#pragma once

#include "compiler_arena.h"
#include "diagnostic.h"

struct Parser;

struct IncludeIdentity;
struct IncludeFrame;

// One zero-initialized traversal per parse_program call. Identity and lexer
// frames belong to metadata; retained filenames and bytes belong to sources.
struct ParserSources {
  struct IncludeIdentity* seen;
  struct IncludeFrame* frames;
};

void parser_sources_begin(struct Parser* p, struct ParserSources* sources);
// The grammar has consumed the include statement and decoded name into
// temporary storage. This call consumes its scratch mark on success or skip.
void parser_sources_enter(struct Parser* p, struct ParserSources* sources,
                          struct SourceSpan span, const char* name,
                          struct CompilerArenaMark mark);
// At EOF, restore the including lexer and token. FALSE means root EOF.
b8 parser_sources_leave(struct Parser* p, struct ParserSources* sources);
