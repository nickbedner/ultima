#ifndef _WIN32
#define _GNU_SOURCE
#endif
#include "compiler_object_cache.h"
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <io.h>
#else
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// Local cache budget, not a language limit. A larger unit simply compiles
// normally. Bound all sizes before reading untrusted/corrupt disk records.
#define CACHE_MAX_BYTES (64u * 1024u * 1024u)
#define CACHE_MAX_DEPS 262144u
#define CACHE_MAX_PATH (1024u * 1024u)
static const u8 cache_magic[8] = {'U','L','T','O','B','J',1,0};

// Small streaming SHA-256 implementation. All serialization below is explicit
// little endian; SHA-256 itself uses the standard big-endian message words.
struct Sha256 { u32 state[8]; u64 length; u8 block[64]; size_t used; };
static u32 rotr(u32 x, unsigned n) { return (x >> n) | (x << (32 - n)); }
static void sha_block(struct Sha256* s, const u8* b) {
  static const u32 k[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
  };
  u32 w[64];
  for (unsigned i = 0; i < 16; i++)
    w[i] = (u32)b[i*4] << 24 | (u32)b[i*4+1] << 16 | (u32)b[i*4+2] << 8 | b[i*4+3];
  for (unsigned i = 16; i < 64; i++) {
    u32 x = w[i-15], y = w[i-2];
    w[i] = w[i-16] + (rotr(x,7)^rotr(x,18)^(x>>3)) + w[i-7] + (rotr(y,17)^rotr(y,19)^(y>>10));
  }
  u32 a=s->state[0], c=s->state[2], d=s->state[3], e=s->state[4];
  u32 f=s->state[5], g=s->state[6], h=s->state[7], v=s->state[1];
  for (unsigned i = 0; i < 64; i++) {
    u32 t1=h+(rotr(e,6)^rotr(e,11)^rotr(e,25))+((e&f)^(~e&g))+k[i]+w[i];
    u32 t2=(rotr(a,2)^rotr(a,13)^rotr(a,22))+((a&v)^(a&c)^(v&c));
    h=g; g=f; f=e; e=d+t1; d=c; c=v; v=a; a=t1+t2;
  }
  s->state[0]+=a; s->state[1]+=v; s->state[2]+=c; s->state[3]+=d;
  s->state[4]+=e; s->state[5]+=f; s->state[6]+=g; s->state[7]+=h;
}
static void sha_init(struct Sha256* s) {
  *s=(struct Sha256){.state={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                            0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}};
}
static void sha_update(struct Sha256* s, const void* data, size_t n) {
  const u8* b=data;
  s->length += (u64)n;
  if (s->used) {
    size_t take = 64 - s->used;
    if (take > n) take = n;
    memcpy(s->block+s->used,b,take); s->used+=take; b+=take; n-=take;
    if (s->used==64) { sha_block(s,s->block); s->used=0; }
  }
  while (n>=64) { sha_block(s,b); b+=64; n-=64; }
  if (n) { memcpy(s->block,b,n); s->used=n; }
}
static void sha_finish(struct Sha256* s, u8 result[32]) {
  u64 bits=s->length*8;
  u8 padding[128]={0x80};
  size_t pad=s->used<56 ? 56-s->used : 120-s->used;
  for (unsigned i=0;i<8;i++) padding[pad+i]=(u8)(bits>>(56-i*8));
  sha_update(s,padding,pad+8);
  for (unsigned i=0;i<32;i++) result[i]=(u8)(s->state[i/4]>>(24-8*(i%4)));
}
static void sha_bytes(const void* data, size_t n, u8 digest[32]) {
  struct Sha256 s; sha_init(&s); sha_update(&s,data,n); sha_finish(&s,digest);
}
static void put_u64(u8* b,u64 v) { for (unsigned i=0;i<8;i++) b[i]=(u8)(v>>(8*i)); }
static u64 get_u64(const u8* b) {
  u64 v=0; for (unsigned i=0;i<8;i++) v|=(u64)b[i]<<(8*i); return v;
}
static void sha_number(struct Sha256* s, u64 v) { u8 b[8]; put_u64(b,v); sha_update(s,b,8); }
static void sha_string(struct Sha256* s, const char* str) {
  size_t n=str?strlen(str):0; sha_number(s,n); if(n) sha_update(s,str,n);
}

struct FileInfo { u64 identity[3], size, modified, modified_fraction, changed, changed_fraction; };
static b8 file_info(FILE* file, struct FileInfo* info) {
  *info=(struct FileInfo){0};
#ifdef _WIN32
  BY_HANDLE_FILE_INFORMATION x;
  HANDLE handle=(HANDLE)_get_osfhandle(_fileno(file));
  if (!GetFileInformationByHandle(handle,&x) || (x.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
  info->identity[0]=x.dwVolumeSerialNumber; info->identity[1]=x.nFileIndexHigh; info->identity[2]=x.nFileIndexLow;
  info->size=((u64)x.nFileSizeHigh<<32)|x.nFileSizeLow;
  info->modified=((u64)x.ftLastWriteTime.dwHighDateTime<<32)|x.ftLastWriteTime.dwLowDateTime;
  info->changed=((u64)x.ftCreationTime.dwHighDateTime<<32)|x.ftCreationTime.dwLowDateTime;
#else
  struct stat x;
  if(fstat(fileno(file),&x)||!S_ISREG(x.st_mode)||x.st_size<0) return FALSE;
  info->identity[0]=(u64)x.st_dev; info->identity[1]=(u64)x.st_ino;
  info->size=(u64)x.st_size;
#ifdef __APPLE__
  info->modified=(u64)x.st_mtimespec.tv_sec; info->modified_fraction=(u64)x.st_mtimespec.tv_nsec;
  info->changed=(u64)x.st_ctimespec.tv_sec; info->changed_fraction=(u64)x.st_ctimespec.tv_nsec;
#else
  info->modified=(u64)x.st_mtim.tv_sec; info->modified_fraction=(u64)x.st_mtim.tv_nsec;
  info->changed=(u64)x.st_ctim.tv_sec; info->changed_fraction=(u64)x.st_ctim.tv_nsec;
#endif
#endif
  return TRUE;
}
static b8 file_digest(FILE* file, u8 digest[32]) {
  struct FileInfo before, after;
  if (!file_info(file,&before)||fseek(file,0,SEEK_SET)) return FALSE;
  struct Sha256 s; sha_init(&s);
  u8 buffer[16384]; size_t n; u64 total=0;
  while ((n=fread(buffer,1,sizeof(buffer),file))!=0) { sha_update(&s,buffer,n); total+=n; }
  if (ferror(file)||total!=before.size||!file_info(file,&after)||memcmp(&before,&after,sizeof(before))) return FALSE;
  sha_finish(&s,digest); return TRUE;
}

void object_cache_snapshot(void* context, const char* path, FILE* file,
                           const char* bytes, size_t length) {
  struct ObjectCache* cache=context;
  if (!cache->valid) return;
  struct FileInfo info;
  u8 digest[32];
  size_t path_length=strlen(path);
  if (!file||!file_info(file,&info)||!path_length||path_length>CACHE_MAX_PATH ||
      (bytes && info.size!=length)) { cache->valid=FALSE; return; }
  if (bytes) sha_bytes(bytes,length,digest);
  else if (!file_digest(file,digest)) { cache->valid=FALSE; return; }
  // Reopening a path must see the same bytes and physical identity. This
  // includes the root's separate include-guard open and repeated aliases.
  for (struct ObjectCacheDependency* d=cache->first;d;d=d->next) {
    if (!strcmp(d->path,path)) {
      if (d->size!=info.size||memcmp(d->identity,info.identity,sizeof(d->identity))||memcmp(d->digest,digest,32)) cache->valid=FALSE;
      return;
    }
  }
  if (cache->count==CACHE_MAX_DEPS) { cache->valid=FALSE; return; }
  struct ObjectCacheDependency* d=compiler_arena_alloc(cache->arena,sizeof(*d),TRUE);
  char* copy=compiler_arena_alloc(cache->arena,path_length+1,FALSE);
  if (!d||!copy) { cache->valid=FALSE; return; }
  memcpy(copy,path,path_length+1); d->path=copy; d->size=info.size;
  memcpy(d->identity,info.identity,sizeof(d->identity)); memcpy(d->digest,digest,32);
  if (cache->last) cache->last->next=d; else cache->first=d;
  cache->last=d; cache->count++;
}

// Fingerprint the loaded images, rather than a PATH-selected compiler or an
// arbitrary SDK installation. Hash the small compiler image itself; use local
// filesystem identity, size and high-resolution timestamps for the large LLVM
// image. This deliberately is a machine-local cache, not a remote build cache.
static b8 image_fingerprint(struct Sha256* sha, struct CompilerArena* arena,
                            const void* address, b8 compiler) {
  struct CompilerArenaMark mark=compiler_arena_mark(arena);
  const char* path=NULL;
#ifdef _WIN32
  HMODULE module=NULL;
  if (compiler) module=GetModuleHandleA(NULL);
  else {
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)address,&module)) goto fail;
    // Some import libraries expose a thunk in the executable.
    if (module==GetModuleHandleA(NULL)) module=GetModuleHandleA("LLVM-C.dll");
  }
  if (!module) goto fail;
  for (DWORD cap=512;cap<=32768;cap*=2) {
    char* name=compiler_arena_alloc(arena,cap,FALSE);
    if (!name) goto fail;
    DWORD n=GetModuleFileNameA(module,name,cap);
    if (!n) goto fail;
    if (n<cap) { path=name; break; }
  }
#else
  Dl_info image;
  if (!dladdr(address,&image)||!image.dli_fname) goto fail;
  path=image.dli_fname;
#endif
  if (!path) goto fail;
  FILE* file=fopen(path,"rb");
  if (!file) goto fail;
  struct FileInfo info; u8 digest[32];
  b8 ok=file_info(file,&info)&&(!compiler||file_digest(file,digest));
  fclose(file);
  if (!ok) goto fail;
  sha_string(sha,path);
  for(unsigned i=0;i<3;i++) sha_number(sha,info.identity[i]);
  sha_number(sha,info.size); sha_number(sha,info.modified); sha_number(sha,info.modified_fraction);
  sha_number(sha,info.changed); sha_number(sha,info.changed_fraction);
  if(compiler) sha_update(sha,digest,32);
  compiler_arena_rewind(arena,mark); return TRUE;
fail:
  compiler_arena_rewind(arena,mark); return FALSE;
}

static b8 link_hash_environment(struct Sha256* sha);

b8 object_cache_prepare(struct ObjectCache* cache, const char* cwd,
                        const char* target, const char* cpu, const char* features,
                        const char* host_cpu, const char* host_features,
                        unsigned optimization, const char* external_driver, const void* compiler_address,
                        const void* llvm_address) {
  if (!cache->valid||!cache->first||!cwd||!target) goto fail;
  struct Sha256 sha; sha_init(&sha); sha_update(&sha,cache_magic,sizeof(cache_magic));
  if (!image_fingerprint(&sha,cache->arena,compiler_address,TRUE)||
      !image_fingerprint(&sha,cache->arena,llvm_address,FALSE)) goto fail;
  sha_string(&sha,cwd); sha_string(&sha,cache->first->path);
  sha_update(&sha,cache->first->digest,32);
  sha_string(&sha,target); sha_string(&sha,cpu); sha_string(&sha,features);
  sha_string(&sha,host_cpu); sha_string(&sha,host_features); sha_number(&sha,optimization);
  // Distinct namespaces for PGO instrumentation and profile consumption.
  // The profile is a content dependency, not a source/header dependency.
  if(cache->pgo) {
    sha_string(&sha,cache->profile?"pgo-use-v1":"pgo-generate-atomic-v1");
    if(cache->profile) {
      if(!compiler_cache_file_digest(cache->profile,cache->profile_digest))goto fail;
      sha_string(&sha,cache->profile);
      sha_update(&sha,cache->profile_digest,32);
    }
  }
  // ThinLTO and PGO also invoke the configured Clang. Use its local
  // installation metadata and environment just as for the native link key.
  if (external_driver) {
    FILE* f=fopen(external_driver,"rb"); if(!f)goto fail;
    struct FileInfo info; b8 ok=file_info(f,&info); fclose(f);
    if(!ok||!link_hash_environment(&sha))goto fail;
    sha_string(&sha,external_driver);
    for(unsigned i=0;i<3;i++)sha_number(&sha,info.identity[i]);
    sha_number(&sha,info.size);sha_number(&sha,info.modified);sha_number(&sha,info.modified_fraction);
    sha_number(&sha,info.changed);sha_number(&sha,info.changed_fraction);
  }
  sha_finish(&sha,cache->key);
  size_t n=strlen(cache->directory);
  if (n>SIZE_MAX-72) goto fail;
  cache->entry=compiler_arena_alloc(cache->arena,n+72,FALSE);
  if (!cache->entry) goto fail;
#ifdef _WIN32
  if (_mkdir(cache->directory)&&errno!=EEXIST) goto fail;
#else
  if (mkdir(cache->directory,0700)&&errno!=EEXIST) goto fail;
#endif
  memcpy(cache->entry,cache->directory,n); cache->entry[n++]='/';
  static const char hex[]="0123456789abcdef";
  for(unsigned i=0;i<32;i++) { cache->entry[n++]=hex[cache->key[i]>>4]; cache->entry[n++]=hex[cache->key[i]&15]; }
  memcpy(cache->entry+n,".uoc",5);
  return TRUE;
fail:
  cache->valid=FALSE; cache->entry=NULL; return FALSE;
}

static b8 dependency_current(const struct ObjectCacheDependency* d) {
  FILE* file=fopen(d->path,"rb");
  if(!file) return FALSE;
  struct FileInfo info; u8 digest[32];
  b8 ok=file_info(file,&info)&&info.size==d->size&&!memcmp(info.identity,d->identity,sizeof(d->identity))&&
    file_digest(file,digest)&&!memcmp(digest,d->digest,32);
  fclose(file); return ok;
}
static u8* read_bounded(const char* path, struct CompilerArena* arena,size_t* length) {
  FILE* file=fopen(path,"rb"); if(!file) return NULL;
  struct FileInfo info;
  u8* result=NULL;
  if(file_info(file,&info)&&info.size>0&&info.size<=CACHE_MAX_BYTES) {
    result=compiler_arena_alloc(arena,(size_t)info.size,FALSE);
    if(result && (fread(result,1,(size_t)info.size,file)!=(size_t)info.size||fgetc(file)!=EOF||ferror(file))) result=NULL;
    if(result) *length=(size_t)info.size;
  }
  fclose(file); return result;
}
struct CacheReader { const u8* at; size_t left; };
static const u8* take(struct CacheReader* r,size_t n) {
  if(n>r->left) return NULL;
  const u8* b=r->at; r->at+=n; r->left-=n; return b;
}
static b8 read_number(struct CacheReader* r,u64* number) {
  const u8* b=take(r,8); if(!b)return FALSE; *number=get_u64(b);return TRUE;
}
b8 object_cache_lookup(const struct ObjectCache* cache, struct CompilerArena* temporary,
                       struct CachedObject* result) {
  *result=(struct CachedObject){0};
  if(!cache->valid||!cache->entry||
     (cache->pgo&&cache->profile&&!compiler_cache_file_matches(cache->profile,cache->profile_digest))) return FALSE;
  struct CompilerArenaMark mark=compiler_arena_mark(temporary);
  size_t n; u8* bytes=read_bounded(cache->entry,temporary,&n),digest[32];
  if(!bytes||n<sizeof(cache_magic)+32+8+8+32) goto miss;
  sha_bytes(bytes,n-32,digest);
  if(memcmp(digest,bytes+n-32,32)) goto miss;
  struct CacheReader r={bytes,n-32};
  const u8* magic=take(&r,sizeof(cache_magic)); const u8* key=take(&r,32);
  if(!magic||!key||memcmp(magic,cache_magic,sizeof(cache_magic))||memcmp(key,cache->key,32)) goto miss;
  u64 count;
  if(!read_number(&r,&count)||!count||count>CACHE_MAX_DEPS||count>r.left/73) goto miss;
  struct ObjectCacheDependency* first=NULL,*last=NULL;
  for(u64 i=0;i<count;i++) {
    u64 length;
    if(!read_number(&r,&length)||!length||length>CACHE_MAX_PATH) goto miss;
    const u8* path=take(&r,(size_t)length);
    if(!path||memchr(path,0,(size_t)length)) goto miss;
    struct ObjectCacheDependency* d=compiler_arena_alloc(temporary,sizeof(*d),TRUE);
    char* copy=compiler_arena_alloc(temporary,(size_t)length+1,FALSE);
    if(!d||!copy) goto miss;
    memcpy(copy,path,(size_t)length); copy[length]=0; d->path=copy;
    for(unsigned j=0;j<3;j++) if(!read_number(&r,&d->identity[j])) goto miss;
    if(!read_number(&r,&d->size)) goto miss;
    const u8* hash=take(&r,32); if(!hash)goto miss; memcpy(d->digest,hash,32);
    if(!i && (strcmp(d->path,cache->first->path)||memcmp(d->digest,cache->first->digest,32)||d->size!=cache->first->size||
              memcmp(d->identity,cache->first->identity,sizeof(d->identity)))) goto miss;
    if(!dependency_current(d)) goto miss;
    if(last)last->next=d; else first=d; last=d;
  }
  u64 object_size;
  if(!read_number(&r,&object_size)||!object_size||object_size!=r.left) goto miss;
  if(cache->pgo&&cache->profile&&!compiler_cache_file_matches(cache->profile,cache->profile_digest))goto miss;
  result->dependencies=first; result->bytes=take(&r,(size_t)object_size); result->size=(size_t)object_size;
  return TRUE;
miss:
  compiler_arena_rewind(temporary,mark); return FALSE;
}

static FILE* atomic_begin(const char* destination, struct CompilerArena* arena,char** path) {
  size_t n=strlen(destination); if(n>SIZE_MAX-64)return NULL;
  *path=compiler_arena_alloc(arena,n+64,FALSE); if(!*path)return NULL;
#ifdef _WIN32
  unsigned long pid=GetCurrentProcessId();
#else
  unsigned long pid=(unsigned long)getpid();
#endif
  for(unsigned i=0;i<100;i++) {
    snprintf(*path,n+64,"%s.tmp.%lu.%u",destination,pid,i);
    FILE* f=fopen(*path,"wbx"); if(f||errno!=EEXIST)return f;
  }
  return NULL;
}
static b8 atomic_end(FILE* file,const char* temp,const char* destination,b8 ok) {
  if(fclose(file)!=0)ok=FALSE;
  if(ok) {
#ifdef _WIN32
    ok=MoveFileExA(temp,destination,MOVEFILE_REPLACE_EXISTING)!=0;
#else
    ok=rename(temp,destination)==0;
#endif
  }
  if(!ok)remove(temp);
  return ok;
}
b8 object_cache_restore(const struct CachedObject* object, const char* output,
                        struct CompilerArena* temporary) {
  struct CompilerArenaMark mark=compiler_arena_mark(temporary);
  char* temp; FILE* file=atomic_begin(output,temporary,&temp);
  b8 ok=file&&atomic_end(file,temp,output,fwrite(object->bytes,1,object->size,file)==object->size);
  compiler_arena_rewind(temporary,mark); return ok;
}
struct CacheWriter { FILE* file; struct Sha256 sha; b8 ok; };
static void write_bytes(struct CacheWriter* w,const void* bytes,size_t n) {
  if(!w->ok)return;
  if(fwrite(bytes,1,n,w->file)!=n) { w->ok=FALSE;return; }
  sha_update(&w->sha,bytes,n);
}
static void write_number(struct CacheWriter* w,u64 number) {
  u8 bytes[8]; put_u64(bytes,number); write_bytes(w,bytes,8);
}
b8 object_cache_store(const struct ObjectCache* cache,const char* output,
                      struct CompilerArena* temporary) {
  if(!cache->valid||!cache->entry||!cache->count||
     (cache->pgo&&cache->profile&&!compiler_cache_file_matches(cache->profile,cache->profile_digest)))return FALSE;
  size_t overhead=sizeof(cache_magic)+32+8+8+32;
  for(const struct ObjectCacheDependency* d=cache->first;d;d=d->next) {
    size_t cost=strlen(d->path)+72;
    if(cost>CACHE_MAX_BYTES-overhead||!dependency_current(d))return FALSE;
    overhead+=cost;
  }
  struct CompilerArenaMark mark=compiler_arena_mark(temporary);
  size_t n; u8* object=read_bounded(output,temporary,&n);
  b8 ok=FALSE;
  if(!object||n>CACHE_MAX_BYTES-overhead)goto done;
  char* temp; FILE* file=atomic_begin(cache->entry,temporary,&temp);
  if(!file)goto done;
  struct CacheWriter w={.file=file,.ok=TRUE}; sha_init(&w.sha);
  write_bytes(&w,cache_magic,sizeof(cache_magic)); write_bytes(&w,cache->key,32); write_number(&w,cache->count);
  for(const struct ObjectCacheDependency* d=cache->first;d;d=d->next) {
    size_t len=strlen(d->path); write_number(&w,len); write_bytes(&w,d->path,len);
    for(unsigned i=0;i<3;i++)write_number(&w,d->identity[i]);
    write_number(&w,d->size);
    write_bytes(&w,d->digest,32);
  }
  write_number(&w,n); write_bytes(&w,object,n);
  u8 digest[32]; sha_finish(&w.sha,digest);
  ok=w.ok&&fwrite(digest,1,32,file)==32&&
     (!cache->pgo||!cache->profile||compiler_cache_file_matches(cache->profile,cache->profile_digest));
  ok=atomic_end(file,temp,cache->entry,ok);
done:
  compiler_arena_rewind(temporary,mark);return ok;
}

// Incremental link records. The stamp is a caller-managed fingerprint of the
// implicit native toolchain (SDK, startup objects, default libraries, linker,
// configuration and any dependencies reached via object directives). The
// legacy driver deliberately bypasses source compilation and named libraries.
// ELF LLD dependency capture can additionally validate resolved library files.
static const u8 link_magic[8]={'U','L','T','L','N','K',1,0};
static FILE* link_open_regular(const char* path) {
#ifdef _WIN32
  DWORD attributes=GetFileAttributesA(path);
  if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&FILE_ATTRIBUTE_DIRECTORY))return NULL;
#else
  struct stat st;
  if(stat(path,&st)||!S_ISREG(st.st_mode))return NULL;
#endif
  return fopen(path,"rb");
}
b8 compiler_cache_file_digest(const char* path,u8 digest[32]) {
  FILE* f=link_open_regular(path);if(!f)return FALSE;
  b8 ok=file_digest(f,digest);fclose(f);return ok;
}
b8 compiler_cache_file_matches(const char* path,const u8 digest[32]) {
  u8 current[32];
  return compiler_cache_file_digest(path,current)&&!memcmp(current,digest,32);
}
// Refuse linker scripts, thin archives and source files. Regular archives and
// native relocatable objects can still contain implicit link directives; those
// dependencies are covered by the caller's toolchain stamp contract.
static b8 link_native_input(FILE* f) {
  u8 h[20]={0};size_t n=fread(h,1,sizeof(h),f);
  if(n>=8&&!memcmp(h,"!<arch>\n",8))return TRUE;
  if(n>=18&&!memcmp(h,"\177ELF",4)) {
    unsigned type=h[5]==1?h[16]|((unsigned)h[17]<<8):h[17]|((unsigned)h[16]<<8);
    return (h[5]==1||h[5]==2)&&type==1;
  }
  if(n>=16&&h[0]==0xcf&&h[1]==0xfa&&h[2]==0xed&&h[3]==0xfe)
    return h[12]==1&&!h[13]&&!h[14]&&!h[15];
  if(n>=16&&h[0]==0xfe&&h[1]==0xed&&h[2]==0xfa&&h[3]==0xcf)
    return h[15]==1&&!h[12]&&!h[13]&&!h[14];
  // Ordinary x64, x86 and ARM64 COFF relocatable objects.
  if(n>=20&&!h[16]&&!h[17]) {
    unsigned machine=h[0]|((unsigned)h[1]<<8);
    return machine==0x8664||machine==0x014c||machine==0xaa64;
  }
  return FALSE;
}
static b8 link_bitcode_input(FILE* f) {
  u8 magic[4];
  return fread(magic,1,sizeof(magic),f)==sizeof(magic) &&
    (!memcmp(magic,"BC\300\336",4)||!memcmp(magic,"\336\300\027\013",4));
}
static b8 link_hash_file(struct Sha256* sha,const char* path,unsigned kind,b8 include_path) {
  FILE* f=link_open_regular(path);if(!f)return FALSE;
  u8 digest[32];b8 ok=(kind==0||(kind==1?link_native_input(f):link_bitcode_input(f)))&&file_digest(f,digest);
  fclose(f);if(!ok)return FALSE;
  if(include_path)sha_string(sha,path);
  sha_update(sha,digest,32);return TRUE;
}
static b8 link_hash_environment(struct Sha256* sha) {
#ifdef _WIN32
  // Hash the native UTF-16 environment without a lossy code-page conversion.
  LPWCH env=GetEnvironmentStringsW();if(!env)return FALSE;
  sha_string(sha,"windows-env-utf16-v1");
  for(const WCHAR* p=env;*p;) {
    const WCHAR* end=p;
    while(*end)end++;
    size_t bytes=(size_t)(end-p)*sizeof(*p);
    sha_number(sha,bytes);sha_update(sha,p,bytes);
    p=end+1;
  }
  FreeEnvironmentStringsW(env);
#else
  extern char** environ;
  if(!environ)return FALSE;
  for(char** p=environ;*p;p++)sha_string(sha,*p);
#endif
  // Explicit terminator; no environment variable is persisted in the record.
  sha_string(sha,"");return TRUE;
}
static b8 link_key(const struct LinkCacheRequest* r,struct CompilerArena* arena,u8 key[32]) {
  struct CompilerArenaMark mark=compiler_arena_mark(arena);
  struct Sha256 sha;sha_init(&sha);sha_update(&sha,link_magic,sizeof(link_magic));
  b8 ok=FALSE;char* cwd=NULL;
  for(size_t cap=512;cap<=CACHE_MAX_PATH;cap*=2) {
    char* buf=compiler_arena_alloc(arena,cap,FALSE);if(!buf)goto done;
#ifdef _WIN32
    DWORD n=GetCurrentDirectoryA((DWORD)cap,buf);
    if(!n)goto done;
    if(n<cap){cwd=buf;break;}
#else
    if(getcwd(buf,cap)){cwd=buf;break;}
    if(errno!=ERANGE)goto done;
#endif
  }
  if(!cwd)goto done;
  sha_string(&sha,cwd);sha_string(&sha,r->output);
  if(r->dependency_file) sha_string(&sha,r->coff_dependencies?"lld-coff-reproduce-v1":"lld-elf-dependencies-v1");
  if(r->lto_level) {sha_string(&sha,r->thin_lto?"thin-lto-lld":"full-lto-lld");sha_string(&sha,r->lto_level); if(r->thin_lto)sha_number(&sha,r->thin_jobs); }
  if(r->pgo) {
    sha_string(&sha,r->profile?"pgo-use-link-v1":"pgo-generate-runtime-link-v1");
    // The stamp covers compiler-rt, as well as the other implicit native
    // linker inputs. Revalidate the profile consumed by the workers.
    if(r->profile) {
      if(!r->profile_digest||!compiler_cache_file_matches(r->profile,r->profile_digest))goto done;
      sha_string(&sha,r->profile);sha_update(&sha,r->profile_digest,32);
    }
  }
  if(r->debug) sha_string(&sha,"native-debug-link-v1");
  if(r->pdb) {sha_string(&sha,"windows-pdb-link-v1");sha_string(&sha,r->pdb);}
  if(!link_hash_environment(&sha))goto done;
  // The C driver can be large; fingerprint its identity and metadata in
  // addition to the stamp instead of hashing its entire image on every hit.
  FILE* driver=link_open_regular(r->driver);if(!driver)goto done;
  struct FileInfo info;b8 readable=file_info(driver,&info);fclose(driver);
  if(!readable)goto done;
  sha_string(&sha,r->driver);
  for(unsigned i=0;i<3;i++)sha_number(&sha,info.identity[i]);
  sha_number(&sha,info.size);sha_number(&sha,info.modified);sha_number(&sha,info.modified_fraction);
  sha_number(&sha,info.changed);sha_number(&sha,info.changed_fraction);
#ifndef _WIN32
  sha_string(&sha,"-lm");
#endif
  if(!link_hash_file(&sha,r->stamp,FALSE,TRUE)||!link_hash_file(&sha,r->runtime,TRUE,TRUE))goto done;
  sha_number(&sha,r->object_count);
  for(size_t i=0;i<r->object_count;i++)
    if(!link_hash_file(&sha,r->objects[i],r->lto_level?2:1,FALSE))goto done;
  sha_number(&sha,r->input_count);
  for(size_t i=0;i<r->input_count;i++) {
    if(r->dependency_file&&!strcmp(r->inputs[i],"-l")) {
      if(i+1==r->input_count)goto done;
      sha_string(&sha,"named-library");sha_string(&sha,r->inputs[++i]);
    } else if(!link_hash_file(&sha,r->inputs[i],TRUE,TRUE))goto done;
  }
  sha_finish(&sha,key);ok=TRUE;
done:
  compiler_arena_rewind(arena,mark);return ok;
}
b8 link_cache_prepare(const struct LinkCacheRequest* r,struct CompilerArena* arena,struct LinkCache* cache) {
  *cache=(struct LinkCache){0};
  if(!link_key(r,arena,cache->key))return FALSE;
  cache->automatic=r->dependency_file!=NULL;
  size_t n=strlen(r->directory);if(n>SIZE_MAX-72)return FALSE;
#ifdef _WIN32
  if(_mkdir(r->directory)&&errno!=EEXIST)return FALSE;
#else
  if(mkdir(r->directory,0700)&&errno!=EEXIST)return FALSE;
#endif
  char* path=compiler_arena_alloc(arena,n+72,FALSE);if(!path)return FALSE;
  memcpy(path,r->directory,n);path[n++]='/';
  static const char hex[]="0123456789abcdef";
  for(unsigned i=0;i<32;i++){path[n++]=hex[cache->key[i]>>4];path[n++]=hex[cache->key[i]&15];}
  memcpy(path+n,cache->automatic?".uld":".ulc",5);cache->entry=path;return TRUE;
}
// Preserve the record format; debug pairs have a distinct key and a combined
// digest of the executable and PDB, in that order.
static b8 link_output_digest(const char* output,const char* pdb,u8 digest[32]) {
  if(!compiler_cache_file_digest(output,digest))return FALSE;
  if(pdb) {
    u8 pair[64];memcpy(pair,digest,32);
    if(!compiler_cache_file_digest(pdb,pair+32))return FALSE;
    sha_bytes(pair,sizeof(pair),digest);
  }
  return TRUE;
}
// LLD ELF emits one escaped prerequisite per line, then phony rules. Parse
// only its first rule, fail closed on unfamiliar syntax. Staged objects are
// already content-hashed in the request key and must not enter the manifest.
static b8 link_dependency_digest(const char* path,u8 digest[32]) {
  FILE* f=link_open_regular(path);if(!f)return FALSE;
  // LLD's dependency file names thin archives but not necessarily their
  // external member objects. Until those are captured, bypass these records.
  u8 magic[8];size_t n=fread(magic,1,sizeof(magic),f);
  b8 ok=!ferror(f)&&!(n==8&&!memcmp(magic,"!<thin>\n",8))&&file_digest(f,digest);
  fclose(f);return ok;
}
static b8 link_capture_dependencies(const struct LinkCacheRequest* r,struct LinkCache* cache,
                                    struct CompilerArena* arena,const char* staged) {
  size_t size=0;u8* bytes=read_bounded(r->dependency_file,arena,&size);
  size_t target=strlen(staged);
  if(!bytes||strpbrk(staged,"\\\r\n\t")||target>=size||size-target<4||memcmp(bytes,staged,target)||
     memcmp(bytes+target,": \\\n",4))return FALSE;
  const u8* at=bytes+target+4,*end=bytes+size;
  struct LinkCacheDependency* last=NULL;
  size_t total=0,objects=0;b8 runtime=FALSE,finished=FALSE;
  while(at<end) {
    const u8* line=at,*nl=memchr(at,'\n',(size_t)(end-at));
    if(!nl||*line!=' ')return FALSE;
    at=nl+1;line++;
    b8 more=nl-line>=2&&nl[-2]==' '&&nl[-1]=='\\';
    const u8* stop=more?nl-2:nl;
    size_t length=(size_t)(stop-line);
    if(!length||length>CACHE_MAX_PATH||++total>CACHE_MAX_DEPS)return FALSE;
    char* path=compiler_arena_alloc(arena,length+1,FALSE);if(!path)return FALSE;
    size_t n=0;
    for(const u8* p=line;p<stop;p++) {
      unsigned char c=*p;
      if(c=='\\') {if(++p==stop||(*p!=' '&&*p!='#'))return FALSE;c=*p;}
      else if(c=='$') {if(++p==stop||*p!='$')return FALSE;}
      else if(c<=' '||c=='#')return FALSE;
      path[n++]=(char)c;
    }
    path[n]=0;
    b8 worker=FALSE;
    for(size_t i=0;i<r->object_count;i++)if(!strcmp(path,r->objects[i])){worker=TRUE;break;}
    if(worker)objects++;
    else {
      if(!strcmp(path,r->runtime))runtime=TRUE;
      struct LinkCacheDependency* d=compiler_arena_alloc(arena,sizeof(*d),TRUE);
      if(!d||!link_dependency_digest(path,d->digest))return FALSE;
      d->path=path;if(last)last->next=d;else cache->dependencies=d;last=d;cache->dependency_count++;
    }
    if(!more){finished=TRUE;break;}
  }
  // No empty/truncated dependency file may produce a reusable record.
  return finished&&objects==r->object_count&&runtime&&cache->dependency_count&&at<end&&*at=='\n';
}
// COFF LLD's /reproduce archive contains the bytes read by the linker, not
// just a list of names. Stream it without extracting anything to disk.
// USTAR can split paths between name and prefix; older and longer paths
// may instead use a single PAX path record.
static b8 tar_octal(const u8* field,size_t n,u64* value) {
  u64 v=0;size_t i=0;while(i<n&&field[i]==' ')i++;
  size_t first=i;
  while(i<n&&field[i]>='0'&&field[i]<='7') {
    if(v>(UINT64_MAX-7)/8)return FALSE;
    v=v*8+field[i++]-'0';
  }
  if(i==first)return FALSE;
  for(;i<n;i++)if(field[i]&&field[i]!=' ')return FALSE;
  *value=v;return TRUE;
}
static b8 tar_zero(const u8* bytes,size_t n) {
  for(size_t i=0;i<n;i++)if(bytes[i])return FALSE;
  return TRUE;
}
static b8 tar_read(FILE* f,u8* bytes,size_t n) {return fread(bytes,1,n,f)==n;}
static b8 tar_padding(FILE* f,u64 size) {
  u8 pad[512];size_t n=(size_t)((512-size%512)%512);
  return tar_read(f,pad,n)&&tar_zero(pad,n);
}
static char* coff_absolute(struct CompilerArena* arena,const char* path) {
#ifdef _WIN32
  DWORD n=GetFullPathNameA(path,0,NULL,NULL);
  if(!n||n>CACHE_MAX_PATH)return NULL;
  char* out=compiler_arena_alloc(arena,n,FALSE);if(!out)return NULL;
  DWORD got=GetFullPathNameA(path,n,out,NULL);if(got<3||got>=n)return NULL;
  if(!((out[0]>='A'&&out[0]<='Z')||(out[0]>='a'&&out[0]<='z'))||out[1]!=':'||(out[2]!='\\'&&out[2]!='/'))return NULL;
  for(char* p=out;*p;p++) {if((unsigned char)*p>=128)return NULL;if(*p=='\\')*p='/';}
  return out;
#else
  // The same archive reader is exercised with real cross-target LLD on Unix.
  char resolved[PATH_MAX];if(!realpath(path,resolved))return NULL;
  size_t n=strlen(resolved)+1;char* out=compiler_arena_alloc(arena,n,FALSE);
  if(out)memcpy(out,resolved,n);
  return out;
#endif
}
static b8 coff_path_equal(const char* a,const char* b) {
#ifdef _WIN32
  return _stricmp(a,b)==0;
#else
  return strcmp(a,b)==0;
#endif
}
static char* coff_tar_path(struct CompilerArena* arena,const char* name) {
  // Reject ambiguous or unsafe archive paths rather than interpreting them.
  size_t n=strlen(name);if(!n||n>CACHE_MAX_PATH-3)return NULL;
  for(const char* p=name;*p;p++)if((unsigned char)*p<32||*p=='\\'||*p==':'||*p=='"')return NULL;
  for(const char* p=name;*p;) {
    const char* slash=strchr(p,'/');size_t len=slash?(size_t)(slash-p):strlen(p);
    if(!len||(len==1&&p[0]=='.')||(len==2&&p[0]=='.'&&p[1]=='.'))return NULL;
    if(!slash)break;
    p=slash+1;if(!*p)return NULL;
  }
  char* path=compiler_arena_alloc(arena,n+3,FALSE);if(!path)return NULL;
#ifdef _WIN32
  if(!((name[0]>='A'&&name[0]<='Z')||(name[0]>='a'&&name[0]<='z'))||name[1]!='/')return NULL;
  // LLD maps C:/foo to C/foo. UNC and non-ASCII paths are outside this
  // ANSI driver mode; never guess their original spelling.
  for(size_t i=0;i<n;i++)if((unsigned char)name[i]>=128)return NULL;
  path[0]=name[0];path[1]=':';memcpy(path+2,name+1,n);
#else
  path[0]='/';memcpy(path+1,name,n+1);
#endif
  return path;
}
static b8 link_capture_coff_archive(const struct LinkCacheRequest* r,struct LinkCache* cache,
                                    struct CompilerArena* arena,const char* staged) {
  FILE* f=link_open_regular(r->dependency_file);
  if(!f){fprintf(stderr,"COFF dependency capture: cannot open reproducer: %s\n",r->dependency_file);return FALSE;}
  const char* failure="archive metadata or input path";
  b8 ok=FALSE,response=FALSE,ended=FALSE,manifest=FALSE;
  struct FileInfo before,after;
  struct LinkCacheDependency* last=NULL;
  size_t entries=0,objects=0,record_bytes=112; b8 runtime=FALSE;
  char* pending=NULL;
  const char* root="link-dependencies/";size_t root_len=strlen(root);
  if(!file_info(f,&before)||before.size>(UINT64_C(16)<<30)||
     !r->object_count||r->object_count>CACHE_MAX_DEPS)goto done;
  char* runtime_path=coff_absolute(arena,r->runtime);if(!runtime_path)goto done;
  const char** workers=compiler_arena_alloc(arena,r->object_count*sizeof(*workers),FALSE);
  u8* seen=compiler_arena_alloc(arena,r->object_count,TRUE);
  if(!workers||!seen)goto done;
  for(size_t i=0;i<r->object_count;i++)if(!(workers[i]=coff_absolute(arena,r->objects[i])))goto done;
  // LLD may append its own embedded-manifest resource after response.txt.
  // It is a deterministic generated input under our private output name.
  size_t staged_len=strlen(staged);
  char* generated=compiler_arena_alloc(arena,staged_len+14,FALSE);if(!generated)goto done;
  memcpy(generated,staged,staged_len);memcpy(generated+staged_len,".manifest.res",14);
#ifdef _WIN32
  char* generated_path=coff_absolute(arena,generated);
#else
  char* generated_path=NULL;
  const char* slash=strrchr(generated,'/');
  if(slash) {
    size_t len=(size_t)(slash-generated);char* parent=compiler_arena_alloc(arena,len+1,FALSE);
    if(!parent)goto done;
    memcpy(parent,generated,len);parent[len]=0;char* absolute=coff_absolute(arena,parent);
    if(absolute) {size_t a=strlen(absolute),b=strlen(slash);generated_path=compiler_arena_alloc(arena,a+b+1,FALSE);
      if(!generated_path)goto done;
      memcpy(generated_path,absolute,a);memcpy(generated_path+a,slash,b+1);
    }
  }
#endif
  if(!generated_path)goto done;
  for(;;) {
    failure="tar header, checksum or terminator";
    u8 h[512];if(!tar_read(f,h,sizeof(h)))goto done;
    if(tar_zero(h,sizeof(h))) {
      if(pending||!tar_read(f,h,sizeof(h))||!tar_zero(h,sizeof(h)))goto done;
      // LLD terminates with two zero blocks; accept only zero trailing padding.
      size_t n;while((n=fread(h,1,sizeof(h),f))!=0)if(!tar_zero(h,n))goto done;
      ended=!ferror(f);break;
    }
    u64 size,sum,actual=0;
    if(++entries>CACHE_MAX_DEPS*2u||memcmp(h+257,"ustar\0" "00",8)||
       !tar_octal(h+124,12,&size)||size>before.size||!tar_octal(h+148,8,&sum))goto done;
    for(size_t i=0;i<sizeof(h);i++)actual+=(i>=148&&i<156)?32:h[i];
    if(actual!=sum||!tar_zero(h+500,12))goto done;
    if(h[156]=='x') {
      failure="PAX path record";
      if(pending||!tar_zero(h+345,155)||size<9||size>CACHE_MAX_PATH+32)goto done;
      char* pax=compiler_arena_alloc(arena,(size_t)size+1,FALSE);if(!pax)goto done;
      if(!tar_read(f,(u8*)pax,(size_t)size)||!tar_padding(f,size)||memchr(pax,0,(size_t)size))goto done;
      pax[size]=0;size_t value=0,i=0;
      while(i<size&&pax[i]>='0'&&pax[i]<='9') {if(value>size/10)goto done;value=value*10+(size_t)(pax[i++]-'0');}
      if(value!=size||i+7>=size||memcmp(pax+i," path=",6)||pax[size-1]!='\n')goto done;
      pax[size-1]=0;pending=pax+i+6;continue;
    }
    if(h[156]&&h[156]!='0')goto done;
    failure="USTAR path or archive root";
    // POSIX USTAR uses prefix[155] + '/' + name[100]. Neither field
    // is required to have a terminator when completely filled.
    char short_name[257];
    size_t prefix_len=0,name_len=0;
    while(prefix_len<155&&h[345+prefix_len])prefix_len++;
    while(name_len<100&&h[name_len])name_len++;
    size_t joined=0;
    if(prefix_len) {
      if(!name_len)goto done;
      memcpy(short_name,h+345,prefix_len);joined=prefix_len;
      short_name[joined++]='/';
    }
    memcpy(short_name+joined,h,name_len);short_name[joined+name_len]=0;
    const char* name=pending?pending:short_name;pending=NULL;
    if(strncmp(name,root,root_len))goto done;
    name+=root_len;
    failure="archive member data or padding";
    struct Sha256 sha;sha_init(&sha);u8 data[16384],digest[32];u64 left=size;
    b8 thin=FALSE;while(left) {
      size_t n=left>sizeof(data)?sizeof(data):(size_t)left;
      if(!tar_read(f,data,n))goto done;
      if(left==size&&n>=8&&!memcmp(data,"!<thin>\n",8))thin=TRUE;
      sha_update(&sha,data,n);left-=n;
    }
    sha_finish(&sha,digest);if(!tar_padding(f,size)||thin)goto done;
    if(!strcmp(name,"response.txt")) {if(response||!size)goto done;response=TRUE;continue;}
    if(!strcmp(name,"version.txt"))continue;
    failure="invalid or unsupported archive member path";
    char* path=coff_tar_path(arena,name);if(!path)goto done;
    if(coff_path_equal(path,generated_path)) {
      if(manifest)goto done;
      manifest=TRUE;continue;
    }
    // Verify the exact bytes consumed by LLD against the current file, even
    // for worker objects. Never retain a staging filename in the record.
    if(!compiler_cache_file_matches(path,digest)) {
      fprintf(stderr,"COFF dependency capture: missing or changed input: %s\n",path);
      failure="input digest mismatch";goto done;
    }
    failure="duplicate or excessive dependency entries";
    b8 worker=FALSE;
    for(size_t i=0;i<r->object_count;i++)if(coff_path_equal(path,workers[i])) {
      if(seen[i])goto done;
      seen[i]=TRUE;objects++;worker=TRUE;break;
    }
    if(worker)continue;
    if(coff_path_equal(path,runtime_path))runtime=TRUE;
    size_t length=strlen(path);if(length+40>CACHE_MAX_BYTES-record_bytes)goto done;
    record_bytes+=length+40;
    struct LinkCacheDependency* d=compiler_arena_alloc(arena,sizeof(*d),TRUE);if(!d)goto done;
    d->path=path;memcpy(d->digest,digest,32);
    if(last)last->next=d;else cache->dependencies=d;last=d;cache->dependency_count++;
  }
  failure="missing response/input or changed reproducer";
  ok=ended&&response&&objects==r->object_count&&runtime&&cache->dependency_count&&
     file_info(f,&after)&&!memcmp(&before,&after,sizeof(before));
done:
  if(!ok)fprintf(stderr,"COFF dependency capture failed: %s\n",failure);
  fclose(f);return ok;
}

// Variable-length automatic record: same 72-byte prefix, then dependency
// count and length-prefixed path/digest pairs, then checksum of all fields.
static b8 link_automatic_hit(const struct LinkCache* cache,const char* output,const char* pdb) {
  struct CompilerArena arena={0};size_t n=0;u8 digest[32];b8 ok=FALSE;
  u8* bytes=read_bounded(cache->entry,&arena,&n);
  if(!bytes||n<112||memcmp(bytes,link_magic,8)||memcmp(bytes+8,cache->key,32))goto done;
  sha_bytes(bytes,n-32,digest);if(memcmp(digest,bytes+n-32,32))goto done;
  struct CacheReader r={bytes+72,n-104};u64 count;
  if(!read_number(&r,&count)||!count||count>CACHE_MAX_DEPS||count>r.left/41)goto done;
  for(u64 i=0;i<count;i++) {
    u64 length;if(!read_number(&r,&length)||!length||length>CACHE_MAX_PATH)goto done;
    const u8* path=take(&r,(size_t)length),*hash=take(&r,32);
    if(!path||!hash||memchr(path,0,(size_t)length))goto done;
    struct CompilerArenaMark mark=compiler_arena_mark(&arena);
    char* name=compiler_arena_alloc(&arena,(size_t)length+1,FALSE);
    if(!name)goto done;
    memcpy(name,path,(size_t)length);name[length]=0;
    b8 matches=compiler_cache_file_matches(name,hash);compiler_arena_rewind(&arena,mark);
    if(!matches)goto done;
  }
  ok=!r.left&&link_output_digest(output,pdb,digest)&&!memcmp(digest,bytes+40,32);
done:
  compiler_arena_dispose(&arena);return ok;
}
// Fixed 104-byte format: magic, request digest, output digest, checksum.
b8 link_cache_hit(const struct LinkCache* cache,const char* output,const char* pdb) {
  if(!cache->entry)return FALSE;
  if(cache->automatic)return link_automatic_hit(cache,output,pdb);
  FILE* f=link_open_regular(cache->entry);if(!f)return FALSE;
  u8 bytes[104],digest[32];
  b8 ok=fread(bytes,1,sizeof(bytes),f)==sizeof(bytes)&&fgetc(f)==EOF&&!ferror(f);
  fclose(f);
  if(!ok||memcmp(bytes,link_magic,8)||memcmp(bytes+8,cache->key,32))return FALSE;
  sha_bytes(bytes,72,digest);
  return !memcmp(digest,bytes+72,32)&&link_output_digest(output,pdb,digest)&&!memcmp(digest,bytes+40,32);
}
b8 link_cache_result(const struct LinkCacheRequest* r,struct LinkCache* cache,
                     struct CompilerArena* arena,const char* staged,const char* staged_pdb,u8 digest[32]) {
  u8 key[32];
  return cache->entry&&link_key(r,arena,key)&&!memcmp(key,cache->key,32)&&
    (!cache->automatic||(r->coff_dependencies?link_capture_coff_archive(r,cache,arena,staged):
      link_capture_dependencies(r,cache,arena,staged)))&&link_output_digest(staged,staged_pdb,digest);
}
b8 link_cache_store(const struct LinkCache* cache,struct CompilerArena* arena,const u8 digest[32]) {
  if(!cache->entry)return FALSE;
  u8 bytes[104];memcpy(bytes,link_magic,8);memcpy(bytes+8,cache->key,32);memcpy(bytes+40,digest,32);
  if(cache->automatic) {
    // Serialize atomically with the output digest; a manifest can never be
    // accidentally paired with a different successful link's record.
    size_t size=112;
    if(!cache->dependency_count||cache->dependency_count>CACHE_MAX_DEPS)return FALSE;
    for(const struct LinkCacheDependency* d=cache->dependencies;d;d=d->next) {
      size_t n=strlen(d->path);
      if(n>CACHE_MAX_PATH||n+40>CACHE_MAX_BYTES-size||!compiler_cache_file_matches(d->path,d->digest))return FALSE;
      size+=n+40;
    }
    struct CompilerArenaMark mark=compiler_arena_mark(arena);
    u8* data=compiler_arena_alloc(arena,size,FALSE);
    if(!data){compiler_arena_rewind(arena,mark);return FALSE;}
    memcpy(data,bytes,72);put_u64(data+72,cache->dependency_count);size_t at=80;
    for(const struct LinkCacheDependency* d=cache->dependencies;d;d=d->next) {
      size_t n=strlen(d->path);put_u64(data+at,n);at+=8;memcpy(data+at,d->path,n);at+=n;
      memcpy(data+at,d->digest,32);at+=32;
    }
    sha_bytes(data,at,data+at);
    char* temp;FILE* f=atomic_begin(cache->entry,arena,&temp);
    b8 ok=f&&atomic_end(f,temp,cache->entry,fwrite(data,1,size,f)==size);
    compiler_arena_rewind(arena,mark);return ok;
  }
  sha_bytes(bytes,72,bytes+72);
  struct CompilerArenaMark mark=compiler_arena_mark(arena);
  char* temp;FILE* f=atomic_begin(cache->entry,arena,&temp);
  b8 ok=f&&atomic_end(f,temp,cache->entry,fwrite(bytes,1,sizeof(bytes),f)==sizeof(bytes));
  compiler_arena_rewind(arena,mark);return ok;
}
