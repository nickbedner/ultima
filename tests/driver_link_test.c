#include "compiler_link.h"
#include "compiler_arena.h"
#include "compiler_process.h"
#include "compiler_windows_args.h"
#include "compiler_pdb.h"
#include <stdio.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "driver link check failed at line %d\n", __LINE__); return 1; } } while (0)

static const char pdb_magic[] = "Microsoft C/C++ MSF 7.00\r\n\032DS\0\0\0";
static const char old_pdb_magic[] = "Microsoft C/C++ MSF 7.00\r\n\032DS\0\0\0old";
static const char* exe_path = "result file.exe";
static const char* pdb_path = "result file.pdb";

static int write_bytes(const char* path, const char* bytes, size_t length) {
  FILE* f = fopen(path, "wb");
  if (!f) return 0;
  int ok = fwrite(bytes, 1, length, f) == length;
  return fclose(f) == 0 && ok;
}

static int has_bytes(const char* path, const char* bytes, size_t length) {
  char buffer[64];
  FILE* f = fopen(path, "rb");
  if (!f) return 0;
  size_t n = fread(buffer, 1, sizeof(buffer), f);
  int ok = !ferror(f) && n == length && !memcmp(buffer, bytes, length);
  return fclose(f) == 0 && ok;
}

static int quoting(void) {
  struct CompilerArena arena = {0};
  CHECK(!strcmp(compiler_quote_windows_argument(&arena, ""), "\"\""));
  CHECK(!strcmp(compiler_quote_windows_argument(&arena, "two words"), "\"two words\""));
  CHECK(!strcmp(compiler_quote_windows_argument(&arena, "a\"b"), "\"a\\\"b\""));
  CHECK(!strcmp(compiler_quote_windows_argument(&arena, "a\\b"), "\"a\\b\""));
  CHECK(!strcmp(compiler_quote_windows_argument(&arena, "a\\"), "\"a\\\\\""));
  CHECK(!strcmp(compiler_quote_windows_argument(&arena, "a\\\"b"), "\"a\\\\\\\"b\""));
  // All three launch paths share this encoding, regardless of clearing policy.
  const char* samples[] = {"", "two words", "a\"b", "a\\b", "a\\", "a\\\"b", "\t spaced ", "\\\\"};
  for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
    const char* expected = compiler_quote_windows_argument(&arena, samples[i]);
    const char* cleared = compiler_windows_quote_argument(&arena, samples[i], TRUE);
    const char* uncleared = compiler_windows_quote_argument(&arena, samples[i], FALSE);
    CHECK(cleared && uncleared && !strcmp(expected, cleared) && !strcmp(expected, uncleared));
  }
  CHECK(valid_library_name("libstdc++-1.2"));
  CHECK(!valid_library_name("") && !valid_library_name("-foo"));
  CHECK(!valid_library_name("a b") && !valid_library_name("a/b") && !valid_library_name("a;b"));
  compiler_arena_dispose(&arena);
  return 0;
}

static int child(int argc, char** argv) {
  CHECK(argc == 6 && !strcmp(argv[2], "two words") && !strcmp(argv[3], ""));
  CHECK(!strcmp(argv[4], "a\\\"b") && !strcmp(argv[5], "trailing\\"));
  return 23;
}

static int process(const char* self) {
  struct CompilerArena arena = {0};
  const char* args[] = {self, "child", "two words", "", "a\\\"b", "trailing\\", NULL};
  CHECK(compiler_process_run(&arena, self, args, 6) == 23);
  CHECK(compiler_process_run(&arena, self, args, 6) == 23);
  compiler_arena_dispose(&arena);
  return 0;
}

// A controlled stand-in for clang: validate every link argument before
// publishing fake executable/PDB contents. No LLVM or shell is required.
static int fake_link(int argc, char** argv) {
  int i = 1;
  CHECK(i < argc && !strcmp(argv[i++], "--no-default-config"));
  CHECK(i < argc && !strcmp(argv[i++], "-fprofile-generate"));
  const char* staged_pdb = NULL;
  if (i < argc && !strcmp(argv[i], "-g")) {
    i++;
    CHECK(i + 5 < argc && !strcmp(argv[i++], "-fuse-ld=lld"));
    CHECK(!strcmp(argv[i++], "-Xlinker") && !strcmp(argv[i++], "/DEBUG:FULL"));
    CHECK(!strcmp(argv[i++], "-Xlinker") && !strncmp(argv[i], "/PDB:", 5));
    staged_pdb = argv[i++] + 5;
    CHECK(i + 1 < argc && !strcmp(argv[i++], "-Xlinker") && !strcmp(argv[i++], "/PDBALTPATH:%_PDB%"));
  }
  CHECK(i + 3 < argc);
  const char* object_name = argv[i];
  for (const char* c = object_name; *c; c++)
    if (*c == '/' || *c == '\\') object_name = c + 1;
  int failure = !strcmp(object_name, "failure object.obj");
  CHECK(failure || !strcmp(object_name, "input object.obj"));
  i++;
  CHECK(!strcmp(argv[i++], "runtime file.obj"));
  CHECK(!strcmp(argv[i++], "extra input.lib") && !strcmp(argv[i++], "-ltest"));
#ifndef _WIN32
  CHECK(i < argc && !strcmp(argv[i++], "-lm"));
#endif
  CHECK(i + 2 == argc && !strcmp(argv[i++], "-o"));
  if (!failure || staged_pdb) {
    CHECK(write_bytes(argv[i], "MZnew", 5));
    if (staged_pdb) CHECK(write_bytes(staged_pdb, pdb_magic, sizeof(pdb_magic) - 1));
  }
  return failure ? 19 : 0;
}

static int run_link(const char* self, int debug, int failure) {
  struct CompilerArena arena = {0};
  const char* obj = failure ? "failure object.obj" : "input object.obj";
  const char* inputs[] = {"extra input.lib", "-ltest"};
  const char* directory = NULL;
  if (debug) {
    CHECK(write_bytes(exe_path, "MZold", 5));
    CHECK(write_bytes(pdb_path, old_pdb_magic, sizeof(old_pdb_magic) - 1));
    directory = compiler_pdb_directory(&arena, exe_path);
    CHECK(directory);
    obj = compiler_pdb_join(&arena, directory, obj);
    CHECK(obj);
  }
  // A file to verify that debug-link cleanup owns the object path.
  CHECK(write_bytes(obj, "object", 6));
  link_executable(self, obj, "runtime file.obj", exe_path, inputs, 2, &arena,
                  debug, debug ? pdb_path : NULL, directory, TRUE, TRUE);
  CHECK(!failure);
  CHECK(has_bytes(exe_path, "MZnew", 5));
  if (debug) {
    CHECK(has_bytes(pdb_path, pdb_magic, sizeof(pdb_magic) - 1));
    CHECK(!has_bytes(obj, "object", 6));
  } else {
    CHECK(has_bytes(obj, "object", 6));
    CHECK(remove(obj) == 0);
  }
  CHECK(remove(exe_path) == 0);
  if (debug) CHECK(remove(pdb_path) == 0);
  compiler_arena_dispose(&arena);
  return 0;
}

int main(int argc, char** argv) {
  CHECK(argc >= 2);
  if (!strcmp(argv[1], "child")) return child(argc, argv);
  if (!strcmp(argv[1], "--no-default-config")) return fake_link(argc, argv);
  CHECK(argc == 2);
  if (!strcmp(argv[1], "quoting")) return quoting();
  if (!strcmp(argv[1], "process")) return process(argv[0]);
  if (!strcmp(argv[1], "link")) return run_link(argv[0], 0, 0);
  if (!strcmp(argv[1], "debug_link")) return run_link(argv[0], 1, 0);
  if (!strcmp(argv[1], "link_failure")) return run_link(argv[0], 0, 1);
  if (!strcmp(argv[1], "debug_failure")) return run_link(argv[0], 1, 1);
  return 1;
}
