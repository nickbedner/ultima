// POSIX test worker: translate the scheduler's compiler arguments into a real
// C object compile. A gate tests wait-any scheduling without timing thresholds.
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#ifndef TEST_CLANG
#define TEST_CLANG "/usr/bin/clang"
#endif
static int event(const char* action,const char* source) {
  const char* log=getenv("ULTIMA_TEST_EVENT_LOG");
  if(!log)return 1;
  char line[512]; int n=snprintf(line,sizeof(line),"%s %s\n",action,source);
  if(n<0||n>=(int)sizeof(line)) return 0;
  int fd=open(log,O_WRONLY|O_CREAT|O_APPEND,0600); if(fd<0)return 0;
  int ok=write(fd,line,(size_t)n)==n;close(fd);return ok;
}
int main(int argc,char** argv) {
  const char* input=NULL,*output=NULL,*level="-O2";int lto=0;
  for(int i=1;i<argc;i++) {
    if(!strcmp(argv[i],"-o")&&i+1<argc) output=argv[++i];
    else if(!strcmp(argv[i],"--lto")) lto=1;
    else if(!strcmp(argv[i],"--lto=thin")) lto=2;
    else if(!strcmp(argv[i],"-O2")||!strcmp(argv[i],"-O3")) level=argv[i];
    else if(!strcmp(argv[i],"--object-cache")||!strcmp(argv[i],"--header-cache")||!strcmp(argv[i],"--cpu")||!strcmp(argv[i],"--features")) { if(++i>=argc)return 2; }
    else if(argv[i][0]!='-')input=argv[i];
  }
  if(!input||!output||!event("start",input))return 2;
  int ok=1;
  if(!strcmp(input,"slow.ult")) {
    struct timespec duration={0,10000000};
    for(int i=0;access("gate.ready",F_OK)&&i<1000;i++)nanosleep(&duration,NULL);
    if(access("gate.ready",F_OK))ok=0;
  }
  if(!strcmp(input,"gate.ult")) {FILE* f=fopen("gate.ready","w");if(!f)ok=0;else fclose(f);}
  if(ok) {
    pid_t pid=fork();
    if(pid==0) {
      if(lto) execl(TEST_CLANG,TEST_CLANG,"-x","c",level,lto==2?"-flto=thin":"-flto=full","-c",input,"-o",output,(char*)NULL);
      else execl(TEST_CLANG,TEST_CLANG,"-x","c","-c",input,"-o",output,(char*)NULL);
      _exit(127);
    }
    int status;pid_t waited=-1;
    if(pid>0) do {waited=waitpid(pid,&status,0);}while(waited<0&&errno==EINTR);
    ok=waited==pid&&pid>0&&WIFEXITED(status)&&WEXITSTATUS(status)==0;
  }
  return event("end",input)&&ok?0:1;
}
