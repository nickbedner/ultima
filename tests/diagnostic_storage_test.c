#include "diagnostic.h"
#include <stdio.h>
#include <string.h>

// Exercise the public API independently of a parser or semantic context.
int main(void) {
  static char payload[131073];
  const char pattern[] = "a\"\\\n\r\t\001z";
  const int lengths[] = {0, 1, 511, 512, 513, 65536, 131072, 3};
  diagnostic_set_source("root.ult", "abc\nxyz\n");
  diagnostic_set_format(DIAGNOSTIC_FORMAT_JSON);
  for (size_t i = 0; i < sizeof(lengths)/sizeof(lengths[0]); ++i) {
    int n = lengths[i];
    for (int j = 0; j < n; ++j) payload[j] = pattern[j % (sizeof(pattern) - 1)];
    payload[n] = '\0';
    // Includes the exact stack threshold, escapes, and multi-page messages.
    diagnostic_error((struct SourceSpan){2, 2, 100, "header\".hult", "abc\nxyz\n"}, "%s", payload);
    diagnostic_error((struct SourceSpan){1, 1, 1, NULL, NULL}, "after %d %s", n, "ok");
  }
  diagnostic_check_success();
  diagnostic_set_format(DIAGNOSTIC_FORMAT_TEXT);
  diagnostic_error((struct SourceSpan){1, 2, 1, NULL, NULL}, "text %d", 42);
  return 0;
}
