#pragma once
#include "ultima_base.h"

struct CompilerArena;

// Windows debug links stage both files on the destination filesystem. The
// helpers are also usable by host-independent publication tests.
char* compiler_pdb_path(struct CompilerArena* arena, const char* executable);
char* compiler_pdb_stage_path(struct CompilerArena* arena, const char* directory, const char* final_pdb);
char* compiler_pdb_option(struct CompilerArena* arena, const char* path);
char* compiler_pdb_directory(struct CompilerArena* arena, const char* executable);
char* compiler_pdb_join(struct CompilerArena* arena, const char* directory, const char* name);
b8 compiler_pdb_safe(const char* path, b8 allow_missing);
b8 compiler_pdb_executable_safe(const char* path, b8 allow_missing);
// Publish the PDB first, then the executable; restore the previous PDB on
// executable replacement failure. A failed rollback retains the backup.
b8 compiler_pdb_publish(const char* staged_exe, const char* staged_pdb,
                         const char* executable, const char* pdb, const char* backup);
void compiler_pdb_cleanup(const char* directory, const char* executable, const char* pdb);
