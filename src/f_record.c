#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

/* A path that cannot be meant: asserts in developer builds and is returned as an error in others. */
#define F_RECORD_REQUIRE(condition, message, path)                                                                                                   \
  do {                                                                                                                                               \
    if (!(condition)) {                                                                                                                              \
      return NEXUS_PROGRAM_PRECONDITION_OR_ERROR(FALSE, message, path);                                                                              \
    }                                                                                                                                                \
  } while (0)

/* What a call does with the value its path names. */
typedef enum FormaRecordAccess {
  FRA_READ,
  FRA_WRITE
} FormaRecordAccess;

/* The value a path names. */
typedef struct FormaRecordTarget {
  byte                             *value;      /* NULL when there is nothing to reach */
  const FormaRuntimeTypeDefinition *definition; /* with every alias followed */
  FormaTypeDefinitionID             type;       /* as the field or element declares it */
} FormaRecordTarget;

/*
Summary: follows a path to the value it names.
Description: a write marks what it passes through changed, appends at "[+]" and selects union
  variants. A damaged value leaves a read without a target and fails a write.
*/
static NexusError *f_record_walk(FormaRecord record, const char *path, FormaRecordAccess access, FormaRecordTarget *out_target) {
  const FormaRuntimeTypeDefinition *definition;
  FormaHandle                      *handle = record.handle;
  FormaTypeDefinitionID             type   = record.type;
  NexusError                       *error  = NEXUS_PROGRAM_ERROR_SUCCESS();
  const char                       *cursor = path;
  byte                             *value;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "record must name a document");
  NEXUS_PROGRAM_PRECONDITION(path != NULL, "path must not be NULL");

  out_target->value = NULL;

  if (access == FRA_WRITE) {
    if (!handle->writable) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_READ_ONLY, "the document is open for reading");
    }

    value = (byte *)forma_table_record_edit(handle, type, record.index);
  } else {
    value = forma_table_record_find(handle, type, record.index);
  }

  F_RECORD_REQUIRE(value != NULL, "the record is not live (path '%s')", path);

  definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, type)->base);

  for (;;) {
    uint_large length = 0U;
    uint32     field;

    while (cursor[length] != '\0' && cursor[length] != '.' && cursor[length] != '[') {
      length++;
    }

    F_RECORD_REQUIRE(definition->representation == FFR_STRUCT || definition->representation == FFR_UNION, "nothing here has fields: '%s'", path);

    for (field = 0U; field < definition->info.t_struct.ordered_fields_count; field++) {
      const char *name = definition->info.t_struct.ordered_fields[field].name;
      uint_large  i    = 0U;

      while (i < length && name[i] == cursor[i]) {
        i++;
      }

      if (i == length && name[i] == '\0') {
        break;
      }
    }

    F_RECORD_REQUIRE(field < definition->info.t_struct.ordered_fields_count, "no such field: '%s'", path);

    if (definition->representation == FFR_UNION) {
      uint32 selected = *(const uint32 *)(const void *)value;

      if (selected != field) {
        if (access == FRA_READ) {
          if (selected >= definition->info.t_struct.ordered_fields_count) {
            return error;
          }

          F_RECORD_REQUIRE(FALSE, "the union holds another variant: '%s'", path);
        }

        error = forma_union_select(handle, type, value, field);

        if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
          return error;
        }
      }

      value += definition->info.t_struct.offsets[0];
    } else {
      value += definition->info.t_struct.offsets[field];
    }

    type       = definition->info.t_struct.ordered_fields[field].type_definition_id;
    definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, type)->base);
    cursor += length;

    while (*cursor == '[') {
      FormaTypeDefinitionID element;
      FormaList             list     = {0U, 0U};
      boolean               append   = FALSE;
      boolean               from_end = FALSE;
      uint32                number   = 0U;
      uint32                count;
      uint32                size;

      cursor++;

      if (*cursor == '+') {
        append = TRUE;
        cursor++;
      } else {
        if (*cursor == '-') {
          from_end = TRUE;
          cursor++;
        }

        F_RECORD_REQUIRE(*cursor >= '0' && *cursor <= '9', "malformed subscript: '%s'", path);

        for (; *cursor >= '0' && *cursor <= '9'; cursor++) {
          uint32 digit = (uint32)(*cursor - '0');

          /* Saturating: a number this large is past every end. */
          number = number > (UINT32_MAX_VAL - digit) / 10U ? UINT32_MAX_VAL : (number * 10U) + digit;
        }
      }

      F_RECORD_REQUIRE(*cursor == ']', "malformed subscript: '%s'", path);
      cursor++;

      F_RECORD_REQUIRE(definition->representation == FFR_ARRAY || definition->representation == FFR_LIST,
                       "only arrays and lists take a subscript: '%s'", path);

      if (definition->representation == FFR_ARRAY) {
        F_RECORD_REQUIRE(!append, "an array cannot grow: '%s'", path);

        element = definition->info.array.element;
        count   = definition->info.array.count;
      } else {
        element = definition->info.list.element;

        if (append) {
          void *added = NULL;

          F_RECORD_REQUIRE(access == FRA_WRITE, "\"[+]\" appends, which a read cannot: '%s'", path);

          error = forma_list_append(handle, type, (FormaList *)(void *)value, &added);

          if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
            return error;
          }

          value      = (byte *)added;
          type       = element;
          definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, type)->base);

          continue;
        }

        list  = *(const FormaList *)(const void *)value;
        count = list.count;
      }

      F_RECORD_REQUIRE(from_end ? number >= 1U && number <= count : number < count, "subscript out of range: '%s'", path);

      number = from_end ? count - number : number;
      size   = forma_runtime_type_get(handle->runtime, element)->size;

      if (definition->representation == FFR_LIST) {
        uint64 capacity;

        value = forma_list_data_find(handle, size, list, &capacity);

        if (value == NULL) {
          return access == FRA_READ ? error : NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "damaged list at '%s'", path);
        }

        /* This element only: marking the whole list would make a write cost its length. */
        if (access == FRA_WRITE) {
          forma_storage_dirty_mark(handle, (list._block * F_HEAP_UNIT) + F_HEAP_BLOCK_HEADER + ((uint64)number * size), size);
        }
      }

      value += (uint_large)number * size;
      type       = element;
      definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, type)->base);
    }

    if (*cursor == '\0') {
      break;
    }

    F_RECORD_REQUIRE(*cursor == '.', "malformed path: '%s'", path);
    cursor++;
  }

  out_target->value      = value;
  out_target->definition = definition;
  out_target->type       = type;

  return error;
}

/* A number, boolean or enum at the end of a path, described as the field calls take it. */
static NexusError *f_record_number_find(FormaRecord record, const char *path, FormaRecordAccess access, byte **out_value, FormaField *out_field) {
  FormaRecordTarget target;
  NexusError       *error = f_record_walk(record, path, access, &target);

  *out_value = NULL;

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || target.value == NULL) {
    return error;
  }

  F_RECORD_REQUIRE(target.definition->representation <= FFR_REAL64 || target.definition->representation == FFR_ENUM, "not a number: '%s'", path);

  out_field->offset             = 0U;
  out_field->representation     = (uint16)target.definition->representation;
  out_field->type_definition_id = forma_runtime_type_get(record.handle->runtime, target.type)->is_boolean ? FBTD_BOOLEAN : target.type;
  *out_value                    = target.value;

  return error;
}

NexusError *forma_record_append(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecord *out_record) {
  FormaRecordIndex index = 0U;
  NexusError      *error;

  NEXUS_PROGRAM_PRECONDITION(out_record != NULL, "out_record must not be NULL");

  error = forma_table_record_append(handle, type, &index);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    *out_record = forma_record_make(handle, type, index);
  }

  return error;
}

boolean forma_record_text_find(FormaHandle *handle, FormaTypeDefinitionID type, const char *path, const char *text, FormaRecordIndex first_index,
                               FormaRecord *out_record) {
  FormaField       field = {0U, 0U, 0U};
  FormaRecordIndex count;
  FormaRecordIndex index;
  NexusError      *error;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(path != NULL, "path must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(text != NULL, "text must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_record != NULL, "out_record must not be NULL");

  error = forma_field_resolve(handle->runtime, type, path, &field);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || field.representation != FFR_TEXT) {
    (void)NEXUS_PROGRAM_PRECONDITION_OR_ERROR(FALSE, "not a text field: '%s'", path);

    return FALSE;
  }

  count = forma_table_slot_count_get(handle, type);

  for (index = first_index; index < count; index++) {
    const void *record = forma_table_record_get(handle, type, index);
    const char *held;

    if (record == NULL) {
      continue;
    }

    held = forma_field_text_get(handle, record, field);

    if (held != NULL && nexus_strings_string_equals(held, text)) {
      *out_record = forma_record_make(handle, type, index);

      return TRUE;
    }
  }

  return FALSE;
}

int64 forma_record_int_get(FormaRecord record, const char *path) {
  FormaField field;
  byte      *value;

  (void)f_record_number_find(record, path, FRA_READ, &value, &field);

  return value == NULL ? 0 : forma_field_int_get(value, field);
}

uint64 forma_record_uint_get(FormaRecord record, const char *path) {
  FormaField field;
  byte      *value;

  (void)f_record_number_find(record, path, FRA_READ, &value, &field);

  return value == NULL ? 0U : forma_field_uint_get(value, field);
}

real64 forma_record_real_get(FormaRecord record, const char *path) {
  FormaField field;
  byte      *value;

  (void)f_record_number_find(record, path, FRA_READ, &value, &field);

  return value == NULL ? 0.0 : forma_field_real_get(value, field);
}

const char *forma_record_text_get(FormaRecord record, const char *path) {
  FormaRecordTarget target;
  int32             number;
  uint32            i;

  (void)f_record_walk(record, path, FRA_READ, &target);

  if (target.value == NULL) {
    return NULL;
  }

  if (target.definition->representation == FFR_TEXT) {
    return forma_string_get(record.handle, *(const FormaText *)(const void *)target.value);
  }

  if (target.definition->representation != FFR_ENUM) {
    (void)NEXUS_PROGRAM_PRECONDITION_OR_ERROR(FALSE, "neither text nor an enum: '%s'", path);

    return NULL;
  }

  number = *(const int32 *)(const void *)target.value;

  for (i = 0U; i < target.definition->info.t_enum.values_count; i++) {
    if (target.definition->info.t_enum.values[i].value == number) {
      return target.definition->info.t_enum.values[i].name;
    }
  }

  return NULL;
}

NexusError *forma_record_int_set(FormaRecord record, const char *path, int64 value) {
  FormaField  field;
  byte       *target;
  NexusError *error = f_record_number_find(record, path, FRA_WRITE, &target, &field);

  if (target != NULL) {
    forma_field_int_set(target, field, value);
  }

  return error;
}

NexusError *forma_record_uint_set(FormaRecord record, const char *path, uint64 value) {
  FormaField  field;
  byte       *target;
  NexusError *error = f_record_number_find(record, path, FRA_WRITE, &target, &field);

  if (target != NULL) {
    forma_field_uint_set(target, field, value);
  }

  return error;
}

NexusError *forma_record_real_set(FormaRecord record, const char *path, real64 value) {
  FormaField  field;
  byte       *target;
  NexusError *error = f_record_number_find(record, path, FRA_WRITE, &target, &field);

  if (target != NULL) {
    forma_field_real_set(target, field, value);
  }

  return error;
}

NexusError *forma_record_text_set(FormaRecord record, const char *path, const char *text) {
  FormaRecordTarget target;
  NexusError       *error;
  uint32            i;

  NEXUS_PROGRAM_PRECONDITION(text != NULL, "text must not be NULL");

  error = f_record_walk(record, path, FRA_WRITE, &target);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || target.value == NULL) {
    return error;
  }

  if (target.definition->representation == FFR_TEXT) {
    return forma_string_set(record.handle, (FormaText *)(void *)target.value, text);
  }

  F_RECORD_REQUIRE(target.definition->representation == FFR_ENUM, "neither text nor an enum: '%s'", path);

  for (i = 0U; i < target.definition->info.t_enum.values_count; i++) {
    if (nexus_strings_string_equals(target.definition->info.t_enum.values[i].name, text)) {
      *(int32 *)(void *)target.value = target.definition->info.t_enum.values[i].value;

      return error;
    }
  }

  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "'%s' has no value named '%s'", target.definition->definition_name,
                                     text);
}

NexusError *forma_record_texts_set(FormaRecord record, const char *const *paths, const char *const *texts, uint32 count) {
  NexusError *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint32      i;

  NEXUS_PROGRAM_PRECONDITION(paths != NULL, "paths must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(texts != NULL, "texts must not be NULL");

  for (i = 0U; i < count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    if (texts[i] != NULL) {
      error = forma_record_text_set(record, paths[i], texts[i]);
    }
  }

  return error;
}

uint32 forma_record_list_count_get(FormaRecord record, const char *path) {
  FormaRecordTarget target;
  FormaList         list;
  uint64            capacity;
  uint32            size;

  (void)f_record_walk(record, path, FRA_READ, &target);

  if (target.value == NULL) {
    return 0U;
  }

  if (target.definition->representation == FFR_ARRAY) {
    return target.definition->info.array.count;
  }

  if (target.definition->representation != FFR_LIST) {
    (void)NEXUS_PROGRAM_PRECONDITION_OR_ERROR(FALSE, "neither a list nor an array: '%s'", path);

    return 0U;
  }

  list = *(const FormaList *)(const void *)target.value;

  if (list.count == 0U) {
    return 0U;
  }

  size = forma_runtime_type_get(record.handle->runtime, target.definition->info.list.element)->size;

  return forma_list_data_find(record.handle, size, list, &capacity) == NULL ? 0U : list.count;
}

NexusError *forma_record_list_resize(FormaRecord record, const char *path, uint32 count) {
  FormaRecordTarget target;
  NexusError       *error = f_record_walk(record, path, FRA_WRITE, &target);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || target.value == NULL) {
    return error;
  }

  F_RECORD_REQUIRE(target.definition->representation == FFR_LIST, "not a list: '%s'", path);

  return forma_list_resize(record.handle, target.type, (FormaList *)(void *)target.value, count);
}

void *forma_record_list_edit(FormaRecord record, const char *path) {
  FormaRecordTarget target;
  NexusError       *error = f_record_walk(record, path, FRA_WRITE, &target);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || target.value == NULL) {
    return NULL;
  }

  if (target.definition->representation != FFR_LIST) {
    (void)NEXUS_PROGRAM_PRECONDITION_OR_ERROR(FALSE, "not a list: '%s'", path);

    return NULL;
  }

  return forma_list_edit(record.handle, target.type, *(const FormaList *)(const void *)target.value);
}

const char *forma_record_variant_get(FormaRecord record, const char *path) {
  FormaRecordTarget target;
  uint32            selected;

  (void)f_record_walk(record, path, FRA_READ, &target);

  if (target.value == NULL) {
    return NULL;
  }

  if (target.definition->representation != FFR_UNION) {
    (void)NEXUS_PROGRAM_PRECONDITION_OR_ERROR(FALSE, "not a union: '%s'", path);

    return NULL;
  }

  selected = *(const uint32 *)(const void *)target.value;

  return selected < target.definition->info.t_struct.ordered_fields_count ? target.definition->info.t_struct.ordered_fields[selected].name : NULL;
}

boolean forma_record_link_get(FormaRecord record, const char *path, FormaRecord *out_target) {
  FormaRecordTarget target;
  FormaReference    reference;

  NEXUS_PROGRAM_PRECONDITION(out_target != NULL, "out_target must not be NULL");

  (void)f_record_walk(record, path, FRA_READ, &target);

  if (target.value == NULL) {
    return FALSE;
  }

  if (target.definition->representation != FFR_REFERENCE) {
    (void)NEXUS_PROGRAM_PRECONDITION_OR_ERROR(FALSE, "not a link: '%s'", path);

    return FALSE;
  }

  reference = *(const FormaReference *)(const void *)target.value;

  if (reference == FORMA_REFERENCE_NULL ||
      !forma_table_record_is_live(record.handle, target.definition->info.reference.target, forma_reference_index_get(reference))) {
    return FALSE;
  }

  *out_target = forma_record_make(record.handle, target.definition->info.reference.target, forma_reference_index_get(reference));

  return TRUE;
}

NexusError *forma_record_link_set(FormaRecord record, const char *path, const FormaRecord *target) {
  FormaRecordTarget link;
  NexusError       *error = f_record_walk(record, path, FRA_WRITE, &link);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || link.value == NULL) {
    return error;
  }

  F_RECORD_REQUIRE(link.definition->representation == FFR_REFERENCE, "not a link: '%s'", path);

  if (target == NULL) {
    *(FormaReference *)(void *)link.value = FORMA_REFERENCE_NULL;

    return error;
  }

  F_RECORD_REQUIRE(target->handle == record.handle && target->type == link.definition->info.reference.target &&
                       forma_table_record_is_live(record.handle, target->type, target->index),
                   "the target is not a live record of the link's type in this document: '%s'", path);

  *(FormaReference *)(void *)link.value = forma_reference_make(target->index);

  return error;
}

const void *forma_record_value_get(FormaRecord record, const char *path) {
  FormaRecordTarget target;

  (void)f_record_walk(record, path, FRA_READ, &target);

  return target.value;
}

void *forma_record_value_edit(FormaRecord record, const char *path) {
  FormaRecordTarget target;

  (void)f_record_walk(record, path, FRA_WRITE, &target);

  return target.value;
}
