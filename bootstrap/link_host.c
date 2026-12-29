// OS-only executable publication bridge. Compiler policy and object emission
// stay in Ultima. No shell, application heap allocation, or overwrite fallback.
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>
extern char **environ;
#endif

#define BOOT_LINK_PATH 4096
#define BOOT_LINK_STAGE (BOOT_LINK_PATH + 64)

extern int32_t boot_host_write_object(const uint8_t *, const uint8_t *, uintptr_t);

static int copy_env(const char *name, uint8_t *out, uintptr_t capacity) {
    const char *value = getenv(name);
    if (!value) return 0;
    if (!out || capacity < 2) return -1;
    uintptr_t n = 0;
    while (n < capacity && value[n]) ++n;
    if (!n || n == capacity) return -1;
    memcpy(out, value, n + 1);
    return 1;
}

static int absolute_path(const char *path) {
    if (!path || !*path) return 0;
#ifdef _WIN32
    return (((path[0] >= 'A' && path[0] <= 'Z') ||
             (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':' &&
            (path[2] == '/' || path[2] == '\\')) ||
           (path[0] == '\\' && path[1] == '\\');
#else
    return path[0] == '/';
#endif
}

int32_t boot_host_executable_path(uint8_t *out, uintptr_t capacity) {
    return copy_env("ULTIMA_BOOTSTRAP_EXECUTABLE", out, capacity);
}

// Explicit, absolute file paths only. Dependencies are an optional pair:
// the host archive (includes VM + native initialization) followed by LLVM.
// Empty strings in the returned optional buffers mean ordinary linking.
static int dependency_pair(const char *host, const char *llvm) {
    if (!host || !llvm) return 0;
    if (!*host && !*llvm) return 1;
    return absolute_path(host) && absolute_path(llvm);
}

int32_t boot_host_link_config(uint8_t *linker, uint8_t *runtime,
                              uint8_t *host, uint8_t *llvm, uintptr_t capacity) {
    if (!host || !llvm || capacity < 2) return 0;
    host[0] = llvm[0] = 0;
    int h = copy_env("ULTIMA_BOOTSTRAP_HOST_LIBRARY", host, capacity);
    int l = copy_env("ULTIMA_BOOTSTRAP_LLVM_LIBRARY", llvm, capacity);
    if (h < 0 || l < 0 || h != l) return 0;
    return copy_env("ULTIMA_BOOTSTRAP_LINKER", linker, capacity) == 1 &&
           copy_env("ULTIMA_BOOTSTRAP_RUNTIME", runtime, capacity) == 1 &&
           absolute_path((const char *)linker) && absolute_path((const char *)runtime) &&
           dependency_pair((const char *)host, (const char *)llvm);
}

static int output_absolute(const char *input, char *out, size_t capacity) {
    if (!input || !*input) return 0;
#ifdef _WIN32
    DWORD n = GetFullPathNameA(input, (DWORD)capacity, out, NULL);
    return n > 0 && n < capacity;
#else
    if (absolute_path(input)) {
        size_t n = strlen(input);
        if (n >= capacity) return 0;
        memcpy(out, input, n + 1);
        return 1;
    }
    if (!getcwd(out, capacity)) return 0;
    size_t n = strlen(out);
    int written = snprintf(out + n, capacity - n, "/%s", input);
    return written >= 0 && (size_t)written < capacity - n;
#endif
}

// Create a private staging directory in the final output's parent, on the
// same volume. Fixed leaf names are safe inside the newly created directory.
static int stage_create(const char *output, char *dir, size_t capacity) {
    const char *slash = strrchr(output, '/');
#ifdef _WIN32
    const char *backslash = strrchr(output, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
    if (!slash || !slash[1]) return 0;
    size_t parent = (size_t)(slash - output) + 1;
    if (parent >= capacity) return 0;
    memcpy(dir, output, parent);
#ifdef _WIN32
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        int n = snprintf(dir + parent, capacity - parent, ".ultima-link-%lu-%llu-%u",
                         (unsigned long)GetCurrentProcessId(),
                         (unsigned long long)GetTickCount64(), attempt);
        if (n < 0 || (size_t)n >= capacity - parent) return 0;
        if (CreateDirectoryA(dir, NULL)) return 1;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    return 0;
#else
    const char suffix[] = ".ultima-link-XXXXXX";
    if (sizeof suffix > capacity - parent) return 0;
    memcpy(dir + parent, suffix, sizeof suffix);
    return mkdtemp(dir) != NULL;
#endif
}

static int stage_path(char *out, size_t capacity, const char *dir, const char *leaf) {
    int n = snprintf(out, capacity, "%s/%s", dir, leaf);
    return n >= 0 && (size_t)n < capacity;
}

#ifdef _WIN32
// CreateProcess uses a command line, not argv. Quote each argument using the
// Microsoft CRT rules, doubling backslashes before quotes and the closing
// delimiter. No cmd.exe or shell interpretation is involved.
static int append_char(char **at, size_t *left, char c) {
    if (*left <= 1) return 0;
    *(*at)++ = c;
    --*left;
    **at = 0;
    return 1;
}
static int append_argument(char **at, size_t *left, const char *arg) {
    if (!append_char(at, left, '"')) return 0;
    while (*arg) {
        size_t slashes = 0;
        while (*arg == '\\') { ++slashes; ++arg; }
        size_t count = slashes;
        if (*arg == '"' || !*arg) count *= 2;
        if (*arg == '"') ++count;
        while (count--) if (!append_char(at, left, '\\')) return 0;
        if (*arg && !append_char(at, left, *arg++)) return 0;
    }
    return append_char(at, left, '"');
}
#endif

// Return 1 for success, -3 for process launch/wait failure, -4 for a linker
// failure. The tool's diagnostics are inherited by the calling terminal.
static int run_linker(const char *tool, const char *object, const char *runtime,
                      const char *host, const char *llvm, const char *output) {
    // Link the consumer before its libraries, including the host's LLVM
    // references. Fixed argv construction: no response files or shell flags.
    const char *args[16];
    size_t count = 0;
    args[count++] = tool;
    args[count++] = object;
    args[count++] = runtime;
    if (*host) {
        args[count++] = host;
        args[count++] = llvm;
    }
#ifdef _WIN32
    if (*host) args[count++] = "-lkernel32";
#else
    char llvm_dir[BOOT_LINK_PATH];
    if (*llvm) {
        const char *slash = strrchr(llvm, '/');
        if (!slash) return -3;
        size_t n = (size_t)(slash - llvm);
        if (n == 0) n = 1;
        if (n >= sizeof llvm_dir) return -3;
        memcpy(llvm_dir, llvm, n);
        llvm_dir[n] = 0;
        // Preserve literal spaces/commas in the library directory. On Unix
        // the generated compiler can locate LLVM without a shell variable.
        args[count++] = "-Xlinker";
        args[count++] = "-rpath";
        args[count++] = "-Xlinker";
        args[count++] = llvm_dir;
    }
    args[count++] = "-lm";
#endif
    args[count++] = "-o";
    args[count++] = output;
    args[count] = NULL;
#ifdef _WIN32
    char command[32767] = {0};
    char *at = command;
    size_t left = sizeof command;
    for (size_t i = 0; args[i]; ++i) {
        if (i && !append_char(&at, &left, ' ')) return -3;
        if (!append_argument(&at, &left, args[i])) return -3;
    }
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process = {0};
    startup.cb = sizeof startup;
    if (!CreateProcessA(tool, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) return -3;
    DWORD exit_code = 1;
    int waited = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                 GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (!waited) return -3;
    return exit_code == 0 ? 1 : -4;
#else
    char *argv[16];
    for (size_t i = 0; i <= count; ++i) argv[i] = (char *)args[i];
    pid_t child;
    if (posix_spawn(&child, tool, NULL, NULL, argv, environ) != 0) return -3;
    int status;
    pid_t waited;
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    if (waited != child) return -3;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 1 : -4;
#endif
}

// A successful process exit is not proof that it produced an executable.
// Inspect the staged file itself (not a symlink/reparse target). This is a
// structural check, not an executable format or authenticity validator.
static int staged_output_valid(const char *path) {
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &info)) return 0;
    if (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) return 0;
    return info.nFileSizeHigh != 0 || info.nFileSizeLow != 0;
#else
    struct stat info;
    return lstat(path, &info) == 0 && S_ISREG(info.st_mode) &&
           info.st_size > 0 && (info.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
#endif
}

static int publish(const char *staged, const char *output) {
#ifdef _WIN32
    return MoveFileA(staged, output) != 0;
#else
    // link() is atomic and fails if output already exists (even a symlink).
    return link(staged, output) == 0;
#endif
}

static int remove_if_present(const char *path) {
#ifdef _WIN32
    if (DeleteFileA(path)) return 1;
    return GetLastError() == ERROR_FILE_NOT_FOUND;
#else
    return unlink(path) == 0 || errno == ENOENT;
#endif
}

// Complete native object bytes enter here. The OS bridge stages the object,
// waits for the explicit Clang-compatible driver, and publishes only on success.
// Return codes: 1 success, -1 staging/config, -2 object write, -3 launch/wait,
// -4 linker failure, -5 output publication, -6 invalid staged executable.
// No existing output is replaced.
int32_t boot_host_link_object(const uint8_t *destination, const uint8_t *data,
                              uintptr_t length, const uint8_t *linker, const uint8_t *runtime,
                              const uint8_t *host, const uint8_t *llvm) {
    char output[BOOT_LINK_PATH];
    char dir[BOOT_LINK_STAGE], object[BOOT_LINK_STAGE], executable[BOOT_LINK_STAGE];
    if (!data || !length || !absolute_path((const char *)linker) ||
        !absolute_path((const char *)runtime) ||
        !dependency_pair((const char *)host, (const char *)llvm) ||
        !output_absolute((const char *)destination, output, sizeof output) ||
        !stage_create(output, dir, sizeof dir)) return -1;
#ifdef _WIN32
    const char *object_leaf = "input.obj", *exe_leaf = "program.exe";
#else
    const char *object_leaf = "input.o", *exe_leaf = "program";
#endif
    int result = -1;
    int have_object = stage_path(object, sizeof object, dir, object_leaf);
    int have_executable = stage_path(executable, sizeof executable, dir, exe_leaf);
    if (have_object && have_executable) {
        result = -2;
        if (boot_host_write_object((const uint8_t *)object, data, length)) {
            result = run_linker((const char *)linker, object, (const char *)runtime,
                                (const char *)host, (const char *)llvm, executable);
            if (result == 1) {
                if (!staged_output_valid(executable)) result = -6;
                else if (!publish(executable, output)) result = -5;
            }
        }
    }
    int cleaned = 1;
    if (have_object && !remove_if_present(object)) cleaned = 0;
    if (have_executable && !remove_if_present(executable)) cleaned = 0;
#ifdef _WIN32
    if (!RemoveDirectoryA(dir)) cleaned = 0;
#else
    if (rmdir(dir) != 0) cleaned = 0;
#endif
    if (!cleaned) fprintf(stderr, "bootstrap link warning: staging cleanup failed: %s\n", dir);
    return result;
}
