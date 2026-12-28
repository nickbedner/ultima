#include "compiler_dependencies.h"
#include "compiler_storage.h"
#include "compiler_file_identity.h"
#include <errno.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

void dependency_add(void* context, const char* path) {
  struct DependencyList* deps = context;
  for (size_t i = 0; i < deps->count; i++) {
    if (strcmp(deps->paths[i], path) == 0)
      return;
  }
  if (deps->count == deps->capacity) {
    if (deps->capacity > SIZE_MAX / 2) {
      fprintf(stderr, "Too many dependencies\n");
      exit(1);
    }
    size_t capacity = deps->capacity ? deps->capacity * 2 : 16;
    char** paths = compiler_storage_alloc(deps->arena, capacity, sizeof(*paths), FALSE);
    if (deps->count)
      memcpy(paths, deps->paths, deps->count * sizeof(*paths));
    deps->paths = paths;
    deps->capacity = capacity;
  }
  char* copy = compiler_storage_alloc(deps->arena, strlen(path) + 1, 1, FALSE);
  strcpy(copy, path);
  deps->paths[deps->count++] = copy;
}

b8 dependency_same_file(const char* a, const char* b) {
  return compiler_same_file(a, b);
}

b8 dependency_validate(const struct DependencyList* deps, const char* path, const char* object) {
  if (path && dependency_same_file(path, object)) {
    fprintf(stderr, "Dependency file must not overwrite object output: %s\n", path);
    return FALSE;
  }
  for (size_t i = 0; i < deps->count; i++) {
    if (path && dependency_same_file(path, deps->paths[i])) {
      fprintf(stderr, "Dependency file must not overwrite source: %s\n", path);
      return FALSE;
    }
    if (dependency_same_file(object, deps->paths[i])) {
      fprintf(stderr, "Object output must not overwrite source: %s\n", object);
      return FALSE;
    }
  }
  return TRUE;
}

internal b8 dependency_path_supported(const char* path) {
  if (!*path || path[strlen(path) - 1] == ' ')
    return FALSE;
  for (size_t i = 0; path[i]; i++) {
    unsigned char c = (unsigned char)path[i];
    if (c < 32 || c == 127 || c == ';' || c == '|' || c == '%' ||
        c == '*' || c == '?' || c == '[' || c == ']' || c == '~' || c == '=')
      return FALSE;
#ifdef _WIN32
    if (c == ':' && !(i == 1 && ((path[0] >= 'A' && path[0] <= 'Z') ||
                                  (path[0] >= 'a' && path[0] <= 'z'))))
      return FALSE;
#else
    if (c == '\\' || c == ':')
      return FALSE;
#endif
  }
  return TRUE;
}

internal b8 dependency_write_path(FILE* out, const char* path) {
  for (; *path; path++) {
    char c = *path;
#ifdef _WIN32
    if (c == '\\')
      c = '/';
#endif
    if ((c == ' ' || c == '#') && fputc('\\', out) == EOF)
      return FALSE;
    if (c == '$' && fputc('$', out) == EOF)
      return FALSE;
    if (fputc(c, out) == EOF)
      return FALSE;
  }
  return TRUE;
}

b8 dependency_validate_paths(const struct DependencyList* deps, const char* object) {
  if (!dependency_path_supported(object)) {
    fprintf(stderr, "Unsupported dependency output path: %s\n", object);
    return FALSE;
  }
  for (size_t i = 0; i < deps->count; i++) {
    if (!dependency_path_supported(deps->paths[i])) {
      fprintf(stderr, "Unsupported dependency source path: %s\n", deps->paths[i]);
      return FALSE;
    }
  }
  return TRUE;
}

b8 dependency_write(const struct DependencyList* deps, const char* path, const char* object) {
  // Recheck after object creation: a previously absent path may alias the output.
  if (!dependency_validate(deps, path, object))
    return FALSE;
  size_t length = strlen(path);
  if (length > SIZE_MAX - 64)
    return FALSE;
  struct CompilerArenaMark mark = compiler_arena_mark(deps->arena);
  char* temp = compiler_storage_alloc(deps->arena, length + 64, 1, FALSE);
#ifdef _WIN32
  unsigned long pid = GetCurrentProcessId();
#else
  unsigned long pid = (unsigned long)getpid();
#endif
  FILE* out = NULL;
  for (unsigned attempt = 0; attempt < 100; attempt++) {
    snprintf(temp, length + 64, "%s.tmp.%lu.%u", path, pid, attempt);
    out = fopen(temp, "wbx");
    if (out || errno != EEXIST)
      break;
  }
  if (!out) {
    fprintf(stderr, "Cannot create dependency file: %s\n", path);
    compiler_arena_rewind(deps->arena, mark);
    return FALSE;
  }
  b8 ok = dependency_write_path(out, object) && fputc(':', out) != EOF;
  for (size_t i = 0; ok && i < deps->count; i++) {
    ok = fputc(' ', out) != EOF && dependency_write_path(out, deps->paths[i]);
  }
  if (ok)
    ok = fputc('\n', out) != EOF;
  if (fclose(out) != 0)
    ok = FALSE;
  if (ok) {
#ifdef _WIN32
    ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    ok = rename(temp, path) == 0;
#endif
  }
  if (!ok) {
    fprintf(stderr, "Cannot write dependency file: %s\n", path);
    remove(temp);
  }
  compiler_arena_rewind(deps->arena, mark);
  return ok;
}
