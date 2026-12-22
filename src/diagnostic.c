#include "diagnostic.h"
#include "compiler_arena.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* current_file = "<input>";
static const char* current_source;
static enum DiagnosticFormat current_format = DIAGNOSTIC_FORMAT_TEXT;

void diagnostic_set_format(enum DiagnosticFormat format) {
  current_format = format;
}

void diagnostic_set_source(const char* filename, const char* source) {
  current_file = filename ? filename : "<input>";
  current_source = source;
}

const char* diagnostic_source_file(const char* source) {
  return current_source == source ? current_file : NULL;
}

void diagnostic_set_default_source(const char* source) {
  // parser_init() is also used directly by C unit tests. Do not replace the
  // real filename installed by main() before the first token is lexed.
  if (current_source != source)
    diagnostic_set_source("<input>", source);
}

static void json_string(FILE* out, const char* value) {
  fputc('"', out);
  if (value) {
    for (const unsigned char* p = (const unsigned char*)value; *p; p++) {
      switch (*p) {
        case '"': fputs("\\\"", out); break;
        case '\\': fputs("\\\\", out); break;
        case '\n': fputs("\\n", out); break;
        case '\r': fputs("\\r", out); break;
        case '\t': fputs("\\t", out); break;
        default:
          if (*p < 0x20)
            fprintf(out, "\\u%04x", (unsigned int)*p);
          else
            fputc(*p, out);
          break;
      }
    }
  }
  fputc('"', out);
}

// Match the on-screen caret width: don't let an error span cross the line.
static int highlight_length(struct SourceSpan span) {
  int length = span.length > 0 ? span.length : 1;
  if (!current_source)
    return length;

  const char* start = current_source;
  for (int n = 1; n < span.line; n++) {
    const char* newline = strchr(start, '\n');
    if (!newline)
      return length;
    start = newline + 1;
  }

  const char* end = start;
  while (*end && *end != '\n' && *end != '\r')
    end++;
  int available = (int)(end - start) - (span.column - 1);
  if (available > 0 && length > available)
    length = available;
  return length;
}

static void diagnostic_json(struct SourceSpan span, const char* message) {
  int line = span.line > 0 ? span.line : 1;
  int column = span.column > 0 ? span.column : 1;
  int length = highlight_length((struct SourceSpan){line, column, span.length});

  fputs("{\"version\":1,\"diagnostics\":[{\"file\":", stdout);
  json_string(stdout, current_file);
  fputs(",\"severity\":\"error\",\"message\":", stdout);
  json_string(stdout, message);
  fprintf(stdout,
          ",\"range\":{\"start\":{\"line\":%d,\"column\":%d},"
          "\"end\":{\"line\":%d,\"column\":%d}}}]}\n",
          line, column, line, column + length);
  fflush(stdout);
}

static void diagnostic_emit(struct SourceSpan span, const char* format, va_list args) {
  if (current_format == DIAGNOSTIC_FORMAT_JSON) {
    // Most errors fit in the stack buffer. A long diagnostic gets a local
    // page-backed arena, independent of parser/semantic storage (the error
    // may be emitted before those owners exist or during their cleanup).
    char local[512];
    va_list copy;
    va_copy(copy, args);
    int size = vsnprintf(local, sizeof(local), format, copy);
    va_end(copy);
    if (size < 0) {
      fputs("Ultima: failed to format diagnostic\n", stderr);
      exit(2);
    }
    struct CompilerArena storage = {0};
    const char* message = local;
    if ((size_t)size >= sizeof(local)) {
      char* long_message = compiler_arena_alloc(&storage, (size_t)size + 1, FALSE);
      if (!long_message) {
        fputs("Ultima: out of memory formatting diagnostic\n", stderr);
        exit(2);
      }
      if (vsnprintf(long_message, (size_t)size + 1, format, args) != size) {
        compiler_arena_dispose(&storage);
        fputs("Ultima: failed to format diagnostic\n", stderr);
        exit(2);
      }
      message = long_message;
    }
    diagnostic_json(span, message);
    compiler_arena_dispose(&storage);
    return;
  }

  int line = span.line > 0 ? span.line : 1;
  int column = span.column > 0 ? span.column : 1;
  fprintf(stderr, "%s:%d:%d: error: ", current_file, line, column);
  vfprintf(stderr, format, args);
  fputc('\n', stderr);

  if (!current_source)
    return;

  const char* start = current_source;
  for (int n = 1; n < line; n++) {
    const char* newline = strchr(start, '\n');
    if (!newline)
      return;
    start = newline + 1;
  }

  const char* end = start;
  while (*end && *end != '\n' && *end != '\r')
    end++;
  int line_length = (int)(end - start);
  if (column > line_length + 1)
    column = line_length + 1;

  fprintf(stderr, "%4d | %.*s\n", line, line_length, start);
  fputs("     | ", stderr);
  for (int i = 0; i < column - 1; i++)
    fputc(start[i] == '\t' ? '\t' : ' ', stderr);
  fputc('^', stderr);

  int length = span.length > 0 ? span.length : 1;
  if (length > line_length - column + 1)
    length = line_length - column + 1;
  if (length > 80)
    length = 80;
  for (int i = 1; i < length; i++)
    fputc('~', stderr);
  fputc('\n', stderr);
}

void diagnostic_error_v(struct SourceSpan span, const char* format, va_list args) {
  const char* saved_file = current_file;
  const char* saved_source = current_source;
  if (span.file) diagnostic_set_source(span.file, span.source);
  diagnostic_emit(span, format, args);
  diagnostic_set_source(saved_file, saved_source);
}

void diagnostic_error(struct SourceSpan span, const char* format, ...) {
  va_list args;
  va_start(args, format);
  diagnostic_error_v(span, format, args);
  va_end(args);
}

void diagnostic_check_success(void) {
  if (current_format == DIAGNOSTIC_FORMAT_JSON)
    puts("{\"version\":1,\"diagnostics\":[]}");
  else
    puts("Semantic analysis passed");
}
