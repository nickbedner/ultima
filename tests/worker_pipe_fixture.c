// Windows scheduler transport fixture: gate a request, copy a real prebuilt
// object, then fragment the completion or deliberately violate the protocol.
#include "compiler_worker_ipc.h"
#ifdef _WIN32
int main(int argc,char** argv) {
  if(argc<3||strcmp(argv[1],"--worker-ipc"))return 2;
  HANDLE pipe=(HANDLE)(uintptr_t)strtoull(argv[2],NULL,10);
  if(!SetHandleInformation(pipe,HANDLE_FLAG_INHERIT,0))return 2;
  u8 header[COMPILER_IPC_HEADER],ack[COMPILER_IPC_ACK];
  struct CompilerArena arena={0};int result=2;
  if(!compiler_ipc_read(pipe,header,sizeof(header))||memcmp(header,"ULTDIR01",8)||compiler_ipc_load(header+8)!=1)goto done;
  char* source=compiler_ipc_read_path(pipe,compiler_ipc_load(header+12),&arena);
  char* object=source?compiler_ipc_read_path(pipe,compiler_ipc_load(header+16),&arena):NULL;
  if(!source||!object)goto done;
  FILE* f=fopen("worker.ready","wb");if(!f)goto done;fclose(f);
  for(unsigned i=0;GetFileAttributesA("gate.ready")==INVALID_FILE_ATTRIBUTES;i++) {
    if(i>=2000)goto done;Sleep(10);
  }
  const char* mode=getenv("ULTIMA_PIPE_FIXTURE_MODE");
  if(mode&&!strcmp(mode,"silent")){result=0;goto done;}
  if(!CopyFileA("seed.obj",object,FALSE))goto done;
  memcpy(ack,"ULTACK01",8);compiler_ipc_store(ack+8,mode&&!strcmp(mode,"wrong")?2:1);
  for(size_t i=0;i<sizeof(ack);i++) {
    if(!compiler_ipc_write(pipe,ack+i,1))goto done;
    if(i==3&&mode&&!strcmp(mode,"partial"))goto done;
    Sleep(15);
  }
  if(compiler_ipc_read(pipe,header,sizeof(header))&&!memcmp(header,"ULTDIR01",8)&&
    !compiler_ipc_load(header+8)&&!compiler_ipc_load(header+12)&&!compiler_ipc_load(header+16))result=0;
done:
  CloseHandle(pipe);compiler_arena_dispose(&arena);return result;
}
#endif
