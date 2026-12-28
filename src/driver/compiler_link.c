#include "compiler_link.h"
#include "compiler_arena.h"
#include "compiler_process.h"
#include "compiler_pdb.h"
#include "compiler_storage.h"

b8 valid_library_name(const char* name) {
  if (!*name || *name == '-')
    return FALSE;
  for (; *name; name++) {
    char c = *name;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-' ||
          c == '.' || c == '+'))
      return FALSE;
  }
  return TRUE;
}

void link_executable(const char* clang_path, const char* obj_path,
                     const char* runtime_input, const char* out_exe,
                     const char** inputs, int input_count, struct CompilerArena* arena,
                     b8 debug, const char* pdb, const char* directory, b8 pgo, b8 instrument) {
  struct CompilerArenaMark mark = compiler_arena_mark(arena);
  const char* staged_exe = out_exe;
  const char* staged_pdb = NULL;
  const char* backup = NULL;
  const char* pdb_option = NULL;
  if (pdb) {
    if (directory) {
      staged_exe = compiler_pdb_join(arena, directory, "result.exe");
      staged_pdb = compiler_pdb_stage_path(arena, directory, pdb);
      backup = compiler_pdb_join(arena, directory, "previous-pdb.backup");
      if (staged_pdb)
        pdb_option = compiler_pdb_option(arena, staged_pdb);
    }
    if (!directory || !staged_exe || !staged_pdb || !backup || !pdb_option) {
      if (directory) {
        remove(obj_path);
        compiler_pdb_cleanup(directory, staged_exe == out_exe ? NULL : staged_exe, staged_pdb);
      }
      fprintf(stderr, "Cannot stage debug link\n");
      exit(1);
    }
  }
  const char** args = compiler_storage_alloc(arena, (size_t)input_count + 18, sizeof(*args), TRUE);
  int count = 0;
  args[count++] = clang_path;
  if (pgo)
    args[count++] = "--no-default-config";
  if (instrument)
    args[count++] = "-fprofile-generate";
  if (debug)
    args[count++] = "-g";
  if (pdb) {
    args[count++] = "-fuse-ld=lld";
    args[count++] = "-Xlinker";
    args[count++] = "/DEBUG:FULL";
    args[count++] = "-Xlinker";
    args[count++] = pdb_option;
    args[count++] = "-Xlinker";
    args[count++] = "/PDBALTPATH:%_PDB%";
  }
  args[count++] = obj_path;
  args[count++] = runtime_input;
  for (int i = 0; i < input_count; i++) {
    args[count++] = inputs[i];
  }
#ifndef _WIN32
  // Precise runtime math and LLVM FMA fallbacks require the system math library.
  args[count++] = "-lm";
#endif
  args[count++] = "-o";
  args[count++] = staged_exe;
  printf("Link:");
  for (int i = 0; i < count; i++) {
    printf(" [%s]", args[i]);
  }
  printf("\n");
  fflush(stdout);
  intptr_t rc = compiler_process_run(arena, clang_path, args, count);
  if (pdb) {
    if (rc == 0 && !compiler_pdb_publish(staged_exe, staged_pdb, out_exe, pdb, backup)) {
      fprintf(stderr, "Cannot publish executable and PDB: %s\n", out_exe);
      rc = 1;
    }
    remove(obj_path);
    compiler_pdb_cleanup(directory, staged_exe, staged_pdb);
  }
  compiler_arena_rewind(arena, mark);
  if (rc != 0) {
    fprintf(stderr, "link failed (code=%d)\n", (int)rc);
    exit(1);
  }
}

