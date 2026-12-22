#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "compiler_thinlto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#endif

#ifdef _WIN32
static char* quote_arg(struct CompilerArena* arena,const char* arg) {
  size_t n=strlen(arg); if(n>(SIZE_MAX-3)/2)return NULL;
  char* result=compiler_arena_alloc(arena,n*2+3,FALSE); if(!result)return NULL;
  char* out=result;*out++='"';
  while(*arg) {
    size_t slashes=0;while(*arg=='\\'){slashes++;arg++;}
    size_t count=(*arg=='"'||!*arg)?slashes*2:slashes;
    while(count--)*out++='\\';
    if(*arg=='"')*out++='\\';
    if(*arg)*out++=*arg++;
  }
  *out++='"';*out=0;return result;
}
#endif
static b8 run_clang(struct CompilerArena* arena,const char* const* args,size_t count) {
  fflush(stdout);fflush(stderr);
#ifdef _WIN32
  const char** quoted=compiler_arena_alloc(arena,(count+1)*sizeof(*quoted),TRUE);
  if(!quoted)return FALSE;
  for(size_t i=0;i<count;i++)if(!(quoted[i]=quote_arg(arena,args[i])))return FALSE;
  return _spawnv(_P_WAIT,args[0],quoted)==0;
#else
  (void)arena;(void)count;
  pid_t pid=fork();
  if(pid==0){execv(args[0],(char* const*)args);perror(args[0]);_exit(127);}
  if(pid<0)return FALSE;
  int status;pid_t waited;
  do{waited=waitpid(pid,&status,0);}while(waited<0&&errno==EINTR);
  return waited==pid&&WIFEXITED(status)&&WEXITSTATUS(status)==0;
#endif
}

static b8 write_ir(struct CompilerArena* arena,const char* clang,
  const char* triple,const void* bytes,size_t size,const char* output,
  const char* level,const char* profile,const char* lto) {
  const b8 pgo=level!=NULL;
  struct CompilerArenaMark mark=compiler_arena_mark(arena);
  b8 ok=FALSE,created=FALSE;
  size_t n=strlen(output);
  char *dir=NULL,*input=NULL,*result=NULL;
  // Clang's developer-only environment override can rewrite arguments after
  // validation, even discarding -flto=thin. Fail rather than silently falling
  // back to full LTO. Default driver configuration files are disabled below.
  const char* override=getenv("CCC_OVERRIDE_OPTIONS");
  if(override&&*override) {
    fprintf(stderr,"IR serialization does not support CCC_OVERRIDE_OPTIONS\n");
    goto done;
  }
  if(n>SIZE_MAX-100)goto done;
  dir=compiler_arena_alloc(arena,n+80,FALSE);
  input=compiler_arena_alloc(arena,n+100,FALSE);
  result=compiler_arena_alloc(arena,n+100,FALSE);
  if(!dir||!input||!result)goto done;
  const char* prefix=(*output=='-'||*output=='@')?"./":"";
#ifdef _WIN32
  for(unsigned i=0;i<1024;i++) {
    snprintf(dir,n+80,"%s%s.ultima-thin-%lu-%u",prefix,output,(unsigned long)GetCurrentProcessId(),i);
    if(CreateDirectoryA(dir,NULL)){created=TRUE;break;}
    if(GetLastError()!=ERROR_ALREADY_EXISTS)break;
  }
#else
  snprintf(dir,n+80,"%s%s.ultima-thin-XXXXXX",prefix,output);
  created=mkdtemp(dir)!=NULL;
#endif
  if(!created)goto done;
  snprintf(input,n+100,"%s/input.bc",dir);
  snprintf(result,n+100,"%s/result.obj",dir);
  FILE* f=fopen(input,"wbx");if(!f)goto done;
  b8 written=fwrite(bytes,1,size,f)==size;
  if(fclose(f)||!written)goto done;
  // LLVM-C does not expose a summary-aware bitcode writer. Clang's IR input
  // path emits the summary with its minimal O0 pipeline. Disabling passes
  // entirely would omit the summary, causing LLD to silently use full LTO.
  // IR input already carries finalized debug metadata when requested. The
  // serializer preserves it without adding or replacing source-level metadata.
  const char* args[24];size_t count=0;
  args[count++]=clang;args[count++]="--no-default-config";
  args[count++]="-target";args[count++]=triple;args[count++]="-x";args[count++]="ir";
  if(pgo) {
    args[count++]=level;
    if(lto) args[count++]=lto;
    // The native Ultima target uses PIC on POSIX, and source names do not
    // imply C library built-ins. Preserve those choices in the external path.
    if(!strstr(triple,"windows"))args[count++]="-fPIC";
    args[count++]="-fno-builtin";
    args[count++]="-ffp-contract=off";
    // Instrument before optimizing, and use atomic increments for training
    // multi-threaded programs. Profile-use builds do not link the runtime.
    if(profile) {
      const char* prefix="-fprofile-use=";
      size_t n=strlen(profile),p=strlen(prefix);
      if(n>SIZE_MAX-p-1)goto done;
      char* flag=compiler_arena_alloc(arena,n+p+1,FALSE);
      if(!flag)goto done;
      memcpy(flag,prefix,p);memcpy(flag+p,profile,n+1);
      args[count++]=flag;
    } else {
      args[count++]="-fprofile-generate";
      args[count++]="-fprofile-update=atomic";
    }
  } else {
    args[count++]="-O0";args[count++]="-flto=thin";
    args[count++]="-Xclang";args[count++]="-disable-O0-optnone";
  }
  args[count++]="-c";args[count++]=input;args[count++]="-o";args[count++]=result;args[count]=NULL;
  if(!run_clang(arena,args,count))goto done;
  unsigned char magic[4];f=fopen(result,"rb");
  b8 valid=f&&fread(magic,1,4,f)==4;
  if(valid) {
    if(pgo&&!lto) valid=!memcmp(magic,"\177ELF",4)||!memcmp(magic,"\317\372\355\376",4)||
      !memcmp(magic,"\376\355\372\317",4)||(magic[0]==0x64&&(magic[1]==0x86||magic[1]==0xaa));
    else valid=!memcmp(magic,"BC\300\336",4)||!memcmp(magic,"\336\300\027\013",4);
  }
  if(f)fclose(f);
  if(!valid)goto done;
#ifdef _WIN32
  ok=MoveFileExA(result,output,MOVEFILE_REPLACE_EXISTING)!=0;
#else
  ok=rename(result,output)==0;
#endif
 done:
  if(created) {
    remove(input);remove(result);
#ifdef _WIN32
    RemoveDirectoryA(dir);
#else
    rmdir(dir);
#endif
  }
  compiler_arena_rewind(arena,mark);return ok;
}

b8 compiler_thinlto_write(struct CompilerArena* arena,const char* clang,
  const char* triple,const void* bytes,size_t size,const char* output) {
  return write_ir(arena,clang,triple,bytes,size,output,NULL,NULL,NULL);
}

b8 compiler_pgo_write(struct CompilerArena* arena,const char* clang,
  const char* triple,const void* bytes,size_t size,const char* output,
  const char* level,const char* profile,const char* lto) {
  if(!level||(strcmp(level,"-O2")&&strcmp(level,"-O3"))||(profile&&!*profile)||
     (lto&&strcmp(lto,"-flto=full")&&strcmp(lto,"-flto=thin")))return FALSE;
  return write_ir(arena,clang,triple,bytes,size,output,level,profile,lto);
}
