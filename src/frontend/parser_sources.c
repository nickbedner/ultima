#include "parser_sources.h"
#include "parser.h"
#include "compiler_source.h"

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

// Keep the same fatal parse diagnostic and span as the grammar.
static void error(struct Parser* p, const char* msg) {
  diagnostic_error(p->current.span, "Parse error: %s", msg);
  exit(1);
}

struct IncludeIdentity {
#ifdef _WIN32
  DWORD volume, high, low;
#else
  dev_t device;
  ino_t inode;
#endif
  struct IncludeIdentity* next;
};

struct IncludeFrame {
  struct Lexer lexer;
  struct Token token;
  struct IncludeFrame* previous;
};

internal b8 include_identity(FILE* file, struct IncludeIdentity* id) {
#ifdef _WIN32
  BY_HANDLE_FILE_INFORMATION info;
  if (!GetFileInformationByHandle((HANDLE)_get_osfhandle(_fileno(file)), &info) ||
      (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
  id->volume = info.dwVolumeSerialNumber;
  id->high = info.nFileIndexHigh;
  id->low = info.nFileIndexLow;
#else
  struct stat info;
  if (fstat(fileno(file), &info) || !S_ISREG(info.st_mode)) return FALSE;
  id->device = info.st_dev;
  id->inode = info.st_ino;
#endif
  return TRUE;
}

internal b8 include_seen(struct Parser* p, struct IncludeIdentity** seen, FILE* file, struct SourceSpan span) {
  struct IncludeIdentity id;
  if (!include_identity(file, &id)) {
    diagnostic_error(span, "Cannot identify included file");
    exit(1);
  }
  for (struct IncludeIdentity* old = *seen; old; old = old->next) {
#ifdef _WIN32
    if (old->volume == id.volume && old->high == id.high && old->low == id.low) return TRUE;
#else
    if (old->device == id.device && old->inode == id.inode) return TRUE;
#endif
  }
  struct IncludeIdentity* entry = compiler_arena_alloc(&p->metadata, sizeof(*entry), FALSE);
  if (!entry) error(p, "Out of memory tracking included file");
  *entry = id;
  entry->next = *seen;
  *seen = entry;
  return FALSE;
}

internal char* include_path(struct Parser* p, const char* including, const char* name) {
  size_t prefix = 0;
  if (name[0] != '/'
#ifdef _WIN32
      && name[0] != '\\' && !(name[0] && name[1] == ':')
#endif
      ) {
    for (size_t i = 0; including && including[i]; i++)
      if (including[i] == '/'
#ifdef _WIN32
          || including[i] == '\\'
#endif
          ) prefix = i + 1;
  }
  size_t length = strlen(name);
  if (prefix > SIZE_MAX - length - 1) error(p, "Include path too long");
  char* path = compiler_arena_alloc(&p->temporary, prefix + length + 1, FALSE);
  if (!path) error(p, "Out of memory storing include path");
  if (prefix) memcpy(path, including, prefix);
  strcpy(path + prefix, name);
  return path;
}

void parser_sources_enter(struct Parser* p, struct ParserSources* sources,
                          struct SourceSpan span, const char* name,
                          struct CompilerArenaMark mark) {
  char* path = include_path(p, p->lexer.file, name);
  FILE* file = fopen(path, "rb");
  if (!file) {
    diagnostic_error(span, "Cannot open included file: %s", path);
    exit(1);
  }
  if (p->dependency) p->dependency(p->dependency_context, path);
  if (include_seen(p, &sources->seen, file, span)) {
    if (p->snapshot) p->snapshot(p->snapshot_context, path, file, NULL, 0);
    fclose(file);
    compiler_arena_rewind(&p->temporary, mark);
    return;
  }
  char* saved_path = compiler_arena_alloc(&p->sources, strlen(path) + 1, FALSE);
  if (!saved_path) goto read_error;
  strcpy(saved_path, path);
  compiler_arena_rewind(&p->temporary, mark);
  path = saved_path;
  char* source = NULL;
  size_t length;
  enum CompilerSourceResult result = compiler_source_read(file, &p->sources, &source, &length);
  if (result == SOURCE_READ_TOO_LARGE || result == SOURCE_READ_NUL) {
    fclose(file);
    diagnostic_error(span, result == SOURCE_READ_TOO_LARGE
      ? "Included file exceeds maximum byte length for source coordinates: %s"
      : "Included file contains an embedded NUL byte: %s", path);
    exit(1);
  }
  if (result != SOURCE_READ_OK) goto read_error;
  if (p->snapshot) p->snapshot(p->snapshot_context, path, file, source, length);
  fclose(file);
  struct IncludeFrame* frame = compiler_arena_alloc(&p->metadata, sizeof(*frame), FALSE);
  if (!frame) error(p, "Out of memory entering included file");
  *frame = (struct IncludeFrame){p->lexer, p->current, sources->frames};
  sources->frames = frame;
  diagnostic_set_source(path, source);
  init_lexer(&p->lexer, source);
  if (p->header_cache) token_cache_begin(&p->lexer, p->header_cache, (size_t)length, &p->cache_stats, &p->tokens);
  p->current = next_token(&p->lexer);
  return;
read_error:
  fclose(file);
  diagnostic_error(span, "Cannot read included file: %s", path);
  exit(1);
}

void parser_sources_begin(struct Parser* p, struct ParserSources* sources) {
  if (p->input_path) {
    if (p->dependency) p->dependency(p->dependency_context, p->input_path);
    FILE* root = fopen(p->input_path, "rb");
    if (root) {
      include_seen(p, &sources->seen, root, p->current.span);
      if (p->snapshot) p->snapshot(p->snapshot_context, p->input_path, root, NULL, 0);
      fclose(root);
    } else if (p->snapshot) {
      // A failed root identity reopen makes the snapshot ineligible for reuse.
      p->snapshot(p->snapshot_context, p->input_path, NULL, NULL, 0);
    }
    if (p->lexer.file && strcmp(p->lexer.file, p->input_path) != 0) {
      root = fopen(p->lexer.file, "rb");
      if (root) { include_seen(p, &sources->seen, root, p->current.span); fclose(root); }
    }
  }
}

// The caller has already checked for an unterminated conditional in this file.
b8 parser_sources_leave(struct Parser* p, struct ParserSources* sources) {
  if (!sources->frames) return FALSE;
  token_cache_end(&p->lexer);
  struct IncludeFrame* frame = sources->frames;
  p->lexer = frame->lexer;
  p->current = frame->token;
  sources->frames = frame->previous;
  diagnostic_set_source(p->lexer.file, p->lexer.source);
  return TRUE;
}
