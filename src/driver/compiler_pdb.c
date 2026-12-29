#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
// Darwin's SDK exposes mkdtemp through its extended API namespace.
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#endif
#include "compiler_pdb.h"
#include "compiler_arena.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static const char* basename_part(const char* path) {
  const char* name=path;
  if(path[0]&&path[1]==':')name=path+2;
  for(const char* p=path;*p;p++) if(*p=='/'||*p=='\\') name=p+1;
  return name;
}
char* compiler_pdb_path(struct CompilerArena* arena,const char* executable) {
  size_t n=strlen(executable);
  const char* name=basename_part(executable);
  if(!*name||n>SIZE_MAX-5)return NULL;
  if(strlen(name)>4&&executable[n-4]=='.'&&
     (executable[n-3]=='e'||executable[n-3]=='E')&&
     (executable[n-2]=='x'||executable[n-2]=='X')&&
     (executable[n-1]=='e'||executable[n-1]=='E'))n-=4;
  char* p=compiler_arena_alloc(arena,n+5,FALSE);
  if(p){memcpy(p,executable,n);memcpy(p+n,".pdb",5);}return p;
}
char* compiler_pdb_join(struct CompilerArena* arena,const char* directory,const char* name) {
  size_t n=strlen(directory),m=strlen(name);
  if(m>SIZE_MAX-2||n>SIZE_MAX-m-2)return NULL;
  char* p=compiler_arena_alloc(arena,n+m+2,FALSE);
  if(p){memcpy(p,directory,n);p[n]='/';memcpy(p+n+1,name,m+1);}return p;
}
char* compiler_pdb_stage_path(struct CompilerArena* arena,const char* directory,const char* final_pdb) {
  return compiler_pdb_join(arena,directory,basename_part(final_pdb));
}
char* compiler_pdb_option(struct CompilerArena* arena,const char* path) {
  size_t n=strlen(path);if(n>SIZE_MAX-6)return NULL;
  char* p=compiler_arena_alloc(arena,n+6,FALSE);
  if(p){memcpy(p,"/PDB:",5);memcpy(p+5,path,n+1);}return p;
}
char* compiler_pdb_directory(struct CompilerArena* arena,const char* executable) {
  size_t n=strlen(executable);if(n>SIZE_MAX-80)return NULL;
  char* p=compiler_arena_alloc(arena,n+80,FALSE);if(!p)return NULL;
#ifdef _WIN32
  for(unsigned i=0;i<1024;i++) {
    snprintf(p,n+80,"%s.ultima-debug-%lu-%u",executable,(unsigned long)GetCurrentProcessId(),i);
    if(CreateDirectoryA(p,NULL))return p;
    if(GetLastError()!=ERROR_ALREADY_EXISTS)return NULL;
  }return NULL;
#else
  snprintf(p,n+80,"%s.ultima-debug-XXXXXX",executable);return mkdtemp(p);
#endif
}
// Return 0 for absent, 1 for regular, -1 for unsafe/inaccessible. Never
// overwrite a directory, symlink/reparse point, or unrelated file.
static int regular(const char* path) {
#ifdef _WIN32
  DWORD a=GetFileAttributesA(path);
  if(a==INVALID_FILE_ATTRIBUTES)return GetLastError()==ERROR_FILE_NOT_FOUND?0:-1;
  return a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)?-1:1;
#else
  struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;
  return S_ISREG(st.st_mode)?1:-1;
#endif
}
static b8 has_magic(const char* path,const char* magic,size_t length,b8 allow_missing) {
  int state=regular(path);if(state!=1)return state==0&&allow_missing;
  FILE* f=fopen(path,"rb");if(!f)return FALSE;
  char bytes[32];b8 ok=length<=sizeof(bytes)&&fread(bytes,1,length,f)==length&&!memcmp(bytes,magic,length);
  fclose(f);return ok;
}
b8 compiler_pdb_safe(const char* path,b8 allow_missing) {
  return has_magic(path,"Microsoft C/C++ MSF 7.00\r\n\032DS\0\0\0",32,allow_missing);
}
b8 compiler_pdb_executable_safe(const char* path,b8 allow_missing) {
  return has_magic(path,"MZ",2,allow_missing);
}
static b8 move_replace(const char* from,const char* to) {
#ifdef _WIN32
  return MoveFileExA(from,to,MOVEFILE_REPLACE_EXISTING)!=0;
#else
  return rename(from,to)==0;
#endif
}
b8 compiler_pdb_publish(const char* staged_exe,const char* staged_pdb,const char* executable,const char* pdb,const char* backup) {
  if(!compiler_pdb_executable_safe(staged_exe,FALSE)||!compiler_pdb_safe(staged_pdb,FALSE)||
     !compiler_pdb_executable_safe(executable,TRUE)||!compiler_pdb_safe(pdb,TRUE)||regular(backup)!=0)return FALSE;
  b8 had_pdb=regular(pdb)==1;
  if(had_pdb&&!move_replace(pdb,backup))return FALSE;
  if(!move_replace(staged_pdb,pdb)) {
    if(had_pdb&&!move_replace(backup,pdb))fprintf(stderr,"Cannot restore PDB; backup retained: %s\n",backup);
    return FALSE;
  }
  if(!move_replace(staged_exe,executable)) {
    if(had_pdb) {
      if(!move_replace(backup,pdb))fprintf(stderr,"Cannot restore PDB; backup retained: %s\n",backup);
    } else if(remove(pdb))fprintf(stderr,"Cannot remove unpublished PDB: %s\n",pdb);
    return FALSE;
  }
  if(had_pdb&&remove(backup))fprintf(stderr,"Previous PDB backup retained: %s\n",backup);
  return TRUE;
}
void compiler_pdb_cleanup(const char* directory,const char* executable,const char* pdb) {
  if(executable)remove(executable);
  if(pdb)remove(pdb);
#ifdef _WIN32
  if(!RemoveDirectoryA(directory))fprintf(stderr,"Debug staging directory retained: %s\n",directory);
#else
  if(rmdir(directory))fprintf(stderr,"Debug staging directory retained: %s\n",directory);
#endif
}
