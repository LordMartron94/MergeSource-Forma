#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

/* 2^63 and 2^64 as doubles: the first values past the integer ranges. */
#define F_FIELD_INT64_LIMIT  9223372036854775808.0
#define F_FIELD_UINT64_LIMIT 18446744073709551616.0

static boolean f_field_unsigned_parse(const char *text, uint64 maximum, byte *out_value, uint32 size) {
  uint64 value = 0U;

  if (nexus_strings_string_to_uint64(text, &value)->code != GLOBAL_NEXUS_ERROR_SUCCESS || value > maximum) {
    return FALSE;
  }

  if (size == 1U) {
    *out_value = (byte)value;
  } else if (size == 2U) {
    *(uint16 *)(void *)out_value = (uint16)value;
  } else if (size == 4U) {
    *(uint32 *)(void *)out_value = (uint32)value;
  } else {
    *(uint64 *)(void *)out_value = value;
  }

  return TRUE;
}

static boolean f_field_signed_parse(const char *text, int64 minimum, int64 maximum, byte *out_value, uint32 size) {
  int64 value = 0;

  if (nexus_strings_string_to_int64(text, &value)->code != GLOBAL_NEXUS_ERROR_SUCCESS || value < minimum || value > maximum) {
    return FALSE;
  }

  if (size == 1U) {
    *(int8 *)out_value = (int8)value;
  } else if (size == 2U) {
    *(int16 *)(void *)out_value = (int16)value;
  } else if (size == 4U) {
    *(int32 *)(void *)out_value = (int32)value;
  } else {
    *(int64 *)(void *)out_value = value;
  }

  return TRUE;
}

/* Infinities and NaN are written by name, which the number conversions reject. */
static boolean f_field_real_parse(const char *text, byte *out_value, boolean is_real32) {
  uint32 bits32 = 0U;
  uint64 bits64 = 0U;

  if (nexus_strings_string_equals(text, "inf")) {
    bits32 = 0x7F800000U;
    bits64 = 0x7FF0000000000000ULL;
  } else if (nexus_strings_string_equals(text, "-inf")) {
    bits32 = 0xFF800000U;
    bits64 = 0xFFF0000000000000ULL;
  } else if (nexus_strings_string_equals(text, "nan")) {
    bits32 = 0x7FC00000U;
    bits64 = 0x7FF8000000000000ULL;
  } else if (is_real32) {
    return (boolean)(nexus_strings_string_to_real32(text, (real32 *)(void *)out_value)->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  } else {
    return (boolean)(nexus_strings_string_to_real64(text, (real64 *)(void *)out_value)->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  }

  if (is_real32) {
    nexus_memory_bytes_copy(&bits32, out_value, 4U);
  } else {
    nexus_memory_bytes_copy(&bits64, out_value, 8U);
  }

  return TRUE;
}

boolean forma_field_token_parse(const FormaRuntime *runtime, FormaTypeDefinitionID type, FormaToken token, byte *out_value) {
  const FormaRuntimeTypeDefinition *definition;
  char                              text[F_NAME_SIZE_MAX];
  uint16                            i;

  definition = forma_runtime_type_get(runtime, forma_runtime_type_get(runtime, type)->base);

  if ((token.kind != FTK_NUMBER && token.kind != FTK_IDENTIFIER) || !forma_lexer_token_copy(token, text, NEXUS_SIZEOF(text))) {
    return FALSE;
  }

  if (forma_runtime_type_get(runtime, type)->is_boolean) {
    /* Declarations compiled as C spell these as Nexus does. */
    if (nexus_strings_string_equals(text, "true") || nexus_strings_string_equals(text, "TRUE") || nexus_strings_string_equals(text, "1")) {
      *out_value = 1U;
    } else if (nexus_strings_string_equals(text, "false") || nexus_strings_string_equals(text, "FALSE") || nexus_strings_string_equals(text, "0")) {
      *out_value = 0U;
    } else {
      return FALSE;
    }

    return TRUE;
  }

  if (definition->representation == FFR_ENUM) {
    for (i = 0U; i < definition->info.t_enum.values_count; i++) {
      if (nexus_strings_string_equals(definition->info.t_enum.values[i].name, text)) {
        *(int32 *)(void *)out_value = definition->info.t_enum.values[i].value;

        return TRUE;
      }
    }

    if (token.kind != FTK_NUMBER || !f_field_signed_parse(text, INT32_MIN_VAL, INT32_MAX_VAL, out_value, 4U)) {
      return FALSE;
    }

    for (i = 0U; i < definition->info.t_enum.values_count; i++) {
      if (definition->info.t_enum.values[i].value == *(int32 *)(void *)out_value) {
        return TRUE;
      }
    }

    return FALSE;
  }

  switch (definition->representation) {
  case FFR_UINT8:
    return f_field_unsigned_parse(text, UINT8_MAX_VAL, out_value, 1U);
  case FFR_UINT16:
    return f_field_unsigned_parse(text, UINT16_MAX_VAL, out_value, 2U);
  case FFR_UINT32:
    return f_field_unsigned_parse(text, UINT32_MAX_VAL, out_value, 4U);
  case FFR_REFERENCE:
    return f_field_unsigned_parse(text, definition->size == 8U ? UINT64_MAX_VAL : UINT32_MAX_VAL, out_value, definition->size);
  case FFR_UINT64:
    return f_field_unsigned_parse(text, UINT64_MAX_VAL, out_value, 8U);
  case FFR_INT8:
    return f_field_signed_parse(text, INT8_MIN_VAL, INT8_MAX_VAL, out_value, 1U);
  case FFR_INT16:
    return f_field_signed_parse(text, INT16_MIN_VAL, INT16_MAX_VAL, out_value, 2U);
  case FFR_INT32:
    return f_field_signed_parse(text, INT32_MIN_VAL, INT32_MAX_VAL, out_value, 4U);
  case FFR_INT64:
    return f_field_signed_parse(text, INT64_MIN_VAL, INT64_MAX_VAL, out_value, 8U);
  case FFR_REAL32:
    return f_field_real_parse(text, out_value, TRUE);
  case FFR_REAL64:
    return f_field_real_parse(text, out_value, FALSE);
  default:
    return FALSE;
  }
}

NexusError *forma_field_resolve(FormaRuntime *runtime, FormaTypeDefinitionID type, const char *path, FormaField *out_field) {
  const FormaRuntimeTypeDefinition *definition;
  uint32                            offset;
  const char                       *cursor;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(path != NULL, "path must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_field != NULL, "out_field must not be NULL");

  if (type >= nexus_data_slabbed_list_length_get(runtime->type_definitions)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type ID '%u' is invalid", (uint32)type);
  }

  offset = 0U;
  cursor = path;

  for (;;) {
    uint_large length;
    uint16     i;

    definition = forma_runtime_type_get(runtime, forma_runtime_type_get(runtime, type)->base);
    if (definition->definition_kind != FTDK_STRUCT) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "'%s' is not a struct, in path '%s'", definition->definition_name,
                                         path);
    }

    for (length = 0U; cursor[length] != '\0' && cursor[length] != '.'; length++) {
    }

    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      const char *name = definition->info.t_struct.ordered_fields[i].name;
      uint_large  j;

      for (j = 0U; j < length && name[j] == cursor[j]; j++) {
      }

      if (j == length && name[j] == '\0') {
        break;
      }
    }

    if (i == definition->info.t_struct.ordered_fields_count) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "no field '%s' in '%s'", cursor, definition->definition_name);
    }

    offset += definition->info.t_struct.offsets[i];
    type = definition->info.t_struct.ordered_fields[i].type_definition_id;
    cursor += length;

    if (*cursor == '\0') {
      break;
    }

    cursor++;
  }

  out_field->offset = offset;
  /* The setters know a boolean by this ID, so an alias of one must not hide it. */
  out_field->type_definition_id = forma_runtime_type_get(runtime, type)->is_boolean ? FBTD_BOOLEAN : type;
  out_field->representation     = (uint16)forma_runtime_type_get(runtime, type)->representation;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static uint64 f_field_unsigned_clamp(real64 number, uint64 maximum) {
  if (!(number > 0.0)) {
    return 0U;
  }

  if (number >= F_FIELD_UINT64_LIMIT || (uint64)number > maximum) {
    return maximum;
  }

  return (uint64)number;
}

static int64 f_field_signed_clamp(real64 number, int64 minimum, int64 maximum) {
  int64 value = 0;

  if (number != number) {
    return 0;
  }

  if (number >= F_FIELD_INT64_LIMIT) {
    return maximum;
  }

  if (number <= -F_FIELD_INT64_LIMIT) {
    return minimum;
  }

  value = (int64)number;

  if (value < minimum) {
    return minimum;
  }

  return value > maximum ? maximum : value;
}

int64 forma_field_int_get(const void *record, FormaField field) {
  const byte *at = (const byte *)record + field.offset;
  uint64      value;

  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");

  switch ((FormaRepresentation)field.representation) {
  case FFR_UINT8:
    return (int64)*at;
  case FFR_UINT16:
    return (int64) * (const uint16 *)(const void *)at;
  case FFR_UINT32:
    return (int64) * (const uint32 *)(const void *)at;
  case FFR_REFERENCE:
    value = *(const FormaReference *)(const void *)at;
    break;
  case FFR_UINT64:
    value = *(const uint64 *)(const void *)at;
    break;
  case FFR_INT8:
    return (int64) * (const int8 *)at;
  case FFR_INT16:
    return (int64) * (const int16 *)(const void *)at;
  case FFR_INT32:
  case FFR_ENUM:
    return (int64) * (const int32 *)(const void *)at;
  case FFR_INT64:
    return *(const int64 *)(const void *)at;
  case FFR_REAL32:
    return f_field_signed_clamp((real64) * (const real32 *)(const void *)at, INT64_MIN_VAL, INT64_MAX_VAL);
  case FFR_REAL64:
    return f_field_signed_clamp(*(const real64 *)(const void *)at, INT64_MIN_VAL, INT64_MAX_VAL);
  default:
    return 0;
  }

  return value > (uint64)INT64_MAX_VAL ? INT64_MAX_VAL : (int64)value;
}

uint64 forma_field_uint_get(const void *record, FormaField field) {
  const byte *at = (const byte *)record + field.offset;
  int64       value;

  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");

  switch ((FormaRepresentation)field.representation) {
  case FFR_UINT8:
    return (uint64)*at;
  case FFR_UINT16:
    return (uint64) * (const uint16 *)(const void *)at;
  case FFR_UINT32:
    return (uint64) * (const uint32 *)(const void *)at;
  case FFR_REFERENCE:
    return (uint64) * (const FormaReference *)(const void *)at;
  case FFR_UINT64:
    return *(const uint64 *)(const void *)at;
  case FFR_INT8:
    value = (int64) * (const int8 *)at;
    break;
  case FFR_INT16:
    value = *(const int16 *)(const void *)at;
    break;
  case FFR_INT32:
  case FFR_ENUM:
    value = *(const int32 *)(const void *)at;
    break;
  case FFR_INT64:
    value = *(const int64 *)(const void *)at;
    break;
  case FFR_REAL32:
    return f_field_unsigned_clamp((real64) * (const real32 *)(const void *)at, UINT64_MAX_VAL);
  case FFR_REAL64:
    return f_field_unsigned_clamp(*(const real64 *)(const void *)at, UINT64_MAX_VAL);
  default:
    return 0U;
  }

  return value < 0 ? 0U : (uint64)value;
}

real64 forma_field_real_get(const void *record, FormaField field) {
  const byte *at = (const byte *)record + field.offset;

  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");

  switch ((FormaRepresentation)field.representation) {
  case FFR_UINT8:
    return (real64)*at;
  case FFR_UINT16:
    return (real64) * (const uint16 *)(const void *)at;
  case FFR_UINT32:
    return (real64) * (const uint32 *)(const void *)at;
  case FFR_REFERENCE:
    return (real64) * (const FormaReference *)(const void *)at;
  case FFR_UINT64:
    return (real64) * (const uint64 *)(const void *)at;
  case FFR_INT8:
    return (real64) * (const int8 *)at;
  case FFR_INT16:
    return (real64) * (const int16 *)(const void *)at;
  case FFR_INT32:
  case FFR_ENUM:
    return (real64) * (const int32 *)(const void *)at;
  case FFR_INT64:
    return (real64) * (const int64 *)(const void *)at;
  case FFR_REAL32:
    return (real64) * (const real32 *)(const void *)at;
  case FFR_REAL64:
    return *(const real64 *)(const void *)at;
  default:
    return 0.0;
  }
}

/* Stores an integer, given as sign and magnitude, into any numeric field, saturating at its limits. */
static void f_field_integer_store(byte *at, FormaField field, boolean negative, uint64 magnitude) {
  uint64 maximum          = 0U;
  uint64 negative_maximum = 0U; /* the largest magnitude below zero */
  uint32 size             = 0U;
  uint64 value;

  if (field.type_definition_id == FBTD_BOOLEAN) {
    *at = (byte)(magnitude != 0U);

    return;
  }

  switch ((FormaRepresentation)field.representation) {
  case FFR_UINT8:
    size    = 1U;
    maximum = UINT8_MAX_VAL;
    break;
  case FFR_UINT16:
    size    = 2U;
    maximum = UINT16_MAX_VAL;
    break;
  case FFR_UINT32:
    size    = 4U;
    maximum = UINT32_MAX_VAL;
    break;
  case FFR_REFERENCE:
    size    = NEXUS_SIZEOF(FormaReference);
    maximum = NEXUS_SIZEOF(FormaReference) == 8U ? UINT64_MAX_VAL : UINT32_MAX_VAL;
    break;
  case FFR_UINT64:
    size    = 8U;
    maximum = UINT64_MAX_VAL;
    break;
  case FFR_INT8:
    size             = 1U;
    maximum          = INT8_MAX_VAL;
    negative_maximum = (uint64)INT8_MAX_VAL + 1U;
    break;
  case FFR_INT16:
    size             = 2U;
    maximum          = INT16_MAX_VAL;
    negative_maximum = (uint64)INT16_MAX_VAL + 1U;
    break;
  case FFR_INT32:
  case FFR_ENUM:
    size             = 4U;
    maximum          = INT32_MAX_VAL;
    negative_maximum = (uint64)INT32_MAX_VAL + 1U;
    break;
  case FFR_INT64:
    size             = 8U;
    maximum          = INT64_MAX_VAL;
    negative_maximum = (uint64)INT64_MAX_VAL + 1U;
    break;
  case FFR_REAL32:
    *(real32 *)(void *)at = negative ? -(real32)magnitude : (real32)magnitude;

    return;
  case FFR_REAL64:
    *(real64 *)(void *)at = negative ? -(real64)magnitude : (real64)magnitude;

    return;
  default:
    NEXUS_PROGRAM_PRECONDITION(FALSE, "field is not a number");

    return;
  }

  if (negative) {
    magnitude = magnitude > negative_maximum ? negative_maximum : magnitude;
  } else {
    magnitude = magnitude > maximum ? maximum : magnitude;
  }

  value = negative ? 0U - magnitude : magnitude;

  if (size == 1U) {
    *at = (byte)value;
  } else if (size == 2U) {
    *(uint16 *)(void *)at = (uint16)value;
  } else if (size == 4U) {
    *(uint32 *)(void *)at = (uint32)value;
  } else {
    *(uint64 *)(void *)at = value;
  }
}

void forma_field_int_set(void *record, FormaField field, int64 value) {
  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");

  f_field_integer_store((byte *)record + field.offset, field, (boolean)(value < 0), value < 0 ? 0U - (uint64)value : (uint64)value);
}

void forma_field_uint_set(void *record, FormaField field, uint64 value) {
  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");

  f_field_integer_store((byte *)record + field.offset, field, FALSE, value);
}

void forma_field_real_set(void *record, FormaField field, real64 value) {
  byte *at = (byte *)record + field.offset;

  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");

  if (field.type_definition_id == FBTD_BOOLEAN) {
    *at = (byte)(value != 0.0);
  } else if (field.representation == FFR_REAL32) {
    *(real32 *)(void *)at = (real32)value;
  } else if (field.representation == FFR_REAL64) {
    *(real64 *)(void *)at = value;
  } else if (value > 0.0) {
    f_field_integer_store(at, field, FALSE, f_field_unsigned_clamp(value, UINT64_MAX_VAL));
  } else {
    /* NaN lands here and is stored as zero. */
    int64 integer = f_field_signed_clamp(value, INT64_MIN_VAL, INT64_MAX_VAL);

    f_field_integer_store(at, field, (boolean)(integer < 0), integer < 0 ? 0U - (uint64)integer : (uint64)integer);
  }
}

/* ---------------------------------------------------------------------------- */
/* TEXT, LIST AND UNION FIELDS                                                   */
/* ---------------------------------------------------------------------------- */

const char *forma_field_text_get(const FormaHandle *handle, const void *record, FormaField field) {
  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(field.representation == FFR_TEXT, "field is not text");

  return forma_string_get(handle, *(const FormaText *)forma_field_pointer_get(record, field));
}

NexusError *forma_field_text_set(FormaHandle *handle, void *record, FormaField field, const char *text) {
  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(field.representation == FFR_TEXT, "field is not text");

  return forma_string_set(handle, (FormaText *)forma_field_pointer_edit(record, field), text);
}

const void *forma_field_list_get(const FormaHandle *handle, const void *record, FormaField field, uint32 *out_count) {
  const void *elements;
  FormaList   list;

  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(field.representation == FFR_LIST, "field is not a list");

  list     = *(const FormaList *)forma_field_pointer_get(record, field);
  elements = forma_list_get(handle, field.type_definition_id, list);

  if (out_count != NULL) {
    *out_count = elements == NULL ? 0U : list.count;
  }

  return elements;
}

void *forma_field_list_edit(FormaHandle *handle, void *record, FormaField field, uint32 *out_count) {
  void     *elements;
  FormaList list;

  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(field.representation == FFR_LIST, "field is not a list");

  list     = *(const FormaList *)forma_field_pointer_get(record, field);
  elements = forma_list_edit(handle, field.type_definition_id, list);

  if (out_count != NULL) {
    *out_count = elements == NULL ? 0U : list.count;
  }

  return elements;
}

NexusError *forma_field_list_resize(FormaHandle *handle, void *record, FormaField field, uint32 count) {
  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(field.representation == FFR_LIST, "field is not a list");

  return forma_list_resize(handle, field.type_definition_id, (FormaList *)forma_field_pointer_edit(record, field), count);
}

NexusError *forma_field_list_append(FormaHandle *handle, void *record, FormaField field, void **out_element) {
  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(field.representation == FFR_LIST, "field is not a list");

  return forma_list_append(handle, field.type_definition_id, (FormaList *)forma_field_pointer_edit(record, field), out_element);
}

const void *forma_field_union_get(const FormaHandle *handle, const void *record, FormaField field, uint32 *out_variant) {
  const FormaRuntimeTypeDefinition *definition;
  const byte                       *value;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_variant != NULL, "out_variant must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(field.representation == FFR_UNION, "field is not a union");

  definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, field.type_definition_id)->base);
  value      = (const byte *)forma_field_pointer_get(record, field);

  *out_variant = *(const uint32 *)(const void *)value;

  return *out_variant < definition->info.t_struct.ordered_fields_count ? value + definition->info.t_struct.offsets[0] : NULL;
}

NexusError *forma_field_union_select(FormaHandle *handle, void *record, FormaField field, uint32 variant, void **out_value) {
  const FormaRuntimeTypeDefinition *definition;
  byte                             *value;
  NexusError                       *error;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_value != NULL, "out_value must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(field.representation == FFR_UNION, "field is not a union");

  definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, field.type_definition_id)->base);
  value      = (byte *)forma_field_pointer_edit(record, field);
  error      = forma_union_select(handle, field.type_definition_id, value, variant);
  *out_value = error->code == GLOBAL_NEXUS_ERROR_SUCCESS ? value + definition->info.t_struct.offsets[0] : NULL;

  return error;
}
