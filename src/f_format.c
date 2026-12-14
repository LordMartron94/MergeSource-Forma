#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

#define F_FORMAT_DIMENSIONS_MAX 64U

#define F_FORMAT_CHUNK_SIZE 4096U

/*
Output that remembers the first failure, so writers need not check every call. Text is gathered
in chunks: most pieces are a few characters, and each append to the builder has a fixed cost.
*/
typedef struct FormaFormatOut {
  NexusStringBuilder *builder;
  NexusError         *error;
  uint_large          length;
  char                chunk[F_FORMAT_CHUNK_SIZE];
} FormaFormatOut;

static void f_format_flush(FormaFormatOut *out) {
  out->chunk[out->length] = '\0';

  if (out->length > 0U && out->error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    out->error = nexus_strings_string_builder_append(out->builder, out->chunk);
  }

  out->length = 0U;
}

static void f_format_put(FormaFormatOut *out, const char *text) {
  while (*text != '\0') {
    if (out->length == F_FORMAT_CHUNK_SIZE - 1U) {
      f_format_flush(out);
    }

    out->chunk[out->length++] = *text++;
  }
}

static void f_format_unsigned_put(FormaFormatOut *out, uint64 value) {
  char   digits[24];
  uint32 at = NEXUS_SIZEOF(digits) - 1U;

  digits[at] = '\0';

  do {
    digits[--at] = (char)('0' + (value % 10U));
    value /= 10U;
  } while (value != 0U);

  f_format_put(out, digits + at);
}

static void f_format_signed_put(FormaFormatOut *out, int64 value) {
  if (value < 0) {
    f_format_put(out, "-");
  }

  f_format_unsigned_put(out, value < 0 ? 0U - (uint64)value : (uint64)value);
}

/* The shortest form that reads back as the same number is not needed; an exact one is. */
static void f_format_real_put(FormaFormatOut *out, real64 value, int digits) {
  char   text[40];
  uint64 bits;

  nexus_memory_bytes_copy(&value, &bits, NEXUS_SIZEOF(bits));

  /* Small whole numbers are common in real data and need no conversion; -0 keeps its sign below. */
  if (bits == 0U) {
    f_format_put(out, "0");
  } else if (value > -1.0e9 && value < 1.0e9 && value != 0.0 && (real64)(int32)value == value) {
    f_format_signed_put(out, (int64)(int32)value);
  } else if (value >= -REAL64_MAX_VAL && value <= REAL64_MAX_VAL) {
    (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "%.*g", digits, value);
    f_format_put(out, text);
  } else if (value > 0.0) {
    f_format_put(out, "inf");
  } else {
    f_format_put(out, value < 0.0 ? "-inf" : "nan");
  }
}

static void f_format_quoted_put(FormaFormatOut *out, const char *text) {
  static const char digits[] = "0123456789abcdef";
  char              piece[8];

  f_format_put(out, "\"");

  while (*text != '\0') {
    uint_large plain = 0U;
    byte       character;

    /* Ordinary characters go out in runs. */
    while (text[plain] != '\0' && (byte)text[plain] >= 0x20U && text[plain] != '"' && text[plain] != '\\' && (byte)text[plain] != 0x7FU) {
      plain++;
    }

    if (plain > 0U) {
      char       run[128];
      uint_large length = plain < NEXUS_SIZEOF(run) - 1U ? plain : NEXUS_SIZEOF(run) - 1U;

      nexus_memory_bytes_copy(text, run, length);
      run[length] = '\0';
      f_format_put(out, run);
      text += length;
      continue;
    }

    character = (byte)*text++;
    piece[0]  = '\\';
    piece[2]  = '\0';

    if (character == '\n') {
      piece[1] = 'n';
    } else if (character == '\t') {
      piece[1] = 't';
    } else if (character == '\r') {
      piece[1] = 'r';
    } else if (character == '"' || character == '\\') {
      piece[1] = (char)character;
    } else {
      piece[1] = 'x';
      piece[2] = digits[character >> 4U];
      piece[3] = digits[character & 15U];
      piece[4] = '\0';
    }

    f_format_put(out, piece);
  }

  f_format_put(out, "\"");
}

static void f_format_fail(FormaFormatOut *out, const char *what, const char *name) {
  if (out->error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    out->error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_UNSUPPORTED, "%s '%s' cannot be written as source", what, name);
  }
}

static boolean f_format_is_identifier(const char *name) {
  uint_large i;

  if (name[0] >= '0' && name[0] <= '9') {
    return FALSE;
  }

  for (i = 0U; name[i] != '\0'; i++) {
    if (!((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= 'A' && name[i] <= 'Z') || (name[i] >= '0' && name[i] <= '9') || name[i] == '_')) {
      return FALSE;
    }
  }

  return (boolean)(i > 0U);
}

static void f_format_name_put(FormaFormatOut *out, const char *what, const char *name) {
  if (f_format_is_identifier(name)) {
    f_format_put(out, name);
  } else {
    f_format_fail(out, what, name);
  }
}

/* ---------------------------------------------------------------------------- */
/* DECLARATIONS                                                                 */
/* ---------------------------------------------------------------------------- */

/* Writes a type as used in a declaration, leaving array lengths for after the declarator. */
static void f_format_spelling_put(FormaFormatOut *out, const FormaRuntime *runtime, FormaTypeDefinitionID type, uint32 *dimensions,
                                  uint32 *dimensions_count) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, type);

  while (definition->definition_kind == FTDK_ARRAY && *dimensions_count < F_FORMAT_DIMENSIONS_MAX) {
    dimensions[(*dimensions_count)++] = definition->info.array.count;
    type                              = definition->info.array.element;
    definition                        = forma_runtime_type_get(runtime, type);
  }

  if (definition->definition_kind == FTDK_LIST) {
    uint32 inner[F_FORMAT_DIMENSIONS_MAX];
    uint32 inner_count = 0U;
    uint32 i;

    f_format_put(out, "list<");
    f_format_spelling_put(out, runtime, definition->info.list.element, inner, &inner_count);

    for (i = 0U; i < inner_count; i++) {
      f_format_put(out, "[");
      f_format_unsigned_put(out, inner[i]);
      f_format_put(out, "]");
    }

    f_format_put(out, ">");
  } else if (definition->definition_kind == FTDK_REFERENCE) {
    f_format_put(out, "ref<");
    f_format_name_put(out, "type", forma_runtime_type_get(runtime, definition->info.reference.target)->definition_name);
    f_format_put(out, ">");
  } else {
    f_format_name_put(out, "type", definition->definition_name);
  }
}

/* "type name[n];" without the semicolon. */
static void f_format_declarator_put(FormaFormatOut *out, const FormaRuntime *runtime, FormaTypeDefinitionID type, const char *name) {
  uint32 dimensions[F_FORMAT_DIMENSIONS_MAX];
  uint32 count = 0U;
  uint32 i;

  f_format_spelling_put(out, runtime, type, dimensions, &count);
  f_format_put(out, " ");
  f_format_name_put(out, "name", name);

  for (i = 0U; i < count; i++) {
    f_format_put(out, "[");
    f_format_unsigned_put(out, dimensions[i]);
    f_format_put(out, "]");
  }
}

static void f_format_field_put(FormaFormatOut *out, const FormaRuntime *runtime, const FormaStructFieldDefinition *field) {
  const FormaFieldMetadata *metadata = field->metadata;

  if (metadata != NULL && metadata->comment != NULL) {
    const char *comment = metadata->comment;
    uint_large  i;

    f_format_put(out, "  /* ");

    for (i = 0U; comment[i] != '\0'; i++) {
      char piece[3];

      /* A comment must not end itself early. */
      piece[0] = comment[i];
      piece[1] = comment[i] == '*' && comment[i + 1U] == '/' ? ' ' : '\0';
      piece[2] = '\0';
      f_format_put(out, piece);
    }

    f_format_put(out, " */\n");
  }

  f_format_put(out, "  ");
  f_format_declarator_put(out, runtime, field->type_definition_id, field->name);

  if (metadata != NULL && metadata->default_value != NULL) {
    f_format_put(out, " FORMA_DEFAULT(");
    f_format_put(out, metadata->default_value);
    f_format_put(out, ")");
  }

  if (metadata != NULL && metadata->unit != NULL) {
    f_format_put(out, " FORMA_UNIT(");
    f_format_quoted_put(out, metadata->unit);
    f_format_put(out, ")");
  }

  if (metadata != NULL && (metadata->has_minimum || metadata->has_maximum)) {
    f_format_put(out, " FORMA_RANGE(");
    f_format_real_put(out, metadata->has_minimum ? metadata->minimum : -1.7976931348623157e308, 17);
    f_format_put(out, ", ");
    f_format_real_put(out, metadata->has_maximum ? metadata->maximum : 1.7976931348623157e308, 17);
    f_format_put(out, ")");
  }

  f_format_put(out, ";\n");
}

static void f_format_definition_put(FormaFormatOut *out, const FormaRuntime *runtime, FormaTypeDefinitionID type) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, type);
  uint32                            i;

  switch (definition->definition_kind) {
  case FTDK_ALIAS:
    f_format_put(out, "typedef ");
    f_format_declarator_put(out, runtime, definition->info.alias.alias_of, definition->definition_name);
    f_format_put(out, definition->info.alias.strict ? " FORMA_STRICT;\n" : ";\n");
    break;
  case FTDK_ENUM:
    f_format_put(out, "enum ");
    f_format_name_put(out, "type", definition->definition_name);
    f_format_put(out, " {\n");

    for (i = 0U; i < definition->info.t_enum.values_count; i++) {
      f_format_put(out, "  ");
      f_format_name_put(out, "value", definition->info.t_enum.values[i].name);
      f_format_put(out, " = ");
      f_format_signed_put(out, definition->info.t_enum.values[i].value);
      f_format_put(out, ",\n");
    }

    f_format_put(out, "};\n");
    break;
  case FTDK_STRUCT:
  case FTDK_UNION:
    if (definition->info.t_struct.ordered_fields_count == 0U) {
      break;
    }

    f_format_put(out, definition->definition_kind == FTDK_UNION ? "union " : "struct ");
    f_format_name_put(out, "type", definition->definition_name);
    f_format_put(out, " {\n");

    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      f_format_field_put(out, runtime, definition->info.t_struct.ordered_fields + i);
    }

    f_format_put(out, "};\n");
    break;
  case FTDK_OPAQUE:
    f_format_put(out, "FORMA_OPAQUE(");
    f_format_name_put(out, "type", definition->definition_name);
    f_format_put(out, ", ");
    f_format_unsigned_put(out, definition->size);
    f_format_put(out, ", ");
    f_format_unsigned_put(out, definition->alignment);
    f_format_put(out, ");\n");
    break;
  default:
    break;
  }
}

/* The types a definition must follow, by position; FALSE past the last. */
static boolean f_format_dependency_get(const FormaRuntime *runtime, FormaTypeDefinitionID type, uint32 position,
                                       FormaTypeDefinitionID *out_dependency) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, type);

  if (type < FBTD_COUNT) {
    return FALSE;
  }

  switch (definition->definition_kind) {
  case FTDK_ALIAS:
    *out_dependency = definition->info.alias.alias_of;
    return (boolean)(position == 0U);
  case FTDK_ARRAY:
    *out_dependency = definition->info.array.element;
    return (boolean)(position == 0U);
  case FTDK_LIST:
    /* Structs are declared first, so a list of them waits for nothing; they are reached as roots. */
    *out_dependency = definition->info.list.element;
    return (boolean)(position == 0U && forma_runtime_type_get(runtime, *out_dependency)->definition_kind != FTDK_STRUCT);
  case FTDK_STRUCT:
  case FTDK_UNION:
    if (position >= definition->info.t_struct.ordered_fields_count) {
      return FALSE;
    }

    *out_dependency = definition->info.t_struct.ordered_fields[position].type_definition_id;
    return TRUE;
  default:
    return FALSE;
  }
}

/* The struct a type leads to without holding it, or the registry's size. */
static FormaTypeDefinitionID f_format_link_get(const FormaRuntime *runtime, FormaTypeDefinitionID type, uint32 none) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, type);

  if (definition->definition_kind == FTDK_REFERENCE) {
    return definition->info.reference.target;
  }

  if (definition->definition_kind == FTDK_LIST && forma_runtime_type_get(runtime, definition->info.list.element)->definition_kind == FTDK_STRUCT) {
    return definition->info.list.element;
  }

  return (FormaTypeDefinitionID)none;
}

void forma_format_types_order(const FormaRuntime *runtime, const FormaTypeDefinitionID *types, uint32 types_count, FormaTypeDefinitionID *out_order,
                              uint32 *out_count) {
  uint32                 total = (uint32)nexus_data_slabbed_list_length_get(runtime->type_definitions);
  FormaTypeDefinitionID *roots;
  FormaTypeDefinitionID *stack;
  uint32                *positions;
  byte                  *state;
  uint32                 roots_count = 0U;
  uint32                 order_count = 0U;
  uint32                 i;

  roots     = (FormaTypeDefinitionID *)nexus_memory_allocate((total + types_count + 1U) * NEXUS_SIZEOF(*roots));
  stack     = (FormaTypeDefinitionID *)nexus_memory_allocate((total + 1U) * NEXUS_SIZEOF(*stack));
  positions = (uint32 *)nexus_memory_allocate((total + 1U) * NEXUS_SIZEOF(*positions));
  state     = (byte *)nexus_memory_allocate(total + 1U);
  nexus_memory_bytes_clear(state, total + 1U);

  for (i = 0U; i < types_count; i++) {
    roots[roots_count++] = types[i];
  }

  /* Depth first without recursion: a type is listed once everything it holds has been. */
  for (i = 0U; i < roots_count; i++) {
    uint32 depth = 0U;

    if (state[roots[i]] != 0U) {
      continue;
    }

    state[roots[i]]  = 1U;
    positions[depth] = 0U;
    stack[depth++]   = roots[i];

    while (depth > 0U) {
      FormaTypeDefinitionID type = stack[depth - 1U];
      FormaTypeDefinitionID dependency;
      FormaTypeDefinitionID link;

      if (f_format_dependency_get(runtime, type, positions[depth - 1U], &dependency)) {
        positions[depth - 1U]++;

        if (state[dependency] == 0U) {
          state[dependency] = 1U;
          positions[depth]  = 0U;
          stack[depth++]    = dependency;
        }

        continue;
      }

      link = f_format_link_get(runtime, type, total);
      if (link < total && state[link] == 0U && roots_count < total + types_count) {
        roots[roots_count++] = link;
      }

      out_order[order_count++] = type;
      depth--;
    }
  }

  *out_count = order_count;

  nexus_memory_deallocate(roots);
  nexus_memory_deallocate(stack);
  nexus_memory_deallocate(positions);
  nexus_memory_deallocate(state);
}

NexusError *forma_format_declarations_write(const FormaRuntime *runtime, const FormaTypeDefinitionID *types, uint32 types_count,
                                            NexusStringBuilder *builder) {
  uint32                 total = (uint32)nexus_data_slabbed_list_length_get(runtime->type_definitions);
  FormaTypeDefinitionID *order = (FormaTypeDefinitionID *)nexus_memory_allocate((total + 1U) * NEXUS_SIZEOF(*order));
  FormaFormatOut         out;
  uint32                 order_count;
  uint32                 i;

  out.builder = builder;
  out.error   = NEXUS_PROGRAM_ERROR_SUCCESS();
  out.length  = 0U;

  forma_format_types_order(runtime, types, types_count, order, &order_count);

  for (i = 0U; i < order_count; i++) {
    const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, order[i]);

    if (order[i] >= FBTD_COUNT && definition->definition_kind == FTDK_STRUCT) {
      f_format_put(&out, "struct ");
      f_format_name_put(&out, "type", definition->definition_name);
      f_format_put(&out, ";\n");
    }
  }

  for (i = 0U; i < order_count; i++) {
    if (order[i] >= FBTD_COUNT) {
      f_format_definition_put(&out, runtime, order[i]);
    }
  }

  nexus_memory_deallocate(order);

  f_format_flush(&out);

  return out.error;
}

/* ---------------------------------------------------------------------------- */
/* VALUES                                                                       */
/* ---------------------------------------------------------------------------- */

static void f_format_value_put(FormaFormatOut *out, const FormaHandle *handle, FormaTypeDefinitionID type, const byte *value, uint32 depth) {
  const FormaRuntimeTypeDefinition *own        = forma_runtime_type_get(handle->runtime, type);
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(handle->runtime, own->base);
  uint32                            i;

  if (own->is_boolean) {
    f_format_put(out, *value != 0U ? "true" : "false");

    return;
  }

  switch (definition->representation) {
  case FFR_UINT8:
    f_format_unsigned_put(out, *value);
    break;
  case FFR_UINT16:
    f_format_unsigned_put(out, *(const uint16 *)(const void *)value);
    break;
  case FFR_UINT32:
    f_format_unsigned_put(out, *(const uint32 *)(const void *)value);
    break;
  case FFR_UINT64:
    f_format_unsigned_put(out, *(const uint64 *)(const void *)value);
    break;
  case FFR_INT8:
    f_format_signed_put(out, *(const int8 *)value);
    break;
  case FFR_INT16:
    f_format_signed_put(out, *(const int16 *)(const void *)value);
    break;
  case FFR_INT32:
    f_format_signed_put(out, *(const int32 *)(const void *)value);
    break;
  case FFR_INT64:
    f_format_signed_put(out, *(const int64 *)(const void *)value);
    break;
  case FFR_REAL32:
    f_format_real_put(out, (real64) * (const real32 *)(const void *)value, 9);
    break;
  case FFR_REAL64:
    f_format_real_put(out, *(const real64 *)(const void *)value, 17);
    break;
  case FFR_TEXT: {
    const char *text = forma_string_get(handle, *(const FormaText *)(const void *)value);

    f_format_quoted_put(out, text == NULL ? "" : text);
    break;
  }
  case FFR_ENUM: {
    int32 number = *(const int32 *)(const void *)value;

    for (i = 0U; i < definition->info.t_enum.values_count; i++) {
      if (definition->info.t_enum.values[i].value == number) {
        f_format_name_put(out, "value", definition->info.t_enum.values[i].name);

        return;
      }
    }

    f_format_signed_put(out, number);
    break;
  }
  case FFR_REFERENCE: {
    FormaReference reference = *(const FormaReference *)(const void *)value;

    if (reference == FORMA_REFERENCE_NULL) {
      f_format_put(out, "null");
    } else {
      f_format_unsigned_put(out, forma_reference_index_get(reference));
    }
    break;
  }
  case FFR_STRUCT:
    f_format_put(out, "{");

    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      f_format_put(out, i == 0U ? "." : ", .");
      f_format_name_put(out, "field", definition->info.t_struct.ordered_fields[i].name);
      f_format_put(out, " = ");
      f_format_value_put(out, handle, definition->info.t_struct.ordered_fields[i].type_definition_id, value + definition->info.t_struct.offsets[i],
                         depth);
    }

    f_format_put(out, "}");
    break;
  case FFR_UNION: {
    uint32 variant = *(const uint32 *)(const void *)value;

    f_format_put(out, "{");

    if (variant < definition->info.t_struct.ordered_fields_count) {
      f_format_put(out, ".");
      f_format_name_put(out, "variant", definition->info.t_struct.ordered_fields[variant].name);
      f_format_put(out, " = ");
      f_format_value_put(out, handle, definition->info.t_struct.ordered_fields[variant].type_definition_id,
                         value + definition->info.t_struct.offsets[variant], depth);
    }

    f_format_put(out, "}");
    break;
  }
  case FFR_ARRAY: {
    FormaTypeDefinitionID element = definition->info.array.element;
    uint32                size    = forma_runtime_type_get(handle->runtime, element)->size;

    f_format_put(out, "{");

    for (i = 0U; i < definition->info.array.count; i++) {
      f_format_put(out, i == 0U ? "" : ", ");
      f_format_value_put(out, handle, element, value + ((uint_large)i * size), depth);
    }

    f_format_put(out, "}");
    break;
  }
  case FFR_LIST: {
    FormaList             list    = *(const FormaList *)(const void *)value;
    FormaTypeDefinitionID element = definition->info.list.element;
    uint32                size    = forma_runtime_type_get(handle->runtime, element)->size;
    const byte           *data    = list.count == 0U ? NULL : (const byte *)forma_list_get(handle, type, list);

    f_format_put(out, "{");

    for (i = 0U; data != NULL && i < list.count && depth < F_LIST_DEPTH_MAX && out->error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
      f_format_put(out, i == 0U ? "" : ", ");
      f_format_value_put(out, handle, element, data + ((uint_large)i * size), depth + 1U);
    }

    f_format_put(out, "}");
    break;
  }
  case FFR_OPAQUE: {
    const FormaOpaqueDescriptor *opaque = &definition->info.opaque;

    if (opaque->to_text != NULL && opaque->from_text != NULL) {
      NexusStringBuilder body  = nexus_strings_string_builder_create_growable(64U);
      NexusError        *error = opaque->to_text(value, &body, opaque->user_data);

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        out->error = error;
      } else {
        f_format_quoted_put(out, nexus_strings_string_builder_string_get(&body));
      }

      nexus_strings_string_builder_destroy(&body);
    } else {
      static const char digits[] = "0123456789abcdef";

      f_format_put(out, "\"hex:");

      for (i = 0U; i < definition->size; i++) {
        char piece[3];

        piece[0] = digits[value[i] >> 4U];
        piece[1] = digits[value[i] & 15U];
        piece[2] = '\0';
        f_format_put(out, piece);
      }

      f_format_put(out, "\"");
    }
    break;
  }
  default:
    break;
  }
}

NexusError *forma_format_write(const FormaHandle *handle, NexusStringBuilder *builder) {
  FormaTypeDefinitionID *types;
  FormaFormatOut         out;
  uint32                 count = 0U;
  uint32                 i;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(builder != NULL, "out must not be NULL");

  /* The text holds every record in the program's types, so tables still stored otherwise are converted now. */
  for (i = 0U; handle->stored_tables != NULL && i < handle->tables_capacity; i++) {
    if (handle->stored_tables[i] != NULL && forma_storage_table_find(handle, (FormaTypeDefinitionID)i) == NULL) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "the records of '%s' could not be converted",
                                         forma_runtime_type_get(handle->runtime, (FormaTypeDefinitionID)i)->definition_name);
    }
  }

  types = (FormaTypeDefinitionID *)nexus_memory_allocate((handle->tables_capacity + 1U) * NEXUS_SIZEOF(*types));

  for (i = 0U; i < handle->tables_capacity; i++) {
    if (handle->tables[i] != NULL) {
      types[count++] = (FormaTypeDefinitionID)i;
    }
  }

  out.builder = builder;
  out.error   = forma_format_declarations_write(handle->runtime, types, count, builder);
  out.length  = 0U;
  nexus_memory_deallocate(types);

  for (i = 0U; i < handle->tables_capacity && out.error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    const FormaTable *table = handle->tables[i];
    FormaRecordIndex  slot;

    if (table == NULL) {
      continue;
    }

    f_format_put(&out, "\nrecords ");
    f_format_name_put(&out, "type", forma_runtime_type_get(handle->runtime, table->type)->definition_name);
    f_format_put(&out, " {\n");

    for (slot = 0U; slot < table->slot_count && out.error->code == GLOBAL_NEXUS_ERROR_SUCCESS; slot++) {
      const byte *record = (const byte *)forma_table_record_get(handle, table->type, slot);

      if (record != NULL) {
        f_format_put(&out, "  [");
        f_format_unsigned_put(&out, slot);
        f_format_put(&out, "] = ");
        f_format_value_put(&out, handle, table->type, record, 0U);
        f_format_put(&out, ",\n");
      }
    }

    f_format_put(&out, "}\n");
  }

  if (handle->has_root && out.error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    f_format_put(&out, "\nroot ");
    f_format_name_put(&out, "type", forma_runtime_type_get(handle->runtime, handle->root_type)->definition_name);
    f_format_put(&out, " ");
    f_format_unsigned_put(&out, handle->root_index);
    f_format_put(&out, "\n");
  }

  f_format_flush(&out);

  return out.error;
}

/* ---------------------------------------------------------------------------- */
/* READING                                                                      */
/* ---------------------------------------------------------------------------- */

typedef struct FormaFormatReader {
  FormaHandle  *document; /* on a registry of the text's own types */
  FormaRuntime *client;
  FormaLexer    lexer;

  char      *decoded; /* the latest string literal */
  uint_large decoded_capacity;
} FormaFormatReader;

static NexusError *f_format_syntax_error(FormaToken token, const char *expected) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_SYNTAX, "line %u: expected %s, found '%.*s'", token.line, expected, (int)token.length,
                                     token.start);
}

static NexusError *f_format_expect(FormaFormatReader *reader, const char *punctuation) {
  FormaToken token = forma_lexer_next(&reader->lexer);

  return forma_lexer_token_is(token, punctuation) ? NEXUS_PROGRAM_ERROR_SUCCESS() : f_format_syntax_error(token, punctuation);
}

static boolean f_format_take(FormaFormatReader *reader, const char *punctuation) {
  FormaLexer ahead = reader->lexer;

  if (!forma_lexer_token_is(forma_lexer_next(&ahead), punctuation)) {
    return FALSE;
  }

  reader->lexer = ahead;

  return TRUE;
}

static NexusError *f_format_string_read(FormaFormatReader *reader, const char **out_string) {
  FormaToken token = forma_lexer_next(&reader->lexer);
  uint_large length;

  if (token.length >= reader->decoded_capacity) {
    nexus_memory_deallocate(reader->decoded);
    reader->decoded_capacity = token.length * 2U;
    reader->decoded          = (char *)nexus_memory_allocate(reader->decoded_capacity);
  }

  if (!forma_lexer_string_decode(token, reader->decoded, &length)) {
    return f_format_syntax_error(token, "a quoted string");
  }

  *out_string = reader->decoded;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static NexusError *f_format_index_read(FormaFormatReader *reader, FormaRecordIndex *out_index) {
  FormaToken token = forma_lexer_next(&reader->lexer);
  uint64     value = 0U;
  uint_large i;

  for (i = 0U; i < token.length && token.start[i] >= '0' && token.start[i] <= '9' && value < F_TABLE_SLOTS_MAX; i++) {
    value = (value * 10U) + (uint64)(token.start[i] - '0');
  }

  if (token.kind != FTK_NUMBER || i != token.length || value >= F_TABLE_SLOTS_MAX) {
    return f_format_syntax_error(token, "a record index");
  }

  *out_index = (FormaRecordIndex)value;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static NexusError *f_format_opaque_read(FormaFormatReader *reader, const FormaRuntimeTypeDefinition *definition, byte *value) {
  const FormaOpaqueDescriptor *opaque = &definition->info.opaque;
  FormaTypeDefinitionID        client_type;
  const char                  *text;
  NexusError                  *error;
  uint32                       i;

  error = f_format_string_read(reader, &text);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  /* The text's own registry has no hooks; the program's type has them. */
  if (forma_runtime_type_definition_id_find(reader->client, definition->definition_name, &client_type) &&
      forma_runtime_type_get(reader->client, client_type)->definition_kind == FTDK_OPAQUE) {
    opaque = &forma_runtime_type_get(reader->client, client_type)->info.opaque;
  }

  if (text[0] == 'h' && text[1] == 'e' && text[2] == 'x' && text[3] == ':') {
    static const char digits[] = "0123456789abcdef";

    text += 4;

    for (i = 0U; i < definition->size * 2U; i++) {
      uint32 digit;

      for (digit = 0U; digit < 16U && digits[digit] != text[i]; digit++) {
      }

      if (digit == 16U) {
        break;
      }

      value[i / 2U] = (byte)(i % 2U == 0U ? digit << 4U : value[i / 2U] | digit);
    }

    if (i == definition->size * 2U && text[i] == '\0') {
      return error;
    }
  } else if (opaque->from_text != NULL && opaque->size == definition->size && opaque->from_text(text, value, opaque->user_data)) {
    return error;
  }

  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_SYNTAX, "line %u: not a value of '%s'", reader->lexer.line, definition->definition_name);
}

static NexusError *f_format_value_read(FormaFormatReader *reader, FormaTypeDefinitionID type, byte *value, uint32 depth);

/* Reads one member of a struct, then holds it to the field's stated range. */
static NexusError *f_format_field_read(FormaFormatReader *reader, const FormaStructFieldDefinition *field, byte *value, uint32 depth) {
  const FormaFieldMetadata *metadata = field->metadata;
  uint32                    line     = reader->lexer.line;
  NexusError               *error    = f_format_value_read(reader, field->type_definition_id, value, depth);
  FormaField                location = {0U, 0U, 0U};
  real64                    number;

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || metadata == NULL || (!metadata->has_minimum && !metadata->has_maximum)) {
    return error;
  }

  location.representation = (uint16)forma_runtime_type_get(reader->document->runtime, field->type_definition_id)->representation;
  number                  = forma_field_real_get(value, location);

  if (location.representation <= FFR_REAL64 &&
      ((metadata->has_minimum && !(number >= metadata->minimum)) || (metadata->has_maximum && !(number <= metadata->maximum)))) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_VALUE_OUT_OF_RANGE, "line %u: '%s' is outside its range", line, field->name);
  }

  return error;
}

static NexusError *f_format_value_read(FormaFormatReader *reader, FormaTypeDefinitionID type, byte *value, uint32 depth) {
  FormaHandle                      *document   = reader->document;
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(document->runtime, forma_runtime_type_get(document->runtime, type)->base);
  NexusError                       *error      = NEXUS_PROGRAM_ERROR_SUCCESS();
  FormaToken                        token;
  uint32                            i;

  if (depth >= F_LIST_DEPTH_MAX) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_UNSUPPORTED, "line %u: values nest too deeply", reader->lexer.line);
  }

  switch (definition->representation) {
  case FFR_TEXT: {
    const char *text = NULL;

    error = f_format_string_read(reader, &text);

    return error->code != GLOBAL_NEXUS_ERROR_SUCCESS ? error : forma_string_set(document, (FormaText *)(void *)value, text);
  }
  case FFR_OPAQUE:
    return f_format_opaque_read(reader, definition, value);
  case FFR_REFERENCE: {
    FormaRecordIndex index = 0U;

    if (f_format_take(reader, "null")) {
      *(FormaReference *)(void *)value = FORMA_REFERENCE_NULL;

      return error;
    }

    error = f_format_index_read(reader, &index);
    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      *(FormaReference *)(void *)value = forma_reference_make(index);
    }

    return error;
  }
  case FFR_STRUCT: {
    uint32 next = 0U;

    error = f_format_expect(reader, "{");

    while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_format_take(reader, "}")) {
      uint32 count = definition->info.t_struct.ordered_fields_count;
      uint32 tried;

      error = f_format_expect(reader, ".");
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        break;
      }

      token = forma_lexer_next(&reader->lexer);

      /* Text is written in field order, so the field after the last one is tried first. */
      for (tried = 0U; tried < count; tried++) {
        i = next + tried < count ? next + tried : next + tried - count;

        if (forma_lexer_token_is(token, definition->info.t_struct.ordered_fields[i].name)) {
          break;
        }
      }

      if (tried == count) {
        return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_UNKNOWN_NAME, "line %u: '%s' has no field '%.*s'", token.line,
                                           definition->definition_name, (int)token.length, token.start);
      }

      error = f_format_expect(reader, "=");
      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_format_field_read(reader, definition->info.t_struct.ordered_fields + i, value + definition->info.t_struct.offsets[i], depth);
      }

      next = i + 1U;

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_format_take(reader, ",")) {
        error = f_format_expect(reader, "}");
        break;
      }
    }

    return error;
  }
  case FFR_UNION:
    error = f_format_expect(reader, "{");

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || f_format_take(reader, "}")) {
      return error;
    }

    error = f_format_expect(reader, ".");
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    token = forma_lexer_next(&reader->lexer);

    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      if (forma_lexer_token_is(token, definition->info.t_struct.ordered_fields[i].name)) {
        break;
      }
    }

    if (i == definition->info.t_struct.ordered_fields_count) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_UNKNOWN_NAME, "line %u: '%s' has no variant '%.*s'", token.line,
                                         definition->definition_name, (int)token.length, token.start);
    }

    error = forma_union_select(document, type, value, i);
    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = f_format_expect(reader, "=");
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = f_format_value_read(reader, definition->info.t_struct.ordered_fields[i].type_definition_id,
                                  value + definition->info.t_struct.offsets[i], depth);
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      (void)f_format_take(reader, ",");
      error = f_format_expect(reader, "}");
    }

    return error;
  case FFR_ARRAY: {
    FormaTypeDefinitionID element = definition->info.array.element;
    uint32                size    = forma_runtime_type_get(document->runtime, element)->size;

    error = f_format_expect(reader, "{");

    for (i = 0U; error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_format_take(reader, "}"); i++) {
      if (i == definition->info.array.count) {
        return f_format_syntax_error(forma_lexer_next(&reader->lexer), "no more elements");
      }

      error = f_format_value_read(reader, element, value + ((uint_large)i * size), depth);

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_format_take(reader, ",")) {
        return f_format_expect(reader, "}");
      }
    }

    return error;
  }
  case FFR_LIST: {
    FormaTypeDefinitionID element = definition->info.list.element;
    FormaList            *list    = (FormaList *)(void *)value;

    error = f_format_expect(reader, "{");

    while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_format_take(reader, "}")) {
      void *added;

      error = forma_list_append(document, type, list, &added);
      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_format_value_read(reader, element, (byte *)added, depth + 1U);
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_format_take(reader, ",")) {
        return f_format_expect(reader, "}");
      }
    }

    return error;
  }
  default:
    token = forma_lexer_next(&reader->lexer);

    if (!forma_field_token_parse(document->runtime, type, token, value)) {
      return f_format_syntax_error(token, "a value of this field's type");
    }

    return error;
  }
}

/* Reads "Name { [index] = value, ... }". */
static NexusError *f_format_records_read(FormaFormatReader *reader) {
  FormaHandle          *document = reader->document;
  FormaTypeDefinitionID type;
  FormaTable           *table;
  NexusDataList        *listed; /* one byte per slot */
  NexusError           *error;
  FormaToken            token = forma_lexer_next(&reader->lexer);
  char                  name[F_NAME_LENGTH_MAX + 1U];
  FormaRecordIndex      i;

  if (token.kind != FTK_IDENTIFIER || !forma_lexer_token_copy(token, name, NEXUS_SIZEOF(name))) {
    return f_format_syntax_error(token, "a type name");
  }

  error = forma_parser_type_find(document->runtime, reader->client, name, token.line, &type);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = forma_storage_table_ensure(document, type, &table);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_format_expect(reader, "{");
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (table->slot_count != 0U) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_SYNTAX, "line %u: records of '%s' are listed twice", token.line, name);
  }

  listed = nexus_data_list_create(1U, 64U);

  while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_format_take(reader, "}")) {
    FormaRecordIndex index;
    FormaRecordIndex first;
    byte             present = 0U;

    error = f_format_expect(reader, "[");
    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = f_format_index_read(reader, &index);
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = f_format_expect(reader, "]");
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = f_format_expect(reader, "=");
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && index >= table->slot_count) {
      /* A gap this wide is a mistake rather than removed records. */
      if (index - table->slot_count > 0x100000U) {
        error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_VALUE_OUT_OF_RANGE, "line %u: record %llu leaves too wide a gap", token.line,
                                            (unsigned long long)index);
      } else {
        error = forma_table_slots_append(document, type, index - table->slot_count + 1U, &first);

        while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && nexus_data_list_length_get(listed) < table->slot_count) {
          (void)nexus_data_list_append(listed, &present);
        }
      }
    }

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      break;
    }

    ((byte *)nexus_data_list_data_get(listed))[index] = 1U;
    error = f_format_value_read(reader, table->type, (byte *)forma_table_record_edit(document, table->type, index), 0U);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_format_take(reader, ",")) {
      error = f_format_expect(reader, "}");
      break;
    }
  }

  /* Indices the text skips stay empty. */
  for (i = 0U; error->code == GLOBAL_NEXUS_ERROR_SUCCESS && i < table->slot_count; i++) {
    if (((const byte *)nexus_data_list_data_get(listed))[i] == 0U) {
      error = forma_table_record_remove(document, table->type, i);
    }
  }

  nexus_data_list_destroy(listed);

  return error;
}

static NexusError *f_format_body_read(FormaFormatReader *reader) {
  NexusError *error = NEXUS_PROGRAM_ERROR_SUCCESS();

  while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    FormaToken token = forma_lexer_next(&reader->lexer);

    if (token.kind == FTK_END) {
      break;
    }

    if (forma_lexer_token_is(token, "records")) {
      error = f_format_records_read(reader);
    } else if (forma_lexer_token_is(token, "root")) {
      FormaTypeDefinitionID type = 0U;
      char                  name[F_NAME_LENGTH_MAX + 1U];
      FormaRecordIndex      index = 0U;

      token = forma_lexer_next(&reader->lexer);

      if (token.kind != FTK_IDENTIFIER || !forma_lexer_token_copy(token, name, NEXUS_SIZEOF(name))) {
        return f_format_syntax_error(token, "a type name");
      }

      error = forma_parser_type_find(reader->document->runtime, reader->client, name, token.line, &type);
      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_format_index_read(reader, &index);
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = forma_handle_root_set(reader->document, type, index);
      }
    } else {
      error = f_format_syntax_error(token, "'records' or 'root'");
    }
  }

  return error;
}

NexusError *forma_format_read(FormaRuntime *runtime, const char *text, FormaHandle **out_handle) {
  FormaFormatReader reader;
  FormaRuntime     *registry;
  FormaHandle      *handle;
  NexusError       *error;
  boolean           data_loss = FALSE;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(text != NULL, "text must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_handle != NULL, "out_handle must not be NULL");

  *out_handle = NULL;

  registry                = forma_runtime_registry_create();
  reader.client           = runtime;
  reader.document         = forma_handle_create(registry);
  reader.decoded_capacity = 256U;
  reader.decoded          = (char *)nexus_memory_allocate(reader.decoded_capacity);
  forma_lexer_initialize(&reader.lexer, text);

  error = forma_parser_declarations_parse(registry, runtime, &reader.lexer, NULL);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_format_body_read(&reader);
  }

  /* The program's types may differ from the text's, so the records are moved across by name. */
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    handle = forma_handle_create(runtime);
    error  = forma_transform_document_copy(reader.document, handle, &data_loss);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      handle->data_loss = data_loss;
      *out_handle       = handle;
    } else {
      forma_handle_destroy(handle);
    }
  }

  nexus_memory_deallocate(reader.decoded);
  forma_handle_destroy(reader.document);
  forma_runtime_destroy(registry);

  return error;
}
