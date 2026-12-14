#include <nexus.h>
#include <echo.h>

#include <forma.h>

/*
Writes the C header for the types declared in a file:
  forma_codegen <declarations> <prefix> <header>
*/

static int forma_codegen_tool_report(NexusError *error, const char *what) {
  char text[2048];

  (void)nexus_program_errors_error_print(error, text, NEXUS_SIZEOF(text));
  (void)nexus_stdio_stderr_write_formatted("forma_codegen: %s: %s\n", what, text);

  return 1;
}

static int forma_codegen_tool_run(FormaRuntime *runtime, const char *declarations, const char *prefix, const char *header) {
  NexusPath              input = nexus_filesystem_path_create(declarations);
  NexusPath              output;
  NexusStringBuilder     builder;
  FormaTypeDefinitionID *types;
  NexusError            *error;
  char                  *source;
  uint_large             length;
  uint16                 count;
  uint16                 i;
  int                    status = 0;

  error = nexus_filesystem_text_read_allocated(&input, &source, &length);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return forma_codegen_tool_report(error, declarations);
  }

  error = forma_parser_declarations_register(runtime, source, NULL);
  nexus_memory_deallocate(source);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return forma_codegen_tool_report(error, declarations);
  }

  count = (uint16)(forma_runtime_type_definition_count_get(runtime) - FBTD_COUNT);

  if (count == 0U) {
    (void)nexus_stdio_stderr_write_formatted("forma_codegen: %s declares no types\n", declarations);

    return 1;
  }

  types = (FormaTypeDefinitionID *)nexus_memory_allocate(count * NEXUS_SIZEOF(*types));

  for (i = 0U; i < count; i++) {
    types[i] = (FormaTypeDefinitionID)(FBTD_COUNT + i);
  }

  builder = nexus_strings_string_builder_create_growable(4096U);
  error   = forma_codegen_header_write(runtime, types, count, prefix, &builder);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    output = nexus_filesystem_path_create(header);
    error =
        nexus_filesystem_text_write(&output, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    status = forma_codegen_tool_report(error, header);
  }

  nexus_strings_string_builder_destroy(&builder);
  nexus_memory_deallocate(types);

  return status;
}

int main(int argument_count, char **arguments) {
  EchoRuntime  *echo = NULL;
  FormaRuntime *runtime;
  NexusError   *error;
  int           status;

  if (argument_count != 4) {
    (void)nexus_stdio_stderr_write_cstring("usage: forma_codegen <declarations> <prefix> <header>\n");

    return 2;
  }

  error = echo_runtime_create(NULL, &echo);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return forma_codegen_tool_report(error, "logging");
  }

  runtime = forma_runtime_create(echo, NULL);
  status  = forma_codegen_tool_run(runtime, arguments[1], arguments[2], arguments[3]);
  forma_runtime_destroy(runtime);

  error = echo_runtime_close(echo);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return forma_codegen_tool_report(error, "logging");
  }

  echo_runtime_destroy(echo);

  return status;
}
