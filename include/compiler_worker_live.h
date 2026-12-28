#pragma once
#include "compiler_worker.h"
#include "compiler_worker_wait.h"
#include <errno.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#include <time.h>
#endif

// A private single-request mailbox. Only the driver writes requests and only
// the worker writes completions. Rename publishes a complete closed file;
// the reader removes it before the next request is dispatched. stdout/stderr
// remain available for ordinary compiler diagnostics.
struct CompilerWorkerMailbox {
  char *request, *request_temp, *response, *response_temp;
};
static inline char* compiler_worker_suffix(struct CompilerArena* arena,const char* base,const char* suffix) {
  size_t n=strlen(base),m=strlen(suffix);
  if(n>SIZE_MAX-m-1)return NULL;
  char* path=compiler_arena_alloc(arena,n+m+1,FALSE);
  if(path){memcpy(path,base,n);memcpy(path+n,suffix,m+1);}return path;
}
static inline b8 compiler_worker_mailbox(struct CompilerArena* arena,const char* base,struct CompilerWorkerMailbox* box) {
  box->request=compiler_worker_suffix(arena,base,".request");
  box->request_temp=compiler_worker_suffix(arena,base,".request.tmp");
  box->response=compiler_worker_suffix(arena,base,".response");
  box->response_temp=compiler_worker_suffix(arena,base,".response.tmp");
  return box->request&&box->request_temp&&box->response&&box->response_temp;
}
static inline void compiler_worker_mailbox_cleanup(const struct CompilerWorkerMailbox* box) {
  if(box->request)remove(box->request);
  if(box->request_temp)remove(box->request_temp);
  if(box->response)remove(box->response);
  if(box->response_temp)remove(box->response_temp);
}
// Windows may expose a renamed file while the publisher still owns a
// delete-access handle. Open with compatible sharing, and bound retries for
// short-lived sharing/lock conflicts (including delete-pending access denied).
#ifdef _WIN32
#define COMPILER_MAILBOX_RETRY_COUNT 100
#define COMPILER_MAILBOX_RETRY_MS 5
static inline b8 compiler_worker_retryable(DWORD error) {
  return error==ERROR_SHARING_VIOLATION||error==ERROR_LOCK_VIOLATION||error==ERROR_ACCESS_DENIED;
}
#endif
// 0: absent, 1: opened, -1: permanent error or retry budget exhausted.
static inline int compiler_worker_open_published(const char* path,FILE** file) {
  *file=NULL;
#ifdef _WIN32
  for(unsigned attempt=0;;attempt++) {
    HANDLE handle=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                              NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(handle!=INVALID_HANDLE_VALUE) {
      int fd=_open_osfhandle((intptr_t)handle,_O_RDONLY|_O_BINARY|_O_NOINHERIT);
      if(fd<0) {
        fprintf(stderr,"Ultima mailbox descriptor conversion failed (errno=%d): %s\n",errno,path);
        CloseHandle(handle);return -1;
      }
      *file=_fdopen(fd,"rb");
      if(!*file) {
        fprintf(stderr,"Ultima mailbox stream conversion failed (errno=%d): %s\n",errno,path);
        _close(fd);return -1;
      }
      return 1;
    }
    DWORD error=GetLastError();
    if(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND)return 0;
    if(!compiler_worker_retryable(error)||attempt==COMPILER_MAILBOX_RETRY_COUNT) {
      fprintf(stderr,"Ultima mailbox open failed (Windows error=%lu): %s\n",(unsigned long)error,path);
      return -1;
    }
    Sleep(COMPILER_MAILBOX_RETRY_MS);
  }
#else
  *file=fopen(path,"rb");
  if(*file)return 1;
  if(errno==ENOENT)return 0;
  fprintf(stderr,"Ultima mailbox open failed (errno=%d): %s\n",errno,path);
  return -1;
#endif
}
static inline b8 compiler_worker_remove_published(const char* path) {
#ifdef _WIN32
  for(unsigned attempt=0;;attempt++) {
    if(DeleteFileA(path))return TRUE;
    DWORD error=GetLastError();
    if(!compiler_worker_retryable(error)||attempt==COMPILER_MAILBOX_RETRY_COUNT) {
      fprintf(stderr,"Ultima mailbox removal failed (Windows error=%lu): %s\n",(unsigned long)error,path);
      return FALSE;
    }
    Sleep(COMPILER_MAILBOX_RETRY_MS);
  }
#else
  if(!remove(path))return TRUE;
  fprintf(stderr,"Ultima mailbox removal failed (errno=%d): %s\n",errno,path);
  return FALSE;
#endif
}
static inline b8 compiler_worker_publish(FILE* f,b8 ok,const char* temp,const char* final) {
  if(fclose(f))ok=FALSE;
  if(ok) {
#ifdef _WIN32
    // No replacement: an unconsumed message must never be overwritten.
    for(unsigned attempt=0;;attempt++) {
      if(MoveFileExA(temp,final,0))break;
      DWORD error=GetLastError();
      if(!compiler_worker_retryable(error)||attempt==COMPILER_MAILBOX_RETRY_COUNT) {
        fprintf(stderr,"Ultima mailbox publish failed (Windows error=%lu): %s -> %s\n",(unsigned long)error,temp,final);
        ok=FALSE;break;
      }
      Sleep(COMPILER_MAILBOX_RETRY_MS);
    }
#else
    if(rename(temp,final)!=0){fprintf(stderr,"Ultima mailbox publish failed (errno=%d): %s -> %s\n",errno,temp,final);ok=FALSE;}
#endif
  }
  if(!ok)remove(temp);
  return ok;
}
// seq==0 is an orderly shutdown, otherwise a single unit.
static inline b8 compiler_worker_send(const struct CompilerWorkerMailbox* box,u32 seq,const struct CompilerWorkerUnit* unit) {
  FILE* f=fopen(box->request_temp,"wb");if(!f)return FALSE;
  b8 ok=fwrite("ULTLIVE1",1,8,f)==8&&compiler_worker_write_u32(f,seq);
  if(seq)ok=ok&&unit&&compiler_worker_write_path(f,unit->source)&&compiler_worker_write_path(f,unit->object);
  return compiler_worker_publish(f,ok,box->request_temp,box->request);
}
static inline b8 compiler_worker_ack(const struct CompilerWorkerMailbox* box,u32 seq) {
  FILE* f=fopen(box->response_temp,"wb");if(!f)return FALSE;
  b8 ok=fwrite("ULTDONE1",1,8,f)==8&&compiler_worker_write_u32(f,seq);
  return compiler_worker_publish(f,ok,box->response_temp,box->response);
}
// 0: not yet available, 1: matching completion, -1: malformed or I/O failure.
static inline int compiler_worker_completion(const struct CompilerWorkerMailbox* box,u32 expected) {
  FILE* f=NULL;
  int state=compiler_worker_open_published(box->response,&f);
  if(state!=1)return state;
  char magic[8];u32 seq=0;
  b8 ok=fread(magic,1,8,f)==8&&!memcmp(magic,"ULTDONE1",8)&&compiler_worker_read_u32(f,&seq)&&seq==expected&&fgetc(f)==EOF&&!ferror(f);
  if(fclose(f))ok=FALSE;
  if(!compiler_worker_remove_published(box->response))ok=FALSE;
  if(!ok)fprintf(stderr,"Ultima mailbox invalid completion: expected %u, read %u\n",expected,seq);
  return ok?1:-1;
}
static inline int compiler_worker_live_run(int argc,char** argv,int (*compile)(int,char**)) {
  if(argc<4||argc>INT_MAX-4||(size_t)argc+4>SIZE_MAX/sizeof(char*))return 2;
  char* end=NULL;errno=0;unsigned long parent=strtoul(argv[3],&end,10);
  if(errno||!parent||*end||argv[3][0]<'0'||argv[3][0]>'9'||parent>UINT32_MAX)return 2;
#ifdef _WIN32
  HANDLE owner=OpenProcess(SYNCHRONIZE,FALSE,(DWORD)parent);
  if(!owner){fprintf(stderr,"Ultima mailbox parent open failed (Windows error=%lu)\n",(unsigned long)GetLastError());return 2;}
#endif
  struct CompilerArena storage={0},request={0};struct CompilerWorkerMailbox box={0};
  int result=2;
  // Resolve the mailbox directory before opening the watcher. A request can
  // already exist when the worker starts, so always scan after arming it.
  char* directory=compiler_worker_suffix(&storage,argv[2],"");
  if(directory) {
    char* slash=strrchr(directory,'/');
#ifdef _WIN32
    char* backslash=strrchr(directory,'\\');
    if(backslash&&(!slash||backslash>slash))slash=backslash;
    if(slash==directory||(slash&&slash==directory+2&&directory[1]==':'))slash++;
#else
    if(slash==directory)slash++;
#endif
    if(slash)*slash=0;else directory=".";
  }
  struct CompilerWorkerWatch watch=compiler_worker_watch_open(directory?directory:".");
#ifdef __linux__
  int owner_fd=compiler_worker_pidfd((pid_t)parent);
#endif
  char** args=compiler_arena_alloc(&storage,((size_t)argc+4)*sizeof(*args),FALSE);
  if(!args||!compiler_worker_mailbox(&storage,argv[2],&box))goto done;
  int n=0;args[n++]=argv[0];args[n++]="-c";
  for(int i=4;i<argc;i++)args[n++]=argv[i];
  for(u32 expected=1;;) {
    compiler_worker_watch_refresh(&watch);
#ifdef _WIN32
    if(WaitForSingleObject(owner,0)!=WAIT_TIMEOUT)break;
#else
    if((unsigned long)getppid()!=parent)break;
#endif
    FILE* f=NULL;
    int state=compiler_worker_open_published(box.request,&f);
    if(state!=1) {
      if(state<0)break;
#ifdef _WIN32
      compiler_worker_watch_wait(&watch,&owner,1);
#elif defined(__linux__)
      compiler_worker_watch_wait(&watch,&owner_fd,1);
#else
      compiler_worker_pause();
#endif
      continue;
    }
    struct CompilerArenaMark mark=compiler_arena_mark(&request);
    char magic[8];u32 seq=0;char* source=NULL;char* object=NULL;
    b8 ok=fread(magic,1,8,f)==8&&!memcmp(magic,"ULTLIVE1",8)&&compiler_worker_read_u32(f,&seq);
    if(ok&&seq) {
      ok=seq==expected&&seq<=COMPILER_WORKER_BATCH_MAX;
      if(ok){source=compiler_worker_read_path(f,&request);object=compiler_worker_read_path(f,&request);ok=source&&object;}
    }
    if(ok)ok=fgetc(f)==EOF&&!ferror(f);
    if(fclose(f))ok=FALSE;
    if(!compiler_worker_remove_published(box.request))ok=FALSE;
    if(!ok){fprintf(stderr,"Invalid Ultima live worker request\n");break;}
    if(!seq){result=0;break;}
    args[n]=source;args[n+1]="-o";args[n+2]=object;args[n+3]=NULL;
    printf("Ultima worker: request %u: %s\n",seq,source);fflush(stdout);
    result=compile(n+3,args);fflush(stdout);fflush(stderr);
    compiler_worker_finish_request(&request, mark, args, n);
    if(result)break;
    result=2;
    if(!compiler_worker_ack(&box,seq)){fprintf(stderr,"Ultima mailbox acknowledgement failed for request %u\n",seq);break;}
    expected++;
  }
done:
  compiler_worker_watch_close(&watch);
#ifdef __linux__
  if(owner_fd>=0)close(owner_fd);
#endif
  compiler_arena_dispose(&request);compiler_arena_dispose(&storage);
#ifdef _WIN32
  CloseHandle(owner);
#endif
  return result;
}
