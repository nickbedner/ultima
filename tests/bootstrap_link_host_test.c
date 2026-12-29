// Regression for publication policy, not native code generation. The test
// executable also acts as a controlled linker child when invoked with -o.
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

extern int32_t boot_host_link_object(const uint8_t *, const uint8_t *, uintptr_t,
                                     const uint8_t *, const uint8_t *, const uint8_t *, const uint8_t *);
#define CAPACITY 4096
#define BYTES(s) ((const uint8_t *)(s))

static int path_join(char *out, const char *dir, const char *leaf) {
    int n = snprintf(out, CAPACITY, "%s/%s", dir, leaf);
    return n > 0 && n < CAPACITY;
}

static int mock_linker(int argc, char **argv) {
    const char *mode = argv[2];
    const char *leaf = strrchr(mode, '/');
    if (!leaf) return 91;
    mode = leaf + 1;
    const char *output = argv[argc - 1];
    if (!strcmp(mode, "missing")) return 0;
    if (!strcmp(mode, "failure")) return 17;
#ifndef _WIN32
    if (!strcmp(mode, "symlink")) return symlink(argv[1], output) == 0 ? 0 : 92;
#endif
    FILE *file = fopen(output, "wb");
    if (!file) return 93;
    int ok = !strcmp(mode, "empty") || fputs("mock-output", file) >= 0;
    if (fclose(file) != 0 || !ok) return 94;
#ifndef _WIN32
    if (chmod(output, !strcmp(mode, "nonexec") ? 0600 : 0700) != 0) return 95;
#endif
    return 0;
}

static int expect_absent(const char *path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return attr == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND;
#else
    struct stat info;
    return lstat(path, &info) != 0;
#endif
}

static int expect_mock(const char *path) {
    char data[32] = {0};
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(data, 1, sizeof data, f);
    int ok = !ferror(f) && n == strlen("mock-output") && !memcmp(data, "mock-output", n);
    return fclose(f) == 0 && ok;
}

static int run_case(const char *tool, const char *dir, const char *mode, const char *output, int expected) {
    char runtime[CAPACITY];
    if (!path_join(runtime, dir, mode)) return 0;
    const uint8_t object[] = {1, 2, 3};
    int result = boot_host_link_object(BYTES(output), object, sizeof object, BYTES(tool), BYTES(runtime), BYTES(""), BYTES(""));
    if (result != expected) {
        fprintf(stderr, "%s: expected %d, got %d\n", mode, expected, result);
        return 0;
    }
    if (expected == 1 || expected == -5) return expect_mock(output);
    return expect_absent(output);
}

int main(int argc, char **argv) {
    if (argc >= 5 && !strcmp(argv[argc - 2], "-o")) return mock_linker(argc, argv);
    if (argc != 3) return 2;
    char dir[CAPACITY], output[CAPACITY];
#ifdef _WIN32
    char leaf[80];
    snprintf(leaf, sizeof leaf, "bootstrap link host %lu-%llu", (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    if (!path_join(dir, argv[2], leaf) || !CreateDirectoryA(dir, NULL)) return 3;
#else
    if (!path_join(dir, argv[2], "bootstrap link host XXXXXX") || !mkdtemp(dir)) return 3;
#endif
    if (!path_join(output, dir, "result.exe")) return 4;
    int ok = run_case(argv[1], dir, "missing", output, -6);
    ok = run_case(argv[1], dir, "empty", output, -6) && ok;
    ok = run_case(argv[1], dir, "failure", output, -4) && ok;
#ifndef _WIN32
    ok = run_case(argv[1], dir, "nonexec", output, -6) && ok;
    ok = run_case(argv[1], dir, "symlink", output, -6) && ok;
#endif
    ok = run_case(argv[1], dir, "good", output, 1) && ok;
    ok = run_case(argv[1], dir, "good", output, -5) && ok;
    if (remove(output) != 0) ok = 0;
#ifdef _WIN32
    if (!RemoveDirectoryA(dir)) ok = 0;
#else
    if (rmdir(dir) != 0) ok = 0;
#endif
    if (!ok) fprintf(stderr, "bootstrap link host regression failed (directory: %s)\n", dir);
    return ok ? 0 : 1;
}
