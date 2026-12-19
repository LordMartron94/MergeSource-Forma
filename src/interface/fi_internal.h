#pragma once

#include <nexus.h>
#include <logos.h>
#include <forma_interface.h>

/* ---------------------------------------------------------------------------- */
/* GRAMMAR                                                                      */
/* ---------------------------------------------------------------------------- */

#define FORMA_INTERFACE_ERROR_GRAMMAR_FACILITY                   NEXUS_PROGRAM_ERROR_FACILITY_IDENTIFIER_CREATE('G', 'R', 'M', 'R')
#define FORMA_INTERFACE_GRAMMAR_ERROR_LIST(X, library, facility) X(FORMA_INTERFACE_GRAMMAR_REJECTED, 0U, 1U, library, facility)
NEXUS_ERROR_FACILITY_DEFINE(FormaInterfaceGrammarError, FORMA_INTERFACE_ERROR_LIBRARY_IDENTIFIER, FORMA_INTERFACE_ERROR_GRAMMAR_FACILITY,
                            FORMA_INTERFACE_GRAMMAR_ERROR_LIST)

/*
Summary: the compiled FIDL grammar of one Logos runtime.
Description: the grammar is the Genesis text of spec/fidl.gen, built into the library, or a file given for tests.
Ownership: owns its Genesis compiler and engine; borrows the Logos runtime until destruction.
Thread-safety: parsing is shared read access; creation and destruction need exclusive access.
*/
typedef struct FormaInterfaceGrammar FormaInterfaceGrammar;

/*
Summary: returns the grammar text built into the library, byte for byte the content of spec/fidl.gen.
Params: out_size  required out; receives the number of bytes
Returns: library-owned bytes, valid for the life of the library.
Errors: NULL out_size asserts.
Thread-safety: safe from any thread.
*/
extern const byte *forma_interface_grammar_text_get(uint_large *out_size);

/*
Summary: compiles the FIDL grammar.
Params:
  logos  borrowed; must outlive the grammar
  override_path  nullable; a Genesis file to compile instead of the built-in text, for tests and tooling
  out_grammar  receives an owned grammar on success, NULL on failure
Ownership: release with forma_interface_grammar_destroy before destroying the Logos runtime.
Errors: NULL logos or out_grammar asserts. Grammar problems, and a grammar that is not the language Fidl, return
  FORMA_INTERFACE_GRAMMAR_REJECTED with the rendered diagnostics in the message.
Thread-safety: exclusive access to the Logos runtime.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_grammar_create(LogosRuntime *logos, const char *override_path,
                                                                  FormaInterfaceGrammar **out_grammar);

/*
Summary: releases a grammar.
Ownership: every tree parsed with it must be destroyed first.
Errors: NULL grammar asserts.
*/
extern void forma_interface_grammar_destroy(FormaInterfaceGrammar *grammar);

/*
Summary: parses FIDL source into a Logos syntax tree.
Description: the whole source is one chunk and parsing runs to its end. Syntax and lexical problems are diagnostics
  of the tree, never errors: read them with the Logos tree accessors, and treat a tree as accepted only when its
  status is LPS_ACCEPTED and it has no diagnostic. Memory and work are bounded by Logos: a source that exceeds its
  internal limit is an error, and deep nesting ends in LPS_LIMIT with a diagnostic.
Params:
  grammar  borrowed
  source  the bytes; copied, so the caller may reuse them after the call; may be NULL when source_size is 0
  source_size  number of bytes
  out_tree  receives an owned tree on success, NULL on failure
Ownership: destroy the tree with logos_language_tooling_parsing_syntax_tree_destroy before the grammar.
Errors: NULL grammar or out_tree asserts. A source over the Logos limit returns LOGOS_PARSER_SOURCE_LIMIT.
Complexity: linear in the source for the grammar's productions; Logos bounds the worst case.
Thread-safety: shared read access to the grammar; trees are independent.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_grammar_source_parse(const FormaInterfaceGrammar *grammar, const byte *source,
                                                                        uint_large source_size, LParserTree **out_tree);

/* ---------------------------------------------------------------------------- */
/* RUNTIME                                                                      */
/* ---------------------------------------------------------------------------- */

/*
Summary: the runtime of the interface compiler: a Logos runtime and the built-in grammar compiled once.
Ownership: owns both; borrows nothing but the Echo runtime that Logos was created on.
*/
struct FormaInterfaceRuntime {
  LogosRuntime          *logos;
  FormaInterfaceGrammar *grammar;
};

/* ---------------------------------------------------------------------------- */
/* DIAGNOSTICS                                                                  */
/* ---------------------------------------------------------------------------- */

/* The longest message of one diagnostic, in bytes with the terminator; a longer message is cut. */
#define FI_DIAGNOSTIC_MESSAGE_CAPACITY 512U

typedef struct FormaInterfaceModule FiModule;

/*
Summary: a diagnostic with the keys that order it.
Fields:
  diagnostic  the public part, first so that a pointer to an entry is a pointer to a diagnostic
  module  the module whose position in the graph orders it; NULL orders last
  sequence  the order in which it was found, the last key
*/
typedef struct FiDiagnosticEntry {
  FormaInterfaceDiagnostic diagnostic;
  const FiModule          *module;
  uint32                   sequence;
} FiDiagnosticEntry;

/*
Summary: the diagnostics of one compilation while it is built, and in order once it is finished.
Ownership: text lives in the compilation's arena; entries live in a chunked list until finalize, then in the arena.
*/
typedef struct FiDiagnosticList {
  NexusDataArena      *arena;
  NexusDataChunkedList entries;
  FiDiagnosticEntry   *ordered;
  uint32               limit;
  uint32               count;
  uint32               error_count;
  uint32               sequence;
  boolean              truncated;
} FiDiagnosticList;

/*
Summary: prepares an empty list that keeps at most limit diagnostics.
Params: arena  borrowed; holds the texts and the final array and must outlive the list
Errors: NULL arguments or a zero limit assert.
*/
extern void forma_interface_diagnostic_list_initialize(FiDiagnosticList *list, NexusDataArena *arena, uint32 limit);

/*
Summary: releases the list's own storage; the texts and the final array belong to the arena.
*/
extern void forma_interface_diagnostic_list_release(FiDiagnosticList *list);

/*
Summary: adds one diagnostic, or notes that the list is full.
Params:
  module  nullable; the module the diagnostic is about: its path and positions are used
  offset  a byte offset in that module's source; zero when there is no module
  message  copied; a line of text
Returns: TRUE when the diagnostic was kept, FALSE when the limit dropped it.
*/
extern boolean forma_interface_diagnostic_list_add(FiDiagnosticList *list, const FiModule *module, FormaInterfaceDiagnosticCode code,
                                                   FormaInterfaceSeverity severity, uint_large offset, const char *message);

/*
Summary: sorts the diagnostics by module graph position, byte offset and the order found, and adds the limit diagnostic
  when some were dropped. Call once, when every module has its graph position.
*/
extern void forma_interface_diagnostic_list_finalize(FiDiagnosticList *list);

/* ---------------------------------------------------------------------------- */
/* SOURCE                                                                       */
/* ---------------------------------------------------------------------------- */

/*
Summary: what a path is, for the one question the loader asks.
Values: MISSING nothing is there; REGULAR a regular file; OTHER a directory, a symbolic link, a device or anything else.
*/
typedef enum FiSourceKind {
  FI_SOURCE_MISSING,
  FI_SOURCE_REGULAR,
  FI_SOURCE_OTHER
} FiSourceKind;

/*
Summary: classifies a path without following a symbolic link.
Params: out_kind  receives the kind
Errors: NULL arguments assert; a path longer than NEXUS_FILESYSTEM_MAX_PATH_LENGTH returns FORMA_INTERFACE_COMPILATION_PATH_TOO_LONG;
  an operating system failure other than a missing path returns it.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_source_path_probe(const char *path, FiSourceKind *out_kind);

/*
Summary: reads a regular file, unless it is larger than a limit.
Params:
  path  a regular file, as the probe classified it
  limit  the largest size to read
  out_text  receives an owned buffer of out_size bytes plus a terminator, or NULL when the file is over the limit
  out_size  receives the file's size, also when it is over the limit
Ownership: release the buffer with nexus_memory_deallocate.
Errors: NULL arguments assert. A file that cannot be opened, measured or read returns FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE.
Thread-safety: safe from any thread.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_source_file_read(const char *path, uint_large limit, byte **out_text, uint_large *out_size);

/*
Summary: builds the line index of a source: the byte offset at which each line starts.
Params: out_count  receives the number of lines, at least one
Returns: an array in the arena of out_count offsets, ascending, the first being zero.
Complexity: linear in the size.
*/
extern uint32 *forma_interface_source_line_index_build(NexusDataArena *arena, const byte *text, uint_large size, uint32 *out_count);

/*
Summary: finds the line and column of a byte offset.
Params: starts  the line index; count  its length; offset  an offset in the source or at its end
Complexity: logarithmic in the number of lines.
*/
extern void forma_interface_source_position_find(const uint32 *starts, uint32 count, uint_large offset, FormaInterfacePosition *out_position);

/* ---------------------------------------------------------------------------- */
/* MODULE GRAPH                                                                 */
/* ---------------------------------------------------------------------------- */

typedef enum FiModuleState {
  FI_MODULE_VISITING,
  FI_MODULE_DONE
} FiModuleState;

/*
Summary: a name that a module makes available to the modules that import it.
Fields: name  the local name; origin  the module that declares the thing
*/
typedef struct FiExport {
  const char     *name;
  const FiModule *origin;
} FiExport;

struct FormaInterfaceImport {
  FormaInterfaceImportKind kind;
  const char              *module;
  const char              *name;
  const char              *alias;
  boolean                  exported;
  uint_large               offset;
  uint_large               module_offset;
  FiModule                *target;
};

struct FormaInterfaceDeclaration {
  FormaInterfaceDeclarationKind kind;
  const char                   *name;
  const char                   *documentation;
  boolean                       exported;
  uint_large                    offset;
};

/*
Summary: one module of a compilation: its source, its tree, what the tree declares and what it exports.
Ownership: allocated in the compilation's arena; owns the Logos tree and the export table, which the compilation releases.
*/
struct FormaInterfaceModule {
  const char                *name;
  const char                *path;
  FiModuleState              state;
  boolean                    usable;
  uint32                     graph_index;
  LParserTree               *tree;
  uint32                    *line_starts;
  uint32                     line_count;
  uint_large                 source_size;
  FormaInterfaceImport      *imports;
  uint32                     import_count;
  FormaInterfaceDeclaration *declarations;
  uint32                     declaration_count;
  NexusDataHashMap          *exports;
  FiExport                 **export_list;
  uint32                     export_count;
};

/*
Summary: tells whether a text is a dotted module name: identifiers of letters, digits and underscores, not starting with
  a digit, separated by single dots. Nothing else can be derived into a path, so a name cannot leave a root.
*/
extern boolean forma_interface_module_name_valid(const char *name);

/*
Summary: builds the module graph of an entry module: resolves, loads, parses and checks every module, in dependency order.
Params:
  runtime  borrowed
  grammar  borrowed; the grammar that parses every file
  description  validated by the caller
  arena  the compilation's arena, which holds the modules and their texts
  diagnostics  receives every diagnostic
  out_modules  receives out_count module pointers in dependency order, allocated in the arena
Returns: success, or an environment error.
Complexity: linear in the sources, the declarations and the imports.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_module_graph_build(const FormaInterfaceGrammar     *grammar,
                                                                      const FormaInterfaceDescription *description, NexusDataArena *arena,
                                                                      FiDiagnosticList *diagnostics, FormaInterfaceModule ***out_modules,
                                                                      uint32 *out_count);

/*
Summary: releases what the modules own outside the arena: their trees and export tables.
*/
extern void forma_interface_module_graph_release(FormaInterfaceModule **modules, uint32 count);

/* ---------------------------------------------------------------------------- */
/* SYNTAX                                                                       */
/* ---------------------------------------------------------------------------- */

/*
Summary: turns the diagnostics of a syntax tree into compilation diagnostics.
Returns: the number of tree diagnostics, zero when the tree is accepted.
*/
extern uint32 forma_interface_syntax_tree_diagnostics_add(FiDiagnosticList *diagnostics, const FiModule *module, const LParserTree *tree);

/*
Summary: finds the deepest nesting of brackets, braces and parentheses outside comments and documentation.
Params: out_offset  receives the byte offset of the bracket that first exceeded the limit, when one did
Returns: TRUE when the nesting stays within the limit.
Complexity: linear in the tree, with an explicit stack: the tree of a long file is as deep as it is long.
*/
extern boolean forma_interface_syntax_tree_nesting_check(const LParserTree *tree, uint32 limit, uint_large *out_offset);

/*
Summary: reads the module header, the imports and the declarations of an accepted tree into the module.
Description: sets name_declared to the module name the file declares, allocates the arrays in the arena and sets the
  counts. It reads only the headers of items; the bodies stay in the tree for the passes that need them.
Params: out_declared  receives the dotted name in the module header, and out_declared_offset where it starts
*/
extern void forma_interface_syntax_module_extract(NexusDataArena *arena, FiModule *module, const char **out_declared,
                                                  uint_large *out_declared_offset);

/* ---------------------------------------------------------------------------- */
/* COMPILATION                                                                  */
/* ---------------------------------------------------------------------------- */

/*
Summary: the result of one compilation: the modules in dependency order and the diagnostics in report order.
Ownership: owns the arena that holds every text, module and array, the Logos trees of the modules, and the override
  grammar when the description named one, which must outlive the trees.
*/
struct FormaInterfaceCompilation {
  NexusDataArena         arena;
  FiDiagnosticList       diagnostics;
  FormaInterfaceModule **modules;
  uint32                 module_count;
  FormaInterfaceGrammar *override_grammar;
  boolean                accepted;
};
