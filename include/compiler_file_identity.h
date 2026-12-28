#pragma once
#include "ultima_base.h"
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

// Equal spellings compare equal even before a file is created. Otherwise
// compare existing file identities, following aliases just as stat does.
static inline b8 compiler_same_file(const char* a, const char* b) {
  if (strcmp(a, b) == 0)
    return TRUE;
#ifdef _WIN32
  HANDLE first = CreateFileA(a, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  HANDLE second = CreateFileA(b, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  BY_HANDLE_FILE_INFORMATION x, y;
  b8 same = first != INVALID_HANDLE_VALUE && second != INVALID_HANDLE_VALUE &&
    GetFileInformationByHandle(first, &x) && GetFileInformationByHandle(second, &y) &&
    x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
    x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
  if (first != INVALID_HANDLE_VALUE)
    CloseHandle(first);
  if (second != INVALID_HANDLE_VALUE)
    CloseHandle(second);
  return same;
#else
  struct stat x, y;
  return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
#endif
}
