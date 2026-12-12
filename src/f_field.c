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

  out_field->offset             = offset;
  out_field->type_definition_id = type;
  out_field->representation     = (uint16)forma_runtime_type_get(runtime, type)->representation;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

real64 forma_field_number_get(const void *record, FormaField field) {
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

void forma_field_number_set(void *record, FormaField field, real64 number) {
  byte *at = (byte *)record + field.offset;

  NEXUS_PROGRAM_PRECONDITION(record != NULL, "record must not be NULL");

  if (field.type_definition_id == FBTD_BOOLEAN) {
    *at = (byte)(number != 0.0);

    return;
  }

  switch ((FormaRepresentation)field.representation) {
  case FFR_UINT8:
    *at = (byte)f_field_unsigned_clamp(number, UINT8_MAX_VAL);
    break;
  case FFR_UINT16:
    *(uint16 *)(void *)at = (uint16)f_field_unsigned_clamp(number, UINT16_MAX_VAL);
    break;
  case FFR_UINT32:
    *(uint32 *)(void *)at = (uint32)f_field_unsigned_clamp(number, UINT32_MAX_VAL);
    break;
  case FFR_REFERENCE:
    *(FormaReference *)(void *)at =
        (FormaReference)f_field_unsigned_clamp(number, NEXUS_SIZEOF(FormaReference) == 8U ? UINT64_MAX_VAL : UINT32_MAX_VAL);
    break;
  case FFR_UINT64:
    *(uint64 *)(void *)at = f_field_unsigned_clamp(number, UINT64_MAX_VAL);
    break;
  case FFR_INT8:
    *(int8 *)at = (int8)f_field_signed_clamp(number, INT8_MIN_VAL, INT8_MAX_VAL);
    break;
  case FFR_INT16:
    *(int16 *)(void *)at = (int16)f_field_signed_clamp(number, INT16_MIN_VAL, INT16_MAX_VAL);
    break;
  case FFR_INT32:
  case FFR_ENUM:
    *(int32 *)(void *)at = (int32)f_field_signed_clamp(number, INT32_MIN_VAL, INT32_MAX_VAL);
    break;
  case FFR_INT64:
    *(int64 *)(void *)at = f_field_signed_clamp(number, INT64_MIN_VAL, INT64_MAX_VAL);
    break;
  case FFR_REAL32:
    *(real32 *)(void *)at = (real32)number;
    break;
  case FFR_REAL64:
    *(real64 *)(void *)at = number;
    break;
  default:
    NEXUS_PROGRAM_PRECONDITION(FALSE, "field is not a number");
  }
}
