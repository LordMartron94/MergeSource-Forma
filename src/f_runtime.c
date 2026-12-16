#include <nexus.h>
#include <echo.h>

#include "../forma.h"
#include "./f_internal.h"

uint32 forma_record_index_size_get(void) {
  return (uint32)sizeof(FormaRecordIndex);
}

const FormaTypeDefinitionID forma_runtime_builtin_type_definition_id_table[FBTD_COUNT] = {
    FBTD_UINT8, FBTD_UINT16, FBTD_UINT32, FBTD_UINT64, FBTD_UINT128, FBTD_INT8,      FBTD_INT16, FBTD_INT32,
    FBTD_INT64, FBTD_REAL32, FBTD_REAL64, FBTD_REAL,   FBTD_BOOLEAN, FBTD_TIMESTAMP, FBTD_TEXT};

static uint64 f_runtime_name_hash(const void *key, uint_large key_size, uint64 seed, void *user_data) {
  const char *name = *(const char *const *)key;

  (void)key_size;
  (void)user_data;

  return nexus_hash_xxh3_64_seeded(name, nexus_strings_string_length_get(name), seed);
}

static boolean f_runtime_name_equals(const void *left, const void *right, uint_large key_size, void *user_data) {
  (void)key_size;
  (void)user_data;

  return nexus_strings_string_equals(*(const char *const *)left, *(const char *const *)right);
}

static char *f_runtime_string_copy(const char *string) {
  uint_large size = nexus_strings_string_length_get(string) + 1U;
  char      *copy = (char *)nexus_memory_allocate(size);

  nexus_memory_bytes_copy(string, copy, size);

  return copy;
}

static uint32 f_runtime_align_up(uint32 value, uint32 alignment) {
  return (value + alignment - 1U) & ~(alignment - 1U);
}

/* Checks what every registration checks: capacity, the name's shape and, unless existing is given, that it is new. */
static NexusError *f_runtime_name_check(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinitionID *out_existing) {
  uint_large length;
  boolean    found;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");

  length = nexus_strings_string_length_get(definition_name);

  /* A document's private registry marks its names, so it has room for longer ones. */
  if (length == 0U || length > (runtime->echo == NULL ? F_NAME_SIZE_MAX - 1U : F_NAME_LENGTH_MAX)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type name must be 1 to %u bytes", F_NAME_LENGTH_MAX);
  }

  found = forma_runtime_type_definition_id_find(runtime, definition_name, out_existing);
  if (!found) {
    *out_existing = FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;

    if (nexus_data_slabbed_list_length_get(runtime->type_definitions) >= FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED, "runtime cannot register more than %u type definitions",
                                         (uint32)FORMA_TYPE_DEFINITIONS_REGISTERED_MAX);
    }
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static NexusError *f_runtime_duplicate(const char *definition_name) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE, "type '%s' is already registered", definition_name);
}

/* Checks a type used by value: it must exist and, when a struct, be defined. */
static NexusError *f_runtime_value_type_check(FormaRuntime *runtime, FormaTypeDefinitionID type, const char *user) {
  const FormaRuntimeTypeDefinition *definition;

  if (type >= nexus_data_slabbed_list_length_get(runtime->type_definitions)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "'%s' has invalid type ID '%u'", user, (uint32)type);
  }

  definition = forma_runtime_type_get(runtime, type);
  if (definition->size == 0U) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INCOMPLETE, "'%s' holds '%s', which has no fields yet", user,
                                       definition->definition_name);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Appends an empty definition under a new name. The caller has checked the name and capacity. */
static FormaRuntimeTypeDefinition *f_runtime_publish(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinitionKind kind,
                                                     FormaTypeDefinitionID *out_definition_id) {
  FormaRuntimeTypeDefinition *definition;
  FormaTypeDefinitionID      *slot;
  const char                 *name;
  FormaTypeDefinitionID       id;

  id         = (FormaTypeDefinitionID)nexus_data_slabbed_list_length_get(runtime->type_definitions);
  definition = (FormaRuntimeTypeDefinition *)nexus_data_slabbed_list_append_uninitialized(runtime->type_definitions);

  if (runtime->types_count == runtime->types_capacity) {
    const FormaRuntimeTypeDefinition **grown;

    runtime->types_capacity = runtime->types_capacity == 0U ? 64U : runtime->types_capacity * 2U;
    grown                   = (const FormaRuntimeTypeDefinition **)nexus_memory_allocate(runtime->types_capacity * NEXUS_SIZEOF(*grown));

    if (runtime->types_count > 0U) {
      nexus_memory_bytes_copy((const void *)runtime->types, (void *)grown, runtime->types_count * NEXUS_SIZEOF(*grown));
      nexus_memory_deallocate((void *)runtime->types);
    }

    runtime->types = grown;
  }

  runtime->types[runtime->types_count++] = definition;

  nexus_memory_bytes_clear(definition, NEXUS_SIZEOF(*definition));
  definition->definition_name = f_runtime_string_copy(definition_name);
  definition->definition_kind = kind;
  definition->alignment       = 1U;
  definition->base            = id;

  name  = definition->definition_name;
  slot  = (FormaTypeDefinitionID *)nexus_data_hashmap_insert(runtime->type_names, (const void *)&name, NULL);
  *slot = id;

  if (out_definition_id != NULL) {
    *out_definition_id = id;
  }

  return definition;
}

/* Adds the initial value of a type, placed count times from offset, to the one being built. */
static void f_runtime_template_add(const FormaRuntimeTypeDefinition *source, uint32 offset, uint32 count, byte *template_bytes,
                                   NexusDataList *text_defaults) {
  uint32 element;
  uint32 i;

  if (source->template_bytes == NULL && source->text_defaults_count == 0U) {
    return;
  }

  for (element = 0U; element < count; element++) {
    uint32 base = offset + (element * source->size);

    if (source->template_bytes != NULL) {
      nexus_memory_bytes_copy(source->template_bytes, template_bytes + base, source->size);
    }

    for (i = 0U; i < source->text_defaults_count; i++) {
      FormaTextDefault entry = source->text_defaults[i];

      entry.offset += base;
      (void)nexus_data_list_append(text_defaults, &entry);
    }
  }
}

/* Keeps a built initial value on its definition, dropping what turns out to be all zero. */
static void f_runtime_template_store(FormaRuntimeTypeDefinition *definition, byte *template_bytes, NexusDataList *text_defaults) {
  uint_large count = nexus_data_list_length_get(text_defaults);
  uint32     i;

  for (i = 0U; i < definition->size && template_bytes[i] == 0U; i++) {
  }

  if (i < definition->size) {
    definition->template_bytes = template_bytes;
  } else {
    nexus_memory_deallocate(template_bytes);
  }

  if (count > 0U) {
    definition->text_defaults       = (FormaTextDefault *)nexus_memory_allocate(count * NEXUS_SIZEOF(FormaTextDefault));
    definition->text_defaults_count = (uint32)count;
    nexus_memory_bytes_copy(nexus_data_list_data_get(text_defaults), definition->text_defaults, count * NEXUS_SIZEOF(FormaTextDefault));
  }
}

/* Writes a field's default into the initial value being built. decoded receives a text default. */
static boolean f_runtime_default_apply(const FormaRuntime *runtime, FormaTypeDefinitionID type, const char *text, uint32 offset, byte *template_bytes,
                                       char *decoded, NexusDataList *text_defaults) {
  const FormaRuntimeTypeDefinition *definition;
  FormaLexer                        lexer;
  FormaToken                        token;
  uint_large                        i;

  definition = forma_runtime_type_get(runtime, forma_runtime_type_get(runtime, type)->base);
  forma_lexer_initialize(&lexer, text);
  token = forma_lexer_next(&lexer);

  if (definition->representation == FFR_TEXT) {
    FormaTextDefault entry;
    uint_large       length;

    if (!forma_lexer_string_decode(token, decoded, &length)) {
      return FALSE;
    }

    /* An earlier default at this offset, inherited from a nested type, is replaced. */
    for (i = 0U; i < nexus_data_list_length_get(text_defaults); i++) {
      FormaTextDefault *existing = (FormaTextDefault *)nexus_data_list_data_get(text_defaults) + i;

      if (existing->offset == offset) {
        existing->text = decoded;

        return (boolean)(forma_lexer_next(&lexer).kind == FTK_END);
      }
    }

    entry.offset = offset;
    entry.text   = decoded;
    (void)nexus_data_list_append(text_defaults, &entry);
  } else if (definition->representation == FFR_ARRAY) {
    FormaTypeDefinitionID element = definition->info.array.element;
    uint32                stride  = forma_runtime_type_get(runtime, element)->size;

    const char *close;

    if (!forma_lexer_token_is(token, "[") && !forma_lexer_token_is(token, "(")) {
      return FALSE;
    }

    close = forma_lexer_token_is(token, "[") ? "]" : ")";

    for (i = 0U; i < definition->info.array.count; i++) {
      token = forma_lexer_next(&lexer);
      if (!forma_field_token_parse(runtime, element, token, template_bytes + offset + (i * stride))) {
        return FALSE;
      }

      token = forma_lexer_next(&lexer);
      if (!forma_lexer_token_is(token, i + 1U == definition->info.array.count ? close : ",")) {
        return FALSE;
      }
    }
  } else if (!forma_field_token_parse(runtime, type, token, template_bytes + offset)) {
    return FALSE;
  }

  return (boolean)(forma_lexer_next(&lexer).kind == FTK_END);
}

/* Copies a string behind a cursor into an owned block. */
static const char *f_runtime_string_place(const char *string, char **cursor) {
  uint_large size;
  char      *placed;

  if (string == NULL) {
    return NULL;
  }

  size   = nexus_strings_string_length_get(string) + 1U;
  placed = *cursor;
  nexus_memory_bytes_copy(string, placed, size);
  *cursor += size;

  return placed;
}

/*
Builds a struct or union from checked fields: one owned block holds the field array, the metadata,
the offsets and every string, followed by room for the decoded text defaults.
*/
static NexusError *f_runtime_members_define(FormaRuntime *runtime, const char *definition_name, const FormaStructFieldDefinition *ordered_fields,
                                            uint16 ordered_fields_count, boolean is_union, FormaTypeDefinitionID *out_definition_id) {
  FormaRuntimeTypeDefinition *definition;
  FormaStructFieldDefinition *owned_fields;
  FormaFieldMetadata         *owned_metadata;
  FormaTypeDefinitionID       existing = FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;
  NexusDataHashMapConfig      names_config;
  NexusDataHashMap           *names;
  NexusDataList              *text_defaults;
  NexusError                 *error;
  uint32                     *offsets;
  byte                       *template_bytes;
  char                       *cursor;
  char                       *decoded;
  uint_large                  strings_size;
  uint_large                  decoded_size;
  uint_large                  block_size;
  uint32                      size;
  uint32                      alignment;
  uint32                      payload_offset;
  uint16                      i;
  boolean                     holds_storage;
  boolean                     constrained;

  NEXUS_PROGRAM_PRECONDITION(ordered_fields != NULL, "ordered_fields must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(ordered_fields_count > 0, "ordered_fields_count must be greater than zero");

  error = f_runtime_name_check(runtime, definition_name, &existing);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (existing != FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    const FormaRuntimeTypeDefinition *declared = forma_runtime_type_get(runtime, existing);

    if (is_union || declared->definition_kind != FTDK_STRUCT || declared->size != 0U) {
      return f_runtime_duplicate(definition_name);
    }
  }

  nexus_data_hashmap_config_initialize(&names_config, NEXUS_SIZEOF(const char *), NEXUS_SIZEOF(uint16));
  names_config.hash             = f_runtime_name_hash;
  names_config.equals           = f_runtime_name_equals;
  names_config.initial_capacity = ordered_fields_count;

  error = nexus_data_hashmap_create(&names_config, &names);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  strings_size  = 0U;
  decoded_size  = 0U;
  alignment     = 1U;
  size          = 0U;
  holds_storage = FALSE;
  constrained   = is_union;

  for (i = 0U; i < ordered_fields_count; i++) {
    const FormaRuntimeTypeDefinition *field_type;
    const FormaFieldMetadata         *metadata = ordered_fields[i].metadata;
    const char                       *name     = ordered_fields[i].name;
    boolean                           inserted;

    NEXUS_PROGRAM_PRECONDITION(name != NULL, "field name must not be NULL");

    if (name[0] == '\0' || nexus_strings_string_length_get(name) > F_NAME_LENGTH_MAX) {
      error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_INVALID, "field name must be 1 to %u bytes", F_NAME_LENGTH_MAX);
    } else {
      (void)nexus_data_hashmap_insert(names, (const void *)&name, &inserted);

      error = inserted ? f_runtime_value_type_check(runtime, ordered_fields[i].type_definition_id, name)
                       : NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_DUPLICATE, "field '%s' is repeated", name);
    }

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      nexus_data_hashmap_destroy(names);

      return error;
    }

    field_type = forma_runtime_type_get(runtime, ordered_fields[i].type_definition_id);
    holds_storage |= field_type->holds_storage;
    constrained |= field_type->constrained;
    alignment = field_type->alignment > alignment ? field_type->alignment : alignment;

    if (is_union) {
      size = field_type->size > size ? field_type->size : size;
    } else {
      size = f_runtime_align_up(size, field_type->alignment) + field_type->size;
    }

    strings_size += nexus_strings_string_length_get(name) + 1U;

    if (metadata != NULL && !is_union) {
      strings_size += metadata->unit == NULL ? 0U : nexus_strings_string_length_get(metadata->unit) + 1U;
      strings_size += metadata->comment == NULL ? 0U : nexus_strings_string_length_get(metadata->comment) + 1U;

      if (metadata->default_value != NULL) {
        uint_large length = nexus_strings_string_length_get(metadata->default_value) + 1U;

        strings_size += length;
        decoded_size += length;
      }
    }

    if (size > FORMA_TYPE_DEFINITION_SIZE_MAX) {
      nexus_data_hashmap_destroy(names);

      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type '%s' is larger than %u bytes", definition_name,
                                         FORMA_TYPE_DEFINITION_SIZE_MAX);
    }
  }

  nexus_data_hashmap_destroy(names);

  payload_offset = 0U;

  if (is_union) {
    alignment      = alignment > 4U ? alignment : 4U;
    payload_offset = f_runtime_align_up(4U, alignment);
    size += payload_offset;
  }

  size = f_runtime_align_up(size, alignment);

  if (size > FORMA_TYPE_DEFINITION_SIZE_MAX) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type '%s' is larger than %u bytes", definition_name,
                                       FORMA_TYPE_DEFINITION_SIZE_MAX);
  }

  block_size = (NEXUS_SIZEOF(FormaStructFieldDefinition) + NEXUS_SIZEOF(FormaFieldMetadata) + NEXUS_SIZEOF(uint32)) * ordered_fields_count;
  block_size += strings_size + decoded_size;

  owned_fields = (FormaStructFieldDefinition *)nexus_memory_allocate(block_size);
  nexus_memory_bytes_clear(owned_fields, block_size);

  owned_metadata = (FormaFieldMetadata *)(void *)(owned_fields + ordered_fields_count);
  offsets        = (uint32 *)(void *)(owned_metadata + ordered_fields_count);
  cursor         = (char *)(offsets + ordered_fields_count);
  decoded        = cursor + strings_size;

  template_bytes = (byte *)nexus_memory_allocate(size);
  nexus_memory_bytes_clear(template_bytes, size);
  text_defaults = nexus_data_list_create(NEXUS_SIZEOF(FormaTextDefault), 4U);

  {
    uint32 offset = 0U;

    for (i = 0U; i < ordered_fields_count; i++) {
      const FormaRuntimeTypeDefinition *field_type = forma_runtime_type_get(runtime, ordered_fields[i].type_definition_id);
      const FormaFieldMetadata         *metadata   = ordered_fields[i].metadata;

      offsets[i] = is_union ? payload_offset : f_runtime_align_up(offset, field_type->alignment);
      offset     = offsets[i] + field_type->size;

      owned_fields[i].name               = f_runtime_string_place(ordered_fields[i].name, &cursor);
      owned_fields[i].type_definition_id = ordered_fields[i].type_definition_id;

      /* A union starts as its first variant. */
      if (!is_union || i == 0U) {
        f_runtime_template_add(field_type, offsets[i], 1U, template_bytes, text_defaults);
      }

      if (metadata != NULL && !is_union) {
        owned_metadata[i]               = *metadata;
        owned_metadata[i].unit          = f_runtime_string_place(metadata->unit, &cursor);
        owned_metadata[i].comment       = f_runtime_string_place(metadata->comment, &cursor);
        owned_metadata[i].default_value = f_runtime_string_place(metadata->default_value, &cursor);
        owned_fields[i].metadata        = owned_metadata + i;

        if (metadata->default_value != NULL) {
          if (!f_runtime_default_apply(runtime, ordered_fields[i].type_definition_id, metadata->default_value, offsets[i], template_bytes, decoded,
                                       text_defaults)) {
            nexus_memory_deallocate(owned_fields);
            nexus_memory_deallocate(template_bytes);
            nexus_data_list_destroy(text_defaults);

            return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_INVALID, "field '%s' cannot take the default '%s'",
                                               ordered_fields[i].name, metadata->default_value);
          }

          decoded += nexus_strings_string_length_get(metadata->default_value) + 1U;
        }
      }
    }
  }

  if (existing != FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    definition = (FormaRuntimeTypeDefinition *)nexus_data_slabbed_list_at(runtime->type_definitions, existing);

    if (out_definition_id != NULL) {
      *out_definition_id = existing;
    }
  } else {
    definition = f_runtime_publish(runtime, definition_name, is_union ? FTDK_UNION : FTDK_STRUCT, out_definition_id);
  }

  definition->representation                     = is_union ? FFR_UNION : FFR_STRUCT;
  definition->size                               = size;
  definition->alignment                          = alignment;
  definition->holds_storage                      = holds_storage;
  definition->constrained                        = constrained;
  definition->info.t_struct.ordered_fields       = owned_fields;
  definition->info.t_struct.offsets              = offsets;
  definition->info.t_struct.ordered_fields_count = ordered_fields_count;

  f_runtime_template_store(definition, template_bytes, text_defaults);
  nexus_data_list_destroy(text_defaults);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static void f_runtime_primitive_define(FormaRuntime *runtime, const char *definition_name, FormaRepresentation representation, uint32 size,
                                       uint32 alignment) {
  FormaRuntimeTypeDefinition *definition = f_runtime_publish(runtime, definition_name, FTDK_PRIMITIVE, NULL);

  definition->representation = representation;
  definition->size           = size;
  definition->alignment      = alignment;
  definition->holds_storage  = (boolean)(representation == FFR_TEXT);
  definition->constrained    = definition->holds_storage;
}

static void f_runtime_builtins_register(FormaRuntime *runtime) {
  static const char *const names[FBTD_COUNT] = {"uint8", "uint16", "uint32", "uint64", "uint128", "int8",      "int16", "int32",
                                                "int64", "real32", "real64", "real",   "boolean", "timestamp", "text"};

  static const FormaRepresentation representations[FBTD_COUNT] = {FFR_UINT8,  FFR_UINT16, FFR_UINT32, FFR_UINT64, FFR_STRUCT,
                                                                  FFR_INT8,   FFR_INT16,  FFR_INT32,  FFR_INT64,  FFR_REAL32,
                                                                  FFR_REAL64, FFR_REAL64, FFR_UINT8,  FFR_UINT64, FFR_TEXT};

#if NEXUS_FLOAT_DOUBLE_PRECISION
  const FormaTypeDefinitionID real_target = FBTD_REAL64;
#else
  const FormaTypeDefinitionID real_target = FBTD_REAL32;
#endif

  static const uint32 sizes[FBTD_COUNT] = {1U, 2U, 4U, 8U, 16U, 1U, 2U, 4U, 8U, 4U, 8U, 8U, 1U, 8U, (uint32)NEXUS_SIZEOF(FormaText)};

  const FormaStructFieldDefinitionByName uint128_fields[2] = {{"lo", "uint64", NULL}, {"hi", "uint64", NULL}};

  FormaRuntimeTypeDefinition *boolean_definition;
  NexusError                 *error;
  uint32                      i;

  for (i = 0U; i < FBTD_COUNT; i++) {
    error = NEXUS_PROGRAM_ERROR_SUCCESS();

    if (i == FBTD_UINT128) {
      error = forma_runtime_type_definition_register_struct_by_names(runtime, names[i], uint128_fields, 2U, NULL);
    } else if (i == FBTD_REAL) {
      error = forma_runtime_type_definition_register_alias(runtime, names[i], real_target, FALSE, NULL);
    } else if (i == FBTD_BOOLEAN) {
      error = forma_runtime_type_definition_register_alias(runtime, names[i], FBTD_UINT8, TRUE, NULL);
    } else if (i == FBTD_TIMESTAMP) {
      error = forma_runtime_type_definition_register_alias(runtime, names[i], FBTD_UINT64, TRUE, NULL);
    } else {
      f_runtime_primitive_define(runtime, names[i], representations[i], sizes[i], i == FBTD_TEXT ? 4U : sizes[i]);
    }

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      NEXUS_PROGRAM_PANIC_ERROR(error);
    }

    NEXUS_PROGRAM_POSTCONDITION(nexus_data_slabbed_list_length_get(runtime->type_definitions) == i + 1U,
                                "built-in type ID does not match its immutable table");
  }

  boolean_definition              = (FormaRuntimeTypeDefinition *)nexus_data_slabbed_list_at(runtime->type_definitions, FBTD_BOOLEAN);
  boolean_definition->is_boolean  = TRUE;
  boolean_definition->constrained = TRUE;
}

FormaRuntime *forma_runtime_registry_create(void) {
  FormaRuntime          *runtime;
  NexusDataHashMapConfig names_config;
  NexusError            *error;

  runtime = (FormaRuntime *)nexus_memory_allocate(NEXUS_SIZEOF(*runtime));
  nexus_memory_bytes_clear(runtime, NEXUS_SIZEOF(*runtime));

  runtime->reference_size   = (uint32)NEXUS_SIZEOF(FormaReference);
  runtime->type_definitions = nexus_data_slabbed_list_create(NEXUS_SIZEOF(FormaRuntimeTypeDefinition), 64U, 64U);

  nexus_data_hashmap_config_initialize(&names_config, NEXUS_SIZEOF(const char *), NEXUS_SIZEOF(FormaTypeDefinitionID));
  names_config.hash             = f_runtime_name_hash;
  names_config.equals           = f_runtime_name_equals;
  names_config.initial_capacity = 64U;

  error = nexus_data_hashmap_create(&names_config, &runtime->type_names);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  f_runtime_builtins_register(runtime);

  return runtime;
}

FormaRuntime *forma_runtime_create(EchoRuntime *echo, EchoSystem *parent_system) {
  FormaRuntime *runtime;
  NexusError   *error;

  NEXUS_PROGRAM_PRECONDITION(echo != NULL, "echo must not be NULL");

  runtime       = forma_runtime_registry_create();
  runtime->echo = echo;

  error = echo_runtime_system_register(echo, FORMA_ECHO_LABEL, parent_system, &runtime->log_system);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  error = echo_context_create(echo, runtime->log_system, &runtime->log_context);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  echo_debug(runtime->log_context, "Initialized Runtime");

  return runtime;
}

void forma_runtime_destroy(FormaRuntime *runtime) {
  uint_large registered_count;
  uint_large i;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");

  if (runtime->echo != NULL) {
    echo_debug(runtime->log_context, "Destroying runtime...");
  }

  registered_count = nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0U; i < registered_count; i++) {
    FormaRuntimeTypeDefinition *definition = (FormaRuntimeTypeDefinition *)nexus_data_slabbed_list_at(runtime->type_definitions, i);

    if (definition->definition_kind == FTDK_STRUCT || definition->definition_kind == FTDK_UNION) {
      if (definition->info.t_struct.ordered_fields != NULL) {
        nexus_memory_deallocate(definition->info.t_struct.ordered_fields);
      }
    } else if (definition->definition_kind == FTDK_ENUM) {
      nexus_memory_deallocate(definition->info.t_enum.values);
    } else if (definition->definition_kind == FTDK_OPAQUE) {
      /* The descriptor's name is the definition's. */
    }

    if (definition->definition_kind != FTDK_ALIAS) {
      if (definition->template_bytes != NULL) {
        nexus_memory_deallocate(definition->template_bytes);
      }

      if (definition->text_defaults != NULL) {
        nexus_memory_deallocate(definition->text_defaults);
      }
    }

    nexus_memory_deallocate(definition->definition_name);
  }

  nexus_data_hashmap_destroy(runtime->type_names);
  nexus_data_slabbed_list_destroy(runtime->type_definitions);
  nexus_memory_deallocate((void *)runtime->types);

  if (runtime->echo != NULL) {
    echo_context_destroy(runtime->log_context);
    (void)echo_runtime_system_unregister(runtime->echo, runtime->log_system);
  }

  nexus_memory_deallocate(runtime);
}

NexusError *forma_runtime_type_definition_register_opaque(FormaRuntime *runtime, const FormaOpaqueDescriptor *descriptor,
                                                          FormaTypeDefinitionID *out_definition_id) {
  FormaRuntimeTypeDefinition *definition;
  FormaTypeDefinitionID       existing = FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;
  NexusError                 *error;

  NEXUS_PROGRAM_PRECONDITION(descriptor != NULL, "descriptor must not be NULL");

  error = f_runtime_name_check(runtime, descriptor->name, &existing);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (existing != FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    return f_runtime_duplicate(descriptor->name);
  }

  if (descriptor->size == 0U || descriptor->size > FORMA_TYPE_DEFINITION_SIZE_MAX ||
      (descriptor->alignment != 1U && descriptor->alignment != 2U && descriptor->alignment != 4U && descriptor->alignment != 8U) ||
      descriptor->size % descriptor->alignment != 0U) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "opaque type '%s' has size %u and alignment %u", descriptor->name,
                                       descriptor->size, descriptor->alignment);
  }

  definition = f_runtime_publish(runtime, descriptor->name, FTDK_OPAQUE, out_definition_id);

  definition->representation   = FFR_OPAQUE;
  definition->size             = descriptor->size;
  definition->alignment        = descriptor->alignment;
  definition->strict           = TRUE;
  definition->constrained      = (boolean)(descriptor->validate != NULL);
  definition->info.opaque      = *descriptor;
  definition->info.opaque.name = definition->definition_name;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_alias(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinitionID original,
                                                         boolean strict_alias, FormaTypeDefinitionID *out_definition_id) {
  const FormaRuntimeTypeDefinition *source;
  FormaRuntimeTypeDefinition       *definition;
  FormaTypeDefinitionID             existing = FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;
  NexusError                       *error;

  error = f_runtime_name_check(runtime, definition_name, &existing);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (existing != FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    return f_runtime_duplicate(definition_name);
  }

  error = f_runtime_value_type_check(runtime, original, definition_name);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  source     = forma_runtime_type_get(runtime, original);
  definition = f_runtime_publish(runtime, definition_name, FTDK_ALIAS, out_definition_id);

  definition->representation      = source->representation;
  definition->size                = source->size;
  definition->alignment           = source->alignment;
  definition->holds_storage       = source->holds_storage;
  definition->strict              = (boolean)(strict_alias || source->strict);
  definition->is_boolean          = source->is_boolean;
  definition->constrained         = source->constrained;
  definition->base                = source->base;
  definition->template_bytes      = source->template_bytes;
  definition->text_defaults       = source->text_defaults;
  definition->text_defaults_count = source->text_defaults_count;
  definition->info.alias.alias_of = original;
  definition->info.alias.strict   = strict_alias;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_alias_by_name(FormaRuntime *runtime, const char *definition_name, const char *original_name,
                                                                 boolean strict_alias, FormaTypeDefinitionID *out_definition_id) {
  FormaTypeDefinitionID original;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(original_name != NULL, "original_name must not be NULL");

  if (!forma_runtime_type_definition_id_find(runtime, original_name, &original)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "type '%s' is not found", original_name);
  }

  return forma_runtime_type_definition_register_alias(runtime, definition_name, original, strict_alias, out_definition_id);
}

NexusError *forma_runtime_type_definition_declare_struct(FormaRuntime *runtime, const char *definition_name,
                                                         FormaTypeDefinitionID *out_definition_id) {
  FormaRuntimeTypeDefinition *definition;
  FormaTypeDefinitionID       existing = FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;
  NexusError                 *error;

  error = f_runtime_name_check(runtime, definition_name, &existing);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (existing != FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    if (forma_runtime_type_get(runtime, existing)->definition_kind != FTDK_STRUCT) {
      return f_runtime_duplicate(definition_name);
    }

    if (out_definition_id != NULL) {
      *out_definition_id = existing;
    }

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  definition                 = f_runtime_publish(runtime, definition_name, FTDK_STRUCT, out_definition_id);
  definition->representation = FFR_STRUCT;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_struct(FormaRuntime *runtime, const char *definition_name,
                                                          const FormaStructFieldDefinition *ordered_fields, uint16 ordered_fields_count,
                                                          FormaTypeDefinitionID *out_definition_id) {
  return f_runtime_members_define(runtime, definition_name, ordered_fields, ordered_fields_count, FALSE, out_definition_id);
}

NexusError *forma_runtime_type_definition_register_union(FormaRuntime *runtime, const char *definition_name,
                                                         const FormaStructFieldDefinition *variants, uint16 variants_count,
                                                         FormaTypeDefinitionID *out_definition_id) {
  return f_runtime_members_define(runtime, definition_name, variants, variants_count, TRUE, out_definition_id);
}

NexusError *forma_runtime_type_definition_register_struct_by_names(FormaRuntime *runtime, const char *definition_name,
                                                                   const FormaStructFieldDefinitionByName *ordered_fields,
                                                                   uint16 ordered_fields_count, FormaTypeDefinitionID *out_definition_id) {
  FormaStructFieldDefinition *resolved_fields;
  NexusError                 *error;
  uint16                      i;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(ordered_fields != NULL, "ordered_fields must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(ordered_fields_count > 0, "ordered_fields_count must be greater than zero");

  resolved_fields = (FormaStructFieldDefinition *)nexus_memory_allocate(NEXUS_SIZEOF(*resolved_fields) * ordered_fields_count);
  error           = NEXUS_PROGRAM_ERROR_SUCCESS();

  for (i = 0U; i < ordered_fields_count; i++) {
    NEXUS_PROGRAM_PRECONDITION(ordered_fields[i].type_definition_name != NULL, "field type name must not be NULL");

    resolved_fields[i].name     = ordered_fields[i].name;
    resolved_fields[i].metadata = ordered_fields[i].metadata;

    if (!forma_runtime_type_definition_id_find(runtime, ordered_fields[i].type_definition_name, &resolved_fields[i].type_definition_id)) {
      error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "type '%s' is not found", ordered_fields[i].type_definition_name);

      break;
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = forma_runtime_type_definition_register_struct(runtime, definition_name, resolved_fields, ordered_fields_count, out_definition_id);
  }

  nexus_memory_deallocate(resolved_fields);

  return error;
}

NexusError *forma_runtime_type_definition_register_enum(FormaRuntime *runtime, const char *definition_name, const FormaEnumValueDefinition *values,
                                                        uint16 values_count, FormaTypeDefinitionID *out_definition_id) {
  FormaRuntimeTypeDefinition *definition;
  FormaEnumValueDefinition   *owned_values;
  FormaTypeDefinitionID       existing = FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;
  NexusError                 *error;
  char                       *cursor;
  uint_large                  block_size;
  int32                       initial;
  uint16                      i;
  uint16                      j;

  NEXUS_PROGRAM_PRECONDITION(values != NULL, "values must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(values_count > 0, "values_count must be greater than zero");

  error = f_runtime_name_check(runtime, definition_name, &existing);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (existing != FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    return f_runtime_duplicate(definition_name);
  }

  block_size = NEXUS_SIZEOF(*owned_values) * values_count;
  initial    = values[0].value;

  /* Enums are small; a quadratic duplicate check avoids two hash maps. */
  for (i = 0U; i < values_count; i++) {
    NEXUS_PROGRAM_PRECONDITION(values[i].name != NULL, "value name must not be NULL");

    if (values[i].name[0] == '\0' || nexus_strings_string_length_get(values[i].name) > F_NAME_LENGTH_MAX) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_INVALID, "value name must be 1 to %u bytes", F_NAME_LENGTH_MAX);
    }

    for (j = 0U; j < i; j++) {
      if (values[j].value == values[i].value) {
        return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "value %d is repeated", values[i].value);
      }

      if (nexus_strings_string_equals(values[j].name, values[i].name)) {
        return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_FIELD_DUPLICATE, "value '%s' is repeated", values[i].name);
      }
    }

    initial = values[i].value == 0 ? 0 : initial;
    block_size += nexus_strings_string_length_get(values[i].name) + 1U;
  }

  owned_values = (FormaEnumValueDefinition *)nexus_memory_allocate(block_size);
  cursor       = (char *)(owned_values + values_count);

  for (i = 0U; i < values_count; i++) {
    owned_values[i].name  = f_runtime_string_place(values[i].name, &cursor);
    owned_values[i].value = values[i].value;
  }

  definition = f_runtime_publish(runtime, definition_name, FTDK_ENUM, out_definition_id);

  definition->representation           = FFR_ENUM;
  definition->size                     = 4U;
  definition->alignment                = 4U;
  definition->constrained              = TRUE;
  definition->info.t_enum.values       = owned_values;
  definition->info.t_enum.values_count = values_count;
  definition->info.t_enum.initial      = initial;

  if (initial != 0) {
    definition->template_bytes = (byte *)nexus_memory_allocate(4U);
    nexus_memory_bytes_copy(&initial, definition->template_bytes, 4U);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/*
Registers a type derived from another one under its generated name, or finds it. out_definition is
NULL when it already exists.
*/
static NexusError *f_runtime_derived_register(FormaRuntime *runtime, FormaTypeDefinitionKind kind, FormaTypeDefinitionID argument, uint32 count,
                                              FormaTypeDefinitionID *out_definition_id, FormaRuntimeTypeDefinition **out_definition) {
  const FormaRuntimeTypeDefinition *source;
  FormaTypeDefinitionID             existing = FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;
  NexusError                       *error;
  char                              name[F_NAME_SIZE_MAX + 32U];

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_definition_id != NULL, "out_definition_id must not be NULL");

  *out_definition = NULL;

  if (argument >= nexus_data_slabbed_list_length_get(runtime->type_definitions)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type ID '%u' is invalid", (uint32)argument);
  }

  source = forma_runtime_type_get(runtime, argument);

  /* A generated name too long for the buffer is also too long to register, which the check reports. */
  if (kind == FTDK_ARRAY) {
    (void)nexus_strings_string_format_with_truncation(name, NEXUS_SIZEOF(name), "%s[%u]", source->definition_name, count);
  } else {
    (void)nexus_strings_string_format_with_truncation(name, NEXUS_SIZEOF(name), kind == FTDK_LIST ? "list<%s>" : "ref<%s>", source->definition_name);
  }

  error = f_runtime_name_check(runtime, name, &existing);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (existing != FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
    const FormaRuntimeTypeDefinition *found = forma_runtime_type_get(runtime, existing);
    boolean                           same  = (boolean)(found->definition_kind == kind);

    if (same && kind == FTDK_ARRAY) {
      same = (boolean)(found->info.array.element == argument && found->info.array.count == count);
    } else if (same) {
      same = (boolean)((kind == FTDK_LIST ? found->info.list.element : found->info.reference.target) == argument);
    }

    if (!same) {
      return f_runtime_duplicate(name);
    }

    *out_definition_id = existing;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  *out_definition = f_runtime_publish(runtime, name, kind, out_definition_id);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_array(FormaRuntime *runtime, FormaTypeDefinitionID element, uint32 count,
                                                         FormaTypeDefinitionID *out_definition_id) {
  const FormaRuntimeTypeDefinition *source;
  FormaRuntimeTypeDefinition       *definition;
  NexusDataList                    *text_defaults;
  NexusError                       *error;
  byte                             *template_bytes;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(count > 0U, "count must be greater than zero");

  error = f_runtime_value_type_check(runtime, element, "array");
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  source = forma_runtime_type_get(runtime, element);

  if (count > FORMA_TYPE_DEFINITION_SIZE_MAX / source->size) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "array of %u '%s' is larger than %u bytes", count,
                                       source->definition_name, FORMA_TYPE_DEFINITION_SIZE_MAX);
  }

  error = f_runtime_derived_register(runtime, FTDK_ARRAY, element, count, out_definition_id, &definition);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || definition == NULL) {
    return error;
  }

  definition->representation     = FFR_ARRAY;
  definition->size               = source->size * count;
  definition->alignment          = source->alignment;
  definition->holds_storage      = source->holds_storage;
  definition->constrained        = source->constrained;
  definition->info.array.element = element;
  definition->info.array.count   = count;

  if (source->template_bytes != NULL || source->text_defaults_count > 0U) {
    template_bytes = (byte *)nexus_memory_allocate(definition->size);
    nexus_memory_bytes_clear(template_bytes, definition->size);
    text_defaults = nexus_data_list_create(NEXUS_SIZEOF(FormaTextDefault), 4U);

    f_runtime_template_add(source, 0U, count, template_bytes, text_defaults);
    f_runtime_template_store(definition, template_bytes, text_defaults);
    nexus_data_list_destroy(text_defaults);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_list(FormaRuntime *runtime, FormaTypeDefinitionID element,
                                                        FormaTypeDefinitionID *out_definition_id) {
  FormaRuntimeTypeDefinition *definition;
  NexusError                 *error;

  error = f_runtime_derived_register(runtime, FTDK_LIST, element, 0U, out_definition_id, &definition);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || definition == NULL) {
    return error;
  }

  definition->representation    = FFR_LIST;
  definition->size              = (uint32)NEXUS_SIZEOF(FormaList);
  definition->alignment         = 4U;
  definition->holds_storage     = TRUE;
  definition->constrained       = TRUE;
  definition->info.list.element = element;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_register_reference(FormaRuntime *runtime, FormaTypeDefinitionID target,
                                                             FormaTypeDefinitionID *out_definition_id) {
  FormaRuntimeTypeDefinition *definition;
  NexusError                 *error;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");

  if (target >= nexus_data_slabbed_list_length_get(runtime->type_definitions) ||
      forma_runtime_type_get(runtime, forma_runtime_type_get(runtime, target)->base)->definition_kind != FTDK_STRUCT) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "a reference needs a struct type");
  }

  error = f_runtime_derived_register(runtime, FTDK_REFERENCE, target, 0U, out_definition_id, &definition);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || definition == NULL) {
    return error;
  }

  definition->representation        = FFR_REFERENCE;
  definition->size                  = runtime->reference_size;
  definition->alignment             = runtime->reference_size;
  definition->constrained           = TRUE;
  definition->info.reference.target = target;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_runtime_type_definition_get(FormaRuntime *runtime, FormaTypeDefinitionID definition_id, FormaTypeDefinition *out_definition) {
  const FormaRuntimeTypeDefinition *definition;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_definition != NULL, "out_definition must not be NULL");

  if (definition_id >= nexus_data_slabbed_list_length_get(runtime->type_definitions)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type ID '%u' is invalid", (uint32)definition_id);
  }

  definition = forma_runtime_type_get(runtime, definition_id);
  nexus_memory_bytes_clear(out_definition, NEXUS_SIZEOF(*out_definition));

  out_definition->definition_name = definition->definition_name;
  out_definition->definition_kind = definition->definition_kind;
  out_definition->representation  = definition->representation;
  out_definition->size            = definition->size;
  out_definition->alignment       = definition->alignment;

  if (definition->definition_kind == FTDK_ALIAS) {
    out_definition->info.alias.alias_of = definition->info.alias.alias_of;
    out_definition->info.alias.strict   = definition->info.alias.strict;
  } else if (definition->definition_kind == FTDK_STRUCT || definition->definition_kind == FTDK_UNION) {
    out_definition->info.t_struct.ordered_fields       = definition->info.t_struct.ordered_fields;
    out_definition->info.t_struct.offsets              = definition->info.t_struct.offsets;
    out_definition->info.t_struct.ordered_fields_count = definition->info.t_struct.ordered_fields_count;
  } else if (definition->definition_kind == FTDK_ENUM) {
    out_definition->info.t_enum.values       = definition->info.t_enum.values;
    out_definition->info.t_enum.values_count = definition->info.t_enum.values_count;
  } else if (definition->definition_kind == FTDK_ARRAY) {
    out_definition->info.array.element = definition->info.array.element;
    out_definition->info.array.count   = definition->info.array.count;
  } else if (definition->definition_kind == FTDK_LIST) {
    out_definition->info.list.element = definition->info.list.element;
  } else if (definition->definition_kind == FTDK_REFERENCE) {
    out_definition->info.reference.target = definition->info.reference.target;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

boolean forma_runtime_type_definition_id_find(const FormaRuntime *runtime, const char *definition_name, FormaTypeDefinitionID *out_definition_id) {
  const FormaTypeDefinitionID *found;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(definition_name != NULL, "definition_name must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_definition_id != NULL, "out_definition_id must not be NULL");

  found = (const FormaTypeDefinitionID *)nexus_data_hashmap_get_const(runtime->type_names, (const void *)&definition_name);
  if (found == NULL) {
    return FALSE;
  }

  *out_definition_id = *found;

  return TRUE;
}

NexusError *forma_runtime_type_definition_get_by_name(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinition *out_definition) {
  FormaTypeDefinitionID definition_id;

  NEXUS_PROGRAM_PRECONDITION(out_definition != NULL, "out_definition must not be NULL");

  if (!forma_runtime_type_definition_id_find(runtime, definition_name, &definition_id)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "type '%s' is not found", definition_name);
  }

  return forma_runtime_type_definition_get(runtime, definition_id, out_definition);
}

uint16 forma_runtime_type_definition_count_get(FormaRuntime *runtime) {
  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");

  return (uint16)nexus_data_slabbed_list_length_get(runtime->type_definitions);
}

boolean forma_runtime_type_definition_exists(FormaRuntime *runtime, const char *definition_name) {
  FormaTypeDefinitionID definition_id;

  return forma_runtime_type_definition_id_find(runtime, definition_name, &definition_id);
}
