#include "compiler_object_cache.h"
#include <llvm-c/Core.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if(!(x)) { fprintf(stderr,"PGO cache check failed at line %d: %s\n",__LINE__,#x); goto done; } } while(0)
static b8 write_file(const char* path,const char* text) {
  FILE* f=fopen(path,"wb"); if(!f)return FALSE;
  b8 ok=fwrite(text,1,strlen(text),f)==strlen(text);
  return fclose(f)==0&&ok;
}
static b8 prepare(struct ObjectCache* cache,struct CompilerArena* arena,b8 pgo,const char* profile,const char* clang,unsigned mode) {
  *cache=(struct ObjectCache){.arena=arena,.directory="objects",.valid=TRUE,.pgo=pgo,.profile=profile};
  FILE* f=fopen("root.ult","rb"); if(!f)return FALSE;
  object_cache_snapshot(cache,"root.ult",f,NULL,0); fclose(f);
  return object_cache_prepare(cache,"fixture-cwd","fixture-target",NULL,NULL,NULL,NULL,mode,clang,
    (const void*)prepare,(const void*)LLVMContextCreate);
}
int main(int argc,char** argv) {
  if(argc!=2)return 2;
  struct CompilerArena arena={0},temporary={0};
  struct ObjectCache ordinary,generate,use,other,repeat,thin,debug;
  struct CachedObject cached={0}; int result=1;
  CHECK(write_file("root.ult","u32 answer() { return 42; }\n"));
  CHECK(write_file("profile data","abc"));
  CHECK(write_file("object.obj","fixture object bytes"));
  CHECK(prepare(&ordinary,&arena,FALSE,NULL,NULL,2));
  CHECK(prepare(&generate,&arena,TRUE,NULL,argv[1],2));
  CHECK(prepare(&use,&arena,TRUE,"profile data",argv[1],2));
  CHECK(strcmp(ordinary.entry,generate.entry)&&strcmp(generate.entry,use.entry)&&strcmp(ordinary.entry,use.entry));
  static const u8 abc_sha256[32]={0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
  CHECK(!memcmp(use.profile_digest,abc_sha256,32));
  CHECK(object_cache_store(&use,"object.obj",&temporary));
  CHECK(object_cache_lookup(&use,&temporary,&cached));
  CHECK(cached.size==strlen("fixture object bytes")&&!memcmp(cached.bytes,"fixture object bytes",cached.size));
  CHECK(cached.dependencies&&!cached.dependencies->next); // No fake header dependency.
  CHECK(object_cache_restore(&cached,"restored.obj",&temporary));
  CHECK(!object_cache_lookup(&ordinary,&temporary,&cached));
  CHECK(!object_cache_lookup(&generate,&temporary,&cached));
  CHECK(write_file("profile data","xyz"));
  CHECK(!object_cache_lookup(&use,&temporary,&cached));
  CHECK(!object_cache_store(&use,"object.obj",&temporary)); // Cannot publish under the stale key.
  CHECK(prepare(&other,&arena,TRUE,"profile data",argv[1],2));
  CHECK(strcmp(use.entry,other.entry)&&!object_cache_lookup(&other,&temporary,&cached));
  CHECK(object_cache_store(&other,"object.obj",&temporary));
  CHECK(write_file("profile data","abc"));
  CHECK(prepare(&repeat,&arena,TRUE,"profile data",argv[1],2));
  CHECK(!strcmp(repeat.entry,use.entry)&&object_cache_lookup(&repeat,&temporary,&cached));
  CHECK(prepare(&thin,&arena,TRUE,"profile data",argv[1],2|0x200));
  CHECK(prepare(&debug,&arena,TRUE,"profile data",argv[1],2|0x400));
  CHECK(strcmp(thin.entry,use.entry)&&strcmp(debug.entry,use.entry));
  CHECK(remove("profile data")==0);
  CHECK(!object_cache_lookup(&repeat,&temporary,&cached));
  CHECK(!prepare(&repeat,&arena,TRUE,"profile data",argv[1],2));
  result=0;
done:
  compiler_arena_dispose(&temporary);compiler_arena_dispose(&arena);return result;
}
