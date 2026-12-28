#pragma once
#include "compiler_arena.h"
#include <stdio.h>
#include <string.h>
#include <limits.h>

// Private driver/worker protocol. All paths are length-prefixed bytes, not
// shell text. A batch is bounded so process-local LLVM state cannot grow
// indefinitely. A failed request ends the entire batch.
#define COMPILER_WORKER_BATCH_MAX 8
#define COMPILER_WORKER_PATH_MAX (1024u * 1024u)
struct CompilerWorkerUnit { const char* source; const char* object; };
static inline b8 compiler_worker_write_u32(FILE* f, u32 n) {
  u8 bytes[4] = {(u8)n,(u8)(n>>8),(u8)(n>>16),(u8)(n>>24)};
  return fwrite(bytes,1,4,f)==4;
}
static inline b8 compiler_worker_read_u32(FILE* f, u32* n) {
  u8 bytes[4];
  if(fread(bytes,1,4,f)!=4) return FALSE;
  *n=(u32)bytes[0]|((u32)bytes[1]<<8)|((u32)bytes[2]<<16)|((u32)bytes[3]<<24);
  return TRUE;
}
static inline b8 compiler_worker_write_path(FILE* f,const char* path) {
  size_t n=strlen(path);
  return n && n<=COMPILER_WORKER_PATH_MAX && path[0]!='-' && path[0]!='@' &&
    compiler_worker_write_u32(f,(u32)n) && fwrite(path,1,n,f)==n;
}
static inline char* compiler_worker_read_path(FILE* f,struct CompilerArena* arena) {
  u32 n;
  if(!compiler_worker_read_u32(f,&n)||!n||n>COMPILER_WORKER_PATH_MAX)return NULL;
  char* s=compiler_arena_alloc(arena,(size_t)n+1,FALSE);
  if(!s||fread(s,1,n,f)!=n||memchr(s,0,n)||s[0]=='-'||s[0]=='@')return NULL;
  s[n]=0;return s;
}
// Keep one ordinary path block hot while waiting for the next request.
// Oversized path buffers are not useful idle storage. No argument slot may
// retain a pointer into the rewound request arena.
#define COMPILER_WORKER_IDLE_PATH_BYTES ((size_t)64 * 1024)
static inline void compiler_worker_finish_request(struct CompilerArena* request,
    struct CompilerArenaMark mark, char** args, int first) {
  args[first] = NULL;
  args[first + 1] = NULL;
  args[first + 2] = NULL;
  compiler_arena_rewind(request, mark);
  compiler_arena_trim_spares(request, COMPILER_WORKER_IDLE_PATH_BYTES);
}
static inline int compiler_worker_run(int argc,char** argv,int (*compile)(int,char**)) {
  struct CompilerArena storage={0};
  struct CompilerWorkerUnit units[COMPILER_WORKER_BATCH_MAX];
  u32 count=0;char magic[8];
  FILE* f=argc>=3?fopen(argv[2],"rb"):NULL;
  b8 ok=f&&fread(magic,1,8,f)==8&&!memcmp(magic,"ULTWORK1",8)&&
    compiler_worker_read_u32(f,&count)&&count&&count<=COMPILER_WORKER_BATCH_MAX;
  for(u32 i=0;ok&&i<count;i++) {
    units[i].source=compiler_worker_read_path(f,&storage);
    units[i].object=compiler_worker_read_path(f,&storage);
    ok=units[i].source&&units[i].object;
  }
  if(ok)ok=fgetc(f)==EOF&&!ferror(f);
  if(f)fclose(f);
  int result=2;
  // argc includes the compiler path, protocol flag and batch filename.
  // Forward common flags, then append the unit-specific source and output.
  if(ok&&argc<=INT_MAX-4&&(size_t)argc+4<=SIZE_MAX/sizeof(char*)) {
    char** args=compiler_arena_alloc(&storage,((size_t)argc+4)*sizeof(*args),FALSE);
    if(args) {
      int n=0;args[n++]=argv[0];args[n++]="-c";
      for(int i=3;i<argc;i++)args[n++]=argv[i];
      result=0;
      for(u32 i=0;i<count;i++) {
        args[n]=(char*)units[i].source;args[n+1]="-o";args[n+2]=(char*)units[i].object;args[n+3]=NULL;
        printf("Ultima worker: request %u/%u: %s\n",i+1,count,units[i].source);fflush(stdout);
        result=compile(n+3,args);
        fflush(stdout);fflush(stderr);
        if(result)break;
      }
    }
  }
  if(result==2&&!ok)fprintf(stderr,"Invalid Ultima worker batch\n");
  compiler_arena_dispose(&storage);
  return result;
}
