#include <nexus.h>
#include <echo.h>

#include <forma_interface.h>

/*
The three client examples of the interface compiler API. They are written as a client would write them and their
output is compared with committed text, so what the documentation shows is what runs.
  1  check an interface and list what it declares
  2  report every problem of a broken interface in one run, then recover with a corrected one
  3  the order in which things are created and destroyed, and what stays valid until then
Run from the fixtures directory: the roots are relative to it.
*/

static const char *const fi_example_roots[] = {"examples/roots"};

/* Example 1: the listing. Returns 0, or 2 for an environment failure. */
static int fi_example_listing(FormaInterfaceRuntime *runtime) {
  FormaInterfaceDescription  description = forma_interface_compilation_description_default();
  FormaInterfaceCompilation *compilation;
  NexusError                *error;
  uint32                     module_index;
  uint32                     index;
  int                        result = 0;

  description.module     = "Faustus";
  description.roots      = fi_example_roots;
  description.root_count = 1U;
  error                  = forma_interface_compilation_create(runtime, &description, &compilation);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    /* An environment fault (a file that cannot be read), not a bad interface. */
    (void)nexus_stdio_stderr_write_formatted("example 1: %s\n", error->message);

    return 2;
  }

  if (!forma_interface_compilation_accepted_get(compilation)) {
    result = 1;
  }

  for (module_index = 0U; result == 0 && module_index < forma_interface_compilation_module_count_get(compilation); module_index++) {
    const FormaInterfaceModule *module = forma_interface_compilation_module_at(compilation, module_index);

    (void)nexus_stdio_stdout_write_formatted("module %s (%s)\n", forma_interface_module_name_get(module), forma_interface_module_path_get(module));

    for (index = 0U; index < forma_interface_module_import_count_get(module); index++) {
      const FormaInterfaceImport *import = forma_interface_module_import_at(module, index);

      (void)nexus_stdio_stdout_write_formatted("  import %s from %s\n", forma_interface_module_import_name_get(import),
                                               forma_interface_module_import_module_get(import));
    }

    for (index = 0U; index < forma_interface_module_declaration_count_get(module); index++) {
      const FormaInterfaceDeclaration *declaration = forma_interface_module_declaration_at(module, index);

      (void)nexus_stdio_stdout_write_formatted(
          "  %s%s %s\n", forma_interface_module_declaration_exported_get(declaration) ? "export " : "",
          forma_interface_module_declaration_kind_name_get(forma_interface_module_declaration_kind_get(declaration)),
          forma_interface_module_declaration_name_get(declaration));
    }
  }

  /* The compilation owns every name that was printed. */
  forma_interface_compilation_destroy(compilation);

  return result;
}

/* Compiles a module and writes its diagnostics, as path:line:column: severity: message, to standard error. */
static int fi_example_diagnostics_report(FormaInterfaceRuntime *runtime, const char *module_name) {
  FormaInterfaceDescription  description = forma_interface_compilation_description_default();
  FormaInterfaceCompilation *compilation;
  NexusError                *error;
  uint32                     index;
  int                        result;

  description.module     = module_name;
  description.roots      = fi_example_roots;
  description.root_count = 1U;
  error                  = forma_interface_compilation_create(runtime, &description, &compilation);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    (void)nexus_stdio_stderr_write_formatted("example 2: %s\n", error->message);

    return 2;
  }

  for (index = 0U; index < forma_interface_compilation_diagnostic_count_get(compilation); index++) {
    const FormaInterfaceDiagnostic *diagnostic = forma_interface_compilation_diagnostic_at(compilation, index);

    (void)nexus_stdio_stderr_write_formatted("%s:%u:%u: %s: %s\n", diagnostic->path, (unsigned int)diagnostic->position.line,
                                             (unsigned int)diagnostic->position.column,
                                             forma_interface_diagnostic_severity_name_get(diagnostic->severity), diagnostic->message);
  }

  result = forma_interface_compilation_accepted_get(compilation) ? 0 : 1;

  if (result == 0) {
    (void)nexus_stdio_stdout_write_formatted("module %s is accepted\n", module_name);
  }

  forma_interface_compilation_destroy(compilation);

  return result;
}

/* Example 3: the lifetime, shown with real objects. Returns 0 when everything held. */
static int fi_example_lifetime(void) {
  FormaInterfaceDescription  description = forma_interface_compilation_description_default();
  FormaInterfaceRuntime     *runtime;
  FormaInterfaceCompilation *compilation;
  EchoRuntime               *echo;
  NexusError                *error;
  NexusStringBuilder         copy;
  char                       name[64];
  int                        result = 0;

  error = echo_runtime_create(NULL, &echo);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return 2;
  }

  runtime                = forma_interface_runtime_create(echo, NULL);
  description.module     = "Nexus";
  description.roots      = fi_example_roots;
  description.root_count = 1U;
  error                  = forma_interface_compilation_create(runtime, &description, &compilation);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    /* A name that must outlive the compilation is copied; every pointer the API returned dies with it. */
    copy = nexus_strings_string_builder_create_fixed(name, NEXUS_SIZEOF(name));
    (void)nexus_strings_string_builder_append(&copy, forma_interface_module_name_get(forma_interface_compilation_module_at(compilation, 0U)));
    forma_interface_compilation_destroy(compilation);
    (void)nexus_stdio_stdout_write_formatted("the module %s was copied before the compilation was destroyed\n", name);
  } else {
    result = 2;
  }

  /* Reverse order of creation: compilation, runtime, then the Echo runtime that the runtime borrowed. */
  forma_interface_runtime_destroy(runtime);
  error = echo_runtime_close(echo);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    result = 2;
  }

  echo_runtime_destroy(echo);

  return result;
}

int main(void) {
  FormaInterfaceRuntime *runtime;
  EchoRuntime           *echo;
  NexusError            *error;
  int                    result;

  error = echo_runtime_create(NULL, &echo);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return 2;
  }

  runtime = forma_interface_runtime_create(echo, NULL);
  result  = fi_example_listing(runtime);

  if (result == 0) {
    (void)nexus_stdio_stdout_write_cstring("--\n");
    /* The broken module reports several problems in one run; the exit status is not an error of the example. */
    result = fi_example_diagnostics_report(runtime, "Broken") == 1 ? 0 : 3;
  }

  if (result == 0) {
    (void)nexus_stdio_stderr_write_cstring("--\n");
    /* Recovery: fix the source and compile again, which gives a new compilation; the old one is never changed. */
    result = fi_example_diagnostics_report(runtime, "Fixed") == 0 ? 0 : 3;
  }

  forma_interface_runtime_destroy(runtime);
  error = echo_runtime_close(echo);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "echo_runtime_close failed");
  echo_runtime_destroy(echo);

  if (result == 0) {
    result = fi_example_lifetime();
  }

  return result;
}
