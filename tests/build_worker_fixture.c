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
#include "compiler_worker_live.h"
#include "compiler_worker_ipc.h"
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
static int compile_fixture(int argc,char** argv) {
  const char* input=NULL,*output=NULL,*level="-O2";int lto=0,debug=0,pgo=0;const char* profile=NULL;
  for(int i=1;i<argc;i++) {
    if(!strcmp(argv[i],"-o")&&i+1<argc) output=argv[++i];
    else if(!strcmp(argv[i],"-g")) debug=1;
    else if(!strcmp(argv[i],"--profile-generate")) pgo=1;
    else if(!strcmp(argv[i],"--profile-use")&&i+1<argc) {pgo=1;profile=argv[++i];}
    else if(!strcmp(argv[i],"--lto")) lto=1;
    else if(!strcmp(argv[i],"--lto=thin")) lto=2;
    else if(!strcmp(argv[i],"-O2")||!strcmp(argv[i],"-O3")) level=argv[i];
    else if(!strcmp(argv[i],"--object-cache")||!strcmp(argv[i],"--header-cache")||!strcmp(argv[i],"--cpu")||!strcmp(argv[i],"--features")) { if(++i>=argc)return 2; }
    else if(argv[i][0]!='-')input=argv[i];
  }
  if(!input||!output||!event("start",input))return 2;
  if(!strcmp(input,"crash.ult"))_exit(7);
  if(!strcmp(input,"silent.ult"))_exit(0);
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
      if(pgo) {
        char option[4096];
        if(profile&&snprintf(option,sizeof(option),"-fprofile-use=%s",profile)>=(int)sizeof(option))_exit(2);
        const char* args[20];int count=0;
        args[count++]=TEST_CLANG;args[count++]="-x";args[count++]="c";args[count++]=level;
        if(debug)args[count++]="-g";
        if(lto)args[count++]=lto==2?"-flto=thin":"-flto=full";
        if(profile)args[count++]=option;
        else {args[count++]="-fprofile-generate";args[count++]="-fprofile-update=atomic";}
        args[count++]="-c";args[count++]=input;args[count++]="-o";args[count++]=output;args[count]=NULL;
        execv(TEST_CLANG,(char* const*)args);
      } else if(lto&&debug) execl(TEST_CLANG,TEST_CLANG,"-x","c",level,"-g",lto==2?"-flto=thin":"-flto=full","-c",input,"-o",output,(char*)NULL);
      else if(lto) execl(TEST_CLANG,TEST_CLANG,"-x","c",level,lto==2?"-flto=thin":"-flto=full","-c",input,"-o",output,(char*)NULL);
      else if(debug) execl(TEST_CLANG,TEST_CLANG,"-x","c","-g","-c",input,"-o",output,(char*)NULL);
      else execl(TEST_CLANG,TEST_CLANG,"-x","c","-c",input,"-o",output,(char*)NULL);
      _exit(127);
    }
    int status;pid_t waited=-1;
    if(pid>0) do {waited=waitpid(pid,&status,0);}while(waited<0&&errno==EINTR);
    ok=waited==pid&&pid>0&&WIFEXITED(status)&&WEXITSTATUS(status)==0;
  }
  return event("end",input)&&ok?0:1;
}

int main(int argc,char** argv) {
#ifdef __linux__
  if(argc>1&&!strcmp(argv[1],"--worker-ipc"))return compiler_worker_ipc_run(argc,argv,compile_fixture);
#endif
  if(argc>1&&!strcmp(argv[1],"--worker-live"))return compiler_worker_live_run(argc,argv,compile_fixture);
  if(argc>1&&!strcmp(argv[1],"--worker-batch"))return compiler_worker_run(argc,argv,compile_fixture);
  return compile_fixture(argc,argv);
}
