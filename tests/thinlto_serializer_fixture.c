#include "compiler_thinlto.h"
#include "compiler_arena.h"
#include <stdio.h>
int main(int argc,char** argv) {
  if(argc!=5)return 2;
  struct CompilerArena arena={0}; FILE* f=fopen(argv[3],"rb");if(!f)return 2;
  if(fseek(f,0,SEEK_END))return 2; long length=ftell(f);if(length<0||fseek(f,0,SEEK_SET))return 2;
  void* bytes=compiler_arena_alloc(&arena,(size_t)length,FALSE);
  if(!bytes||fread(bytes,1,(size_t)length,f)!=(size_t)length)return 2;fclose(f);
  b8 ok=compiler_thinlto_write(&arena,argv[1],argv[2],bytes,(size_t)length,argv[4]);
  compiler_arena_dispose(&arena);return ok?0:1;
}
