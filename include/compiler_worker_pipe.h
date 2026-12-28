#pragma once
// Windows driver-only transport. Included after LiveJob.
// Each overlapped read owns stable storage in its worker slot.
#include "compiler_windows_args.h"
#ifdef _WIN32
#define COMPILER_PIPE_WRITE_MS 2000u

// Cancel on the issuing thread and drain before any buffer/event is released.
static void compiler_pipe_cancel(HANDLE pipe,OVERLAPPED* op) {
  DWORD ignored=0;
  CancelIo(pipe);
  GetOverlappedResult(pipe,op,&ignored,TRUE);
}
static void compiler_pipe_cleanup(struct LiveJob* j) {
  if(j->read_pending)compiler_pipe_cancel(j->ipc,&j->read_op);
  CloseHandle(j->ipc);CloseHandle(j->read_event);
  j->ipc=NULL;j->read_event=NULL;j->read_pending=FALSE;j->ack_used=0;
  memset(&j->read_op,0,sizeof(j->read_op));
}
// A stuck worker cannot block the scheduler indefinitely. A failed or
// partial write retires the channel; there is no replay of a request.
static b8 compiler_pipe_write(struct LiveJob* j,const void* data,size_t size,ULONGLONG start) {
  const u8* p=data;
  while(size) {
    OVERLAPPED op={0};op.hEvent=j->read_event;
    if(!ResetEvent(op.hEvent))return FALSE;
    DWORD sent=0;
    if(!WriteFile(j->ipc,p,(DWORD)size,&sent,&op)) {
      if(GetLastError()!=ERROR_IO_PENDING)return FALSE;
      ULONGLONG elapsed=GetTickCount64()-start;
      DWORD remaining=elapsed>=COMPILER_PIPE_WRITE_MS?0:(DWORD)(COMPILER_PIPE_WRITE_MS-elapsed);
      if(WaitForSingleObject(op.hEvent,remaining)!=WAIT_OBJECT_0) {
        compiler_pipe_cancel(j->ipc,&op);return FALSE;
      }
    }
    if(!GetOverlappedResult(j->ipc,&op,&sent,FALSE))return FALSE;
    if(!sent)return FALSE;
    p+=sent;size-=sent;
  }
  return TRUE;
}
static b8 compiler_pipe_send(struct LiveJob* j,u32 seq,const struct CompilerWorkerUnit* unit) {
  if(j->read_pending)return FALSE;
  size_t a=0,b=0;
  if(seq) {
    if(seq>COMPILER_WORKER_BATCH_MAX||!unit||!unit->source||!unit->object)return FALSE;
    a=strlen(unit->source);b=strlen(unit->object);
    if(!compiler_ipc_path_valid(unit->source,a)||!compiler_ipc_path_valid(unit->object,b))return FALSE;
  }
  u8 header[COMPILER_IPC_HEADER];memcpy(header,"ULTDIR01",8);
  compiler_ipc_store(header+8,seq);compiler_ipc_store(header+12,(u32)a);compiler_ipc_store(header+16,(u32)b);
  ULONGLONG start=GetTickCount64();
  return compiler_pipe_write(j,header,sizeof(header),start)&&(!seq||
    (compiler_pipe_write(j,unit->source,a,start)&&compiler_pipe_write(j,unit->object,b,start)));
}
// At most one pending read per worker, with a manual-reset completion event.
// Short reads are accumulated; a signaled event is not itself a valid ack.
static int compiler_pipe_completion(struct LiveJob* j) {
  while(j->ack_used<COMPILER_IPC_ACK) {
    DWORD got=0;
    if(j->read_pending) {
      if(!GetOverlappedResult(j->ipc,&j->read_op,&got,FALSE)) {
        if(GetLastError()==ERROR_IO_INCOMPLETE)return 0;
        j->read_pending=FALSE;return -1;
      }
      j->read_pending=FALSE;
    } else {
      memset(&j->read_op,0,sizeof(j->read_op));j->read_op.hEvent=j->read_event;
      if(!ResetEvent(j->read_event))return -1;
      if(!ReadFile(j->ipc,j->ack+j->ack_used,(DWORD)(COMPILER_IPC_ACK-j->ack_used),&got,&j->read_op)) {
        if(GetLastError()!=ERROR_IO_PENDING)return -1;
        j->read_pending=TRUE;return 0;
      }
      if(!GetOverlappedResult(j->ipc,&j->read_op,&got,FALSE))return -1;
    }
    if(!got)return -1;
    j->ack_used+=got;
  }
  j->ack_used=0;
  return !memcmp(j->ack,"ULTACK01",8)&&compiler_ipc_load(j->ack+8)==j->requests?1:-1;
}
// Both endpoints are opened locally before the child starts. Refuse a name
// collision and verify the connected client belongs to this driver process.
static b8 compiler_pipe_pair(HANDLE* server,HANDLE* client,HANDLE event) {
  static unsigned serial;
  char name[128];
  snprintf(name,sizeof(name),"\\\\.\\pipe\\UltimaWorker-%lu-%llu-%u",(unsigned long)GetCurrentProcessId(),
    (unsigned long long)GetTickCount64(),++serial);
  *server=CreateNamedPipeA(name,PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED|FILE_FLAG_FIRST_PIPE_INSTANCE,
    PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,65536,65536,0,NULL);
  if(*server==INVALID_HANDLE_VALUE)return FALSE;
  SECURITY_ATTRIBUTES inherit={sizeof(inherit),NULL,TRUE};
  *client=CreateFileA(name,GENERIC_READ|GENERIC_WRITE,0,&inherit,OPEN_EXISTING,
    SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,NULL);
  if(*client==INVALID_HANDLE_VALUE)return FALSE;
  OVERLAPPED op={0};op.hEvent=event;
  if(!ResetEvent(event))return FALSE;
  if(!ConnectNamedPipe(*server,&op)) {
    DWORD error=GetLastError();
    if(error!=ERROR_PIPE_CONNECTED) {
      if(error==ERROR_IO_PENDING)compiler_pipe_cancel(*server,&op);
      return FALSE;
    }
  }
  ULONG pid=0;
  return GetNamedPipeClientProcessId(*server,&pid)&&pid==GetCurrentProcessId();
}
// Duplicate only the output streams. An idle compiler must never consume
// daemon stdin, which is reserved for build requests.
static HANDLE compiler_pipe_std(DWORD which) {
  HANDLE source=GetStdHandle(which),copy=NULL;
  if(source&&source!=INVALID_HANDLE_VALUE) {
    if(DuplicateHandle(GetCurrentProcess(),source,GetCurrentProcess(),&copy,0,TRUE,DUPLICATE_SAME_ACCESS))return copy;
    return INVALID_HANDLE_VALUE;
  }
  SECURITY_ATTRIBUTES inherit={sizeof(inherit),NULL,TRUE};
  return CreateFileA("NUL",GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,NULL);
}
static Worker start_pipe_worker(struct CompilerArena* arena,struct LiveJob* j,const char** args,
                                size_t flag_count,const char* compiler,const char** flags) {
  struct CompilerArenaMark mark=compiler_arena_mark(arena);
  HANDLE server=INVALID_HANDLE_VALUE,client=INVALID_HANDLE_VALUE,event=NULL;
  HANDLE handles[4]={INVALID_HANDLE_VALUE,INVALID_HANDLE_VALUE,INVALID_HANDLE_VALUE,INVALID_HANDLE_VALUE};
  LPPROC_THREAD_ATTRIBUTE_LIST attrs=NULL;b8 initialized=FALSE;
  PROCESS_INFORMATION process={0};STARTUPINFOEXA info={0};
  Worker result=NO_WORKER;
  event=CreateEventA(NULL,TRUE,FALSE,NULL);
  if(!event||!compiler_pipe_pair(&server,&client,event))goto done;
  char descriptor[32];snprintf(descriptor,sizeof(descriptor),"%llu",(unsigned long long)(uintptr_t)client);
  size_t n=0;args[n++]=compiler;args[n++]="--worker-ipc";args[n++]=descriptor;
  for(size_t f=0;f<flag_count;f++)args[n++]=flags[f];args[n]=NULL;
  // CreateProcess requires a writable command line, at most 32767 chars.
  char* command=allocate(arena,32767,1);size_t length=0;
  if(!command)goto done;
  for(size_t i=0;i<n;i++) {
    char* quoted=compiler_windows_quote_argument(arena,args[i],TRUE);if(!quoted)goto done;
    size_t len=strlen(quoted);
    if(length+(i?1:0)>32766||len>32766-length-(i?1:0))goto done;
    if(i)command[length++]=' ';
    memcpy(command+length,quoted,len);length+=len;
    if(length==32766&&i+1<n)goto done;
  }
  command[length]=0;
  SECURITY_ATTRIBUTES inherit={sizeof(inherit),NULL,TRUE};
  handles[0]=client;
  handles[1]=CreateFileA("NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,NULL);
  handles[2]=compiler_pipe_std(STD_OUTPUT_HANDLE);handles[3]=compiler_pipe_std(STD_ERROR_HANDLE);
  for(size_t i=1;i<4;i++)if(!handles[i]||handles[i]==INVALID_HANDLE_VALUE)goto done;
  SIZE_T bytes=0;
  InitializeProcThreadAttributeList(NULL,1,0,&bytes);
  if(!bytes)goto done;
  attrs=compiler_arena_alloc(arena,bytes,TRUE);
  if(!attrs||!InitializeProcThreadAttributeList(attrs,1,0,&bytes))goto done;
  initialized=TRUE;
  if(!UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),NULL,NULL))goto done;
  info.StartupInfo.cb=sizeof(info);info.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
  info.StartupInfo.hStdInput=handles[1];info.StartupInfo.hStdOutput=handles[2];info.StartupInfo.hStdError=handles[3];
  info.lpAttributeList=attrs;
  fflush(stdout);fflush(stderr);
  if(!CreateProcessA(compiler,command,NULL,NULL,TRUE,EXTENDED_STARTUPINFO_PRESENT,NULL,NULL,&info.StartupInfo,&process))goto done;
  CloseHandle(process.hThread);result=process.hProcess;
  j->ipc=server;j->read_event=event;j->ack_used=0;j->read_pending=FALSE;
  server=INVALID_HANDLE_VALUE;event=NULL;
done:
  if(initialized)DeleteProcThreadAttributeList(attrs);
  for(size_t i=1;i<4;i++)if(handles[i]&&handles[i]!=INVALID_HANDLE_VALUE)CloseHandle(handles[i]);
  if(client!=INVALID_HANDLE_VALUE)CloseHandle(client);
  if(server!=INVALID_HANDLE_VALUE)CloseHandle(server);
  if(event)CloseHandle(event);
  compiler_arena_rewind(arena,mark);
  return result;
}
static void wait_pipe_workers(struct LiveJob* live,unsigned workers) {
  HANDLE handles[MAX_WORKERS];DWORD n=0;
  for(unsigned i=0;i<workers;i++) {
    struct LiveJob* j=&live[i];if(j->process==NO_WORKER)continue;
    // Broken pipes signal the pending read on normal child exit. One handle
    // per slot fits even at -j 64. A slow process check covers stray handles.
    handles[n++]=j->busy&&j->read_pending?j->read_event:j->process;
  }
  if(n&&WaitForMultipleObjects(n,handles,FALSE,COMPILER_WORKER_HEALTH_MS)==WAIT_FAILED)
    Sleep(COMPILER_WORKER_PROCESS_HEALTH_MS);
}
#endif
