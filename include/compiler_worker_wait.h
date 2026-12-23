#pragma once
// A notification is only a hint: the atomically published mailbox remains
// authoritative. Arm before scanning, and keep a slow health check for missed
// notifications, remote filesystems and kernels without process descriptors.
#include <errno.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <unistd.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/syscall.h>
// syscall is hidden by some libc feature-test configurations.
extern long syscall(long, ...);
#endif

#define COMPILER_WORKER_HEALTH_MS 1000
#define COMPILER_WORKER_PROCESS_HEALTH_MS 100

static inline void compiler_worker_pause(void) {
#ifdef _WIN32
  Sleep(2);
#else
  struct timespec delay={0,2000000};
  while(nanosleep(&delay,&delay)&&errno==EINTR){}
#endif
}

#ifdef _WIN32
struct CompilerWorkerWatch { HANDLE handle; };
static inline struct CompilerWorkerWatch compiler_worker_watch_open(const char* directory) {
  struct CompilerWorkerWatch watch={FindFirstChangeNotificationA(directory,FALSE,FILE_NOTIFY_CHANGE_FILE_NAME)};
  return watch;
}
static inline void compiler_worker_watch_close(struct CompilerWorkerWatch* watch) {
  if(watch->handle!=INVALID_HANDLE_VALUE)FindCloseChangeNotification(watch->handle);
  watch->handle=INVALID_HANDLE_VALUE;
}
static inline void compiler_worker_watch_refresh(struct CompilerWorkerWatch* watch) {
  if(watch->handle==INVALID_HANDLE_VALUE)return;
  DWORD state=WaitForSingleObject(watch->handle,0);
  if(state==WAIT_TIMEOUT)return;
  if(state!=WAIT_OBJECT_0||!FindNextChangeNotification(watch->handle))compiler_worker_watch_close(watch);
}
// A directory notification shares the 64-object Windows wait budget. If all
// 64 workers are active, one exit is observed by the bounded health check.
static inline void compiler_worker_watch_wait(struct CompilerWorkerWatch* watch,const HANDLE* processes,size_t count) {
  if(watch->handle==INVALID_HANDLE_VALUE){compiler_worker_pause();return;}
  HANDLE handles[MAXIMUM_WAIT_OBJECTS];handles[0]=watch->handle;
  size_t n=count<MAXIMUM_WAIT_OBJECTS?count:MAXIMUM_WAIT_OBJECTS-1;
  for(size_t i=0;i<n;i++)handles[i+1]=processes[i];
  DWORD result=WaitForMultipleObjects((DWORD)n+1,handles,FALSE,n<count?COMPILER_WORKER_PROCESS_HEALTH_MS:COMPILER_WORKER_HEALTH_MS);
  if(result==WAIT_FAILED)compiler_worker_watch_close(watch);
}
#elif defined(__linux__)
struct CompilerWorkerWatch { int fd; };
static inline struct CompilerWorkerWatch compiler_worker_watch_open(const char* directory) {
  struct CompilerWorkerWatch watch={inotify_init1(IN_CLOEXEC|IN_NONBLOCK)};
  if(watch.fd>=0&&inotify_add_watch(watch.fd,directory,IN_MOVED_TO|IN_CREATE|IN_DELETE_SELF|IN_MOVE_SELF)<0) {
    close(watch.fd);watch.fd=-1;
  }
  return watch;
}
static inline void compiler_worker_watch_close(struct CompilerWorkerWatch* watch) {
  if(watch->fd>=0)close(watch->fd);
  watch->fd=-1;
}
static inline void compiler_worker_watch_refresh(struct CompilerWorkerWatch* watch) {
  if(watch->fd<0)return;
  // Read at most one bounded batch per scan. If more events are queued, poll
  // remains readable and the next pass will drain them without starving work.
  union { struct inotify_event align; char bytes[8192]; } buffer;
  ssize_t n=read(watch->fd,buffer.bytes,sizeof(buffer.bytes));
  if(n<0) {
    if(errno!=EAGAIN&&errno!=EINTR)compiler_worker_watch_close(watch);
    return;
  }
  for(size_t i=0;i<(size_t)n;) {
    struct inotify_event* event=(struct inotify_event*)(buffer.bytes+i);
    if(event->mask&(IN_IGNORED|IN_DELETE_SELF|IN_MOVE_SELF)) {compiler_worker_watch_close(watch);return;}
    i+=sizeof(*event)+event->len;
  }
}
static inline int compiler_worker_pidfd(pid_t pid) {
#ifdef SYS_pidfd_open
  return (int)syscall(SYS_pidfd_open,pid,0u);
#else
  (void)pid;return -1;
#endif
}
// pidfds are CLOEXEC and survive pid reuse. Open once per wait pass in the
// driver, and once per lifetime in the worker. Unsupported pidfds fall back
// to a slow liveness check, not a two-millisecond mailbox scan.
static inline void compiler_worker_watch_wait(struct CompilerWorkerWatch* watch,const int* processes,size_t count) {
  if(watch->fd<0){compiler_worker_pause();return;}
  struct pollfd fds[65];size_t n=1;int timeout=COMPILER_WORKER_HEALTH_MS;
  fds[0]=(struct pollfd){watch->fd,POLLIN,0};
  for(size_t i=0;i<count;i++) {
    if(processes[i]<0||n==sizeof(fds)/sizeof(fds[0]))timeout=COMPILER_WORKER_PROCESS_HEALTH_MS;
    else fds[n++]=(struct pollfd){processes[i],POLLIN,0};
  }
  int result=poll(fds,(nfds_t)n,timeout);
  if(result<0&&errno!=EINTR)compiler_worker_watch_close(watch);
  else if(result>0&&(fds[0].revents&(POLLERR|POLLHUP|POLLNVAL)))compiler_worker_watch_close(watch);
}
#else
// Preserve support for other POSIX targets until they have a native watcher.
struct CompilerWorkerWatch { int unused; };
static inline struct CompilerWorkerWatch compiler_worker_watch_open(const char* directory) {
  (void)directory;return (struct CompilerWorkerWatch){0};
}
static inline void compiler_worker_watch_close(struct CompilerWorkerWatch* watch) {(void)watch;}
static inline void compiler_worker_watch_refresh(struct CompilerWorkerWatch* watch) {(void)watch;}
#endif
