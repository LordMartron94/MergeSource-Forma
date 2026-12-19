#include <nexus.h>
#include <echo.h>

#include <forma_interface.h>

#include "./fi_test.h"

/*
Tests of the interface compiler API, through forma_interface.h only.
  fi_compiler_tests modules            the rules of module resolution, one fixture each (run from the fixtures directory)
  fi_compiler_tests paths              what a module name can reach, and files that cannot be modules (run in a prepared scratch directory)
  fi_compiler_tests limits <directory> every limit at limit-1, limit and limit+1, in files written below the directory
  fi_compiler_tests inspect <root> <module>...  the inspect text of each module
*/

typedef struct FiCompileContext {
  EchoRuntime           *echo;
  FormaInterfaceRuntime *runtime;
} FiCompileContext;

static FiCompileContext fi_compile_context_create(void) {
  FiCompileContext context;
  NexusError      *error;

  error = echo_runtime_create(NULL, &context.echo);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "echo_runtime_create failed");
  context.runtime = forma_interface_runtime_create(context.echo, NULL);

  return context;
}

static void fi_compile_context_destroy(FiCompileContext *context) {
  NexusError *error;

  forma_interface_runtime_destroy(context->runtime);
  error = echo_runtime_close(context->echo);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "echo_runtime_close failed");
  echo_runtime_destroy(context->echo);
}

/* Compiles a module under the given roots. A NULL limits pointer keeps the defaults; a NULL mapping list maps nothing. */
static NexusError *fi_compile(const FiCompileContext *context, const char *module, const char *const *roots, uint32 root_count,
                              const FormaInterfaceModuleMapping *mappings, uint32 mapping_count, const FormaInterfaceLimits *limits,
                              FormaInterfaceCompilation **out_compilation) {
  FormaInterfaceDescription description = forma_interface_compilation_description_default();

  description.module        = module;
  description.roots         = roots;
  description.root_count    = root_count;
  description.mappings      = mappings;
  description.mapping_count = mapping_count;

  if (limits != NULL) {
    description.limits = *limits;
  }

  return forma_interface_compilation_create(context->runtime, &description, out_compilation);
}

/* The number of diagnostics of a code. */
static uint32 fi_diagnostics_with_code_count(const FormaInterfaceCompilation *compilation, FormaInterfaceDiagnosticCode code) {
  uint32 count = 0U;
  uint32 i;

  for (i = 0U; i < forma_interface_compilation_diagnostic_count_get(compilation); i++) {
    if (forma_interface_compilation_diagnostic_at(compilation, i)->code == code) {
      count += 1U;
    }
  }

  return count;
}

static boolean fi_text_equals(const char *left, const char *right) {
  return left != NULL && right != NULL && nexus_strings_string_equals(left, right);
}

/* ---------------------------------------------------------------------------- */
/* MODULES                                                                      */
/* ---------------------------------------------------------------------------- */

/*
One fixture of fixtures/rules, and what its compilation must report: whether it is accepted, how many diagnostics it has, and
the code and position of the first.
*/
typedef struct FiRuleCase {
  const char                  *directory;
  const char                  *module;
  const char                  *second_root;
  const char                  *mapped_module;
  const char                  *mapped_path;
  boolean                      accepted;
  uint32                       diagnostic_count;
  FormaInterfaceDiagnosticCode first_code;
  uint32                       line;
  uint32                       column;
} FiRuleCase;

static const FiRuleCase fi_rule_cases[] = {
    {"module-import", "App", NULL, NULL, NULL, TRUE, 0U, FORMA_INTERFACE_DIAGNOSTIC_SYNTAX, 0U, 0U},
    {"named-import", "App", NULL, NULL, NULL, TRUE, 0U, FORMA_INTERFACE_DIAGNOSTIC_SYNTAX, 0U, 0U},
    {"wildcard-import", "App", NULL, NULL, NULL, TRUE, 0U, FORMA_INTERFACE_DIAGNOSTIC_SYNTAX, 0U, 0U},
    {"reexport", "App", NULL, NULL, NULL, TRUE, 0U, FORMA_INTERFACE_DIAGNOSTIC_SYNTAX, 0U, 0U},
    {"diamond", "App", NULL, NULL, NULL, TRUE, 0U, FORMA_INTERFACE_DIAGNOSTIC_SYNTAX, 0U, 0U},
    {"map-override", "App", NULL, "Lib", "rules/map-override/mapped/Special.fidl", TRUE, 0U, FORMA_INTERFACE_DIAGNOSTIC_SYNTAX, 0U, 0U},
    {"wildcard-reexport", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_EXPORT_WILDCARD, 3U, 24U},
    {"module-reexport", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_EXPORT_MODULE, 3U, 15U},
    {"unknown-name", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_IMPORT_UNKNOWN_NAME, 3U, 25U},
    {"unexported-name", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_IMPORT_UNKNOWN_NAME, 3U, 17U},
    {"collision-declaration", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_NAME_COLLISION, 4U, 6U},
    {"collision-import", "App", NULL, NULL, NULL, FALSE, 3U, FORMA_INTERFACE_DIAGNOSTIC_NAME_COLLISION, 4U, 17U},
    {"unresolved", "App", NULL, NULL, NULL, FALSE, 2U, FORMA_INTERFACE_DIAGNOSTIC_MODULE_UNRESOLVED, 3U, 8U},
    {"duplicate-root", "App", "second", NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_MODULE_DUPLICATE, 3U, 8U},
    {"mismatch", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_MODULE_MISMATCH, 1U, 8U},
    {"cycle", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_MODULE_CYCLE, 3U, 8U},
    {"self-import", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_MODULE_CYCLE, 3U, 8U},
    {"syntax-no-cascade", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_SYNTAX, 3U, 42U},
    {"graph-order", "App", NULL, NULL, NULL, FALSE, 4U, FORMA_INTERFACE_DIAGNOSTIC_MODULE_UNRESOLVED, 3U, 8U},
    {"lexical-error", "App", NULL, NULL, NULL, FALSE, 1U, FORMA_INTERFACE_DIAGNOSTIC_LEXICAL, 3U, 16U},
};

/* Every diagnostic's position must agree with the module it is about: the same offset gives the same line and column. */
static void fi_rule_positions_check(const FormaInterfaceCompilation *compilation, const char *name) {
  uint32 i;
  uint32 m;

  for (i = 0U; i < forma_interface_compilation_diagnostic_count_get(compilation); i++) {
    const FormaInterfaceDiagnostic *diagnostic = forma_interface_compilation_diagnostic_at(compilation, i);

    FI_TEST_REQUIRE_FOR(diagnostic->severity == FORMA_INTERFACE_SEVERITY_ERROR, name);
    FI_TEST_REQUIRE_FOR(diagnostic->message != NULL && diagnostic->message[0] != '\0', name);
    FI_TEST_REQUIRE_FOR(diagnostic->path != NULL && diagnostic->path[0] != '\0', name);

    for (m = 0U; m < forma_interface_compilation_module_count_get(compilation); m++) {
      const FormaInterfaceModule *module = forma_interface_compilation_module_at(compilation, m);
      FormaInterfacePosition      position;

      if (fi_text_equals(forma_interface_module_path_get(module), diagnostic->path)) {
        forma_interface_module_position_get(module, diagnostic->position.byte_offset, &position);
        FI_TEST_REQUIRE_FOR(position.line == diagnostic->position.line, name);
        FI_TEST_REQUIRE_FOR(position.column == diagnostic->position.column, name);
      }
    }
  }
}

static void fi_rule_case_run(const FiCompileContext *context, const FiRuleCase *rule) {
  char                        first_root[256];
  char                        second_root[256];
  const char                 *roots[2];
  FormaInterfaceModuleMapping mapping;
  FormaInterfaceCompilation  *compilation;
  NexusStringBuilder          text;
  NexusError                 *error;
  uint32                      root_count = 1U;

  text = nexus_strings_string_builder_create_fixed(first_root, NEXUS_SIZEOF(first_root));
  (void)nexus_strings_string_builder_append_formatted(&text, "rules/%s/%s", rule->directory, rule->second_root != NULL ? "first" : "root");
  roots[0] = first_root;

  if (rule->second_root != NULL) {
    text = nexus_strings_string_builder_create_fixed(second_root, NEXUS_SIZEOF(second_root));
    (void)nexus_strings_string_builder_append_formatted(&text, "rules/%s/%s", rule->directory, rule->second_root);
    roots[1]   = second_root;
    root_count = 2U;
  }

  mapping.module = rule->mapped_module;
  mapping.path   = rule->mapped_path;
  error = fi_compile(context, rule->module, roots, root_count, rule->mapped_module != NULL ? &mapping : NULL, rule->mapped_module != NULL ? 1U : 0U,
                     NULL, &compilation);
  FI_TEST_REQUIRE_FOR(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, rule->directory);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return;
  }

  FI_TEST_REQUIRE_FOR(forma_interface_compilation_accepted_get(compilation) == rule->accepted, rule->directory);
  FI_TEST_REQUIRE_FOR(forma_interface_compilation_diagnostic_count_get(compilation) == rule->diagnostic_count, rule->directory);

  if (rule->diagnostic_count != 0U && forma_interface_compilation_diagnostic_count_get(compilation) != 0U) {
    const FormaInterfaceDiagnostic *first = forma_interface_compilation_diagnostic_at(compilation, 0U);

    FI_TEST_REQUIRE_FOR(first->code == rule->first_code, rule->directory);
    FI_TEST_REQUIRE_FOR(first->position.line == rule->line, rule->directory);
    FI_TEST_REQUIRE_FOR(first->position.column == rule->column, rule->directory);
  }

  fi_rule_positions_check(compilation, rule->directory);
  forma_interface_compilation_destroy(compilation);
}

/* Compiles a valid fixture; the caller destroys the compilation. */
static FormaInterfaceCompilation *fi_rule_compile(const FiCompileContext *context, const char *directory, const char *module) {
  char                       root[256];
  const char                *roots[1];
  FormaInterfaceCompilation *compilation = NULL;
  NexusStringBuilder         text        = nexus_strings_string_builder_create_fixed(root, NEXUS_SIZEOF(root));
  NexusError                *error;

  (void)nexus_strings_string_builder_append_formatted(&text, "rules/%s/root", directory);
  roots[0] = root;
  error    = fi_compile(context, module, roots, 1U, NULL, 0U, NULL, &compilation);
  FI_TEST_REQUIRE_FOR(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, directory);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "a valid fixture did not compile");

  return compilation;
}

/* The module graph, its imports and its declarations, read through the accessors. */
static void fi_modules_accessors_check(const FiCompileContext *context) {
  FormaInterfaceCompilation       *compilation;
  const FormaInterfaceModule      *module;
  const FormaInterfaceImport      *import;
  const FormaInterfaceDeclaration *declaration;
  FormaInterfacePosition           position;

  /* Two module imports, one with an alias, in dependency order: Lib and Util.Math before App. */
  compilation = fi_rule_compile(context, "module-import", "App");
  FI_TEST_REQUIRE(forma_interface_compilation_module_count_get(compilation) == 3U);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_name_get(forma_interface_compilation_module_at(compilation, 0U)), "Lib"));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_name_get(forma_interface_compilation_module_at(compilation, 1U)), "Util.Math"));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_name_get(forma_interface_compilation_module_at(compilation, 2U)), "App"));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_path_get(forma_interface_compilation_module_at(compilation, 1U)),
                                 "rules/module-import/root/Util/Math.fidl"));
  module = forma_interface_compilation_module_at(compilation, 2U);
  FI_TEST_REQUIRE(forma_interface_module_usable_get(module));
  FI_TEST_REQUIRE(forma_interface_module_import_count_get(module) == 2U);
  import = forma_interface_module_import_at(module, 0U);
  FI_TEST_REQUIRE(forma_interface_module_import_kind_get(import) == FORMA_INTERFACE_IMPORT_MODULE);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_import_module_get(import), "Lib"));
  FI_TEST_REQUIRE(forma_interface_module_import_name_get(import) == NULL);
  FI_TEST_REQUIRE(forma_interface_module_import_alias_get(import) == NULL);
  FI_TEST_REQUIRE(!forma_interface_module_import_exported_get(import));
  forma_interface_module_position_get(module, forma_interface_module_import_offset_get(import), &position);
  FI_TEST_REQUIRE(position.line == 3U && position.column == 8U);
  import = forma_interface_module_import_at(module, 1U);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_import_module_get(import), "Util.Math"));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_import_alias_get(import), "M"));
  FI_TEST_REQUIRE(forma_interface_module_declaration_count_get(module) == 1U);
  declaration = forma_interface_module_declaration_at(module, 0U);
  FI_TEST_REQUIRE(forma_interface_module_declaration_kind_get(declaration) == FORMA_INTERFACE_DECLARATION_PRIMITIVE);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_declaration_kind_name_get(FORMA_INTERFACE_DECLARATION_PRIMITIVE), "type"));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_declaration_name_get(declaration), "local"));
  FI_TEST_REQUIRE(forma_interface_module_declaration_exported_get(declaration));
  FI_TEST_REQUIRE(forma_interface_module_declaration_documentation_get(declaration) == NULL);
  /* Documentation is the text between the quotes, and an unexported declaration is still listed. */
  module = forma_interface_compilation_module_at(compilation, 0U);
  FI_TEST_REQUIRE(forma_interface_module_declaration_count_get(module) == 3U);
  FI_TEST_REQUIRE(
      fi_text_equals(forma_interface_module_declaration_documentation_get(forma_interface_module_declaration_at(module, 0U)), "The first type."));
  FI_TEST_REQUIRE(!forma_interface_module_declaration_exported_get(forma_interface_module_declaration_at(module, 2U)));
  forma_interface_compilation_destroy(compilation);

  /* A named import with an alias and one without; a list is one import per name. */
  compilation = fi_rule_compile(context, "named-import", "App");
  module      = forma_interface_compilation_module_at(compilation, 1U);
  FI_TEST_REQUIRE(forma_interface_module_import_count_get(module) == 2U);
  import = forma_interface_module_import_at(module, 0U);
  FI_TEST_REQUIRE(forma_interface_module_import_kind_get(import) == FORMA_INTERFACE_IMPORT_NAMED);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_import_module_get(import), "Lib"));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_import_name_get(import), "alpha"));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_import_alias_get(import), "a"));
  import = forma_interface_module_import_at(module, 1U);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_import_name_get(import), "beta"));
  FI_TEST_REQUIRE(forma_interface_module_import_alias_get(import) == NULL);
  forma_interface_compilation_destroy(compilation);

  /* A wildcard names no thing, only a module. */
  compilation = fi_rule_compile(context, "wildcard-import", "App");
  import      = forma_interface_module_import_at(forma_interface_compilation_module_at(compilation, 1U), 0U);
  FI_TEST_REQUIRE(forma_interface_module_import_kind_get(import) == FORMA_INTERFACE_IMPORT_WILDCARD);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_import_module_get(import), "Lib"));
  FI_TEST_REQUIRE(forma_interface_module_import_name_get(import) == NULL);
  forma_interface_compilation_destroy(compilation);

  /* A re-export is an exported named import, and it can be imported again. */
  compilation = fi_rule_compile(context, "reexport", "App");
  FI_TEST_REQUIRE(forma_interface_compilation_module_count_get(compilation) == 3U);
  FI_TEST_REQUIRE(
      forma_interface_module_import_exported_get(forma_interface_module_import_at(forma_interface_compilation_module_at(compilation, 1U), 0U)));
  FI_TEST_REQUIRE(
      !forma_interface_module_import_exported_get(forma_interface_module_import_at(forma_interface_compilation_module_at(compilation, 2U), 0U)));
  forma_interface_compilation_destroy(compilation);

  /* A module reached twice is loaded once, and comes before everything that imports it. */
  compilation = fi_rule_compile(context, "diamond", "App");
  FI_TEST_REQUIRE(forma_interface_compilation_module_count_get(compilation) == 4U);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_name_get(forma_interface_compilation_module_at(compilation, 0U)), "Base"));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_name_get(forma_interface_compilation_module_at(compilation, 3U)), "App"));
  forma_interface_compilation_destroy(compilation);
}

static int fi_modules_run(void) {
  FiCompileContext context = fi_compile_context_create();
  uint32           i;

  for (i = 0U; i < (uint32)(NEXUS_SIZEOF(fi_rule_cases) / NEXUS_SIZEOF(fi_rule_cases[0])); i++) {
    fi_rule_case_run(&context, &fi_rule_cases[i]);
  }

  fi_modules_accessors_check(&context);
  fi_compile_context_destroy(&context);

  return fi_test_failures == 0 ? 0 : 1;
}

/* ---------------------------------------------------------------------------- */
/* PATHS                                                                        */
/* ---------------------------------------------------------------------------- */

/* A compilation that must fail with an environment error, which leaves no compilation behind. */
static void fi_paths_error_require(const FiCompileContext *context, const char *module, const char *const *roots, uint32 root_count,
                                   const FormaInterfaceModuleMapping *mappings, uint32 mapping_count, NexusErrorCode expected_code,
                                   const char *label) {
  FormaInterfaceCompilation *compilation = NULL;
  NexusError                *error;

  error = fi_compile(context, module, roots, root_count, mappings, mapping_count, NULL, &compilation);
  FI_TEST_REQUIRE_FOR(error->code != GLOBAL_NEXUS_ERROR_SUCCESS, label);
  FI_TEST_REQUIRE_FOR(error->code == expected_code, label);
  FI_TEST_REQUIRE_FOR(compilation == NULL, label);

  if (compilation != NULL) {
    forma_interface_compilation_destroy(compilation);
  }
}

static int fi_paths_run(void) {
  static const char *const    roots[]         = {"roots/a"};
  static const char *const    slash_roots[]   = {"roots/a/"};
  static const char *const    invalid_names[] = {"..",  "a/b",         "A..B", ".A",      "A.",           "",    "9A",
                                                 "A-B", "/etc/passwd", "A B",  "../Real", "Real/../Real", "A\\B"};
  FiCompileContext            context         = fi_compile_context_create();
  FormaInterfaceModuleMapping mapping;
  FormaInterfaceCompilation  *compilation;
  NexusError                 *error;
  const char                 *long_roots[1];
  NexusPath                   nul_path;
  char                       *long_root;
  uint32                      i;

  /* A symbolic link, a directory and a path that is not there are environment errors and not crashes. */
  fi_paths_error_require(&context, "Linked", roots, 1U, NULL, 0U, GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE, "symbolic link");
  fi_paths_error_require(&context, "Dir", roots, 1U, NULL, 0U, GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE, "directory named like a module");
  /* The same inside a graph that was partly loaded: what was loaded before is released. */
  fi_paths_error_require(&context, "Imports", roots, 1U, NULL, 0U, GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE, "imported symbolic link");
  fi_paths_error_require(&context, "ImportsDir", roots, 1U, NULL, 0U, GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE, "imported directory");
  mapping.module = "Mapped";
  mapping.path   = "roots/a/Absent.fidl";
  fi_paths_error_require(&context, "Mapped", NULL, 0U, &mapping, 1U, GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE,
                         "mapping to a missing file");
  mapping.path = "roots/a/Dir.fidl";
  fi_paths_error_require(&context, "Mapped", NULL, 0U, &mapping, 1U, GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE, "mapping to a directory");
  mapping.path = "roots/a/Linked.fidl";
  fi_paths_error_require(&context, "Mapped", NULL, 0U, &mapping, 1U, GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE,
                         "mapping to a symbolic link");

  /* A name that is not identifiers separated by single dots cannot be turned into a path at all. */
  for (i = 0U; i < (uint32)(NEXUS_SIZEOF(invalid_names) / NEXUS_SIZEOF(invalid_names[0])); i++) {
    fi_paths_error_require(&context, invalid_names[i], roots, 1U, NULL, 0U, GLOBAL_FORMA_INTERFACE_COMPILATION_INVALID_NAME, invalid_names[i]);
  }

  mapping.module = "../Escape";
  mapping.path   = "roots/a/Ok.fidl";
  fi_paths_error_require(&context, "Ok", roots, 1U, &mapping, 1U, GLOBAL_FORMA_INTERFACE_COMPILATION_INVALID_NAME, "mapped name that escapes");

  /* Only the roots are searched: a file in the working directory is not found, and neither is anything when there is no root. */
  error = fi_compile(&context, "Local", roots, 1U, NULL, 0U, NULL, &compilation);
  FI_TEST_REQUIRE(error->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  FI_TEST_REQUIRE(!forma_interface_compilation_accepted_get(compilation));
  FI_TEST_REQUIRE(fi_diagnostics_with_code_count(compilation, FORMA_INTERFACE_DIAGNOSTIC_MODULE_UNRESOLVED) == 1U);
  forma_interface_compilation_destroy(compilation);
  error = fi_compile(&context, "Ok", NULL, 0U, NULL, 0U, NULL, &compilation);
  FI_TEST_REQUIRE(error->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  FI_TEST_REQUIRE(fi_diagnostics_with_code_count(compilation, FORMA_INTERFACE_DIAGNOSTIC_MODULE_UNRESOLVED) == 1U);
  forma_interface_compilation_destroy(compilation);

  /* A module under a root, with and without a trailing separator on the root. */
  error = fi_compile(&context, "Ok", roots, 1U, NULL, 0U, NULL, &compilation);
  FI_TEST_REQUIRE(error->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  FI_TEST_REQUIRE(forma_interface_compilation_accepted_get(compilation));
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_path_get(forma_interface_compilation_module_at(compilation, 0U)), "roots/a/Ok.fidl"));
  forma_interface_compilation_destroy(compilation);
  error = fi_compile(&context, "Ok", slash_roots, 1U, NULL, 0U, NULL, &compilation);
  FI_TEST_REQUIRE(error->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  FI_TEST_REQUIRE(fi_text_equals(forma_interface_module_path_get(forma_interface_compilation_module_at(compilation, 0U)), "roots/a/Ok.fidl"));
  forma_interface_compilation_destroy(compilation);

  /* A root and a name that do not fit one path. */
  long_root = (char *)nexus_memory_allocate(5001U);
  nexus_memory_bytes_set(long_root, 5000U, (byte)'x');
  long_root[5000] = '\0';
  long_roots[0]   = long_root;
  fi_paths_error_require(&context, "Ok", long_roots, 1U, NULL, 0U, GLOBAL_FORMA_INTERFACE_COMPILATION_PATH_TOO_LONG, "root over the path limit");
  nexus_memory_deallocate(long_root);

  /* A NUL byte in a source is a lexical error, not the end of the text; the file is written here because CMake cannot write one. */
  nul_path = nexus_filesystem_path_create("roots/a/Nul.fidl");
  error    = nexus_filesystem_text_write(&nul_path, "module Nul;\n\0export", 19U);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "the NUL fixture could not be written");
  error = fi_compile(&context, "Nul", roots, 1U, NULL, 0U, NULL, &compilation);
  FI_TEST_REQUIRE(error->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  FI_TEST_REQUIRE(!forma_interface_compilation_accepted_get(compilation));
  FI_TEST_REQUIRE(forma_interface_compilation_diagnostic_count_get(compilation) >= 1U);
  forma_interface_compilation_destroy(compilation);

  fi_compile_context_destroy(&context);

  return fi_test_failures == 0 ? 0 : 1;
}

/* ---------------------------------------------------------------------------- */
/* LIMITS                                                                       */
/* ---------------------------------------------------------------------------- */

/* Writes text to a file below the directory; any failure ends the test, since the fixture is then missing. */
static void fi_limits_file_write(const char *directory, const char *name, const char *text, uint_large length) {
  char               path_text[512];
  NexusStringBuilder builder = nexus_strings_string_builder_create_fixed(path_text, NEXUS_SIZEOF(path_text));
  NexusPath          path;
  NexusError        *error;

  (void)nexus_strings_string_builder_append_formatted(&builder, "%s/%s.fidl", directory, name);
  path  = nexus_filesystem_path_create(path_text);
  error = nexus_filesystem_text_write(&path, text, length);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "a limits fixture could not be written");
}

/* Writes a chain of modules C0 -> C1 -> ... -> C(count-1), each importing the next. */
static void fi_limits_chain_write(const char *directory, uint32 count) {
  char               name[32];
  char               text[128];
  NexusStringBuilder builder;
  uint32             i;

  for (i = 0U; i < count; i++) {
    builder = nexus_strings_string_builder_create_fixed(name, NEXUS_SIZEOF(name));
    (void)nexus_strings_string_builder_append_formatted(&builder, "C%u", (unsigned int)i);
    builder = nexus_strings_string_builder_create_fixed(text, NEXUS_SIZEOF(text));
    (void)nexus_strings_string_builder_append_formatted(&builder, "module C%u;\n", (unsigned int)i);

    if (i + 1U < count) {
      (void)nexus_strings_string_builder_append_formatted(&builder, "import C%u;\n", (unsigned int)(i + 1U));
    }

    fi_limits_file_write(directory, name, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  }
}

/* Writes App importing leaves L0 ... L(count-1), which makes count + 1 modules at depth one. */
static void fi_limits_wide_write(const char *directory, uint32 count) {
  char               name[32];
  char               text[64];
  NexusStringBuilder builder = nexus_strings_string_builder_create_growable(1024U);
  NexusStringBuilder leaf;
  uint32             i;

  (void)nexus_strings_string_builder_append(&builder, "module App;\n");

  for (i = 0U; i < count; i++) {
    (void)nexus_strings_string_builder_append_formatted(&builder, "import L%u;\n", (unsigned int)i);
    leaf = nexus_strings_string_builder_create_fixed(name, NEXUS_SIZEOF(name));
    (void)nexus_strings_string_builder_append_formatted(&leaf, "L%u", (unsigned int)i);
    leaf = nexus_strings_string_builder_create_fixed(text, NEXUS_SIZEOF(text));
    (void)nexus_strings_string_builder_append_formatted(&leaf, "module L%u;\n", (unsigned int)i);
    fi_limits_file_write(directory, name, nexus_strings_string_builder_string_get(&leaf), nexus_strings_string_builder_length_get(&leaf));
  }

  fi_limits_file_write(directory, "App", nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  nexus_strings_string_builder_destroy(&builder);
}

/* Compiles a module of the directory under limits; the compilation must exist. */
static FormaInterfaceCompilation *fi_limits_compile(const FiCompileContext *context, const char *directory, const char *module,
                                                    const FormaInterfaceLimits *limits) {
  const char                *roots[1];
  FormaInterfaceCompilation *compilation = NULL;
  NexusError                *error;

  roots[0] = directory;
  error    = fi_compile(context, module, roots, 1U, NULL, 0U, limits, &compilation);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "a limits compilation failed with an environment error");

  return compilation;
}

/* A limit is respected when the value at the limit is accepted and the value after it gives the diagnostic, exactly once. */
static void fi_limits_outcome_require(const FormaInterfaceCompilation *compilation, boolean accepted, FormaInterfaceDiagnosticCode code,
                                      const char *label) {
  FI_TEST_REQUIRE_FOR(forma_interface_compilation_accepted_get(compilation) == accepted, label);
  FI_TEST_REQUIRE_FOR(fi_diagnostics_with_code_count(compilation, code) == (accepted ? 0U : 1U), label);
  FI_TEST_REQUIRE_FOR(forma_interface_compilation_diagnostic_count_get(compilation) == (accepted ? 0U : 1U), label);
}

static int fi_limits_run(const char *directory) {
  FiCompileContext           context = fi_compile_context_create();
  FormaInterfaceLimits       limits;
  FormaInterfaceDescription  defaults = forma_interface_compilation_description_default();
  FormaInterfaceCompilation *compilation;
  NexusStringBuilder         text;
  uint32                     count;
  uint_large                 size;
  uint_large                 i;

  /* The defaults are the documented values, and zero asks for them. */
  FI_TEST_REQUIRE(defaults.structure_size == NEXUS_SIZEOF(defaults));
  FI_TEST_REQUIRE(defaults.limits.source_size == (uint_large)16U * 1024U * 1024U);
  FI_TEST_REQUIRE(defaults.limits.module_count == 256U);
  FI_TEST_REQUIRE(defaults.limits.import_depth == 64U);
  FI_TEST_REQUIRE(defaults.limits.nesting_depth == 128U);
  FI_TEST_REQUIRE(defaults.limits.diagnostic_count == 1000U);

  /* Source size 4096: files of 4095, 4096 and 4097 bytes. */
  nexus_memory_bytes_clear(&limits, NEXUS_SIZEOF(limits));
  limits.source_size = 4096U;

  for (size = 4095U; size <= 4097U; size++) {
    text = nexus_strings_string_builder_create_growable(size + 16U);
    (void)nexus_strings_string_builder_append(&text, "module Big;\n//");

    for (i = nexus_strings_string_builder_length_get(&text); i + 1U < size; i++) {
      (void)nexus_strings_string_builder_append(&text, "x");
    }

    (void)nexus_strings_string_builder_append(&text, "\n");
    FI_TEST_REQUIRE(nexus_strings_string_builder_length_get(&text) == size);
    fi_limits_file_write(directory, "Big", nexus_strings_string_builder_string_get(&text), nexus_strings_string_builder_length_get(&text));
    nexus_strings_string_builder_destroy(&text);
    compilation = fi_limits_compile(&context, directory, "Big", &limits);
    fi_limits_outcome_require(compilation, size <= 4096U, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_SOURCE, "source size");
    forma_interface_compilation_destroy(compilation);
  }

  /* Module count 4: chains of 3, 4 and 5 modules. */
  nexus_memory_bytes_clear(&limits, NEXUS_SIZEOF(limits));
  limits.module_count = 4U;

  for (count = 3U; count <= 5U; count++) {
    fi_limits_chain_write(directory, count);
    compilation = fi_limits_compile(&context, directory, "C0", &limits);
    fi_limits_outcome_require(compilation, count <= 4U, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_MODULES, "module count");
    forma_interface_compilation_destroy(compilation);
  }

  /* Import depth 3: the last module of a chain of 3, 4 and 5 modules is at depth 2, 3 and 4. */
  nexus_memory_bytes_clear(&limits, NEXUS_SIZEOF(limits));
  limits.import_depth = 3U;

  for (count = 3U; count <= 5U; count++) {
    fi_limits_chain_write(directory, count);
    compilation = fi_limits_compile(&context, directory, "C0", &limits);
    fi_limits_outcome_require(compilation, count <= 4U, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_IMPORT_DEPTH, "import depth");
    forma_interface_compilation_destroy(compilation);
  }

  /* Nesting depth 8: parentheses nested 7, 8 and 9 deep. */
  nexus_memory_bytes_clear(&limits, NEXUS_SIZEOF(limits));
  limits.nesting_depth = 8U;

  for (count = 7U; count <= 9U; count++) {
    text = nexus_strings_string_builder_create_growable(256U);
    (void)nexus_strings_string_builder_append(&text, "module Deep;\nconst uint8 X = ");

    for (i = 0U; i < count; i++) {
      (void)nexus_strings_string_builder_append(&text, "(");
    }

    (void)nexus_strings_string_builder_append(&text, "1");

    for (i = 0U; i < count; i++) {
      (void)nexus_strings_string_builder_append(&text, ")");
    }

    (void)nexus_strings_string_builder_append(&text, ";\n");
    fi_limits_file_write(directory, "Deep", nexus_strings_string_builder_string_get(&text), nexus_strings_string_builder_length_get(&text));
    nexus_strings_string_builder_destroy(&text);
    compilation = fi_limits_compile(&context, directory, "Deep", &limits);
    fi_limits_outcome_require(compilation, count <= 8U, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_NESTING, "nesting depth");
    forma_interface_compilation_destroy(compilation);
  }

  /* Diagnostic count 3: sources with 2, 3 and 4 problems keep 2, 3 and 3 and, past the limit, end with one limit diagnostic. */
  nexus_memory_bytes_clear(&limits, NEXUS_SIZEOF(limits));
  limits.diagnostic_count = 3U;

  for (count = 2U; count <= 4U; count++) {
    text = nexus_strings_string_builder_create_growable(256U);
    (void)nexus_strings_string_builder_append(&text, "module Noisy;\n");

    for (i = 0U; i < count; i++) {
      (void)nexus_strings_string_builder_append_formatted(&text, "import Missing%u;\n", (unsigned int)i);
    }

    fi_limits_file_write(directory, "Noisy", nexus_strings_string_builder_string_get(&text), nexus_strings_string_builder_length_get(&text));
    nexus_strings_string_builder_destroy(&text);
    compilation = fi_limits_compile(&context, directory, "Noisy", &limits);
    FI_TEST_REQUIRE(forma_interface_compilation_diagnostic_count_get(compilation) == (count <= 3U ? count : 4U));
    FI_TEST_REQUIRE(fi_diagnostics_with_code_count(compilation, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_DIAGNOSTICS) == (count <= 3U ? 0U : 1U));
    FI_TEST_REQUIRE(fi_diagnostics_with_code_count(compilation, FORMA_INTERFACE_DIAGNOSTIC_MODULE_UNRESOLVED) == (count <= 3U ? count : 3U));

    if (count > 3U) {
      /* The limit diagnostic belongs to no file and comes last. */
      const FormaInterfaceDiagnostic *last = forma_interface_compilation_diagnostic_at(compilation, 3U);

      FI_TEST_REQUIRE(last->code == FORMA_INTERFACE_DIAGNOSTIC_LIMIT_DIAGNOSTICS);
      FI_TEST_REQUIRE(last->path[0] == '\0');
    }

    forma_interface_compilation_destroy(compilation);
  }

  /* Zero is the default: the same boundaries at 256 modules, 64 imports deep, 128 brackets and 1000 diagnostics. */
  nexus_memory_bytes_clear(&limits, NEXUS_SIZEOF(limits));

  for (count = 255U; count <= 256U; count++) {
    fi_limits_wide_write(directory, count);
    compilation = fi_limits_compile(&context, directory, "App", &limits);
    fi_limits_outcome_require(compilation, count <= 255U, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_MODULES, "default module count");
    forma_interface_compilation_destroy(compilation);
  }

  for (count = 65U; count <= 66U; count++) {
    fi_limits_chain_write(directory, count);
    compilation = fi_limits_compile(&context, directory, "C0", &limits);
    fi_limits_outcome_require(compilation, count <= 65U, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_IMPORT_DEPTH, "default import depth");
    forma_interface_compilation_destroy(compilation);
  }

  for (count = 128U; count <= 129U; count++) {
    text = nexus_strings_string_builder_create_growable(512U);
    (void)nexus_strings_string_builder_append(&text, "module Deep;\nconst uint8 X = ");

    for (i = 0U; i < count; i++) {
      (void)nexus_strings_string_builder_append(&text, "(");
    }

    (void)nexus_strings_string_builder_append(&text, "1");

    for (i = 0U; i < count; i++) {
      (void)nexus_strings_string_builder_append(&text, ")");
    }

    (void)nexus_strings_string_builder_append(&text, ";\n");
    fi_limits_file_write(directory, "Deep", nexus_strings_string_builder_string_get(&text), nexus_strings_string_builder_length_get(&text));
    nexus_strings_string_builder_destroy(&text);
    compilation = fi_limits_compile(&context, directory, "Deep", &limits);
    fi_limits_outcome_require(compilation, count <= 128U, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_NESTING, "default nesting depth");
    forma_interface_compilation_destroy(compilation);
  }

  for (count = 1000U; count <= 1001U; count++) {
    text = nexus_strings_string_builder_create_growable(32768U);
    (void)nexus_strings_string_builder_append(&text, "module Noisy;\n");

    for (i = 0U; i < count; i++) {
      (void)nexus_strings_string_builder_append_formatted(&text, "import Missing%u;\n", (unsigned int)i);
    }

    fi_limits_file_write(directory, "Noisy", nexus_strings_string_builder_string_get(&text), nexus_strings_string_builder_length_get(&text));
    nexus_strings_string_builder_destroy(&text);
    compilation = fi_limits_compile(&context, directory, "Noisy", &limits);
    FI_TEST_REQUIRE(forma_interface_compilation_diagnostic_count_get(compilation) == (count == 1000U ? 1000U : 1001U));
    FI_TEST_REQUIRE(fi_diagnostics_with_code_count(compilation, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_DIAGNOSTICS) == (count == 1000U ? 0U : 1U));
    forma_interface_compilation_destroy(compilation);
  }

  fi_compile_context_destroy(&context);

  return fi_test_failures == 0 ? 0 : 1;
}

/* ---------------------------------------------------------------------------- */
/* INSPECT                                                                      */
/* ---------------------------------------------------------------------------- */

static int fi_inspect_run(const char *root, int module_count, char **modules) {
  FiCompileContext           context = fi_compile_context_create();
  const char                *roots[1];
  FormaInterfaceCompilation *compilation;
  NexusStringBuilder         text;
  NexusError                *error;
  int                        i;

  roots[0] = root;

  for (i = 0; i < module_count; i++) {
    error = fi_compile(&context, modules[i], roots, 1U, NULL, 0U, NULL, &compilation);
    NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "inspect: the compilation failed with an environment error");
    text  = nexus_strings_string_builder_create_growable(4096U);
    error = forma_interface_inspect_write(compilation, &text);
    NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "inspect: the text could not be written");

    if (i != 0) {
      (void)nexus_stdio_stdout_write_cstring("--\n");
    }

    (void)nexus_stdio_stdout_write_cstring(nexus_strings_string_builder_string_get(&text));
    nexus_strings_string_builder_destroy(&text);
    forma_interface_compilation_destroy(compilation);
  }

  fi_compile_context_destroy(&context);

  return 0;
}

int main(int argument_count, char **arguments) {
  if (argument_count >= 2 && nexus_strings_string_equals(arguments[1], "modules")) {
    return fi_modules_run();
  }

  if (argument_count >= 2 && nexus_strings_string_equals(arguments[1], "paths")) {
    return fi_paths_run();
  }

  if (argument_count >= 3 && nexus_strings_string_equals(arguments[1], "limits")) {
    return fi_limits_run(arguments[2]);
  }

  if (argument_count >= 4 && nexus_strings_string_equals(arguments[1], "inspect")) {
    return fi_inspect_run(arguments[2], argument_count - 3, &arguments[3]);
  }

  (void)nexus_stdio_stderr_write_cstring("usage: fi_compiler_tests modules | paths | limits <directory> | inspect <root> <module>...\n");

  return 2;
}
