// Temporary OS ABI bridge; all graph, allocation and parser policy is in Ultima.
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdint.h>
#include <stddef.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#endif

int32_t boot_host_windows(void) {
#ifdef _WIN32
    return 1;
#else
    return 0;
#endif
}

void *boot_host_open(const uint8_t *path, uint64_t *identity, uintptr_t *length) {
#ifdef _WIN32
    HANDLE h = CreateFileA((const char *)path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { CloseHandle(h); return NULL; }
    uint64_t bytes = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    if (bytes > UINTPTR_MAX) { CloseHandle(h); return NULL; }
    identity[0] = info.dwVolumeSerialNumber;
    identity[1] = info.nFileIndexHigh;
    identity[2] = info.nFileIndexLow;
    *length = (uintptr_t)bytes;
    return h;
#else
    int fd = open((const char *)path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || (uintmax_t)st.st_size > UINTPTR_MAX) {
        close(fd); return NULL;
    }
    identity[0] = (uint64_t)st.st_dev;
    identity[1] = (uint64_t)st.st_ino;
    identity[2] = 0;
    *length = (uintptr_t)st.st_size;
    return (void *)((uintptr_t)fd + 1);
#endif
}

// Read exactly the observed length and verify EOF. No application allocation.
int32_t boot_host_read(void *handle, uint8_t *out, uintptr_t length) {
    uintptr_t pos = 0;
    uint8_t extra;
    for (;;) {
        uintptr_t remaining = length - pos;
        uint8_t *dst = remaining ? out + pos : &extra;
        unsigned chunk = remaining > 1048576 ? 1048576 : (remaining ? (unsigned)remaining : 1);
#ifdef _WIN32
        DWORD got;
        if (!ReadFile((HANDLE)handle, dst, chunk, &got, NULL)) return 0;
#else
        ssize_t got = read((int)((uintptr_t)handle - 1), dst, chunk);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) return 0;
#endif
        if (!remaining) return got == 0;
        if (!got) return 0;
        pos += (uintptr_t)got;
    }
}

int32_t boot_host_close(void *handle) {
#ifdef _WIN32
    return CloseHandle((HANDLE)handle) != 0;
#else
    return close((int)((uintptr_t)handle - 1)) == 0;
#endif
}

// Stage 0 currently requires a parameterless main. The standalone checker
// takes one input path via the environment, copied into bounded caller storage.
#include <stdlib.h>
#include <stdio.h>
uintptr_t boot_host_check_path(uint8_t *out, uintptr_t capacity) {
    const char *path = getenv("ULTIMA_BOOTSTRAP_SOURCE");
    if (!path || !out || capacity < 2) return 0;
    uintptr_t n = 0;
    while (n < capacity && path[n]) ++n;
    if (!n || n == capacity) return 0;
    for (uintptr_t i = 0; i < n; ++i) out[i] = (uint8_t)path[i];
    out[n] = 0;
    return n;
}
void boot_host_print_path(const uint8_t *path, uintptr_t length) {
    if (path && length) fwrite(path, 1, length, stdout);
    fputc('\n', stdout);
}

// IR driver transport only. No compiler logic or application allocation.
int32_t boot_host_write_ir(const uint8_t *text) {
    if (!text || fputs((const char *)text, stdout) == EOF) return 0;
    return fflush(stdout) == 0;
}
void boot_host_compile_diagnostic(uint32_t stage, int32_t detail, uintptr_t occurrence,
                                  uintptr_t node, uint32_t semantic_stage, int32_t semantic_detail,
                                  int32_t cause, const uint8_t *path, uintptr_t line,
                                  uintptr_t column, const uint8_t *diagnostic) {
    fprintf(stderr, "bootstrap compile failed: stage=%u detail=%d occurrence=%llu node=%llu semantic_stage=%u semantic_detail=%d cause=%d\n",
            (unsigned)stage, (int)detail, (unsigned long long)occurrence, (unsigned long long)node,
            (unsigned)semantic_stage, (int)semantic_detail, (int)cause);
    if (path && *path) fprintf(stderr, "%s:%llu:%llu\n", (const char *)path,
                              (unsigned long long)line, (unsigned long long)column);
    if (diagnostic && *diagnostic) fprintf(stderr, "%s\n", (const char *)diagnostic);
}

// Source preview transport only. Escape nonprintable bytes and delimiters
// so an arbitrary source token cannot inject extra diagnostic lines.
void boot_host_diagnostic_node(uint32_t node_kind, uint32_t token_kind,
                               const uint8_t *preview, uintptr_t preview_length,
                               uintptr_t token_length) {
    if (!node_kind) return;
    if (!preview) preview_length = 0;
    if (preview_length > 64) preview_length = 64;
    if (preview_length > token_length) preview_length = token_length;
    fprintf(stderr, "bootstrap source: ast_kind=%u token_kind=%u token=\"",
            (unsigned)node_kind, (unsigned)token_kind);
    for (uintptr_t i = 0; i < preview_length; ++i) {
        unsigned c = preview[i];
        if (c >= 32 && c <= 126 && c != '"' && c != '\\') fputc((int)c, stderr);
        else fprintf(stderr, "\\x%02X", c);
    }
    fputc('"', stderr);
    if (preview_length < token_length) fputs(" (truncated)", stderr);
    fputc('\n', stderr);
}

// Optional native object destination. Absent selects the old IR-only mode;
// present but empty or over capacity is a configuration error.
int32_t boot_host_object_path(uint8_t *out, uintptr_t capacity) {
    const char *path = getenv("ULTIMA_BOOTSTRAP_OBJECT");
    if (!path) return 0;
    if (!out || capacity < 2) return -1;
    uintptr_t n = 0;
    while (n < capacity && path[n]) ++n;
    if (!n || n == capacity) return -1;
    for (uintptr_t i = 0; i <= n; ++i) out[i] = (uint8_t)path[i];
    return 1;
}

// The object is fully emitted before opening the output. Exclusive creation
// avoids truncating an existing object, source file or other caller data.
int32_t boot_host_write_object(const uint8_t *path, const uint8_t *data, uintptr_t length) {
    if (!path || !*path || !data || !length) return 0;
    FILE *file = fopen((const char *)path, "wbx");
    if (!file) return 0;
    int ok = fwrite(data, 1, length, file) == length;
    if (fclose(file) != 0) ok = 0;
    if (!ok) remove((const char *)path);
    return ok;
}
