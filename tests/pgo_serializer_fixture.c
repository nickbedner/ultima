#include "compiler_thinlto.h"
#include "compiler_arena.h"
#include <stdio.h>
int main(int argc,char** argv) {
  if(argc!=7&&argc!=8)return 2;
  struct CompilerArena arena={0};FILE* f=fopen(argv[3],"rb");if(!f)return 2;
  b8 ok=FALSE;
  if(!fseek(f,0,SEEK_END)) {
    long length=ftell(f);
    if(length>0&&!fseek(f,0,SEEK_SET)) {
      void* bytes=compiler_arena_alloc(&arena,(size_t)length,FALSE);
      if(bytes&&fread(bytes,1,(size_t)length,f)==(size_t)length)
        ok=compiler_pgo_write(&arena,argv[1],argv[2],bytes,(size_t)length,argv[4],argv[5],argc==8?argv[7]:NULL,argv[6][0]?argv[6]:NULL);
    }
  }
  fclose(f);compiler_arena_dispose(&arena);return ok?0:1;
}
