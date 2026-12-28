#include "compiler_pdb.h"
#include "compiler_arena.h"
#include "compiler_object_cache.h"
#include <string.h>
#include <stdio.h>
int main(int argc,char** argv) {
  struct CompilerArena arena={0};int result=1;
  if(argc==2&&!strcmp(argv[1],"paths")) {
    const char* a=compiler_pdb_path(&arena,"a directory/game.EXE");
    const char* b=compiler_pdb_path(&arena,"app");
    const char* c=compiler_pdb_path(&arena,"C:\\game dir\\game.exe");
    const char* d=compiler_pdb_stage_path(&arena,"stage",c);
    const char* e=compiler_pdb_option(&arena,d);
    result=!(a&&b&&c&&d&&e&&!strcmp(a,"a directory/game.pdb")&&!strcmp(b,"app.pdb")&&
      !strcmp(c,"C:\\game dir\\game.pdb")&&!strcmp(d,"stage/game.pdb")&&!strcmp(e,"/PDB:stage/game.pdb"));
  } else if(argc==7&&!strcmp(argv[1],"publish")) {
    result=!compiler_pdb_publish(argv[2],argv[3],argv[4],argv[5],argv[6]);
  } else if(argc==11&&(!strcmp(argv[1],"coff-store")||!strcmp(argv[1],"coff-hit"))) {
    const char* objects[]={argv[6]};
    struct LinkCacheRequest request={.directory=argv[2],.stamp=argv[3],.output=argv[4],.pdb=argv[5],
      .objects=objects,.object_count=1,.runtime=argv[7],.driver=argv[8],
      .dependency_file=argv[9],.coff_dependencies=TRUE,.debug=TRUE};
    struct LinkCache cache={0};u8 digest[32];
    if(link_cache_prepare(&request,&arena,&cache)) {
      if(!strcmp(argv[1],"coff-store"))result=!(link_cache_result(&request,&cache,&arena,argv[10],argv[5],digest)&&link_cache_store(&cache,&arena,digest));
      else result=!link_cache_hit(&cache,argv[4],argv[5]);
    }
  } else if(argc==8&&(!strcmp(argv[1],"store")||!strcmp(argv[1],"hit"))) {
    // Native COFF relocatable object, real driver, toolchain stamp, and pair.
    const char* objects[]={argv[6]};
    struct LinkCacheRequest request={.directory=argv[2],.stamp=argv[3],.output=argv[4],.pdb=argv[5],
      .driver=argv[7],.runtime=argv[6],.debug=TRUE,.objects=objects,.object_count=1};
    struct LinkCache cache={0};u8 digest[32];
    if(link_cache_prepare(&request,&arena,&cache)) {
      if(!strcmp(argv[1],"store"))result=!(link_cache_result(&request,&cache,&arena,argv[4],argv[5],digest)&&link_cache_store(&cache,&arena,digest));
      else result=!link_cache_hit(&cache,argv[4],argv[5]);
    }
  }
  compiler_arena_dispose(&arena);return result;
}
