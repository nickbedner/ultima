#pragma once
// Direct transport: a private inherited endpoint per compiler. Diagnostics
// remain separate from binary protocol traffic.
#if defined(__linux__) || defined(_WIN32)
#include "compiler_worker.h"
#include <errno.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
typedef HANDLE CompilerIpcEndpoint;
#else
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
typedef int CompilerIpcEndpoint;
#endif

#define COMPILER_IPC_HEADER 20
#define COMPILER_IPC_ACK 12
static inline void compiler_ipc_store(u8* p,u32 n) {
  p[0]=(u8)n;p[1]=(u8)(n>>8);p[2]=(u8)(n>>16);p[3]=(u8)(n>>24);
}
static inline u32 compiler_ipc_load(const u8* p) {
  return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);
}
#ifdef _WIN32
// The child endpoint is synchronous; EOF or a broken pipe ends the worker.
static inline b8 compiler_ipc_read(CompilerIpcEndpoint fd,void* data,size_t size) {
  u8* p=data;
  while(size) {
    DWORD got=0;
    if(!ReadFile(fd,p,(DWORD)size,&got,NULL)||!got)return FALSE;
    p+=got;size-=got;
  }
  return TRUE;
}
static inline b8 compiler_ipc_write(CompilerIpcEndpoint fd,const void* data,size_t size) {
  const u8* p=data;
  while(size) {
    DWORD sent=0;
    if(!WriteFile(fd,p,(DWORD)size,&sent,NULL)||!sent)return FALSE;
    p+=sent;size-=sent;
  }
  return TRUE;
}
#else
static inline b8 compiler_ipc_read(CompilerIpcEndpoint fd,void* data,size_t size) {
  u8* p=data;
  while(size) {
    ssize_t n=recv(fd,p,size,0);
    if(n<0&&errno==EINTR)continue;
    if(n<=0)return FALSE;
    p+=n;size-=(size_t)n;
  }
  return TRUE;
}
// Never block the scheduler behind a compiler which does not read its input.
// A partial failed send invalidates the channel; its caller retires the worker.
static inline b8 compiler_ipc_write(int fd,const void* data,size_t size) {
  const u8* p=data;
  while(size) {
    ssize_t n=send(fd,p,size,MSG_NOSIGNAL|MSG_DONTWAIT);
    if(n<0&&errno==EINTR)continue;
    if(n<=0)return FALSE;
    p+=n;size-=(size_t)n;
  }
  return TRUE;
}
#endif
static inline b8 compiler_ipc_path_valid(const char* s,size_t n) {
  return s&&n&&n<=COMPILER_WORKER_PATH_MAX&&s[0]!='-'&&s[0]!='@'&&!memchr(s,0,n);
}
#ifdef __linux__
static inline b8 compiler_ipc_send(int fd,u32 seq,const struct CompilerWorkerUnit* unit) {
  size_t a=0,b=0;
  if(seq) {
    if(seq>COMPILER_WORKER_BATCH_MAX||!unit||!unit->source||!unit->object)return FALSE;
    a=strlen(unit->source);b=strlen(unit->object);
    if(!compiler_ipc_path_valid(unit->source,a)||!compiler_ipc_path_valid(unit->object,b))return FALSE;
  }
  u8 header[COMPILER_IPC_HEADER];memcpy(header,"ULTDIR01",8);
  compiler_ipc_store(header+8,seq);compiler_ipc_store(header+12,(u32)a);compiler_ipc_store(header+16,(u32)b);
  return compiler_ipc_write(fd,header,sizeof(header))&&(!seq||
    (compiler_ipc_write(fd,unit->source,a)&&compiler_ipc_write(fd,unit->object,b)));
}
// Nonblocking, incremental fixed-size completion parsing. No assumption that
// a stream read returns a whole frame, even when the writer used one send.
static inline int compiler_ipc_completion(int fd,u32 expected,u8* ack,size_t* used) {
  while(*used<COMPILER_IPC_ACK) {
    ssize_t n=recv(fd,ack+*used,COMPILER_IPC_ACK-*used,MSG_DONTWAIT);
    if(n<0&&errno==EINTR)continue;
    if(n<0&&(errno==EAGAIN||errno==EWOULDBLOCK))return 0;
    if(n<=0)return -1;
    *used+=(size_t)n;
  }
  *used=0;
  return !memcmp(ack,"ULTACK01",8)&&compiler_ipc_load(ack+8)==expected?1:-1;
}
#endif
static inline char* compiler_ipc_read_path(CompilerIpcEndpoint fd,u32 length,struct CompilerArena* arena) {
  if(!length||length>COMPILER_WORKER_PATH_MAX)return NULL;
  char* path=compiler_arena_alloc(arena,(size_t)length+1,FALSE);
  if(!path||!compiler_ipc_read(fd,path,length)||!compiler_ipc_path_valid(path,length))return NULL;
  path[length]=0;return path;
}
static inline int compiler_worker_ipc_run(int argc,char** argv,int (*compile)(int,char**)) {
  if(argc<3||argc>INT_MAX-4||(size_t)argc+4>SIZE_MAX/sizeof(char*))return 2;
#ifdef _WIN32
  char* end=NULL;errno=0;unsigned long long value=strtoull(argv[2],&end,10);
  if(errno||!value||value>UINTPTR_MAX||*end||argv[2][0]<'0'||argv[2][0]>'9')return 2;
  HANDLE fd=(HANDLE)(uintptr_t)value;DWORD flags=0;
  if(!GetNamedPipeInfo(fd,&flags,NULL,NULL,NULL)||(flags&(PIPE_SERVER_END|PIPE_TYPE_MESSAGE))||
     !SetHandleInformation(fd,HANDLE_FLAG_INHERIT,0))return 2;
#else
  char* end=NULL;errno=0;long value=strtol(argv[2],&end,10);
  if(errno||value<3||value>INT_MAX||*end||argv[2][0]<'0'||argv[2][0]>'9')return 2;
  int fd=(int)value,type=0;socklen_t length=sizeof(type);
  if(getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&length)||type!=SOCK_STREAM||fcntl(fd,F_SETFD,FD_CLOEXEC)<0)return 2;
#endif
  struct CompilerArena storage={0},request={0};
  int result=2;
  char** args=compiler_arena_alloc(&storage,((size_t)argc+4)*sizeof(*args),FALSE);
  if(!args)goto done;
  int n=0;args[n++]=argv[0];args[n++]="-c";
  for(int i=3;i<argc;i++)args[n++]=argv[i];
  for(u32 expected=1;;expected++) {
    u8 header[COMPILER_IPC_HEADER];
    if(!compiler_ipc_read(fd,header,sizeof(header)))break;
    u32 seq=compiler_ipc_load(header+8),a=compiler_ipc_load(header+12),b=compiler_ipc_load(header+16);
    if(memcmp(header,"ULTDIR01",8)||(!seq&&(a||b))||
       (seq&&(seq!=expected||seq>COMPILER_WORKER_BATCH_MAX||!a||!b||a>COMPILER_WORKER_PATH_MAX||b>COMPILER_WORKER_PATH_MAX))) {
      fprintf(stderr,"Invalid Ultima IPC worker request\n");break;
    }
    if(!seq){result=0;break;}
    struct CompilerArenaMark mark=compiler_arena_mark(&request);
    char* source=compiler_ipc_read_path(fd,a,&request);
    char* object=source?compiler_ipc_read_path(fd,b,&request):NULL;
    if(!source||!object){fprintf(stderr,"Invalid Ultima IPC worker path\n");break;}
    args[n]=source;args[n+1]="-o";args[n+2]=object;args[n+3]=NULL;
    printf("Ultima worker: request %u: %s\n",seq,source);fflush(stdout);
    result=compile(n+3,args);fflush(stdout);fflush(stderr);
    compiler_worker_finish_request(&request, mark, args, n);
    if(result)break;
    result=2;
    u8 ack[COMPILER_IPC_ACK];memcpy(ack,"ULTACK01",8);compiler_ipc_store(ack+8,seq);
    if(!compiler_ipc_write(fd,ack,sizeof(ack)))break;
  }
done:
#ifdef _WIN32
  CloseHandle(fd);
#else
  close(fd);
#endif
  compiler_arena_dispose(&request);compiler_arena_dispose(&storage);
  return result;
}
#endif
