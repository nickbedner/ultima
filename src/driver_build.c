// Native multi-unit build driver. Workers use the existing compiler CLI, not
// shared frontend or LLVM state. No shell commands or shared object filenames.
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "compiler_arena.h"
#include "compiler_object_cache.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#include <direct.h>
#else
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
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
struct Job { Worker process; size_t unit; };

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
  do {pid=waitpid(-1,&status,0);} while(pid<0&&errno==EINTR);
  if(pid>0) for(size_t i=0;i<count;i++) if(jobs[i].process==pid) {
    *index=i; return WIFEXITED(status)&&WEXITSTATUS(status)==0?0:1;
  }
  *index=0;
  do {pid=waitpid(jobs[0].process,&status,0);} while(pid<0&&errno==EINTR);
  return 1;
#endif
}
static b8 publish(const char* from,const char* to) {
#ifdef _WIN32
  return MoveFileExA(from,to,MOVEFILE_REPLACE_EXISTING)!=0;
#else
  return rename(from,to)==0;
#endif
}
static void cleanup(const char* directory,struct Unit* units,size_t count,const char* executable) {
  for(size_t i=0;i<count;i++) if(units[i].object) remove(units[i].object);
  if(executable) remove(executable);
#ifdef _WIN32
  if(!RemoveDirectoryA(directory)) fprintf(stderr,"Could not remove staging directory: %s\n",directory);
#else
  if(rmdir(directory)) fprintf(stderr,"Could not remove staging directory: %s\n",directory);
#endif
}
static int usage(void) {
  fputs("Usage: UltimaBuild [-j N] [-Odev|-O0|-O1|-O2|-O3|-Os|-Oz] [--cpu name] [--features list] [--object-cache dir] [--object-cache-stats] [--header-cache dir] [--header-cache-stats] [--link path] [--library name] [--runtime-source] [--lto|--lto=thin] [--thinlto-cache dir] [--link-cache dir --link-cache-stamp file] [--compiler path] -o executable unit.ult [unit.ult ...]\n",stderr);
  return 2;
}
static int build(int argc,char** argv,struct CompilerArena* arena) {
  const char* compiler=ULTIMA_COMPILER_PATH; const char* output=NULL;
  const char* runtime=ULTIMA_RUNTIME_OBJECT_PATH;
  const char* link_cache_dir=NULL;const char* link_stamp=NULL; b8 named_library=FALSE;
  b8 lto=FALSE,thin_lto=FALSE;const char* opt_arg=NULL;const char* thin_cache=NULL;
  unsigned workers=default_jobs(); b8 jobs_set=FALSE,compiler_set=FALSE,runtime_set=FALSE;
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
    else if(!strcmp(a,"-o")&&!output&&i+1<argc&&path_argument(argv[i+1])) output=argv[++i];
    else if(!strcmp(a,"--compiler")&&!compiler_set&&i+1<argc&&path_argument(argv[i+1])) {compiler_set=TRUE;compiler=argv[++i];}
    else if((!strcmp(a,"--lto")||!strcmp(a,"--lto=thin"))&&!lto) {lto=TRUE;thin_lto=!strcmp(a,"--lto=thin");flags[flag_count++]=a;}
    else if(!strcmp(a,"--thinlto-cache")&&!thin_cache&&i+1<argc&&path_argument(argv[i+1])) thin_cache=argv[++i];
    else if(!strcmp(a,"--runtime-source")&&!runtime_set) {runtime_set=TRUE;runtime=ULTIMA_RUNTIME_PATH;}
    else if(!strcmp(a,"--link")&&i+1<argc&&path_argument(argv[i+1])) {links[link_count++]=argv[++i];protected_paths[protected_count++]=argv[i];}
    else if(!strcmp(a,"--link-cache")&&!link_cache_dir&&i+1<argc&&path_argument(argv[i+1])) link_cache_dir=argv[++i];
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
  if(thin_cache&&!thin_lto) return usage();
  if(lto) {
    if(!opt_arg) {opt_arg="-O2";flags[flag_count++]=opt_arg;}
    if(strcmp(opt_arg,"-O2")&&strcmp(opt_arg,"-O3")) {
      fprintf(stderr,"--lto requires -O2 or -O3\n");return 2;
    }
  }
  if(!*runtime) runtime=ULTIMA_RUNTIME_PATH;
  if(!output_safe(output)||same_file(output,argv[0])||same_file(output,compiler)||same_file(output,ULTIMA_CLANG_PATH)||same_file(output,ULTIMA_RUNTIME_PATH)||same_file(output,runtime)||(*ULTIMA_RUNTIME_OBJECT_PATH&&same_file(output,ULTIMA_RUNTIME_OBJECT_PATH))) {
    fprintf(stderr,"Unsafe executable output: %s\n",output);return 1;
  }
  if(link_stamp&&same_file(output,link_stamp)) {fprintf(stderr,"Output aliases link cache stamp: %s\n",output);return 1;}
  for(size_t i=0;i<unit_count;i++) if(same_file(output,units[i].source)) {fprintf(stderr,"Output aliases source: %s\n",output);return 1;}
  for(size_t i=0;i<protected_count;i++) if(same_file(output,protected_paths[i])) {fprintf(stderr,"Output aliases link input: %s\n",output);return 1;}
  FILE* check=fopen(runtime,"rb"); if(!check) {fprintf(stderr,"Cannot open runtime: %s\n",runtime);return 1;} fclose(check);
  char* dir=staging_directory(arena,output);
  if(!dir) {fprintf(stderr,"Cannot create staging directory for %s\n",output);return 1;}
  char* exe=stage_path(arena,dir,0,TRUE); b8 failed=!exe;
  for(size_t i=0;i<unit_count&&!failed;i++) {units[i].object=stage_path(arena,dir,i,FALSE);if(!units[i].object)failed=TRUE;}
  const char** args=allocate(arena,flag_count+6,sizeof(*args)); if(!args)failed=TRUE;
  struct Job jobs[MAX_WORKERS]; size_t active=0,next=0,completed=0;
  printf("UltimaBuild: %zu units, up to %u workers\n",unit_count,workers);
  while(active||(!failed&&next<unit_count)) {
    while(!failed&&next<unit_count&&active<workers) {
      size_t n=0;args[n++]=compiler;args[n++]="-c";
      for(size_t i=0;i<flag_count;i++)args[n++]=flags[i];
      args[n++]=units[next].source;args[n++]="-o";args[n++]=units[next].object;args[n]=NULL;
      printf("[%zu/%zu] Compile %s\n",next+1,unit_count,units[next].source);
      Worker p=start_process(arena,args,n);
      if(p==NO_WORKER) {fprintf(stderr,"Cannot start compiler for %s\n",units[next].source);failed=TRUE;break;}
      jobs[active++]=(struct Job){p,next++};
    }
    if(active) {
      size_t slot=0; int result=wait_job(jobs,active,&slot);
      if(result) {fprintf(stderr,"Compilation failed: %s\n",units[jobs[slot].unit].source);failed=TRUE;}
      else completed++;
      jobs[slot]=jobs[--active];
    }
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
    const char** link=allocate(arena,unit_count+link_count+18,sizeof(*link));
    if(!link) failed=TRUE;
    else {
      link[count++]=ULTIMA_CLANG_PATH;
      for(size_t i=0;i<unit_count;i++)link[count++]=units[i].object;
      link[count++]=runtime;
      for(size_t i=0;i<link_count;i++)link[count++]=links[i];
      if(lto) {link[count++]=thin_lto?"-flto=thin":"-flto=full";link[count++]="-fuse-ld=lld";link[count++]=opt_arg;}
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
      link[count++]="-o";link[count++]=exe;link[count]=NULL;
      struct LinkCacheRequest request={.directory=link_cache_dir,.stamp=link_stamp,.output=output,
        .driver=ULTIMA_CLANG_PATH,.runtime=runtime,.lto_level=lto?opt_arg:NULL,.thin_lto=thin_lto,.thin_jobs=workers,.objects=link+1,.object_count=unit_count,
        .inputs=protected_paths,.input_count=protected_count};
      if(link_cache_dir) {
        if(runtime_set||named_library||!link_cache_prepare(&request,arena,&record))
          puts("Link cache: bypass (untracked inputs or unavailable cache)");
        else if(output_safe(output)&&link_cache_hit(&record,output)) {
          puts("Link cache: hit");reused=TRUE;
        } else puts("Link cache: miss");
      }
      if(!reused) {
        printf("UltimaBuild: linking %zu objects\n",unit_count);
        Worker p=start_process(arena,link,count);
        if(p==NO_WORKER)failed=TRUE;
        else {jobs[0]=(struct Job){p,0};size_t slot;failed=wait_job(jobs,1,&slot)!=0;}
        if(failed)fprintf(stderr,"Link failed; existing executable unchanged\n");
        else if(record.entry)record_ready=link_cache_result(&request,&record,arena,exe,result_digest);
      }
    }
  }
link_done:
  if(!failed&&!reused&&(!output_safe(output)||!output_safe(exe)||!publish(exe,output))) {fprintf(stderr,"Cannot publish executable: %s\n",output);failed=TRUE;}
  if(!failed&&record_ready) puts(link_cache_store(&record,arena,result_digest)?"Link cache: stored":"Link cache: not stored");
  cleanup(dir,units,unit_count,exe);
  if(failed) {fprintf(stderr,"UltimaBuild failed (%zu/%zu units completed)\n",completed,unit_count);return 1;}
  printf("Built: %s (%zu units)\n",output,completed);return 0;
}
int main(int argc,char** argv) {
  struct CompilerArena arena={0};int result=build(argc,argv,&arena);compiler_arena_dispose(&arena);return result;
}
