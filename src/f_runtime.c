#include <nexus.h>
#include <echo.h>

#include "../forma.h"
#include "./f_internal.h"

const FormaTypeDefinitionID forma_runtime_builtin_type_definition_id_table[FBTD_COUNT] = {
    FBTD_UINT8, FBTD_UINT16, FBTD_UINT32, FBTD_UINT64, FBTD_UINT128, FBTD_INT8,    FBTD_INT16,
    FBTD_INT32, FBTD_INT64,  FBTD_REAL32, FBTD_REAL64, FBTD_REAL,    FBTD_BOOLEAN, FBTD_TIMESTAMP};

FormaRuntime *forma_runtime_create(EchoRuntime *echo, EchoSystem *parent_system) {
  FormaRuntime *runtime;
  NexusError   *error;
  uint32        i;

  const char *const builtin_definition_names[FBTD_COUNT] = {"uint8", "uint16", "uint32", "uint64", "uint128", "int8",    "int16",
                                                            "int32", "int64",  "real32", "real64", "real",    "boolean", "timestamp"};

  const FormaStructFieldDefinitionByName uint128_fields[2] = {{"lo", "uint64"}, {"hi", "uint64"}};

  NEXUS_PROGRAM_PRECONDITION(echo != NULL, "echo must not be NULL");

  runtime       = nexus_memory_allocate(NEXUS_SIZEOF(*runtime));
  runtime->echo = echo;

  error = echo_runtime_system_register(echo, FORMA_ECHO_LABEL, parent_system, &runtime->log_system);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  error = echo_context_create(echo, runtime->log_system, &runtime->log_context);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  runtime->type_definitions = nexus_data_slabbed_list_create(NEXUS_SIZEOF(FormaRuntimeTypeDefinition), 64, 64);

  for (i = 0; i < FBTD_COUNT; i++) {
    FormaTypeDefinitionID builtin_definition_id = FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;

    if (i == FBTD_UINT128) {
      error = forma_runtime_type_definition_register_struct_by_names(runtime, builtin_definition_names[i], uint128_fields, 2, &builtin_definition_id);
    } else if (i == FBTD_BOOLEAN) {
      error = forma_runtime_type_definition_register_alias(runtime, builtin_definition_names[i],
                                                           forma_runtime_builtin_type_definition_id_table[FBTD_UINT8], TRUE, &builtin_definition_id);
    } else if (i == FBTD_TIMESTAMP) {
      error = forma_runtime_type_definition_register_alias(runtime, builtin_definition_names[i],
                                                           forma_runtime_builtin_type_definition_id_table[FBTD_UINT64], TRUE, &builtin_definition_id);
    } else {
      error = forma_runtime_type_definition_register_primitive(runtime, builtin_definition_names[i], &builtin_definition_id);
    }

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      NEXUS_PROGRAM_PANIC_ERROR(error);
    }

    NEXUS_PROGRAM_POSTCONDITION(builtin_definition_id == forma_runtime_builtin_type_definition_id_table[i],
                                "built-in type ID does not match its immutable table");
  }

  echo_debug(runtime->log_context, "Initialized Runtime");

  return runtime;
}

void forma_runtime_destroy(FormaRuntime *runtime) {
  uint16 registered_count;
  uint16 i;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");

  echo_debug(runtime->log_context, "Destroying runtime...");

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0; i < registered_count; i++) {
    FormaRuntimeTypeDefinition *scan_definition = nexus_data_slabbed_list_at(runtime->type_definitions, i);

    nexus_memory_deallocate(scan_definition->definition_name);

    if (scan_definition->definition_kind == FTDK_STRUCT) {
      nexus_memory_deallocate(scan_definition->info.t_struct.ordered_fields);
    }
  }

  nexus_data_slabbed_list_destroy(runtime->type_definitions);

  echo_context_destroy(runtime->log_context);
  (void)echo_runtime_system_unregister(runtime->echo, runtime->log_system);

  nexus_memory_deallocate(runtime);
}

NexusError *forma_runtime_type_definition_register_primitive(FormaRuntime *runtime, const char *definition_name,
                                                             FormaTypeDefinitionID *out_definition_id) {
  uint16 registered_count;
  uint16 i;

  FormaRuntimeTypeDefinition *new_definition;
  uint_large                  definition_name_length;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");

  if (nexus_data_slabbed_list_length_get(runtime->type_definitions) >= FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED, "runtime cannot register more than %u type definitions",
                                       (uint32)FORMA_TYPE_DEFINITIONS_REGISTERED_MAX);
  }

  if (definition_name[0] == '\0') {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type name must not be empty");
  }

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0; i < registered_count; i++) {
    const FormaRuntimeTypeDefinition *scan_definition = nexus_data_slabbed_list_at_const(runtime->type_definitions, i);

    if (nexus_strings_string_equals(scan_definition->definition_name, definition_name)) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE, "type '%s' is already registered", definition_name);
    }
  }

  definition_name_length = nexus_strings_string_length_get(definition_name) + 1;
  new_definition         = nexus_data_slabbed_list_append_uninitialized(runtime->type_definitions);

  new_definition->definition_kind = FTDK_PRIMITIVE;
  new_definition->definition_name = nexus_memory_allocate(definition_name_length);

  nexus_memory_bytes_copy(definition_name, new_definition->definition_name, definition_name_length);

  if (out_definition_id != NULL) {
    *out_definition_id = registered_count;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_alias(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinitionID original,
                                                         boolean strict_alias, FormaTypeDefinitionID *out_definition_id) {
  uint16 registered_count;
  uint16 i;

  FormaRuntimeTypeDefinition *new_definition;
  uint_large                  definition_name_length;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");

  if (nexus_data_slabbed_list_length_get(runtime->type_definitions) >= FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED, "runtime cannot register more than %u type definitions",
                                       (uint32)FORMA_TYPE_DEFINITIONS_REGISTERED_MAX);
  }

  if (definition_name[0] == '\0') {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type name must not be empty");
  }

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0; i < registered_count; i++) {
    const FormaRuntimeTypeDefinition *scan_definition = nexus_data_slabbed_list_at_const(runtime->type_definitions, i);

    if (nexus_strings_string_equals(scan_definition->definition_name, definition_name)) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE, "type '%s' is already registered", definition_name);
    }
  }

  if (original >= registered_count) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "original type ID '%u' is invalid", (uint32)original);
  }

  definition_name_length = nexus_strings_string_length_get(definition_name) + 1;
  new_definition         = nexus_data_slabbed_list_append_uninitialized(runtime->type_definitions);

  new_definition->definition_kind = FTDK_ALIAS;
  new_definition->definition_name = nexus_memory_allocate(definition_name_length);

  nexus_memory_bytes_copy(definition_name, new_definition->definition_name, definition_name_length);

  new_definition->info.alias.alias_of = original;
  new_definition->info.alias.strict   = strict_alias;

  if (out_definition_id != NULL) {
    *out_definition_id = registered_count;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_alias_by_name(FormaRuntime *runtime, const char *definition_name, const char *original_name,
                                                                 boolean strict_alias, FormaTypeDefinitionID *out_definition_id) {
  uint16                registered_count;
  uint16                i;
  FormaTypeDefinitionID aliased_id;

  FormaRuntimeTypeDefinition *new_definition;
  uint_large                  definition_name_length;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(original_name != NULL, "original_name must not be NULL");

  if (nexus_data_slabbed_list_length_get(runtime->type_definitions) >= FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED, "runtime cannot register more than %u type definitions",
                                       (uint32)FORMA_TYPE_DEFINITIONS_REGISTERED_MAX);
  }

  if (definition_name[0] == '\0' || original_name[0] == '\0') {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "alias and original type names must not be empty");
  }

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);
  aliased_id       = registered_count;

  for (i = 0; i < registered_count; i++) {
    const FormaRuntimeTypeDefinition *scan_definition = nexus_data_slabbed_list_at_const(runtime->type_definitions, i);

    if (nexus_strings_string_equals(scan_definition->definition_name, definition_name)) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE, "type '%s' is already registered", definition_name);
    }

    if (nexus_strings_string_equals(scan_definition->definition_name, original_name)) {
      aliased_id = i;
    }
  }

  if (aliased_id == registered_count) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "type '%s' is not found", original_name);
  }

  definition_name_length = nexus_strings_string_length_get(definition_name) + 1;
  new_definition         = nexus_data_slabbed_list_append_uninitialized(runtime->type_definitions);

  new_definition->definition_kind = FTDK_ALIAS;
  new_definition->definition_name = nexus_memory_allocate(definition_name_length);

  nexus_memory_bytes_copy(definition_name, new_definition->definition_name, definition_name_length);

  new_definition->info.alias.alias_of = aliased_id;
  new_definition->info.alias.strict   = strict_alias;

  if (out_definition_id != NULL) {
    *out_definition_id = registered_count;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_struct(FormaRuntime *runtime, const char *definition_name,
                                                          const FormaStructFieldDefinition *ordered_fields, uint8 ordered_fields_count,
                                                          FormaTypeDefinitionID *out_definition_id) {
  uint16 registered_count;
  uint16 i;
  uint16 j;

  FormaRuntimeTypeDefinition *new_definition;
  FormaStructFieldDefinition *owned_fields;
  char                       *owned_name;
  char                       *field_name;
  uint_large                  definition_name_length;
  uint_large                  fields_storage_size;
  uint_large                  field_name_lengths[UINT8_MAX_VAL];

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(ordered_fields != NULL, "ordered_fields must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(ordered_fields_count > 0, "ordered_fields_count must be greater than zero");

  if (nexus_data_slabbed_list_length_get(runtime->type_definitions) >= FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED, "runtime cannot register more than %u type definitions",
                                       (uint32)FORMA_TYPE_DEFINITIONS_REGISTERED_MAX);
  }

  if (definition_name[0] == '\0') {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type name must not be empty");
  }

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0; i < registered_count; i++) {
    const FormaRuntimeTypeDefinition *scan_definition = nexus_data_slabbed_list_at_const(runtime->type_definitions, i);

    if (nexus_strings_string_equals(scan_definition->definition_name, definition_name)) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE, "type '%s' is already registered", definition_name);
    }
  }

  fields_storage_size = NEXUS_SIZEOF(FormaStructFieldDefinition) * ordered_fields_count;

  for (i = 0; i < ordered_fields_count; i++) {
    NEXUS_PROGRAM_PRECONDITION(ordered_fields[i].name != NULL, "field name must not be NULL");

    if (ordered_fields[i].name[0] == '\0') {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_INVALID, "field name must not be empty");
    }

    if (ordered_fields[i].type_definition_id >= registered_count) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "field '%s' has invalid type ID '%u'", ordered_fields[i].name,
                                         (uint32)ordered_fields[i].type_definition_id);
    }

    for (j = 0; j < i; j++) {
      if (nexus_strings_string_equals(ordered_fields[j].name, ordered_fields[i].name)) {
        return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_DUPLICATE, "field '%s' is repeated", ordered_fields[i].name);
      }
    }

    field_name_lengths[i] = nexus_strings_string_length_get(ordered_fields[i].name) + 1;

    if (field_name_lengths[i] > UINT_LARGE_MAX_VAL - fields_storage_size) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_INVALID, "field descriptions are too large");
    }

    fields_storage_size += field_name_lengths[i];
  }

  definition_name_length = nexus_strings_string_length_get(definition_name) + 1;
  owned_name             = nexus_memory_allocate(definition_name_length);
  nexus_memory_bytes_copy(definition_name, owned_name, definition_name_length);

  /* Keep the const public views in one owned allocation, including names. */
  owned_fields = nexus_memory_allocate(fields_storage_size);
  field_name   = (char *)owned_fields + (NEXUS_SIZEOF(FormaStructFieldDefinition) * ordered_fields_count);

  for (i = 0; i < ordered_fields_count; i++) {
    nexus_memory_bytes_copy(ordered_fields[i].name, field_name, field_name_lengths[i]);
    owned_fields[i].name               = field_name;
    owned_fields[i].type_definition_id = ordered_fields[i].type_definition_id;
    field_name += field_name_lengths[i];
  }

  new_definition                                     = nexus_data_slabbed_list_append_uninitialized(runtime->type_definitions);
  new_definition->definition_kind                    = FTDK_STRUCT;
  new_definition->definition_name                    = owned_name;
  new_definition->info.t_struct.ordered_fields       = owned_fields;
  new_definition->info.t_struct.ordered_fields_count = ordered_fields_count;

  if (out_definition_id != NULL) {
    *out_definition_id = registered_count;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_struct_by_names(FormaRuntime *runtime, const char *definition_name,
                                                                   const FormaStructFieldDefinitionByName *ordered_fields, uint8 ordered_fields_count,
                                                                   FormaTypeDefinitionID *out_definition_id) {
  uint16 registered_count;
  uint16 i;
  uint16 j;

  FormaStructFieldDefinition resolved_fields[UINT8_MAX_VAL];

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(ordered_fields != NULL, "ordered_fields must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(ordered_fields_count > 0, "ordered_fields_count must be greater than zero");

  if (nexus_data_slabbed_list_length_get(runtime->type_definitions) >= FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED, "runtime cannot register more than %u type definitions",
                                       (uint32)FORMA_TYPE_DEFINITIONS_REGISTERED_MAX);
  }

  if (definition_name[0] == '\0') {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type name must not be empty");
  }

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0; i < ordered_fields_count; i++) {
    NEXUS_PROGRAM_PRECONDITION(ordered_fields[i].name != NULL, "field name must not be NULL");
    NEXUS_PROGRAM_PRECONDITION(ordered_fields[i].type_definition_name != NULL, "field type name must not be NULL");

    if (ordered_fields[i].type_definition_name[0] == '\0') {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_INVALID, "field type name must not be empty");
    }

    for (j = 0; j < registered_count; j++) {
      const FormaRuntimeTypeDefinition *scan_definition = nexus_data_slabbed_list_at_const(runtime->type_definitions, j);

      if (nexus_strings_string_equals(scan_definition->definition_name, ordered_fields[i].type_definition_name)) {
        break;
      }
    }

    if (j == registered_count) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "type '%s' is not found", ordered_fields[i].type_definition_name);
    }

    resolved_fields[i].name               = ordered_fields[i].name;
    resolved_fields[i].type_definition_id = j;
  }

  return forma_runtime_type_definition_register_struct(runtime, definition_name, resolved_fields, ordered_fields_count, out_definition_id);
}

NexusError *forma_runtime_type_definition_get(FormaRuntime *runtime, FormaTypeDefinitionID definition_id, FormaTypeDefinition *out_definition) {
  uint16                            registered_count;
  const FormaRuntimeTypeDefinition *scan_definition;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_definition != NULL, "out_definition must not be NULL");

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  if (definition_id >= registered_count) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type ID '%u' is invalid", (uint32)definition_id);
  }

  scan_definition = nexus_data_slabbed_list_at_const(runtime->type_definitions, definition_id);

  out_definition->definition_name = scan_definition->definition_name;
  out_definition->definition_kind = scan_definition->definition_kind;

  if (scan_definition->definition_kind == FTDK_ALIAS) {
    out_definition->info.alias.alias_of = scan_definition->info.alias.alias_of;
    out_definition->info.alias.strict   = scan_definition->info.alias.strict;
  } else if (scan_definition->definition_kind == FTDK_STRUCT) {
    out_definition->info.t_struct.ordered_fields       = scan_definition->info.t_struct.ordered_fields;
    out_definition->info.t_struct.ordered_fields_count = scan_definition->info.t_struct.ordered_fields_count;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_get_by_name(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinition *out_definition) {
  uint16 registered_count;
  uint16 i;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_definition != NULL, "out_definition must not be NULL");

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0; i < registered_count; i++) {
    const FormaRuntimeTypeDefinition *scan_definition = nexus_data_slabbed_list_at_const(runtime->type_definitions, i);

    if (nexus_strings_string_equals(scan_definition->definition_name, definition_name)) {
      return forma_runtime_type_definition_get(runtime, i, out_definition);
    }
  }

  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "type '%s' is not found", definition_name);
}

uint16 forma_runtime_type_definition_count_get(FormaRuntime *runtime) {
  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");

  return nexus_data_slabbed_list_length_get(runtime->type_definitions);
}

boolean forma_runtime_type_definition_exists(FormaRuntime *runtime, const char *definition_name) {
  uint16 registered_count;
  uint16 i;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0; i < registered_count; i++) {
    const FormaRuntimeTypeDefinition *scan_definition = nexus_data_slabbed_list_at_const(runtime->type_definitions, i);

    if (nexus_strings_string_equals(scan_definition->definition_name, definition_name)) {
      return TRUE;
    }
  }

  return FALSE;
}
