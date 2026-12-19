#include <nexus.h>
#include <echo.h>
#include <logos.h>

#include <forma_interface.h>

#include "./fi_internal.h"

FormaInterfaceRuntime *forma_interface_runtime_create(EchoRuntime *echo, EchoSystem *parent_system) {
  FormaInterfaceRuntime *runtime;
  NexusError            *error;

  NEXUS_PROGRAM_PRECONDITION(echo != NULL, "forma_interface_runtime_create: NULL echo");

  runtime          = (FormaInterfaceRuntime *)nexus_memory_allocate(NEXUS_SIZEOF(*runtime));
  runtime->logos   = logos_runtime_create(echo, parent_system);
  runtime->grammar = NULL;
  error            = forma_interface_grammar_create(runtime->logos, NULL, &runtime->grammar);

  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "forma_interface_runtime_create: the built-in grammar does not compile");

  return runtime;
}

void forma_interface_runtime_destroy(FormaInterfaceRuntime *runtime) {
  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "forma_interface_runtime_destroy: NULL runtime");

  forma_interface_grammar_destroy(runtime->grammar);
  logos_runtime_destroy(runtime->logos);
  nexus_memory_deallocate(runtime);
}
