#include <nexus.h>
#include <forma_interface.h>

#include "./fi_internal.h"

FormaInterfaceDescription forma_interface_compilation_description_default(void) {
  FormaInterfaceDescription description;

  nexus_memory_bytes_clear(&description, NEXUS_SIZEOF(description));
  description.structure_size          = NEXUS_SIZEOF(description);
  description.limits.source_size      = FORMA_INTERFACE_LIMIT_SOURCE_SIZE_DEFAULT;
  description.limits.module_count     = FORMA_INTERFACE_LIMIT_MODULE_COUNT_DEFAULT;
  description.limits.import_depth     = FORMA_INTERFACE_LIMIT_IMPORT_DEPTH_DEFAULT;
  description.limits.nesting_depth    = FORMA_INTERFACE_LIMIT_NESTING_DEPTH_DEFAULT;
  description.limits.diagnostic_count = FORMA_INTERFACE_LIMIT_DIAGNOSTIC_COUNT_DEFAULT;

  return description;
}

/* Releases a compilation that was not finished or whose build failed; the arena goes last because it holds the modules. */
static void fi_compilation_dispose(FormaInterfaceCompilation *compilation) {
  forma_interface_diagnostic_list_release(&compilation->diagnostics);

  if (compilation->modules != NULL) {
    forma_interface_module_graph_release(compilation->modules, compilation->module_count);
  }

  if (compilation->override_grammar != NULL) {
    forma_interface_grammar_destroy(compilation->override_grammar);
  }

  nexus_data_arena_release(&compilation->arena);
  nexus_memory_deallocate(compilation);
}

NexusError *forma_interface_compilation_create(FormaInterfaceRuntime *runtime, const FormaInterfaceDescription *description,
                                               FormaInterfaceCompilation **out_compilation) {
  FormaInterfaceCompilation   *compilation;
  FormaInterfaceDescription    effective;
  const FormaInterfaceGrammar *grammar;
  NexusError                  *error;
  uint32                       i;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "forma_interface_compilation_create: NULL runtime");
  NEXUS_PROGRAM_PRECONDITION(description != NULL, "forma_interface_compilation_create: NULL description");
  NEXUS_PROGRAM_PRECONDITION(out_compilation != NULL, "forma_interface_compilation_create: NULL out_compilation");
  NEXUS_PROGRAM_PRECONDITION(description->structure_size == NEXUS_SIZEOF(*description), "forma_interface_compilation_create: wrong structure_size");
  NEXUS_PROGRAM_PRECONDITION(description->module != NULL, "forma_interface_compilation_create: NULL module");
  NEXUS_PROGRAM_PRECONDITION(description->roots != NULL || description->root_count == 0U, "forma_interface_compilation_create: NULL roots");
  NEXUS_PROGRAM_PRECONDITION(description->mappings != NULL || description->mapping_count == 0U, "forma_interface_compilation_create: NULL mappings");
  NEXUS_PROGRAM_PRECONDITION(description->limits.source_size <= FORMA_INTERFACE_LIMIT_SOURCE_SIZE_MAXIMUM,
                             "forma_interface_compilation_create: source_size limit over 32 bits");

  for (i = 0U; i < description->root_count; i++) {
    NEXUS_PROGRAM_PRECONDITION(description->roots[i] != NULL, "forma_interface_compilation_create: NULL root");
  }

  /* A limit of zero asks for the default, so the rest of the compiler only ever sees a real limit. */
  effective = *description;

  if (effective.limits.source_size == 0U) {
    effective.limits.source_size = FORMA_INTERFACE_LIMIT_SOURCE_SIZE_DEFAULT;
  }

  if (effective.limits.module_count == 0U) {
    effective.limits.module_count = FORMA_INTERFACE_LIMIT_MODULE_COUNT_DEFAULT;
  }

  if (effective.limits.import_depth == 0U) {
    effective.limits.import_depth = FORMA_INTERFACE_LIMIT_IMPORT_DEPTH_DEFAULT;
  }

  if (effective.limits.nesting_depth == 0U) {
    effective.limits.nesting_depth = FORMA_INTERFACE_LIMIT_NESTING_DEPTH_DEFAULT;
  }

  if (effective.limits.diagnostic_count == 0U) {
    effective.limits.diagnostic_count = FORMA_INTERFACE_LIMIT_DIAGNOSTIC_COUNT_DEFAULT;
  }

  *out_compilation = NULL;
  compilation      = (FormaInterfaceCompilation *)nexus_memory_allocate(NEXUS_SIZEOF(*compilation));
  nexus_memory_bytes_clear(compilation, NEXUS_SIZEOF(*compilation));
  nexus_data_arena_initialize(&compilation->arena);
  forma_interface_diagnostic_list_initialize(&compilation->diagnostics, &compilation->arena, effective.limits.diagnostic_count);
  grammar = runtime->grammar;

  if (description->grammar_path != NULL) {
    error = forma_interface_grammar_create(runtime->logos, description->grammar_path, &compilation->override_grammar);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      compilation->override_grammar = NULL;
      fi_compilation_dispose(compilation);

      return error;
    }

    grammar = compilation->override_grammar;
  }

  error = forma_interface_module_graph_build(grammar, &effective, &compilation->arena, &compilation->diagnostics, &compilation->modules,
                                             &compilation->module_count);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    /* A failed build released its modules already. */
    compilation->modules = NULL;
    fi_compilation_dispose(compilation);

    return error;
  }

  forma_interface_diagnostic_list_finalize(&compilation->diagnostics);
  compilation->accepted = compilation->diagnostics.error_count == 0U;
  *out_compilation      = compilation;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

void forma_interface_compilation_destroy(FormaInterfaceCompilation *compilation) {
  NEXUS_PROGRAM_PRECONDITION(compilation != NULL, "forma_interface_compilation_destroy: NULL compilation");

  fi_compilation_dispose(compilation);
}

boolean forma_interface_compilation_accepted_get(const FormaInterfaceCompilation *compilation) {
  NEXUS_PROGRAM_PRECONDITION(compilation != NULL, "forma_interface_compilation_accepted_get: NULL compilation");

  return compilation->accepted;
}

uint32 forma_interface_compilation_diagnostic_count_get(const FormaInterfaceCompilation *compilation) {
  NEXUS_PROGRAM_PRECONDITION(compilation != NULL, "forma_interface_compilation_diagnostic_count_get: NULL compilation");

  return compilation->diagnostics.count;
}

const FormaInterfaceDiagnostic *forma_interface_compilation_diagnostic_at(const FormaInterfaceCompilation *compilation, uint32 index) {
  NEXUS_PROGRAM_PRECONDITION(compilation != NULL, "forma_interface_compilation_diagnostic_at: NULL compilation");
  NEXUS_PROGRAM_PRECONDITION(index < compilation->diagnostics.count, "forma_interface_compilation_diagnostic_at: index past the count");

  return &compilation->diagnostics.ordered[index].diagnostic;
}

uint32 forma_interface_compilation_module_count_get(const FormaInterfaceCompilation *compilation) {
  NEXUS_PROGRAM_PRECONDITION(compilation != NULL, "forma_interface_compilation_module_count_get: NULL compilation");

  return compilation->module_count;
}

const FormaInterfaceModule *forma_interface_compilation_module_at(const FormaInterfaceCompilation *compilation, uint32 index) {
  NEXUS_PROGRAM_PRECONDITION(compilation != NULL, "forma_interface_compilation_module_at: NULL compilation");
  NEXUS_PROGRAM_PRECONDITION(index < compilation->module_count, "forma_interface_compilation_module_at: index past the count");

  return compilation->modules[index];
}
