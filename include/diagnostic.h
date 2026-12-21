#pragma once

#include <stdarg.h>

// 1-based UTF-8 source position. length is a single-line byte width.
struct SourceSpan {
  int line;
  int column;
  int length;
  const char* file;
  const char* source;
};

enum DiagnosticFormat {
  DIAGNOSTIC_FORMAT_TEXT,
  DIAGNOSTIC_FORMAT_JSON
};

// Set the format before parsing. JSON mode writes one complete JSON document
// to stdout (including when parsing exits immediately on its first error).
void diagnostic_set_format(enum DiagnosticFormat format);
void diagnostic_set_source(const char* filename, const char* source);
const char* diagnostic_source_file(const char* source);
void diagnostic_set_default_source(const char* source);
void diagnostic_error(struct SourceSpan span, const char* format, ...);
void diagnostic_error_v(struct SourceSpan span, const char* format, va_list args);
void diagnostic_check_success(void);
