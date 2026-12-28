# Ultima IDE protocol v1 (proposed compiler contract)

This is an experimental interface for the core compiler agent, not a claim
that the compiler in the current repository implements it. Do not add an
independent semantic parser to satisfy it: reuse the frontend's binding and
type analysis. Neither command should emit objects, link, execute target
programs or run external build tools. Compile-time evaluation should be
bounded; if a result is incomplete, return `status: "unavailable"`.

## Discovery

`Ultima --ide-capabilities=json` reads no input. On success, stdout contains
exactly one UTF-8 JSON object (no banner or token dump):

```json
{"protocol":"ultima.ide","version":1,"positionEncoding":"utf-16","overlays":true,"methods":["hover","definition"]}
```

Advertise only implemented methods. `overlays: true` means all supplied
snapshots override the corresponding disk source, including transitive
includes. If that is not implemented, do not advertise it. Diagnostics and
existing CLI behavior are unchanged.

## Query

`Ultima --ide-query=json` reads one UTF-8 JSON object from stdin until EOF.
There are no file arguments. Example (one of the open files):

```json
{"protocol":"ultima.ide","version":1,"id":1,"method":"hover","uri":"file:///project/main.ult","position":{"line":1,"character":19},"documents":[{"uri":"file:///project/main.ult","version":5,"text":"i32 f();\ni32 main(){ return f(); }"}]}
```

All positions are zero-based UTF-16 code units, and ranges are half-open.
Convert compiler byte offsets against the exact source used for analysis.
URIs are canonical local file URIs, including percent encoding. Use the
root URI for relative includes; cwd is not the source root. `documents`
contains the root and all open local Ultima files, with current versions and
unsaved text. Never write snapshots back to source files. Read closed
headers normally, and resolve overlay paths using the frontend's file
identity rules. Do not ignore an overlay when its file is included through
a relative alias or a symlink. If the compiler cannot establish consistency,
return unavailable, not an approximate answer. Other project translation
units and custom build flags are not provided in v1; return unavailable
when they are needed to answer correctly.

Successful response (echo `id`, `protocol`, `version`):

```json
{"protocol":"ultima.ide","version":1,"id":1,"status":"ok","result":{"text":"i32 f()","range":{"start":{"line":1,"character":19},"end":{"line":1,"character":20}}}}
```

`hover.result` is a plain-text description and optional range in the root
snapshot. `definition.result` is an array of `{ "uri": "file:///...", "range": {"start": {"line":0,"character":4},"end":{"line":0,"character":5}} }`
locations. Return only local `.ult`/`.hult` source locations. Multiple
locations are allowed for genuine ambiguity. `result: null` means a
complete semantic answer of no symbol, not a failed analysis. If analysis
is incomplete, unsupported, or blocked by errors, use:

```json
{"protocol":"ultima.ide","version":1,"id":1,"status":"unavailable","result":null}
```

Exit 0 for protocol responses; stderr is optional diagnostic logging. Other
exit codes, malformed output or incompatible versions cause editor fallback.
The adapter limits requests to 2 MiB, 128 open documents, output to 256 KiB,
hover to 16,384 characters, definitions to 64 locations, and each subprocess
(including discovery) to 1.2 seconds. The compiler should enforce its own
limits as well. Do not advertise support until frontend overlay and position
tests pass. Persistent compiler analysis and build configuration require a later protocol
revision or extension. Optional reference and rename methods are specified below.

## Optional v1 methods (extension 0.23 and newer)

The original v1 hover/definition contract is unchanged. The following methods
are individually opt-in through `methods`: `completion`, `signatureHelp`, and
`semanticTokens/full`. Older editors ignore methods they do not know. Do not
advertise them until tested with partial/incomplete editor source. In particular,
do not return an empty successful result just because the parser failed.

Completion and signature queries use the same positional request as hover.
`semanticTokens/full` uses the same overlay envelope but omits `position`;
it covers the root document only. There is no request for a token delta.

### Completion

`result` is an array (up to 512) of the following plain-text subset of LSP
CompletionItem, with an explicit same-line edit containing the request cursor:

```json
[{"label":"position","kind":5,"detail":"Position position","sortText":"000001","textEdit":{"range":{"start":{"line":1,"character":7},"end":{"line":1,"character":10}},"newText":"position"}}]
```

`kind` is the standard one-based LSP CompletionItemKind (1..25, except 15
Snippet). `detail` (4096 chars) and `sortText` (512 chars) are optional;
`label` (512 chars) and `newText` (4096 chars) are nonempty single-line strings.
No snippets, extra edits, commands or documentation markup. Return an empty
array for a complete result with no candidates, or unavailable for incomplete
analysis. An invalid item rejects the entire result, not just that item.

### Signature help

```json
{"signatures":[{"label":"i32 f(i32 x)","parameters":[{"label":[6,11],"documentation":"Input value"}],"activeParameter":0}],"activeSignature":0,"activeParameter":0}
```

Return at most 32 signatures and 128 parameters per signature. Labels are
nonempty, single-line strings (8192 characters max for signatures, 4096 for
parameter labels), or parameter label pairs `[start,end]` in UTF-16 units
relative to the signature label. String parameter labels must occur in the
signature label. Optional documentation is plain text (8192 characters max).
Active indices are zero-based; use 0 if a signature has no parameters. Null
means no active signature. Return unavailable for unresolved call analysis.

### Semantic tokens

Advertise `semanticTokens/full` only with this exact additional capability:

```json
{"semanticTokensLegend":{"tokenTypes":["type","struct","enum","function","method","parameter","variable","property","enumMember","decorator"],"tokenModifiers":["declaration","readonly","defaultLibrary"]}}
```

`result` is `{ "data": [0,0,3,0,4,0,4,1,3,1] }` (for `i32 f();`). Each
five-integer tuple is `[deltaLine,deltaStart,length,tokenType,modifierBits]`
using the LSP relative UTF-16 encoding, zero-based type indices and a modifier
bitset (1 declaration, 2 readonly, 4 defaultLibrary). Tokens must be sorted,
non-overlapping, single-line, positive length and inside the root snapshot.
At most 50,000 tokens, subject to the existing 256 KiB output cap. Null or an
empty data array means no tokens after complete analysis. If the compiler cannot
supply a complete supported result within these bounds, return unavailable.
A missing or mismatched legend disables only this method, not the others.

All new methods retain the v1 request/process limits. Responses are validated
against the exact submitted snapshots before editor conversion. No partial
results, extra side-effectful editor actions, or Markdown are used.

## Optional v1 references and refactoring (extension 0.24 and newer)

Advertise `references`, `documentHighlight`, and/or the pair `prepareRename`
and `rename`. Both rename methods must be advertised together. All use the
positional overlay request. `references` additionally receives
`context: { "includeDeclaration": true }`; honor this flag. Return up to 2048
local source locations in the same format as definition. Closed-file locations
are allowed; offsets must refer to current on-disk source. The reference search
scope is the analyzed root and its includes and supplied overlays, not an implied
complete workspace index. If requested analysis is incomplete, return unavailable.

`documentHighlight` returns up to 2048 sorted, nonoverlapping identifier ranges
in the root, with `kind` 1 (text), 2 (read), or 3 (write). Both read-only methods
may return an empty array or null when analysis is complete and no symbol exists.

`prepareRename` returns `{ "range": <identifier range>, "placeholder": "name" }`
for a renamable identifier at the cursor. `rename` adds `newName` (ASCII identifier,
maximum 128 characters, nonreserved) and returns the following restricted LSP
WorkspaceEdit shape:

```json
{"documentChanges":[{"textDocument":{"uri":"file:///project/main.ult","version":5},"edits":[{"range":{"start":{"line":0,"character":4},"end":{"line":0,"character":5}},"newText":"renamed"}]}]}
```

The compiler must prove the binding identity of **every** edit, include every
required declaration and reference (not strings/comments), reject name capture,
collisions and ambiguous or incomplete analysis, and refuse changes to external
ABI names if not safe. In particular, v1 lacks a complete project build graph;
return unavailable whenever closed translation units, configuration, generated
source, or missing overlays could contain required edits. Every affected file
must be an open local overlay with its exact version; if any required file is
closed, return unavailable. At most 64 distinct documents and 2048 total edits;
per-file ranges sorted ascending and nonoverlapping, exact whole identifiers of
the same old spelling, replacement equal to `newName`, and one edit containing
the original cursor in the root. No file operations, unversioned edits, annotations,
or partial rename plans. Null or unavailable refuses the rename. A negotiated
native rename failure does not fall back to heuristic edits. The VS Code client
revalidates all versions and spans immediately before constructing a WorkspaceEdit;
cross-file changes must remain in the root's trusted workspace folder, including
real paths. The public VS Code WorkspaceEdit API does not expose LSP versioned
text edits; the client cannot guarantee version checks after returning the edit.

## Optional persistent transport (extension 0.25 and newer)

The v1 request and response schemas above are unchanged. Add the capability
`"sessionTransport":"ndjson-v1"` only if the compiler implements the following
transport as well as the existing one-shot CLI. Older clients ignore this field.

`Ultima --ide-session=json` reads newline-delimited UTF-8 JSON objects from
stdin and writes exactly one newline-terminated response object per request to
stdout, echoing its id. No banners, notifications, unsolicited replies or pretty
printed JSON. The byte limits are 2 MiB per request and 256 KiB per response
(excluding the terminating LF). The editor may have two outstanding requests;
processing them serially is valid. EOF should terminate the worker. Each request
is independently complete: it contains the full current overlay set, not a delta.
It may refer to a different root and omit documents that have since closed.
Never assume a missing overlay still exists; revert to current disk source.

Retain frontend caches only when their validity can be established against the
new full snapshot, root, build context and current disk dependencies. Versions
alone are insufficient: reopened documents may reuse version numbers. Check
source identity/content, transitive include dependencies (including resolution
changes, newly created and deleted files), and any relevant compiler settings.
Do not reuse semantic results if the frontend cannot prove consistency. Bound
all retained source/AST/semantic caches and release obsolete state; the worker
must not create outputs, execute target programs or persist overlay contents.
Return unavailable for incomplete analysis as in one-shot mode.

The editor retains at most one worker, keyed by compiler identity and the root
workspace folder (or the source directory for loose files). The usual full v1
open-overlay scope is unchanged. Each request has a 1.2-second deadline; a
transport failure kills the worker and permits a fresh one-shot query with the
same snapshot (up to another 1.2 seconds) if still current. The session is
cooled down for 30 seconds after transport failure. Cancellation kills the
worker and rejects all pending requests; independent still-current requests
may retry via one-shot mode. After 30 seconds of inactivity the worker is
terminated; reset, compiler/workspace switch and extension disposal also stop
it. There is no graceful-shutdown message or cancellation notification. The
compiler must tolerate abrupt process termination and must not spawn detached
children. No heuristic rename is substituted for a negotiated native failure.


## Optional acknowledged overlay deltas (extension 0.26 and newer)

Advertise `"sessionOverlays":"delta-v1"` alongside `sessionTransport: ndjson-v1`
only when the following stateful extension is implemented. Clients without
this capability continue sending independent full v1 requests. The one-shot
CLI is unchanged and does not share or mutate worker overlays.

A full session request includes the existing `documents` array and
`"overlay":{"base":null,"revision":<request id>}`. Atomically replace the
entire previous overlay set (including removals). An incremental request
omits `documents` and instead carries, for example:

```json
{"protocol":"ultima.ide","version":1,"id":18,"method":"hover","uri":"file:///project/main.ult","position":{"line":0,"character":4},"overlay":{"base":17,"revision":18,"changed":[{"uri":"file:///project/main.ult","version":6,"previousVersion":5,"splice":{"start":4,"end":5,"text":"g"}}],"removed":["file:///project/old.hult"]}}
```

`base` must equal the last acknowledged revision on this process, not a
file version. Revisions are request IDs, strictly increasing but not
necessarily consecutive. `changed` holds either a complete `{uri,version,text}`
replacement (including new files) or `{uri,version,previousVersion,splice}`
for a previously present file. A splice replaces the half-open interval
`[start,end)` of the old document, in absolute UTF-16 code units, not UTF-8
bytes or line/column positions. Validate boundaries, avoid splitting surrogate
pairs, and require the exact previous version. Document versions may decrease
or be reused after reopening: content, not version alone, defines identity.
`removed` lists closed overlays, reverting them to current disk source.
Unlisted overlays retain their exact previous contents. Empty changed/removed
arrays are valid. Reject duplicate URIs, conflicting changes/removals, unknown
removals, invalid offsets or missing root. Apply atomically only after validating
all edits and the resulting full snapshot against the v1 limits (128 overlays,
2 MiB full request). Use the same semantic result schema as before.

Add `"overlayRevision":<request id>` to every response acknowledging a
successfully applied overlay, including a semantic `unavailable` result.
If synchronization cannot be established, return unavailable with no such
acknowledgement; the client discards the worker. Never acknowledge a partial
or invalid update. The client keeps at most one acknowledged snapshot and one
stateful request in flight; concurrent queries use a separate one-shot process.
Full replacement is permitted on any request, including when a delta would be
larger. Cancellation, timeout, invalid acknowledgement and crashes discard the
worker; if still current, retry with the complete one-shot v1 snapshot, then
resume with a fresh full session snapshot after cooldown. An idle worker may
be discarded at any time.

### Dependency-aware invalidation requirements

Overlay acknowledgement attests to source synchronization, not to semantic
cache validity. Track dependencies of parsed files and analyzed translation
units, including transitive includes, overlay additions/removals, file identity,
include resolution and compiler configuration. A changed overlay invalidates
its own cached parse and all dependent semantic results; a removed overlay
requires checking the current disk replacement. A version-only change with
identical content may reuse analysis but must preserve the new edit version.
Revalidate closed-file contents and include resolution against the filesystem
on every query, including empty deltas, newly created or removed headers and
symlink changes. If dependency completeness or consistency cannot be proven,
recompute or return unavailable. Do not rely on editor file watchers as the
sole validity check. Bound retained overlay and frontend caches and discard
obsolete state when the worker exits. The extension does not implement this
compiler frontend logic; it is a requirement for the core compiler agent.

## Optional diagnostics method (0.27.0 editor)

Advertise `diagnostics` only when root diagnostics use the same semantic
frontend and exact overlay semantics described above. Like semantic tokens,
this method has no `position`. Return `status: ok` even when the analyzed
source has errors; use `result: []` for a complete clean result. A null
result or unavailable response triggers the legacy `--check` fallback.
Root diagnostics only: never silently discard diagnostics from included
files; if a root diagnostic cannot faithfully describe the included error
with an overlay related location, return unavailable. Other open files
are checked separately. Related locations must refer to supplied overlays
(not closed files); omit optional related locations that cannot be validated
without losing essential diagnostic context. Use plain text only.

Example result (all ranges are zero-based, half-open UTF-16):

```json
[{"range":{"start":{"line":0,"character":4},"end":{"line":0,"character":5}},"severity":"warning","message":"Example warning","code":"U1001","relatedInformation":[],"fixes":[{"title":"Replace identifier","edits":[{"range":{"start":{"line":0,"character":4},"end":{"line":0,"character":5}},"newText":"value"}]}]}]
```

`severity` is error, warning, information or hint. `code` is an optional
plain string (128 units). Optional `tags` is an array of distinct strings from
`unnecessary` and `deprecated` (maximum two). Emit `unnecessary` for dead code,
unused declarations or unused includes only when established by the compiler
for this translation unit and dependency state; do not infer from spelling or
workspace reference counts. Tags affect presentation only, not severity or
removal. An unused include removal must be a separately proven-safe `fixes`
entry, revalidated before application. Older clients ignore tags. `relatedInformation` is an optional array of
`{uri, range, message}` (16 per diagnostic). `fixes` is optional (8 per
diagnostic), with only `title` and `edits`; each edit contains only `range`
and `newText`. Edits are ordered by original source offset, non-overlapping,
with no shared starts, and may not split surrogate pairs. All edits target
the requested document; no resource operations, other files, commands,
snippets or additional workspace edits. Advertise only fixes proven correct
for the exact source and dependency state. The editor limits a response to
256 diagnostics and 256 total edits, 32 edits per fix, 8192 units per edit
or message, 4096 per related message and 256 per fix title, in addition to
existing transport limits. Invalid results fall back as a whole. Fixes are
requeried on invocation, compared to the original diagnostic and refused
if overlays, compiler configuration or the active document change.
Closed dependency validity must be checked on every diagnostic query,
including the fresh query before applying fixes.

## Optional inlayHint method (0.28.0 editor)

Advertise `inlayHint` only when the frontend can produce semantic inlay hints
against the exact supplied overlays and validated closed dependencies. This
method omits `position` and adds `range`, a zero-based UTF-16 range in the root
source. Hint insertion positions must lie within that range, including its
end insertion point; neither endpoint nor hint may be outside the source.
Use the existing query envelope, one-shot and optional session transports.
The compiler should omit obvious, redundant or ambiguous hints; type labels
are for inferred types and parameter labels for actual bound arguments.

Example query fields (in addition to the usual envelope and overlays):

```json
{"method":"inlayHint","range":{"start":{"line":0,"character":0},"end":{"line":4,"character":0}}}
```

Example result:

```json
[{"position":{"line":1,"character":8},"kind":"type","label":": i32","paddingLeft":true},{"position":{"line":2,"character":10},"kind":"parameter","label":"count:","paddingRight":true,"tooltip":"Parameter count"}]
```

Return `status: ok` with `result: []` for no hints; null or unavailable does
not provide hints. At most 512 hints, sorted by insertion position, with at
most one of each kind per position. `kind` is `type` or `parameter`; `label`
is nonempty plain single-line text (256 UTF-16 units), `tooltip` is optional
plain single-line text (1024 units). Padding flags are optional booleans,
default false. No structured label parts, commands, links, edits, Markdown,
control or bidirectional formatting characters. Never split surrogate pairs.
Invalid replies are discarded as a whole. The extension does not guess hints
when this method is unavailable; all other syntax-based providers are unchanged.

## Optional call and type hierarchy methods (0.29.0 editor)

Advertise `prepareCallHierarchy` and/or `prepareTypeHierarchy` when the
frontend can bind the cursor to concrete declarations. Advertise each
expansion method independently, together with its corresponding prepare
method. The expansion methods are `callHierarchy/incomingCalls`,
`callHierarchy/outgoingCalls`, `typeHierarchy/supertypes` and
`typeHierarchy/subtypes`. Prepare uses the ordinary positional query.
Expansion omits `position` and adds `item` (the full validated node described
below). The root `uri` remains the original translation unit, even when
expanding a declaration in a different file. All methods use the ordinary
snapshot envelope and optional persistent/delta transports. Rebind the node
from its URI and selection range on every expansion; never rely on stale
compiler pointers or opaque IDs. Return unavailable if identity, dependency
validity or graph completeness cannot be established.

A node has only `uri`, `name`, `kind`, optional `detail`, `range` and
`selectionRange`. The name must match the full source identifier at
`selectionRange`. `range` encloses the entire declaration or definition;
`selectionRange` is nonempty and contained within it. Both ranges use the
existing half-open UTF-16 convention and may not split a surrogate pair.
Use one-based LSP SymbolKind: Method (6) or Function (12) for calls; Struct
(23, including unions), Enum (10) or Class (5, used only as the editor icon
for named aliases/typedefs) for types. Detail is optional single-line plain
text (2048 units), e.g. a qualified signature. No commands, arbitrary data,
markup or resource operations. Every node must refer to a supplied open
overlay; the editor rejects closed-file locations instead of accepting
unvalidated ranges. If a complete answer needs closed files, return
unavailable rather than silently filtering the graph.

Example prepare result:

```json
[{"uri":"file:///project/main.ult","name":"tick","kind":12,"detail":"void tick()","range":{"start":{"line":0,"character":0},"end":{"line":2,"character":1}},"selectionRange":{"start":{"line":0,"character":5},"end":{"line":0,"character":9}}}]
```

For incoming calls, return an array of `{from: node, fromRanges: [range]}`;
for outgoing calls return `{to: node, fromRanges: [range]}`. In both cases
ranges describe actual call sites **in the caller** (incoming: `from`;
outgoing: request `item`), sorted by offset and non-overlapping, enclosed by
that caller's range. Group multiple call sites for a target in one edge.
Recursion is valid; unresolved indirect calls must not be represented as
certain direct edges. Return unavailable for incomplete graphs. v1 is scoped
to the original translation unit and its resolved includes, not a promise
of project-wide call graph completeness.

For type hierarchy, return arrays of nodes for direct named alias/typedef
relationships: supertypes are the explicitly named underlying declarations;
subtypes are declarations explicitly derived via alias/typedef in the
opposite direction. This is navigation over declaration relationships, not
class inheritance or a statement that an alias introduces a distinct type.
Do not infer edges from fields, pointers, arrays, layout compatibility or
structural similarity. Anonymous/builtin underlying types without source
declarations have no node. Never return a self-edge.

All methods allow `result: []` or null for a complete empty answer. Limits:
128 distinct nodes/edges per result, 128 call sites per edge and 512 total
call sites, in addition to the normal transport limits. Invalid results are
rejected as a whole. The editor invalidates hierarchy views on open overlay,
configuration or session changes; reopen the view to query the new snapshot.

## Optional codeLens method (0.30.0 editor)

Advertise `codeLens` when semantic analysis can enumerate reference locations
and/or distinct caller declarations in the root translation unit's open source
snapshots. The request is document-scoped with no `position` or `range` field;
all standard envelope, overlay, cancellation and session rules still apply.
Return `status: "unavailable"` when analysis cannot produce reliable results;
`[]` means no lenses. Return neither fabricated zero counts nor truncated lists.

Example result (ranges are zero-based UTF-16, end exclusive):

```json
[
  {"range":{"start":{"line":0,"character":4},"end":{"line":0,"character":8}},"kind":"references","locations":[{"uri":"file:///project/main.ult","range":{"start":{"line":2,"character":2},"end":{"line":2,"character":6}}}]}
]
```

Each lens anchors one entire declaration identifier in the root document;
`kind` is `references` (bound references with the same identifier spelling,
excluding this declaration) or `callers` (distinct direct caller declaration
identifiers, including self for recursion). Emit at most one lens per kind and
anchor. Targets must be distinct, canonical file URIs from the supplied open
snapshots, with ranges covering entire identifiers. The compiler is responsible
for proving semantic bindings, declaration identity, and completeness within
that scope. No closed-file locations, commands, titles, count fields, or edits
are accepted. A complete zero count is an empty `locations` array. The editor
computes counts from locations and explicitly labels the open-file scope.

Limits: 512 lenses, 512 locations per lens, 2048 locations overall. Oversize or
malformed responses are rejected wholesale; omit the capability if unsupported.
The editor requeries on click before opening Peek Locations. Existing clients
ignore the new optional method; no protocol version bump is necessary.

## Core compiler integration handoff (editor 0.61.0)

This is the **editor-side v1 proposal**, not an implementation in
`src/main.c` or a requirement to implement all optional methods in one change.
The supplied compiler snapshot has `--check --diagnostic-format=json`,
`--source-path`, native object emission and `--depfile`, but no `--ide-*`
entry points. A newer compiler checkout must be checked independently.
The existing syntax-based LSP is the default until native integration is
verified; keep `ultima.intellisense.compilerQueries` opt-in.

### Implementation and acceptance order

1. Preserve existing compiler and UltimaBuild CLI compatibility. Run the
   repository's existing native JSON diagnostic tests. Do not change the
   legacy diagnostic format to the IDE format: the former reports one-based
   UTF-8 byte columns; v1 IDE positions are zero-based UTF-16 code units.
2. Implement overlay-aware frontend entry points and the two initial
   one-shot methods (`hover`, `definition`). Resolve a transitive include
   against the supplied overlay even when its file path is a relative alias.
   Test Unicode, CRLF, incomplete code, reused document versions, closed
   headers, and file identity. Reuse the core parser and semantic analyzer;
   do not introduce a separate compiler-side heuristic implementation.
3. Add optional methods individually, with native correctness tests before
   advertising each capability. In particular, return unavailable for
   incomplete analysis, do not claim whole-workspace rename completeness
   without a build graph, and do not execute target programs or external
   build tools from editor queries. Keep all v1 request/output limits and
   the 1.2-second per-process/request editor deadline in mind. A compiler
   must retain its own resource limits rather than trust the client.
4. Add persistent NDJSON and acknowledged overlay deltas only after the
   corresponding one-shot queries are correct. Cache dependency validity,
   not just document versions. Revalidate closed headers and changes in
   include resolution. Preserve frontend ownership and bounded memory;
   do not retain AST or semantic pointers into released source arenas.
5. Native compiler distribution is a separate gate (README, Compiler release
   contract). Test each published OS/architecture on an actual target host.
   A release must work after relocation away from the build machine and
   from an unrelated project working directory. The supplied snapshot uses
   build-time `ULTIMA_RUNTIME_PATH`, `ULTIMA_RUNTIME_OBJECT_PATH` and toolchain
   paths: ensure these resolve correctly in the installed bundle or through
   supported external tool/SDK discovery. Include both Ultima and UltimaBuild,
   runtime/standard-library files, required redistributable dependencies, and
   document externally required SDKs. Smoke-test checks, object compilation,
   dependency files, multi-unit linking, and execution. Do not infer native
   architecture or linker compatibility from the manifest alone.
6. After real native contract tests and platform smoke tests, run the
   extension's real VS Code integration suite on Windows, Linux and macOS.
   Review language syntax changes (including the move of game-oriented
   math types to the standard library) against syntax fallback and snippets.
   Only then consider enabling native queries by default. Changing the
   protocol or release schema incompatibly requires a negotiated version.

### Source-repository conformance commands

From `editors/vscode` (Node.js, no npm dependencies for these commands):

```sh
node test/compiler-contract.js ide /absolute/path/to/Ultima
node test/compiler-contract.js release release.json linux-x64 /path/to/downloaded-assets
```

The first command **executes the explicitly supplied trusted compiler** with
its normal editor flags and deadlines. It checks the initial hover/definition
milestone using a saved root that differs from the supplied unsaved root,
a transitive header overlay with CRLF and Unicode, a changed overlay with a
reused version, and closure of that header. If advertised, it checks the
persistent transport and delta acknowledgement/update/removal as well. It
reports other negotiated methods as `notExercised`; passing is not proof of
full semantic correctness, safety, or dependency cache completeness. A
compiler with no IDE protocol fails this explicitly requested check, as
intended. The fixture directory is temporary; this command is not a sandbox.

The second command reads a saved GitHub release API JSON object and local
release assets. It is offline and uses the same manifest/asset validation as
the managed installer, including stable tags, exact target, required
executables, canonical release URLs, unique safe paths, sizes, and SHA-256.
It verifies the bytes of the named manifest and each payload without
executing or installing anything. It does not certify executable architecture,
SDK compatibility, publisher identity, or runtime relocatability. Repeat for
every published target. The input must represent a published stable release;
use actual GitHub asset metadata (including digests) for release acceptance.
Both commands return nonzero on failure and are intentionally not bundled in
the VSIX. A successful unit test using a test double does not satisfy either
native acceptance gate.
