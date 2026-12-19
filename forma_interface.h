#pragma once

#include <nexus.h>
#include <echo.h>

/*
Forma::Interface is the compiler of FIDL, the interface description language of FIDL.md. It is a library of its own
beside Forma's document library: it links Logos, and Forma's documents never link it.

One compilation turns a description (roots, module mappings, an entry module, limits) into an immutable result: the
module graph in dependency order and the diagnostics of every problem found, in one pass. A source that is wrong is not
an error of the call: it is a compilation that is not accepted, with its diagnostics. The call returns an error only when
the environment fails (a file that cannot be read, a name that cannot be a module).

Lifetime, from the first object to the last: an EchoRuntime, a FormaInterfaceRuntime, a FormaInterfaceCompilation. Destroy
them in the reverse order. Every view, text and diagnostic that an accessor returns is borrowed from its compilation and
expires when the compilation is destroyed.
*/

/* ---------------------------------------------------------------------------- */
/* ERRORS                                                                       */
/* ---------------------------------------------------------------------------- */

#define FORMA_INTERFACE_ERROR_LIBRARY_IDENTIFIER   NEXUS_PROGRAM_ERROR_LIBRARY_IDENTIFIER_CREATE('F', 'I', 'D', 'L')
#define FORMA_INTERFACE_ERROR_COMPILATION_FACILITY NEXUS_PROGRAM_ERROR_FACILITY_IDENTIFIER_CREATE('C', 'O', 'M', 'P')
#define FORMA_INTERFACE_COMPILATION_ERROR_LIST(X, library, facility)                                                                                 \
  X(FORMA_INTERFACE_COMPILATION_INVALID_NAME, 0U, 1U, library, facility)                                                                             \
  X(FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE, 0U, 2U, library, facility)                                                                        \
  X(FORMA_INTERFACE_COMPILATION_PATH_TOO_LONG, 0U, 3U, library, facility)
NEXUS_ERROR_FACILITY_DEFINE(FormaInterfaceCompilationError, FORMA_INTERFACE_ERROR_LIBRARY_IDENTIFIER, FORMA_INTERFACE_ERROR_COMPILATION_FACILITY,
                            FORMA_INTERFACE_COMPILATION_ERROR_LIST)

/* ---------------------------------------------------------------------------- */
/* LIMITS                                                                       */
/* ---------------------------------------------------------------------------- */

/*
Summary: the documented default of each limit; a limit of zero in a description means its default.
Values:
  SOURCE_SIZE  bytes of one source file: 16 MiB
  MODULE_COUNT  modules of one compilation: 256
  IMPORT_DEPTH  import edges in the chain by which a module is first reached from the entry module: 64
  NESTING_DEPTH  open brackets, braces and parentheses at once in one file: 128
  DIAGNOSTIC_COUNT  diagnostics reported before the list ends with a limit diagnostic: 1000
*/
#define FORMA_INTERFACE_LIMIT_SOURCE_SIZE_DEFAULT      ((uint_large)16U * 1024U * 1024U)
#define FORMA_INTERFACE_LIMIT_MODULE_COUNT_DEFAULT     256U
#define FORMA_INTERFACE_LIMIT_IMPORT_DEPTH_DEFAULT     64U
#define FORMA_INTERFACE_LIMIT_NESTING_DEPTH_DEFAULT    128U
#define FORMA_INTERFACE_LIMIT_DIAGNOSTIC_COUNT_DEFAULT 1000U

/*
Summary: the largest source size a description may ask for: positions inside a source are 32-bit offsets.
*/
#define FORMA_INTERFACE_LIMIT_SOURCE_SIZE_MAXIMUM ((uint_large)0xffffffffU)

/*
Summary: bounds on the work and memory of one compilation.
Description: a value equal to its limit is accepted and one more is a diagnostic, never a crash. A zero means the default.
Fields:
  source_size  bytes of one file; at most FORMA_INTERFACE_LIMIT_SOURCE_SIZE_MAXIMUM
  module_count  modules loaded, the entry module included
  import_depth  import edges in the chain by which a module is first reached, the entry module being at depth zero
  nesting_depth  brackets, braces and parentheses open at once in one file
  diagnostic_count  diagnostics kept before the list ends with one limit diagnostic
*/
typedef struct FormaInterfaceLimits {
  uint_large source_size;
  uint32     module_count;
  uint32     import_depth;
  uint32     nesting_depth;
  uint32     diagnostic_count;
} FormaInterfaceLimits;

/* ---------------------------------------------------------------------------- */
/* DESCRIPTION                                                                  */
/* ---------------------------------------------------------------------------- */

/*
Summary: names a module that lives at an explicit path instead of under a root.
Fields:
  module  a dotted module name
  path  the file; it must exist and be a regular file, or the compilation fails with an environment error
*/
typedef struct FormaInterfaceModuleMapping {
  const char *module;
  const char *path;
} FormaInterfaceModuleMapping;

/*
Summary: everything one compilation needs, copied by the call, so the caller may reuse its strings and arrays afterwards.
Description: start from forma_interface_compilation_description_default and set what differs.
  A dotted module name maps to a path below a root (Blaze.Statistics is Blaze/Statistics.fidl) unless a mapping names
  the file. Roots are searched in order and the module must be found in exactly one of them. Neither the working
  directory nor the network is searched.
Fields:
  structure_size  set by the default function; lets the structure grow without breaking callers
  module  the entry module, dotted
  roots  root_count directories, never NULL strings
  mappings  mapping_count explicit module paths; a module may be mapped once
  grammar_path  nullable; a Genesis file to compile instead of the grammar built into the library, for tests and tooling
  limits  see FormaInterfaceLimits
*/
typedef struct FormaInterfaceDescription {
  uint_large                         structure_size;
  const char                        *module;
  const char *const                 *roots;
  uint32                             root_count;
  const FormaInterfaceModuleMapping *mappings;
  uint32                             mapping_count;
  const char                        *grammar_path;
  FormaInterfaceLimits               limits;
} FormaInterfaceDescription;

/* ---------------------------------------------------------------------------- */
/* DIAGNOSTICS                                                                  */
/* ---------------------------------------------------------------------------- */

/*
Summary: how serious a diagnostic is. A compilation is accepted when it has no error.
*/
typedef enum FormaInterfaceSeverity {
  FORMA_INTERFACE_SEVERITY_ERROR,
  FORMA_INTERFACE_SEVERITY_WARNING,
  FORMA_INTERFACE_SEVERITY_NOTE
} FormaInterfaceSeverity;

/*
Summary: the stable identity of a kind of diagnostic; forma_interface_diagnostic_code_name_get gives its fixed text.
Values:
  SYNTAX  a source that the grammar does not accept
  LEXICAL  a character, string, comment or number that the lexer does not accept
  MODULE_UNRESOLVED  no file under any root, and no mapping, for an imported module
  MODULE_DUPLICATE  the module is found in more than one root
  MODULE_MISMATCH  the file declares another module than the one that was asked for
  MODULE_CYCLE  an import that leads back to a module being imported
  IMPORT_UNKNOWN_NAME  a named import of something the module does not export
  EXPORT_WILDCARD  a wildcard import that is exported
  EXPORT_MODULE  a module import that is exported; only a named import can be re-exported
  NAME_COLLISION  a name bound twice in one module, by declarations and imports
  LIMIT_SOURCE  a file over the source size limit
  LIMIT_MODULES  an import that would load more modules than the limit
  LIMIT_IMPORT_DEPTH  an import chain longer than the limit
  LIMIT_NESTING  nesting deeper than the limit
  LIMIT_DIAGNOSTICS  the list stopped at its limit
*/
typedef enum FormaInterfaceDiagnosticCode {
  FORMA_INTERFACE_DIAGNOSTIC_SYNTAX,
  FORMA_INTERFACE_DIAGNOSTIC_LEXICAL,
  FORMA_INTERFACE_DIAGNOSTIC_MODULE_UNRESOLVED,
  FORMA_INTERFACE_DIAGNOSTIC_MODULE_DUPLICATE,
  FORMA_INTERFACE_DIAGNOSTIC_MODULE_MISMATCH,
  FORMA_INTERFACE_DIAGNOSTIC_MODULE_CYCLE,
  FORMA_INTERFACE_DIAGNOSTIC_IMPORT_UNKNOWN_NAME,
  FORMA_INTERFACE_DIAGNOSTIC_EXPORT_WILDCARD,
  FORMA_INTERFACE_DIAGNOSTIC_EXPORT_MODULE,
  FORMA_INTERFACE_DIAGNOSTIC_NAME_COLLISION,
  FORMA_INTERFACE_DIAGNOSTIC_LIMIT_SOURCE,
  FORMA_INTERFACE_DIAGNOSTIC_LIMIT_MODULES,
  FORMA_INTERFACE_DIAGNOSTIC_LIMIT_IMPORT_DEPTH,
  FORMA_INTERFACE_DIAGNOSTIC_LIMIT_NESTING,
  FORMA_INTERFACE_DIAGNOSTIC_LIMIT_DIAGNOSTICS,
  FORMA_INTERFACE_DIAGNOSTIC_CODE_COUNT
} FormaInterfaceDiagnosticCode;

/*
Summary: a place in a source file.
Fields:
  byte_offset  bytes from the start of the file, from zero
  line  from one; a line ends at a line feed
  column  from one; counts bytes from the start of the line, so a multi-byte character spans several columns
*/
typedef struct FormaInterfacePosition {
  uint_large byte_offset;
  uint32     line;
  uint32     column;
} FormaInterfacePosition;

/*
Summary: one problem found in a compilation.
Ownership: borrowed from the compilation; the text of path and message lives as long as it does.
Fields:
  code  the stable kind
  severity  how serious
  path  the file the diagnostic is about, as the roots and mappings spelled it; empty when it concerns no file
  position  where in that file; zero for a diagnostic that concerns no place in it
  message  one line of text without a trailing line feed
*/
typedef struct FormaInterfaceDiagnostic {
  FormaInterfaceDiagnosticCode code;
  FormaInterfaceSeverity       severity;
  const char                  *path;
  FormaInterfacePosition       position;
  const char                  *message;
} FormaInterfaceDiagnostic;

/*
Summary: returns the fixed text of a severity: error, warning or note.
Errors: a value outside the enumeration asserts.
Thread-safety: safe from any thread.
*/
extern const char *forma_interface_diagnostic_severity_name_get(FormaInterfaceSeverity severity);

/*
Summary: returns the stable text of a diagnostic code, such as module.cycle.
Errors: a value outside the enumeration asserts.
Thread-safety: safe from any thread.
*/
extern const char *forma_interface_diagnostic_code_name_get(FormaInterfaceDiagnosticCode code);

/* ---------------------------------------------------------------------------- */
/* MODULE GRAPH                                                                 */
/* ---------------------------------------------------------------------------- */

typedef struct FormaInterfaceRuntime     FormaInterfaceRuntime;
typedef struct FormaInterfaceCompilation FormaInterfaceCompilation;
typedef struct FormaInterfaceModule      FormaInterfaceModule;
typedef struct FormaInterfaceImport      FormaInterfaceImport;
typedef struct FormaInterfaceDeclaration FormaInterfaceDeclaration;

/*
Summary: how an import names what it brings in.
Values:
  MODULE  import M [as N]: the module under its alias, or under its dotted name
  NAMED  from M import {name [as alias]}: one name; a list is one import per name
  WILDCARD  from M import *: every name M exports
*/
typedef enum FormaInterfaceImportKind {
  FORMA_INTERFACE_IMPORT_MODULE,
  FORMA_INTERFACE_IMPORT_NAMED,
  FORMA_INTERFACE_IMPORT_WILDCARD
} FormaInterfaceImportKind;

/*
Summary: the kind of a declaration, in the words of the grammar.
Values: PRIMITIVE is type, ALIAS alias, STRUCT and UNION the two records, OPAQUE opaque struct, ENUMERATION enum,
  CONSTANT const, CONFIGURATION config, FUNCTION fn, CALLBACK callback, RESOURCE resource, VARIANT variant and
  CONDITIONAL a when block, which declares nothing by itself.
*/
typedef enum FormaInterfaceDeclarationKind {
  FORMA_INTERFACE_DECLARATION_PRIMITIVE,
  FORMA_INTERFACE_DECLARATION_ALIAS,
  FORMA_INTERFACE_DECLARATION_STRUCT,
  FORMA_INTERFACE_DECLARATION_UNION,
  FORMA_INTERFACE_DECLARATION_OPAQUE,
  FORMA_INTERFACE_DECLARATION_ENUMERATION,
  FORMA_INTERFACE_DECLARATION_CONSTANT,
  FORMA_INTERFACE_DECLARATION_CONFIGURATION,
  FORMA_INTERFACE_DECLARATION_FUNCTION,
  FORMA_INTERFACE_DECLARATION_CALLBACK,
  FORMA_INTERFACE_DECLARATION_RESOURCE,
  FORMA_INTERFACE_DECLARATION_VARIANT,
  FORMA_INTERFACE_DECLARATION_CONDITIONAL,
  FORMA_INTERFACE_DECLARATION_KIND_COUNT
} FormaInterfaceDeclarationKind;

/* ---------------------------------------------------------------------------- */
/* RUNTIME                                                                      */
/* ---------------------------------------------------------------------------- */

/*
Summary: creates the runtime of the interface compiler on an Echo runtime.
Description: the runtime owns a Logos runtime and the built-in FIDL grammar compiled once, so each compilation only
  parses. A compilation with its own grammar_path compiles that grammar for itself.
Params:
  echo  borrowed; must outlive the runtime
  parent_system  nullable; the Echo system the runtime nests under
Returns: an owned runtime.
Ownership: release with forma_interface_runtime_destroy before closing the Echo runtime.
Errors: NULL echo asserts. A built-in grammar that does not compile is a defect of the library and asserts.
Thread-safety: creation and destruction need exclusive access; compilations may run in parallel on one runtime only
  when each uses the built-in grammar.
*/
extern FormaInterfaceRuntime *forma_interface_runtime_create(EchoRuntime *echo, EchoSystem *parent_system);

/*
Summary: releases a runtime.
Ownership: every compilation made with it must be destroyed first.
Errors: NULL runtime asserts.
*/
extern void forma_interface_runtime_destroy(FormaInterfaceRuntime *runtime);

/* ---------------------------------------------------------------------------- */
/* COMPILATION                                                                  */
/* ---------------------------------------------------------------------------- */

/*
Summary: returns a description with its size set, no module, no roots and the default limits.
*/
extern FormaInterfaceDescription forma_interface_compilation_description_default(void);

/*
Summary: compiles the entry module and every module it imports, directly or not.
Description: the result is complete when it exists and never changes, so there is no half-built state to misuse. A
  source that is wrong gives a compilation that is not accepted, with all its diagnostics in module graph order and then
  source order. A module that does not parse reports its syntax diagnostics and is not examined further, so a broken
  declaration causes no second error elsewhere.
  Roots and mappings are the only places a module is looked for; a name that is not a chain of identifiers separated
  by single dots is refused, so no name reaches outside a root. A module file must be a regular file: a symbolic link
  is not followed and is an environment error.
Params:
  runtime  borrowed
  description  copied; see FormaInterfaceDescription
  out_compilation  receives an owned compilation, which may be not accepted, or NULL on an error
Returns: success, or an environment error that leaves *out_compilation NULL.
Ownership: release with forma_interface_compilation_destroy before the runtime.
Errors: NULL runtime, description or out_compilation, a wrong structure_size, a NULL root, or a
  source_size limit above FORMA_INTERFACE_LIMIT_SOURCE_SIZE_MAXIMUM assert.
  FORMA_INTERFACE_COMPILATION_INVALID_NAME: the entry module or a mapped module is not a dotted name.
  FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE: a file that exists cannot be read or is not a regular file, a mapped
  file is missing, or a module name maps to a directory.
  FORMA_INTERFACE_COMPILATION_PATH_TOO_LONG: a root and a module name do not fit one path.
  An override grammar that does not compile returns FORMA_INTERFACE_GRAMMAR_REJECTED.
Complexity: linear in the size of the sources and the number of declarations.
Thread-safety: shared access to the runtime.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_compilation_create(FormaInterfaceRuntime *runtime, const FormaInterfaceDescription *description,
                                                                      FormaInterfaceCompilation **out_compilation);

/*
Summary: releases a compilation and invalidates every pointer borrowed from it.
Errors: NULL compilation asserts.
*/
extern void forma_interface_compilation_destroy(FormaInterfaceCompilation *compilation);

/*
Summary: reports whether the compilation has no error diagnostic.
Errors: NULL compilation asserts.
*/
extern boolean forma_interface_compilation_accepted_get(const FormaInterfaceCompilation *compilation);

/*
Summary: returns the number of diagnostics.
Errors: NULL compilation asserts.
*/
extern uint32 forma_interface_compilation_diagnostic_count_get(const FormaInterfaceCompilation *compilation);

/*
Summary: returns one diagnostic; the order is the module graph order, then the position in the file, then the order found.
Errors: NULL compilation or an index past the count asserts.
*/
extern const FormaInterfaceDiagnostic *forma_interface_compilation_diagnostic_at(const FormaInterfaceCompilation *compilation, uint32 index);

/*
Summary: returns the number of modules that were loaded, the entry module included.
Errors: NULL compilation asserts.
*/
extern uint32 forma_interface_compilation_module_count_get(const FormaInterfaceCompilation *compilation);

/*
Summary: returns one module; the order is dependency order, so a module follows everything it imports and the entry module
  is last. A module that is in an import cycle follows the modules that were completed before it.
Errors: NULL compilation or an index past the count asserts.
*/
extern const FormaInterfaceModule *forma_interface_compilation_module_at(const FormaInterfaceCompilation *compilation, uint32 index);

/* ---------------------------------------------------------------------------- */
/* MODULE                                                                       */
/* ---------------------------------------------------------------------------- */

/*
Summary: returns the dotted name the module was asked for.
Errors: NULL module asserts.
*/
extern const char *forma_interface_module_name_get(const FormaInterfaceModule *module);

/*
Summary: returns the path of the module's file, spelled root, separator and relative path, or as the mapping gave it.
Errors: NULL module asserts.
*/
extern const char *forma_interface_module_path_get(const FormaInterfaceModule *module);

/*
Summary: reports whether the module's source was understood; a module that failed has no imports and no declarations.
Errors: NULL module asserts.
*/
extern boolean forma_interface_module_usable_get(const FormaInterfaceModule *module);

/*
Summary: returns the number of imports, one per imported name.
Errors: NULL module asserts.
*/
extern uint32 forma_interface_module_import_count_get(const FormaInterfaceModule *module);

/*
Summary: returns one import, in source order.
Errors: NULL module or an index past the count asserts.
*/
extern const FormaInterfaceImport *forma_interface_module_import_at(const FormaInterfaceModule *module, uint32 index);

/*
Summary: returns the number of declarations, a when block counting as one.
Errors: NULL module asserts.
*/
extern uint32 forma_interface_module_declaration_count_get(const FormaInterfaceModule *module);

/*
Summary: returns one declaration, in source order.
Errors: NULL module or an index past the count asserts.
*/
extern const FormaInterfaceDeclaration *forma_interface_module_declaration_at(const FormaInterfaceModule *module, uint32 index);

/*
Summary: fills in the line and column of a byte offset in the module's source.
Params: byte_offset  an offset within the source or at its end
Errors: NULL module or out_position, or an offset past the end of the source asserts.
Complexity: logarithmic in the number of lines.
*/
extern void forma_interface_module_position_get(const FormaInterfaceModule *module, uint_large byte_offset, FormaInterfacePosition *out_position);

/* ---------------------------------------------------------------------------- */
/* IMPORT                                                                       */
/* ---------------------------------------------------------------------------- */

/*
Summary: returns how the import names what it brings in.
Errors: NULL import asserts.
*/
extern FormaInterfaceImportKind forma_interface_module_import_kind_get(const FormaInterfaceImport *import);

/*
Summary: returns the dotted name of the module the import reads from.
Errors: NULL import asserts.
*/
extern const char *forma_interface_module_import_module_get(const FormaInterfaceImport *import);

/*
Summary: returns the imported name of a named import, or NULL for the other kinds.
Errors: NULL import asserts.
*/
extern const char *forma_interface_module_import_name_get(const FormaInterfaceImport *import);

/*
Summary: returns the name given with as, or NULL when there is none.
Errors: NULL import asserts.
*/
extern const char *forma_interface_module_import_alias_get(const FormaInterfaceImport *import);

/*
Summary: reports whether the import is exported.
Errors: NULL import asserts.
*/
extern boolean forma_interface_module_import_exported_get(const FormaInterfaceImport *import);

/*
Summary: returns where the import's name starts: the imported name, or the module for the kinds without a name.
Errors: NULL import asserts.
*/
extern uint_large forma_interface_module_import_offset_get(const FormaInterfaceImport *import);

/* ---------------------------------------------------------------------------- */
/* DECLARATION                                                                  */
/* ---------------------------------------------------------------------------- */

/*
Summary: returns the kind of a declaration.
Errors: NULL declaration asserts.
*/
extern FormaInterfaceDeclarationKind forma_interface_module_declaration_kind_get(const FormaInterfaceDeclaration *declaration);

/*
Summary: returns the keyword of a kind: type, alias, struct, union, opaque, enum, const, config, fn, callback, resource,
  variant or when.
Errors: a value outside the enumeration asserts.
Thread-safety: safe from any thread.
*/
extern const char *forma_interface_module_declaration_kind_name_get(FormaInterfaceDeclarationKind kind);

/*
Summary: returns the declared name, or NULL for a when block.
Errors: NULL declaration asserts.
*/
extern const char *forma_interface_module_declaration_name_get(const FormaInterfaceDeclaration *declaration);

/*
Summary: reports whether the declaration is exported.
Errors: NULL declaration asserts.
*/
extern boolean forma_interface_module_declaration_exported_get(const FormaInterfaceDeclaration *declaration);

/*
Summary: returns the documentation between the triple quotes, or NULL when the declaration has none.
Errors: NULL declaration asserts.
*/
extern const char *forma_interface_module_declaration_documentation_get(const FormaInterfaceDeclaration *declaration);

/*
Summary: returns where the declaration's name starts, or where a when block starts.
Errors: NULL declaration asserts.
*/
extern uint_large forma_interface_module_declaration_offset_get(const FormaInterfaceDeclaration *declaration);

/* ---------------------------------------------------------------------------- */
/* INSPECT                                                                      */
/* ---------------------------------------------------------------------------- */

/*
Summary: writes the module graph and the diagnostics of a compilation as JSON.
Description: the text is the same for the same compilation in any process: members and arrays have a fixed order, two
  spaces indent a level and one line feed ends the text. It is built from the accessors above and nothing else, so what
  inspect shows is what a client can read.
Params:
  compilation  borrowed
  out_text  a builder that the text is appended to; the caller creates and destroys it
Errors: NULL arguments assert. A builder that cannot hold the text returns its error.
Complexity: linear in the size of the module graph.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_inspect_write(const FormaInterfaceCompilation *compilation, NexusStringBuilder *out_text);
