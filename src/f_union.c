#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

NexusError *forma_union_select(FormaHandle *handle, FormaTypeDefinitionID union_type, void *value, uint32 variant) {
  const FormaRuntimeTypeDefinition *definition;
  byte                             *bytes = (byte *)value;
  uint32                            payload;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(value != NULL, "value must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(union_type < nexus_data_slabbed_list_length_get(handle->runtime->type_definitions), "union_type must be registered");

  definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, union_type)->base);
  NEXUS_PROGRAM_PRECONDITION(definition->representation == FFR_UNION, "union_type must be a union");
  NEXUS_PROGRAM_PRECONDITION(variant < definition->info.t_struct.ordered_fields_count, "variant is out of range");

  if (!handle->writable) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_READ_ONLY, "the document is open for reading");
  }

  payload = definition->info.t_struct.offsets[0];

  forma_storage_value_release(handle, union_type, bytes);
  nexus_memory_bytes_clear(bytes, definition->size);
  *(uint32 *)value = variant;

  return forma_storage_value_initialize(handle, definition->info.t_struct.ordered_fields[variant].type_definition_id, bytes + payload);
}
