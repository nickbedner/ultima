// Native multi-unit build driver. Workers use the existing compiler CLI, not
// shared frontend or LLVM state. No shell commands or shared object filenames.
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#elif !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0600
#endif
#include "compiler_arena.h"
#include "compiler_object_cache.h"
#include "compiler_pdb.h"
#include "compiler_worker_live.h"
#include "compiler_worker_ipc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#include <direct.h>
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#endif
#ifndef ULTIMA_COMPILER_PATH
#define ULTIMA_COMPILER_PATH "./Ultima"
#endif
#ifndef ULTIMA_CLANG_PATH
#define ULTIMA_CLANG_PATH "clang"
#endif
#ifndef ULTIMA_RUNTIME_OBJECT_PATH
#define ULTIMA_RUNTIME_OBJECT_PATH "ultima-runtime.obj"
#endif
#ifndef ULTIMA_RUNTIME_PATH
#define ULTIMA_RUNTIME_PATH "src/runtime.c"
#endif
#define MAX_WORKERS 64
#ifdef _WIN32
typedef HANDLE Worker;
#define NO_WORKER NULL
#else
typedef pid_t Worker;
#define NO_WORKER 0
#endif
struct Unit { const char* source; char* object; };
struct Job { Worker process; size_t unit; size_t count; };

static void* allocate(struct CompilerArena* arena, size_t count, size_t size) {
  if (size && count > SIZE_MAX/size) return NULL;
  return compiler_arena_alloc(arena, count*size, TRUE);
}
static b8 path_argument(const char* s) { return *s && *s!='-' && *s!='@'; }
static b8 library_name(const char* s) {
  if (!*s || *s=='-') return FALSE;
  for (;*s;s++) if (!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s=='_'||*s=='-'||*s=='.'||*s=='+')) return FALSE;
  return TRUE;
}
static b8 same_file(const char* a, const char* b) {
  if (!strcmp(a,b)) return TRUE;
#ifdef _WIN32
  HANDLE x=CreateFileA(a,0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,NULL);
  HANDLE y=CreateFileA(b,0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,NULL);
  BY_HANDLE_FILE_INFORMATION i,j;
  b8 same=x!=INVALID_HANDLE_VALUE&&y!=INVALID_HANDLE_VALUE&&GetFileInformationByHandle(x,&i)&&GetFileInformationByHandle(y,&j)&&i.dwVolumeSerialNumber==j.dwVolumeSerialNumber&&i.nFileIndexHigh==j.nFileIndexHigh&&i.nFileIndexLow==j.nFileIndexLow;
  if(x!=INVALID_HANDLE_VALUE) CloseHandle(x);
  if(y!=INVALID_HANDLE_VALUE) CloseHandle(y);
  return same;
#else
  struct stat x,y;
  return !stat(a,&x)&&!stat(b,&y)&&x.st_dev==y.st_dev&&x.st_ino==y.st_ino;
#endif
}
// Do not replace source files, directories, or symlinks as executable outputs.
// Existing native executables can be replaced, but other formats are refused.
static b8 output_safe(const char* path) {
#ifdef _WIN32
  DWORD attributes=GetFileAttributesA(path);
  if(attributes==INVALID_FILE_ATTRIBUTES) return GetLastError()==ERROR_FILE_NOT_FOUND;
  if(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) return FALSE;
#else
  struct stat st;
  if(lstat(path,&st)) return errno==ENOENT;
  if(!S_ISREG(st.st_mode)||!(st.st_mode&0111)) return FALSE;
#endif
  FILE* f=fopen(path,"rb");
  if(!f) return FALSE;
  unsigned char h[20]={0};
  size_t n=fread(h,1,sizeof(h),f); fclose(f);
#ifdef _WIN32
  return n>=2&&h[0]=='M'&&h[1]=='Z';
#else
  if(n>=18&&h[0]==0x7f&&h[1]=='E'&&h[2]=='L'&&h[3]=='F') {
    unsigned type=h[5]==1?h[16]|((unsigned)h[17]<<8):h[17]|((unsigned)h[16]<<8);
    return type==2||type==3;
  }
  // Native Mach-O executable (MH_EXECUTE), either byte order.
  if(n>=16&&h[0]==0xcf&&h[1]==0xfa&&h[2]==0xed&&h[3]==0xfe) return h[12]==2&&h[13]==0&&h[14]==0&&h[15]==0;
  if(n>=16&&h[0]==0xfe&&h[1]==0xed&&h[2]==0xfa&&h[3]==0xcf) return h[15]==2&&h[12]==0&&h[13]==0&&h[14]==0;
  return FALSE;
#endif
}
static unsigned default_jobs(void) {
#ifdef _WIN32
  SYSTEM_INFO info; GetSystemInfo(&info); unsigned n=info.dwNumberOfProcessors;
#else
  long cpus=sysconf(_SC_NPROCESSORS_ONLN); unsigned n=cpus>0&&cpus<UINT_MAX?(unsigned)cpus:1;
#endif
  return n>8?8:n?n:1;
}
static unsigned parse_jobs(const char* s) {
  unsigned n=0;
  if(!*s) return 0;
  for(;*s;s++) { if(*s<'0'||*s>'9'||n>MAX_WORKERS) return 0; n=n*10+(unsigned)(*s-'0'); }
  return n<=MAX_WORKERS?n:0;
}
static char* staging_directory(struct CompilerArena* arena,const char* output) {
  size_t n=strlen(output);
  if(n>SIZE_MAX-80) return NULL;
  char* path=allocate(arena,n+80,1);
  if(!path) return NULL;
#ifdef _WIN32
  for(unsigned i=0;i<1024;i++) {
    snprintf(path,n+80,"%s.ultima-build-%lu-%u",output,(unsigned long)GetCurrentProcessId(),i);
    if(CreateDirectoryA(path,NULL)) return path;
    if(GetLastError()!=ERROR_ALREADY_EXISTS) return NULL;
  }
  return NULL;
#else
  snprintf(path,n+80,"%s.ultima-build-XXXXXX",output);
  return mkdtemp(path);
#endif
}
static char* stage_path(struct CompilerArena* arena,const char* directory,size_t index,b8 executable) {
  size_t n=strlen(directory);
  if(n>SIZE_MAX-64) return NULL;
  char* path=allocate(arena,n+64,1);
  if(path) {
    if(executable) snprintf(path,n+64,"%s/result.exe",directory);
    else snprintf(path,n+64,"%s/unit-%zu.obj",directory,index);
  }
  return path;
}
#ifdef _WIN32
static char* quote_argument(struct CompilerArena* arena,const char* arg) {
  size_t n=strlen(arg); if(n>(SIZE_MAX-3)/2) return NULL;
  char* result=allocate(arena,n*2+3,1); if(!result) return NULL;
  char* out=result; *out++='"';
  while(*arg) {
    size_t slashes=0; while(*arg=='\\') {slashes++;arg++;}
    size_t count=(*arg=='"'||!*arg)?slashes*2:slashes;
    while(count--) *out++='\\';
    if(*arg=='"') *out++='\\';
    if(*arg) *out++=*arg++;
  }
  *out++='"'; *out=0; return result;
}
#endif
static Worker start_process(struct CompilerArena* arena,const char** args,size_t count) {
  fflush(stdout); fflush(stderr);
#ifdef _WIN32
  struct CompilerArenaMark mark=compiler_arena_mark(arena);
  const char** quoted=allocate(arena,count+1,sizeof(*quoted));
  intptr_t handle=-1;
  if(quoted) {
    size_t i=0; for(;i<count;i++) {quoted[i]=quote_argument(arena,args[i]);if(!quoted[i])break;}
    if(i==count) handle=_spawnv(_P_NOWAIT,args[0],quoted);
  }
  compiler_arena_rewind(arena,mark);
  return handle==-1?NO_WORKER:(HANDLE)handle;
#else
  (void)arena;(void)count;
  pid_t pid=fork();
  if(pid==0) {execv(args[0],(char* const*)args);perror(args[0]);_exit(127);}
  return pid>0?pid:NO_WORKER;
#endif
}
// Wait for whichever worker finishes first, so a slow unit never prevents
// dispatch of another unit when a different slot becomes available.
static int wait_job(struct Job* jobs,size_t count,size_t* index) {
#ifdef _WIN32
  HANDLE handles[MAX_WORKERS];
  for(size_t i=0;i<count;i++) handles[i]=jobs[i].process;
  DWORD result=WaitForMultipleObjects((DWORD)count,handles,FALSE,INFINITE);
  if(result<WAIT_OBJECT_0+count) {
    *index=result-WAIT_OBJECT_0; DWORD code=1;
    GetExitCodeProcess(handles[*index],&code);CloseHandle(handles[*index]);
    return code==0?0:1;
  }
  // Drain one process even if the multi-wait itself failed.
  *index=0; WaitForSingleObject(handles[0],INFINITE);CloseHandle(handles[0]);return 1;
#else
  int status; pid_t pid;
  do {pid=waitpid(count==1?jobs[0].process:-1,&status,0);} while(pid<0&&errno==EINTR);
  if(pid>0) for(size_t i=0;i<count;i++) if(jobs[i].process==pid) {
    *index=i; return WIFEXITED(status)&&WEXITSTATUS(status)==0?0:1;
  }
  *index=0;
  do {pid=waitpid(jobs[0].process,&status,0);} while(pid<0&&errno==EINTR);
  return 1;
#endif
}
// Nonblocking process observation is required even if a worker exits without
// a completion (fatal diagnostic, crash or incompatible compiler override).
static int poll_worker(Worker process) {
#ifdef _WIN32
  DWORD wait=WaitForSingleObject(process,0);
  if(wait==WAIT_TIMEOUT)return 0;
  DWORD code=1;
  b8 ok=wait==WAIT_OBJECT_0&&GetExitCodeProcess(process,&code)&&code==0;
  CloseHandle(process);return ok?1:-1;
#else
  int status;pid_t p;
  do {p=waitpid(process,&status,WNOHANG);}while(p<0&&errno==EINTR);
  if(!p)return 0;
  return p==process&&WIFEXITED(status)&&WEXITSTATUS(status)==0?1:-1;
#endif
}
static void terminate_worker(Worker process) {
#ifdef _WIN32
  TerminateProcess(process,1);WaitForSingleObject(process,INFINITE);CloseHandle(process);
#else
  kill(process,SIGKILL);int status;while(waitpid(process,&status,0)<0&&errno==EINTR){}
#endif
}
// Reap an orderly shutdown without a tight polling loop on supported hosts.
static b8 wait_worker_grace(Worker process) {
#ifdef _WIN32
  if(WaitForSingleObject(process,2000)==WAIT_OBJECT_0)return poll_worker(process)!=0;
  return FALSE;
#elif defined(__linux__)
  int fd=compiler_worker_pidfd(process);
  if(fd>=0) {
    struct pollfd wait={fd,POLLIN,0};
    int result=poll(&wait,1,2000);
    close(fd);
    if(result>=0)return poll_worker(process)!=0;
  }
#endif
#ifndef _WIN32
  // Older kernels and unsupported hosts keep the previous bounded fallback.
  for(unsigned n=0;n<1000;n++) {
    if(poll_worker(process))return TRUE;
    compiler_worker_pause();
  }
  return FALSE;
#endif
}
struct LiveJob {
  Worker process;
  struct CompilerWorkerMailbox box;
  const char* prefix;
  size_t unit;
  u32 requests;
  b8 busy,stopping;
#ifdef __linux__
  int ipc; // descriptor plus one; zero means mailbox transport
  u8 ack[COMPILER_IPC_ACK];
  size_t ack_used;
#elif defined(_WIN32)
  HANDLE ipc,read_event;
  OVERLAPPED read_op;
  u8 ack[COMPILER_IPC_ACK];
  size_t ack_used;
  b8 read_pending;
#endif
};
#ifdef _WIN32
#include "compiler_worker_pipe.h"
#endif
static b8 live_send(struct LiveJob* j,u32 seq,const struct CompilerWorkerUnit* unit) {
#ifdef __linux__
  if(j->ipc)return compiler_ipc_send(j->ipc-1,seq,unit);
#elif defined(_WIN32)
  if(j->ipc)return compiler_pipe_send(j,seq,unit);
#endif
  return compiler_worker_send(&j->box,seq,unit);
}
static int live_completion(struct LiveJob* j) {
#ifdef __linux__
  if(j->ipc)return compiler_ipc_completion(j->ipc-1,j->requests,j->ack,&j->ack_used);
#elif defined(_WIN32)
  if(j->ipc)return compiler_pipe_completion(j);
#endif
  return compiler_worker_completion(&j->box,j->requests);
}
static void live_cleanup(struct LiveJob* j) {
#ifdef __linux__
  if(j->ipc){close(j->ipc-1);j->ipc=0;j->ack_used=0;return;}
#elif defined(_WIN32)
  if(j->ipc){compiler_pipe_cleanup(j);return;}
#endif
  compiler_worker_mailbox_cleanup(&j->box);
}
#ifdef __linux__
static Worker start_ipc_worker(struct LiveJob* j,const char** args,size_t flag_count,const char* compiler,const char** flags) {
  int pair[2];
  if(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair))return NO_WORKER;
  if(pair[0]<3||pair[1]<3||pair[0]==INT_MAX){close(pair[0]);close(pair[1]);return NO_WORKER;}
  char descriptor[32];snprintf(descriptor,sizeof(descriptor),"%d",pair[1]);
  size_t n=0;args[n++]=compiler;args[n++]="--worker-ipc";args[n++]=descriptor;
  for(size_t f=0;f<flag_count;f++)args[n++]=flags[f];args[n]=NULL;
  fflush(stdout);fflush(stderr);
  pid_t pid=fork();
  if(!pid) {
    close(pair[0]);
    if(fcntl(pair[1],F_SETFD,0)<0)_exit(127);
    execv(compiler,(char* const*)args);_exit(127);
  }
  close(pair[1]);
  if(pid<0){close(pair[0]);return NO_WORKER;}
  j->ipc=pair[0]+1;j->ack_used=0;
  return pid;
}
static void wait_ipc_workers(struct LiveJob* live,unsigned workers) {
  struct pollfd fds[MAX_WORKERS*2];int owned[MAX_WORKERS];size_t n=0,owned_count=0;
  int timeout=-1;
  for(unsigned i=0;i<workers;i++) {
    struct LiveJob* j=&live[i];if(j->process==NO_WORKER)continue;
    if(j->busy)fds[n++]=(struct pollfd){j->ipc-1,POLLIN,0};
    int fd=compiler_worker_pidfd(j->process);
    if(fd>=0){owned[owned_count++]=fd;fds[n++]=(struct pollfd){fd,POLLIN,0};}
    else timeout=COMPILER_WORKER_PROCESS_HEALTH_MS;
  }
  if(n||timeout>=0)poll(fds,(nfds_t)n,timeout);
  for(size_t i=0;i<owned_count;i++)close(owned[i]);
}
#endif
struct DaemonPool {
  struct CompilerArena storage;
  struct LiveJob live[MAX_WORKERS];
  const char* directory;
  const char* compiler;
  const char** flags;
  size_t flag_count;
  unsigned workers;
  u8 digest[32];
};
// Only idle workers are retained across builds. A failed request or changed
// configuration discards the entire pool; no object publication is shared.
static void daemon_pool_reset(struct DaemonPool* pool) {
  for(unsigned i=0;i<pool->workers;i++) {
    struct LiveJob* j=&pool->live[i];
    if(j->process!=NO_WORKER) {
      if(!j->busy&&!j->stopping&&live_send(j,0,NULL)) {
        // Give a well-behaved worker time to release its LLVM state.
        if(wait_worker_grace(j->process))j->process=NO_WORKER;
      }
      if(j->process!=NO_WORKER)terminate_worker(j->process);
    }
    live_cleanup(j);
  }
  const char* directory=pool->directory;
  compiler_arena_dispose(&pool->storage);
  memset(pool,0,sizeof(*pool));pool->directory=directory;
}
static b8 daemon_pool_prepare(struct DaemonPool* pool,const char* compiler,
                             const char** flags,size_t count,unsigned workers,const u8 digest[32]) {
  b8 same=pool->compiler&&pool->workers==workers&&pool->flag_count==count&&
    !strcmp(pool->compiler,compiler)&&!memcmp(pool->digest,digest,32);
  for(size_t i=0;same&&i<count;i++)same=!strcmp(pool->flags[i],flags[i]);
  if(same)return TRUE;
  daemon_pool_reset(pool);
  pool->workers=workers;pool->flag_count=count;memcpy(pool->digest,digest,32);
  pool->compiler=compiler_worker_suffix(&pool->storage,compiler,"");
  pool->flags=allocate(&pool->storage,count,sizeof(*pool->flags));
  if(!pool->compiler||!pool->flags)goto fail;
  for(size_t i=0;i<count;i++) {
    pool->flags[i]=compiler_worker_suffix(&pool->storage,flags[i],"");
    if(!pool->flags[i])goto fail;
  }
  for(unsigned i=0;i<workers;i++) {
    char suffix[32];snprintf(suffix,sizeof(suffix),"/worker-%u",i);
    struct LiveJob* j=&pool->live[i];
    j->prefix=compiler_worker_suffix(&pool->storage,pool->directory,suffix);
    if(!j->prefix||!compiler_worker_mailbox(&pool->storage,j->prefix,&j->box))goto fail;
  }
  return TRUE;
fail:
  daemon_pool_reset(pool);return FALSE;
}
static b8 schedule_live(struct CompilerArena* arena,const char* directory,const char* compiler,
                        const char** flags,size_t flag_count,const char** args,
                        struct Unit* units,size_t unit_count,unsigned workers,size_t* completed,struct DaemonPool* pool) {
  struct LiveJob local[MAX_WORKERS]={0};
  struct LiveJob* live=pool?pool->live:local;
  size_t next=0,active=0,launched=0; b8 failed=FALSE;
  if(!pool&&workers>unit_count)workers=(unsigned)unit_count;
  char parent[32];
#ifdef _WIN32
  snprintf(parent,sizeof(parent),"%lu",(unsigned long)GetCurrentProcessId());
#else
  snprintf(parent,sizeof(parent),"%lu",(unsigned long)getpid());
#endif
  for(unsigned i=0;!pool&&i<workers;i++) {
    size_t length=strlen(directory);
    char* prefix=length<=SIZE_MAX-64?allocate(arena,length+64,1):NULL;
    if(prefix)snprintf(prefix,length+64,"%s/worker-%u",directory,i);
    live[i].prefix=prefix;
    if(!prefix||!compiler_worker_mailbox(arena,prefix,&live[i].box)){failed=TRUE;break;}
  }
  size_t reused=0;
  if(pool)for(unsigned i=0;i<workers;i++) {
    struct LiveJob* j=&live[i];
    if(j->process==NO_WORKER)continue;
    // An idle process can have exited between requests. Replace it rather
    // than treating it as the failure of a unit from this build.
    if(poll_worker(j->process)) {
      live_cleanup(j);j->process=NO_WORKER;
    } else {active++;reused++;}
  }
#ifdef __linux__
  const char* mailbox=getenv("ULTIMA_WORKER_MAILBOX");
  b8 direct=!(mailbox&&!strcmp(mailbox,"1"));
  struct CompilerWorkerWatch watch={-1};
  if(!direct)watch=compiler_worker_watch_open(pool?pool->directory:directory);
#elif defined(_WIN32)
  const char* mailbox=getenv("ULTIMA_WORKER_MAILBOX");
  b8 direct=!(mailbox&&!strcmp(mailbox,"1"));
  struct CompilerWorkerWatch watch={INVALID_HANDLE_VALUE};
  if(!direct)watch=compiler_worker_watch_open(pool?pool->directory:directory);
#else
  struct CompilerWorkerWatch watch=compiler_worker_watch_open(pool?pool->directory:directory);
#endif
  while(active||(!failed&&next<unit_count)) {
    compiler_worker_watch_refresh(&watch);
    b8 progress=FALSE;
    // Observe every worker before assigning more work. A fatal failure stops
    // dispatch, but already-running requests are allowed to finish.
    for(unsigned i=0;i<workers;i++) {
      struct LiveJob* j=&live[i];if(j->process==NO_WORKER)continue;
      int exited=poll_worker(j->process);
      if(exited) {
        if(j->busy||(!pool&&(exited<0||!j->stopping))||(j->stopping&&exited<0)) {
          fprintf(stderr,"Compilation failed: %s (worker exited)\n",j->busy?units[j->unit].source:"worker shutdown");failed=TRUE;
        }
        live_cleanup(j);j->process=NO_WORKER;active--;progress=TRUE;continue;
      }
      if(j->busy) {
        int ack=live_completion(j);
        if(ack<0) {
          fprintf(stderr,"Compilation failed: %s (invalid worker completion)\n",units[j->unit].source);
          failed=TRUE;terminate_worker(j->process);live_cleanup(j);
          j->process=NO_WORKER;active--;progress=TRUE;
        } else if(ack>0) {j->busy=FALSE;(*completed)++;progress=TRUE;}
      }
    }
    for(unsigned i=0;i<workers;i++) {
      struct LiveJob* j=&live[i];
      if(j->process==NO_WORKER) {
        if(failed||next==unit_count)continue;
#ifdef __linux__
        if(direct)j->process=start_ipc_worker(j,args,flag_count,compiler,flags);
        else
#elif defined(_WIN32)
        if(direct)j->process=start_pipe_worker(arena,j,args,flag_count,compiler,flags);
        else
#endif
        {
        size_t n=0;args[n++]=compiler;args[n++]="--worker-live";args[n++]=j->prefix;args[n++]=parent;
        for(size_t f=0;f<flag_count;f++)args[n++]=flags[f];args[n]=NULL;
        j->process=start_process(arena,args,n);
        }
        if(j->process==NO_WORKER){fprintf(stderr,"Cannot start compiler worker\n");failed=TRUE;continue;}
        j->requests=0;j->busy=FALSE;j->stopping=FALSE;j->unit=next;active++;launched++;progress=TRUE;
      }
      if(j->busy||j->stopping)continue;
      if(pool&&!failed&&next==unit_count&&j->requests<COMPILER_WORKER_BATCH_MAX)continue;
      if(failed||next==unit_count||j->requests==COMPILER_WORKER_BATCH_MAX) {
        if(live_send(j,0,NULL))j->stopping=TRUE;
        else {fprintf(stderr,"Cannot stop compiler worker\n");failed=TRUE;terminate_worker(j->process);live_cleanup(j);j->process=NO_WORKER;active--;}
      } else {
        struct CompilerWorkerUnit request={units[next].source,units[next].object};
        j->unit=next;
        if(live_send(j,j->requests+1,&request)) {
          j->requests++;j->busy=TRUE;printf("[%zu/%zu] Compile %s (persistent worker)\n",next+1,unit_count,units[next].source);next++;
        } else {
          fprintf(stderr,"Cannot send compiler worker request\n");failed=TRUE;terminate_worker(j->process);live_cleanup(j);j->process=NO_WORKER;active--;
        }
      }
      progress=TRUE;
    }
    if(pool&&!failed&&next==unit_count) {
      b8 pending=FALSE;
      for(unsigned i=0;i<workers;i++)if(live[i].process!=NO_WORKER&&(live[i].busy||live[i].stopping))pending=TRUE;
      if(!pending)break;
    }
    if(!progress&&active) {
#ifdef _WIN32
      if(direct){wait_pipe_workers(live,workers);continue;}
      HANDLE processes[MAX_WORKERS];size_t count=0;
      for(unsigned i=0;i<workers;i++)if(live[i].process!=NO_WORKER)processes[count++]=live[i].process;
      compiler_worker_watch_wait(&watch,processes,count);
#elif defined(__linux__)
      if(direct){wait_ipc_workers(live,workers);continue;}
      int processes[MAX_WORKERS];size_t count=0;
      for(unsigned i=0;i<workers;i++)if(live[i].process!=NO_WORKER)processes[count++]=compiler_worker_pidfd(live[i].process);
      compiler_worker_watch_wait(&watch,processes,count);
      for(size_t i=0;i<count;i++)if(processes[i]>=0)close(processes[i]);
#else
      compiler_worker_pause();
#endif
    }
  }
  compiler_worker_watch_close(&watch);
  if(pool)printf("Ultima daemon: %zu warm workers, %zu new processes\n",reused,launched);
  printf("UltimaBuild: %zu compiler processes for %zu units\n",launched,unit_count);
  return !failed&&*completed==unit_count;
}
static b8 publish(const char* from,const char* to) {
#ifdef _WIN32
  return MoveFileExA(from,to,MOVEFILE_REPLACE_EXISTING)!=0;
#else
  return rename(from,to)==0;
#endif
}
static void cleanup(const char* directory,struct Unit* units,size_t count,const char* executable) {
  for(size_t i=0;i<count;i++) {
    if(units[i].object) remove(units[i].object);
  }
  if(executable) remove(executable);
#ifdef _WIN32
  if(!RemoveDirectoryA(directory)) fprintf(stderr,"Could not remove staging directory: %s\n",directory);
#else
  if(rmdir(directory)) fprintf(stderr,"Could not remove staging directory: %s\n",directory);
#endif
}
static int usage(void) {
  fputs("Usage: UltimaBuild [-j N] [--persistent-workers] [-Odev|-O0|-O1|-O2|-O3|-Os|-Oz] [--cpu name] [--features list] [--object-cache dir] [--object-cache-stats] [--header-cache dir] [--header-cache-stats] [--link path] [--library name] [--runtime-source] [-g] [--lto|--lto=thin] [--thinlto-cache dir] [--profile-generate|--profile-use file] [--link-cache dir --link-cache-stamp file [--link-cache-dependencies]] [--compiler path] -o executable unit.ult [unit.ult ...]\n",stderr);
  fputs("       UltimaBuild --daemon-session (binary request stream on stdin)\n",stderr);
  return 2;
}
static int build(int argc,char** argv,struct CompilerArena* arena,struct DaemonPool* pool) {
  const char* compiler=ULTIMA_COMPILER_PATH; const char* output=NULL;
  const char* runtime=ULTIMA_RUNTIME_OBJECT_PATH;
  const char* link_cache_dir=NULL;const char* link_stamp=NULL; b8 named_library=FALSE,link_dependencies=FALSE;
  b8 pgo=FALSE;const char* profile=NULL;u8 profile_digest[32];
  b8 lto=FALSE,thin_lto=FALSE,debug=FALSE;const char* opt_arg=NULL;const char* thin_cache=NULL;
  unsigned workers=default_jobs(); b8 jobs_set=FALSE,compiler_set=FALSE,runtime_set=FALSE,persistent_workers=FALSE;
  b8 cache=FALSE,cache_stats=FALSE,header=FALSE,header_stats=FALSE,cpu=FALSE,features=FALSE,opt=FALSE;
  struct Unit* units=allocate(arena,(size_t)argc,sizeof(*units));
  const char** flags=allocate(arena,(size_t)argc+2,sizeof(*flags));
  const char** links=allocate(arena,(size_t)argc,sizeof(*links));
  const char** protected_paths=allocate(arena,(size_t)argc,sizeof(*protected_paths));
  if(!units||!flags||!links||!protected_paths) return 1;
  size_t unit_count=0,flag_count=0,link_count=0,protected_count=0;
  flags[flag_count++]="--no-token-dump";
  for(int i=1;i<argc;i++) {
    const char* a=argv[i];
    if(!strcmp(a,"-j")&&!jobs_set&&i+1<argc) { jobs_set=TRUE;workers=parse_jobs(argv[++i]);if(!workers)return usage(); }
    else if(!strcmp(a,"--persistent-workers")&&!persistent_workers) persistent_workers=TRUE;
    else if(!strcmp(a,"-o")&&!output&&i+1<argc&&path_argument(argv[i+1])) output=argv[++i];
    else if(!strcmp(a,"--compiler")&&!compiler_set&&i+1<argc&&path_argument(argv[i+1])) {compiler_set=TRUE;compiler=argv[++i];}
    else if(!strcmp(a,"-g")&&!debug) {debug=TRUE;flags[flag_count++]=a;}
    else if((!strcmp(a,"--lto")||!strcmp(a,"--lto=thin"))&&!lto) {lto=TRUE;thin_lto=!strcmp(a,"--lto=thin");flags[flag_count++]=a;}
    else if(!strcmp(a,"--profile-generate")&&!pgo) {pgo=TRUE;flags[flag_count++]=a;}
    else if(!strcmp(a,"--profile-use")&&!pgo&&i+1<argc&&path_argument(argv[i+1])) {
      pgo=TRUE;flags[flag_count++]=a;profile=argv[++i];flags[flag_count++]=profile;
      protected_paths[protected_count++]=profile;
    }
    else if(!strcmp(a,"--thinlto-cache")&&!thin_cache&&i+1<argc&&path_argument(argv[i+1])) thin_cache=argv[++i];
    else if(!strcmp(a,"--runtime-source")&&!runtime_set) {runtime_set=TRUE;runtime=ULTIMA_RUNTIME_PATH;}
    else if(!strcmp(a,"--link")&&i+1<argc&&path_argument(argv[i+1])) {links[link_count++]=argv[++i];protected_paths[protected_count++]=argv[i];}
    else if(!strcmp(a,"--link-cache")&&!link_cache_dir&&i+1<argc&&path_argument(argv[i+1])) link_cache_dir=argv[++i];
    else if(!strcmp(a,"--link-cache-dependencies")&&!link_dependencies) link_dependencies=TRUE;
    else if(!strcmp(a,"--link-cache-stamp")&&!link_stamp&&i+1<argc&&path_argument(argv[i+1])) link_stamp=argv[++i];
    else if(!strcmp(a,"--library")&&i+1<argc&&library_name(argv[i+1])) {named_library=TRUE;links[link_count++]="-l";links[link_count++]=argv[++i];}
    else if((!strcmp(a,"--cpu")&&!cpu)||(!strcmp(a,"--features")&&!features)||(!strcmp(a,"--object-cache")&&!cache)||(!strcmp(a,"--header-cache")&&!header)) {
      if(i+1>=argc||!*argv[i+1]) return usage();
      if(!strcmp(a,"--cpu")) cpu=TRUE; else if(!strcmp(a,"--features")) features=TRUE; else if(!strcmp(a,"--object-cache")) cache=TRUE; else header=TRUE;
      flags[flag_count++]=a;flags[flag_count++]=argv[++i];
    } else if(!strcmp(a,"--object-cache-stats")&&!cache_stats) {cache_stats=TRUE;flags[flag_count++]=a;}
    else if(!strcmp(a,"--header-cache-stats")&&!header_stats) {header_stats=TRUE;flags[flag_count++]=a;}
    else if(!opt&&(!strcmp(a,"-Odev")||!strcmp(a,"-O0")||!strcmp(a,"-O1")||!strcmp(a,"-O2")||!strcmp(a,"-O3")||!strcmp(a,"-Os")||!strcmp(a,"-Oz"))) {opt=TRUE;opt_arg=a;flags[flag_count++]=a;}
    else if(path_argument(a)) {size_t n=strlen(a);if(n<5||strcmp(a+n-4,".ult"))return usage();units[unit_count++].source=a;}
    else return usage();
  }
  if(!unit_count||!output||(cache_stats&&!cache)||(header_stats&&!header)||((link_cache_dir!=NULL)!=(link_stamp!=NULL))) return usage();
  if(link_dependencies&&!link_cache_dir)return usage();
#if !defined(__linux__) && !defined(_WIN32)
  if(link_dependencies) {fprintf(stderr,"Automatic link dependencies require Linux ELF or Windows COFF LLD\n");return 2;}
#endif
  if(thin_cache&&!thin_lto) return usage();
  if(pgo) {
    if(!opt_arg) {opt_arg="-O2";flags[flag_count++]=opt_arg;}
    if(strcmp(opt_arg,"-O2")&&strcmp(opt_arg,"-O3")) {
      fprintf(stderr,"PGO requires -O2 or -O3\n");return 2;
    }
    const char* override=getenv("CCC_OVERRIDE_OPTIONS");
    if(override&&*override) {fprintf(stderr,"PGO does not support CCC_OVERRIDE_OPTIONS\n");return 2;}
    if(profile&&!compiler_cache_file_digest(profile,profile_digest)) {
      fprintf(stderr,"Cannot read stable regular PGO profile: %s\n",profile);return 1;
    }
  }
#if !defined(__linux__) && !defined(_WIN32)
  if(debug) {fprintf(stderr,"-g executable linking is not yet supported on this platform; use Ultima -g -c\n");return 2;}
#endif
  if(lto) {
    if(!opt_arg) {opt_arg="-O2";flags[flag_count++]=opt_arg;}
    if(strcmp(opt_arg,"-O2")&&strcmp(opt_arg,"-O3")) {
      fprintf(stderr,"--lto requires -O2 or -O3\n");return 2;
    }
  }
  if(!*runtime) runtime=ULTIMA_RUNTIME_PATH;
  const char* pdb=NULL;
#ifdef _WIN32
  if(debug) {
    pdb=compiler_pdb_path(arena,output);
    if(!pdb||!compiler_pdb_safe(pdb,TRUE)||same_file(output,pdb)||same_file(pdb,argv[0])||
       same_file(pdb,compiler)||same_file(pdb,ULTIMA_CLANG_PATH)||same_file(pdb,ULTIMA_RUNTIME_PATH)||
       same_file(pdb,runtime)||(*ULTIMA_RUNTIME_OBJECT_PATH&&same_file(pdb,ULTIMA_RUNTIME_OBJECT_PATH))||
       (link_stamp&&same_file(pdb,link_stamp))) {
      fprintf(stderr,"Unsafe PDB output: %s\n",pdb?pdb:output);return 1;
    }
    for(size_t i=0;i<unit_count;i++)if(same_file(pdb,units[i].source)) {fprintf(stderr,"PDB aliases source: %s\n",pdb);return 1;}
    for(size_t i=0;i<protected_count;i++)if(same_file(pdb,protected_paths[i])) {fprintf(stderr,"PDB aliases link input: %s\n",pdb);return 1;}
  }
#endif
  if(!output_safe(output)||same_file(output,argv[0])||same_file(output,compiler)||same_file(output,ULTIMA_CLANG_PATH)||same_file(output,ULTIMA_RUNTIME_PATH)||same_file(output,runtime)||(*ULTIMA_RUNTIME_OBJECT_PATH&&same_file(output,ULTIMA_RUNTIME_OBJECT_PATH))) {
    fprintf(stderr,"Unsafe executable output: %s\n",output);return 1;
  }
  if(link_stamp&&same_file(output,link_stamp)) {fprintf(stderr,"Output aliases link cache stamp: %s\n",output);return 1;}
  for(size_t i=0;i<unit_count;i++) if(same_file(output,units[i].source)) {fprintf(stderr,"Output aliases source: %s\n",output);return 1;}
  for(size_t i=0;i<protected_count;i++) if(same_file(output,protected_paths[i])) {fprintf(stderr,"Output aliases link input: %s\n",output);return 1;}
  FILE* check=fopen(runtime,"rb"); if(!check) {fprintf(stderr,"Cannot open runtime: %s\n",runtime);return 1;} fclose(check);
  char* dir=staging_directory(arena,output);
  if(!dir) {fprintf(stderr,"Cannot create staging directory for %s\n",output);return 1;}
  char* exe=stage_path(arena,dir,0,TRUE);
#ifdef _WIN32
  char* depfile=link_dependencies?compiler_pdb_join(arena,dir,"link-dependencies.tar"):NULL;
#else
  char* depfile=link_dependencies?compiler_pdb_join(arena,dir,"link-dependencies.d"):NULL;
#endif
  char* staged_pdb=pdb?compiler_pdb_stage_path(arena,dir,pdb):NULL;
  char* pdb_backup=pdb?compiler_pdb_join(arena,dir,"previous-pdb.backup"):NULL;
  b8 failed=!exe||(link_dependencies&&!depfile)||(pdb&&(!staged_pdb||!pdb_backup));
  for(size_t i=0;i<unit_count&&!failed;i++) {units[i].object=stage_path(arena,dir,i,FALSE);if(!units[i].object)failed=TRUE;}
  const char** args=allocate(arena,flag_count+6,sizeof(*args)); if(!args)failed=TRUE;
  struct Job jobs[MAX_WORKERS]; size_t active=0,next=0,completed=0;
  printf("UltimaBuild: %zu units, up to %u workers\n",unit_count,workers);
  if((persistent_workers||pool)&&!failed) {
    struct DaemonPool* warm=NULL;u8 digest[32];
    // PGO inputs and non-regular compiler overrides are handled by ordinary
    // bounded workers, not retained between requests.
    if(pool) {
      if(!pgo&&compiler_cache_file_digest(compiler,digest)) {
        if(daemon_pool_prepare(pool,compiler,flags,flag_count,workers,digest))warm=pool;
        else failed=TRUE;
      } else daemon_pool_reset(pool);
    }
    if(!failed)failed=!schedule_live(arena,dir,compiler,flags,flag_count,args,units,unit_count,workers,&completed,warm);
    if(warm&&!compiler_cache_file_matches(compiler,digest)) {
      fprintf(stderr,"Compiler changed during daemon build; existing executable unchanged\n");failed=TRUE;
    }
  } else while(active||(!failed&&next<unit_count)) {
    while(!failed&&next<unit_count&&active<workers) {
      size_t n=0;args[n++]=compiler;args[n++]="-c";
      for(size_t i=0;i<flag_count;i++)args[n++]=flags[i];
      args[n++]=units[next].source;args[n++]="-o";args[n++]=units[next].object;args[n]=NULL;
      printf("[%zu/%zu] Compile %s\n",next+1,unit_count,units[next].source);
      Worker p=start_process(arena,args,n);
      if(p==NO_WORKER) {fprintf(stderr,"Cannot start compiler for %s\n",units[next].source);failed=TRUE;break;}
      jobs[active++]=(struct Job){p,next,1};next++;
    }
    if(active) {
      size_t slot=0; int result=wait_job(jobs,active,&slot);
      if(result) {fprintf(stderr,"Compilation failed: %s\n",units[jobs[slot].unit].source);failed=TRUE;}
      else completed++;
      jobs[slot]=jobs[--active];
    }
  }
  if(!failed&&profile&&!compiler_cache_file_matches(profile,profile_digest)) {
    fprintf(stderr,"PGO profile changed during compilation; existing executable unchanged\n");failed=TRUE;
  }
  // Refuse a custom worker that silently ignores --lto. LLVMWriteBitcodeToFile
  // emits raw bitcode or the Darwin bitcode wrapper, not a native object.
  if(lto&&!failed) for(size_t i=0;i<unit_count;i++) {
    FILE* f=fopen(units[i].object,"rb");unsigned char magic[4];
    b8 valid=f&&fread(magic,1,4,f)==4&&(!memcmp(magic,"BC\300\336",4)||!memcmp(magic,"\336\300\027\013",4));
    if(f)fclose(f);
    if(!valid) {fprintf(stderr,"LTO worker did not emit LLVM bitcode: %s\n",units[i].source);failed=TRUE;break;}
  }
  b8 reused=FALSE,record_ready=FALSE;
  struct LinkCache record={0};u8 result_digest[32];
  if(!failed) {
    // All objects are linked in input order regardless of worker completion.
    size_t count=0;
    const char** link=allocate(arena,unit_count+link_count+34,sizeof(*link));
    if(!link) failed=TRUE;
    else {
      link[count++]=ULTIMA_CLANG_PATH;
      if(pgo)link[count++]="--no-default-config";
      if(pgo&&!profile)link[count++]="-fprofile-generate";
      for(size_t i=0;i<unit_count;i++)link[count++]=units[i].object;
      link[count++]=runtime;
      for(size_t i=0;i<link_count;i++)link[count++]=links[i];
      if(debug) link[count++]="-g";
      if(pdb) {
        char* option=compiler_pdb_option(arena,staged_pdb);
        if(!option){failed=TRUE;goto link_done;}
        link[count++]="-fuse-ld=lld";
        link[count++]="-Xlinker";link[count++]="/DEBUG:FULL";
        link[count++]="-Xlinker";link[count++]=option;
        link[count++]="-Xlinker";link[count++]="/PDBALTPATH:%_PDB%";
      }
      if(lto) {link[count++]=thin_lto?"-flto=thin":"-flto=full";if(!pdb)link[count++]="-fuse-ld=lld";link[count++]=opt_arg;}
      char jobs_option[64];
      if(thin_lto) {
#ifdef _WIN32
        snprintf(jobs_option,sizeof(jobs_option),"/opt:lldltojobs=%u",workers);
#else
        snprintf(jobs_option,sizeof(jobs_option),"--thinlto-jobs=%u",workers);
#endif
        link[count++]="-Xlinker";link[count++]=jobs_option;
#if defined(_WIN32)
        link[count++]="-Xlinker";link[count++]=!strcmp(opt_arg,"-O3")?"/opt:lldlto=3":"/opt:lldlto=2";
#elif defined(__APPLE__)
        link[count++]="-Xlinker";link[count++]=!strcmp(opt_arg,"-O3")?"--lto-O3":"--lto-O2";
#endif
        if(thin_cache) {
#ifdef __APPLE__
          link[count++]="-Xlinker";link[count++]="-cache_path_lto";
          link[count++]="-Xlinker";link[count++]=thin_cache;
#else
#ifdef _WIN32
          const char* prefix="/lldltocache:";
#else
          const char* prefix="--thinlto-cache-dir=";
#endif
          size_t n=strlen(thin_cache),p=strlen(prefix);
          char* option=n<=SIZE_MAX-p-1?allocate(arena,n+p+1,1):NULL;
          if(!option) {failed=TRUE;goto link_done;}
          memcpy(option,prefix,p);memcpy(option+p,thin_cache,n+1);
          link[count++]="-Xlinker";link[count++]=option;
#endif
        }
      }
#ifndef _WIN32
      link[count++]="-lm";
#endif
      if(depfile) {
        if(!lto&&!pdb)link[count++]="-fuse-ld=lld";
#ifdef _WIN32
        const char prefix[]="/reproduce:";
        size_t n=strlen(depfile);
        char* option=n<=SIZE_MAX-sizeof(prefix)?allocate(arena,n+sizeof(prefix),1):NULL;
        if(!option){failed=TRUE;goto link_done;}
        memcpy(option,prefix,sizeof(prefix)-1);memcpy(option+sizeof(prefix)-1,depfile,n+1);
        link[count++]="-Xlinker";link[count++]=option;
#else
        link[count++]="-Xlinker";link[count++]="--dependency-file";
        link[count++]="-Xlinker";link[count++]=depfile;
#endif
      }
      link[count++]="-o";link[count++]=exe;link[count]=NULL;
      struct LinkCacheRequest request={.directory=link_cache_dir,.stamp=link_stamp,.dependency_file=depfile,.output=output,.pdb=pdb,
#ifdef _WIN32
        .coff_dependencies=depfile!=NULL,
#endif
        .driver=ULTIMA_CLANG_PATH,.runtime=runtime,.lto_level=lto?opt_arg:NULL,.thin_lto=thin_lto,.thin_jobs=workers,.debug=debug,.objects=link+1+(pgo?1:0)+(pgo&&!profile?1:0),.object_count=unit_count,
        .pgo=pgo,.profile=profile,.profile_digest=profile?profile_digest:NULL,
        .inputs=links,.input_count=link_count};
      if(link_cache_dir) {
        if(runtime_set||(named_library&&!depfile)||!link_cache_prepare(&request,arena,&record))
          puts("Link cache: bypass (untracked inputs or unavailable cache)");
        else if(profile&&same_file(profile,record.entry)) {
          fprintf(stderr,"Link cache entry aliases PGO profile\n");failed=TRUE;goto link_done;
        } else if(output_safe(output)&&link_cache_hit(&record,output,pdb)) {
          puts("Link cache: hit");reused=TRUE;
        } else puts("Link cache: miss");
      }
      if(!reused) {
        printf("UltimaBuild: linking %zu objects\n",unit_count);
        Worker p=start_process(arena,link,count);
        if(p==NO_WORKER)failed=TRUE;
        else {jobs[0]=(struct Job){p,0,1};size_t slot;failed=wait_job(jobs,1,&slot)!=0;}
        if(failed)fprintf(stderr,"Link failed; existing executable unchanged\n");
        else if(record.entry) {
          record_ready=link_cache_result(&request,&record,arena,exe,staged_pdb,result_digest);
          for(const struct LinkCacheDependency* d=record.dependencies;d;d=d->next)
            if(same_file(output,d->path)||(pdb&&same_file(pdb,d->path))) {
              fprintf(stderr,"Output aliases discovered link dependency: %s\n",d->path);failed=TRUE;break;
            }
          if(depfile&&!record_ready&&!failed)puts("Link cache: not stored (dependency capture or validation failed)");
        }
      }
    }
  }
link_done:
  if(!failed&&profile&&!compiler_cache_file_matches(profile,profile_digest)) {
    fprintf(stderr,"PGO profile changed during linking; existing executable unchanged\n");failed=TRUE;
  }
  if(!failed&&!reused&&(!output_safe(output)||!output_safe(exe)||!(pdb?compiler_pdb_publish(exe,staged_pdb,output,pdb,pdb_backup):publish(exe,output)))) {fprintf(stderr,"Cannot publish executable: %s\n",output);failed=TRUE;}
  if(!failed&&record_ready) puts(link_cache_store(&record,arena,result_digest)?"Link cache: stored":"Link cache: not stored");
  if(depfile)remove(depfile);
  if(staged_pdb)remove(staged_pdb);
  cleanup(dir,units,unit_count,exe);
  if(failed) {fprintf(stderr,"UltimaBuild failed (%zu/%zu units completed)\n",completed,unit_count);return 1;}
  printf("Built: %s (%zu units)\n",output,completed);
  if(pdb)printf("Debug symbols: %s\n",pdb);
  return 0;
}
// Explicit foreground daemon session. Input is a bounded binary stream:
// ULTDAEM1 + little-endian u32 argument count + length-prefixed arguments.
// Count zero or EOF stops the session. No shell parsing or network listener.
#define DAEMON_ARGUMENT_MAX 4096u
#define DAEMON_BYTES_MAX (8u*1024u*1024u)
static FILE* daemon_input(void) {
  // The protocol stream must never be inherited as a compiler's stdin.
#ifdef _WIN32
  int fd=_dup(_fileno(stdin));
  if(fd<0)return NULL;
  if(!SetHandleInformation((HANDLE)_get_osfhandle(fd),HANDLE_FLAG_INHERIT,0)||
     _setmode(fd,_O_BINARY)<0||!freopen("NUL","rb",stdin)) {_close(fd);return NULL;}
  FILE* stream=_fdopen(fd,"rb");if(!stream)_close(fd);return stream;
#else
  int fd=dup(STDIN_FILENO);if(fd<0)return NULL;
  if(fcntl(fd,F_SETFD,FD_CLOEXEC)<0||!freopen("/dev/null","rb",stdin)){close(fd);return NULL;}
  FILE* stream=fdopen(fd,"rb");if(!stream)close(fd);return stream;
#endif
}
static int daemon_session(const char* program,const char* marker) {
  struct CompilerArena session={0};struct DaemonPool pool={0};
  FILE* stream=daemon_input();if(!stream)return 1;
  pool.directory=staging_directory(&session,".ultima-daemon");
  if(!pool.directory){fclose(stream);return 1;}
  int status=0;
  if(marker)printf("Ultima daemon: ready %s\n",marker);
  else puts("Ultima daemon: ready");
  fflush(stdout);
  for(;;) {
    char magic[8];u32 count=0;size_t got=fread(magic,1,8,stream);
    if(!got&&feof(stream)&&!ferror(stream))break;
    if(got!=8||memcmp(magic,"ULTDAEM1",8)||!compiler_worker_read_u32(stream,&count)||count>DAEMON_ARGUMENT_MAX) {status=2;break;}
    if(!count)break;
    struct CompilerArena request={0};
    char** args=allocate(&request,(size_t)count+2,sizeof(*args));
    b8 ok=args!=NULL;size_t total=0;
    if(ok)args[0]=(char*)program;
    for(u32 i=1;ok&&i<=count;i++) {
      u32 n=0;
      ok=compiler_worker_read_u32(stream,&n)&&n&&n<=COMPILER_WORKER_PATH_MAX&&n<=DAEMON_BYTES_MAX-total;
      if(!ok)break;
      total+=n;args[i]=compiler_arena_alloc(&request,(size_t)n+1,FALSE);
      ok=args[i]&&fread(args[i],1,n,stream)==n&&!memchr(args[i],0,n);
      if(ok)args[i][n]=0;
    }
    if(!ok){compiler_arena_dispose(&request);status=2;break;}
    int result=build((int)count+1,args,&request,&pool);
    if(result)daemon_pool_reset(&pool);
    compiler_arena_dispose(&request);
    fflush(stderr);
    if(marker)printf("\nUltima daemon: result %s %d\n",marker,result);
    else printf("Ultima daemon: result %d\n",result);
    fflush(stdout);
  }
  if(status)fprintf(stderr,"Invalid Ultima daemon request\n");
  daemon_pool_reset(&pool);cleanup(pool.directory,NULL,0,NULL);
  compiler_arena_dispose(&session);fclose(stream);return status;
}
// The broker's owner lock does not outlive a killed broker. Hold a separate
// native lease until the driver has finished publishing and drained its pool.
// Never inherit the lease into compiler or linker children.
static int guarded_daemon_session(const char* program,const char* marker,const char* lease) {
#ifdef _WIN32
  HANDLE guard=CreateFileA(lease,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                           NULL,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
  OVERLAPPED region={0};
  if(guard==INVALID_HANDLE_VALUE)return 3;
  if(!LockFileEx(guard,LOCKFILE_EXCLUSIVE_LOCK|LOCKFILE_FAIL_IMMEDIATELY,0,1,0,&region)) {
    CloseHandle(guard);return 3;
  }
  int result=daemon_session(program,marker);
  CloseHandle(guard);return result;
#else
  int guard=open(lease,O_CREAT|O_RDWR,0600);
  if(guard<0)return 3;
  if(fcntl(guard,F_SETFD,FD_CLOEXEC)<0||flock(guard,LOCK_EX|LOCK_NB)<0) {
    close(guard);return 3;
  }
  // Broken broker output must not abort the driver before pool cleanup.
  if(signal(SIGPIPE,SIG_IGN)==SIG_ERR){close(guard);return 3;}
  int result=daemon_session(program,marker);
  close(guard);return result;
#endif
}
int main(int argc,char** argv) {
  if(argc>=2&&!strcmp(argv[1],"--daemon-session")) {
    if(argc==2)return daemon_session(argv[0],NULL);
    if(argc==3&&strlen(argv[2])==64&&strspn(argv[2],"0123456789abcdef")==64)
      return daemon_session(argv[0],argv[2]);
    if(argc==4&&strlen(argv[2])==64&&strspn(argv[2],"0123456789abcdef")==64)
      return guarded_daemon_session(argv[0],argv[2],argv[3]);
    return usage();
  }
  struct CompilerArena arena={0};int result=build(argc,argv,&arena,NULL);compiler_arena_dispose(&arena);return result;
}
