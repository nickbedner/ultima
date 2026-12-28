#pragma once
#include "ultima_base.h"

struct CompilerArena;

b8 valid_library_name(const char* name);
// Link a single compilation unit, using the existing fatal-on-error policy.
// A non-NULL PDB requires a caller-created staging directory; publication and
// staging cleanup are handled here. All inputs are borrowed from the driver.
void link_executable(const char* clang_path, const char* obj_path,
                     const char* runtime_input, const char* out_exe,
                     const char** inputs, int input_count, struct CompilerArena* arena,
                     b8 debug, const char* pdb, const char* directory, b8 pgo, b8 instrument);
