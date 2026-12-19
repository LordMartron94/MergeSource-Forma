#include <nexus.h>
#include <echo.h>

#include <forma_interface.h>

/*
Checks an interface module and everything it imports:
  forma_interface check --root <directory>... --module <name> [--map <name>=<file>]...
Exit status: 0 when the modules are valid, 1 when they have diagnostics, 2 for a wrong command line or a file that cannot be read.
Diagnostics go to standard error as path:line:column: severity: message.
*/

#define FORMA_INTERFACE_TOOL_STATUS_VALID       0
#define FORMA_INTERFACE_TOOL_STATUS_DIAGNOSTICS 1
#define FORMA_INTERFACE_TOOL_STATUS_FAILURE     2

static int forma_interface_tool_usage(const char *reason) {
  (void)nexus_stdio_stderr_write_formatted("forma_interface: %s\n"
                                           "usage: forma_interface check --root <directory>... --module <name> [--map <name>=<file>]...\n",
                                           reason);

  return FORMA_INTERFACE_TOOL_STATUS_FAILURE;
}

static int forma_interface_tool_report(const NexusError *error) {
  (void)nexus_stdio_stderr_write_formatted("forma_interface: %s\n", error->message);

  return FORMA_INTERFACE_TOOL_STATUS_FAILURE;
}

static int forma_interface_tool_check(int argument_count, char **arguments) {
  FormaInterfaceDescription    description = forma_interface_compilation_description_default();
  FormaInterfaceModuleMapping *mappings;
  FormaInterfaceRuntime       *runtime;
  FormaInterfaceCompilation   *compilation;
  NexusDataArena               arena;
  EchoRuntime                 *echo;
  NexusError                  *error;
  const char                 **roots;
  const char                  *equals;
  uint32                       root_count    = 0U;
  uint32                       mapping_count = 0U;
  uint32                       count;
  uint32                       i;
  int                          index;
  int                          status;

  roots    = (const char **)nexus_memory_allocate((uint_large)argument_count * NEXUS_SIZEOF(*roots));
  mappings = (FormaInterfaceModuleMapping *)nexus_memory_allocate((uint_large)argument_count * NEXUS_SIZEOF(*mappings));
  nexus_data_arena_initialize(&arena);
  status = FORMA_INTERFACE_TOOL_STATUS_VALID;

  for (index = 2; index < argument_count && status == FORMA_INTERFACE_TOOL_STATUS_VALID; index += 2) {
    if (index + 1 >= argument_count) {
      status = forma_interface_tool_usage("an option has no value");
    } else if (nexus_strings_string_equals(arguments[index], "--root")) {
      roots[root_count] = arguments[index + 1];
      root_count += 1U;
    } else if (nexus_strings_string_equals(arguments[index], "--module")) {
      description.module = arguments[index + 1];
    } else if (nexus_strings_string_equals(arguments[index], "--map")) {
      equals = arguments[index + 1];

      while (*equals != '\0' && *equals != '=') {
        equals++;
      }

      if (*equals == '\0' || equals == arguments[index + 1]) {
        status = forma_interface_tool_usage("--map needs <name>=<file>");
      } else {
        mappings[mapping_count].module = nexus_data_arena_text_copy(&arena, arguments[index + 1], (uint_large)(equals - arguments[index + 1]));
        mappings[mapping_count].path   = equals + 1;
        mapping_count += 1U;
      }
    } else {
      status = forma_interface_tool_usage("unknown option");
    }
  }

  if (status == FORMA_INTERFACE_TOOL_STATUS_VALID && description.module == NULL) {
    status = forma_interface_tool_usage("--module is required");
  }

  if (status == FORMA_INTERFACE_TOOL_STATUS_VALID) {
    description.roots         = roots;
    description.root_count    = root_count;
    description.mappings      = mappings;
    description.mapping_count = mapping_count;
    error                     = echo_runtime_create(NULL, &echo);
    NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "forma_interface: echo_runtime_create failed");
    runtime = forma_interface_runtime_create(echo, NULL);
    error   = forma_interface_compilation_create(runtime, &description, &compilation);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      status = forma_interface_tool_report(error);
    } else {
      count = forma_interface_compilation_diagnostic_count_get(compilation);

      for (i = 0U; i < count; i++) {
        const FormaInterfaceDiagnostic *diagnostic = forma_interface_compilation_diagnostic_at(compilation, i);

        if (diagnostic->path[0] == '\0') {
          (void)nexus_stdio_stderr_write_formatted("forma_interface: %s: %s\n", forma_interface_diagnostic_severity_name_get(diagnostic->severity),
                                                   diagnostic->message);
        } else {
          (void)nexus_stdio_stderr_write_formatted("%s:%u:%u: %s: %s\n", diagnostic->path, (unsigned int)diagnostic->position.line,
                                                   (unsigned int)diagnostic->position.column,
                                                   forma_interface_diagnostic_severity_name_get(diagnostic->severity), diagnostic->message);
        }
      }

      status = forma_interface_compilation_accepted_get(compilation) ? FORMA_INTERFACE_TOOL_STATUS_VALID : FORMA_INTERFACE_TOOL_STATUS_DIAGNOSTICS;
      forma_interface_compilation_destroy(compilation);
    }

    forma_interface_runtime_destroy(runtime);
    error = echo_runtime_close(echo);
    NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "forma_interface: echo_runtime_close failed");
    echo_runtime_destroy(echo);
  }

  nexus_data_arena_release(&arena);
  nexus_memory_deallocate(mappings);
  nexus_memory_deallocate((void *)roots);

  return status;
}

int main(int argument_count, char **arguments) {
  if (argument_count < 2 || !nexus_strings_string_equals(arguments[1], "check")) {
    return forma_interface_tool_usage("the command must be check");
  }

  return forma_interface_tool_check(argument_count, arguments);
}
