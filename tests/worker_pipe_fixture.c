// Windows scheduler transport fixture: gate a request, copy a real prebuilt
// object, then fragment the completion or deliberately violate the protocol.
#include "compiler_worker_ipc.h"
#include "compiler_worker_live.h"
#ifdef _WIN32
// A held rename/delete handle must be compatible with a mailbox reader.
// An exclusive handle must be retried until released, not treated as a
// malformed message. Both checks use the actual production helpers.
static DWORD WINAPI release_mailbox_lock(LPVOID argument) {
  Sleep(100);
  return CloseHandle((HANDLE)argument)?0:1;
}
static int mailbox_sharing(void) {
  struct CompilerArena arena={0};struct CompilerWorkerMailbox box={0};
  HANDLE owner=INVALID_HANDLE_VALUE,thread=NULL;
  FILE* file=NULL;int result=1;
  if(!compiler_worker_mailbox(&arena,"mailbox sharing",&box))goto done;
  if(compiler_worker_open_published(box.response,&file)!=0||file)goto done;
  if(!compiler_worker_ack(&box,1))goto done;
  owner=CreateFileA(box.response,DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                    NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
  if(owner==INVALID_HANDLE_VALUE)goto done;
  if(compiler_worker_open_published(box.response,&file)!=1||!file)goto done;
  b8 closed=fclose(file)==0;file=NULL;
  if(!closed||!CloseHandle(owner))goto done;
  owner=INVALID_HANDLE_VALUE;
  owner=CreateFileA(box.response,GENERIC_READ,0,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
  if(owner==INVALID_HANDLE_VALUE)goto done;
  thread=CreateThread(NULL,0,release_mailbox_lock,owner,0,NULL);
  if(!thread)goto done;
  owner=INVALID_HANDLE_VALUE; // ownership transferred to the release thread
  if(compiler_worker_completion(&box,1)!=1)goto done;
  if(compiler_worker_completion(&box,1)!=0)goto done;
  // A genuine protocol error remains fatal even after successful publication.
  if(!compiler_worker_ack(&box,2)||compiler_worker_completion(&box,3)!=-1)goto done;
  result=0;
done:
  if(file)fclose(file);
  if(owner!=INVALID_HANDLE_VALUE)CloseHandle(owner);
  if(thread) {
    DWORD code=1;
    if(WaitForSingleObject(thread,INFINITE)!=WAIT_OBJECT_0||!GetExitCodeThread(thread,&code)||code)result=1;
    CloseHandle(thread);
  }
  compiler_worker_mailbox_cleanup(&box);compiler_arena_dispose(&arena);
  return result;
}
int main(int argc,char** argv) {
  if(argc==2&&!strcmp(argv[1],"--mailbox-sharing"))return mailbox_sharing();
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
