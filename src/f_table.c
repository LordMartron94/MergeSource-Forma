#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

static NexusError *f_table_read_only_error(void) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_READ_ONLY, "the document is open for reading");
}

static NexusError *f_table_missing_error(FormaRecordIndex index) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND, "there is no record %llu", (unsigned long long)index);
}

/* The address of a live record and where it is, or NULL. */
static byte *f_table_record_find(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index, FormaTable **out_table,
                                 uint32 *out_segment, FormaRecordIndex *out_local) {
  FormaTable *table = forma_storage_table_find(handle, type);
  byte       *record;

  if (table == NULL || index >= table->slot_count) {
    return NULL;
  }

  record = forma_storage_table_slot(table, index, out_segment, out_local);

  if ((forma_storage_table_live_bits(table, *out_segment)[*out_local / 64U] & ((uint64)1U << (*out_local % 64U))) == 0U) {
    return NULL;
  }

  *out_table = table;

  return record;
}

/* Sets or clears the live bit of a slot and marks the word changed. */
static void f_table_live_set(FormaHandle *handle, const FormaTable *table, uint32 segment, FormaRecordIndex local, boolean live) {
  uint64 *bits = forma_storage_table_live_bits(table, segment);
  uint64  bit  = (uint64)1U << (local % 64U);

  bits[local / 64U] = live ? bits[local / 64U] | bit : bits[local / 64U] & ~bit;

  forma_storage_dirty_mark(handle, table->segment_offsets[segment] + (uint64)((byte *)(bits + (local / 64U)) - table->segments[segment]), 8U);
}

/* The lowest removed slot; the caller knows there is one. */
static FormaRecordIndex f_table_free_slot_find(const FormaTable *table) {
  FormaRecordIndex slot = table->free_hint;

  while (slot < table->slot_count) {
    uint32           segment;
    FormaRecordIndex local;
    const uint64    *bits;
    uint64           capacity;
    uint64           free_bits;

    (void)forma_storage_table_slot(table, slot, &segment, &local);
    bits      = forma_storage_table_live_bits(table, segment);
    capacity  = (uint64)1U << (table->shift + segment);
    free_bits = ~bits[local / 64U] >> (local % 64U);

    /* A segment smaller than a word ends before the word does: the bits past it are not slots. */
    if (capacity < 64U) {
      free_bits &= ((uint64)1U << (capacity - local)) - 1U;
    }

    /* Whole words of live records are skipped at once. */
    if (free_bits != 0U) {
      FormaRecordIndex found = slot + nexus_bits_uint64_trailing_zeros(free_bits);

      return found < table->slot_count ? found : table->slot_count;
    }

    slot += (FormaRecordIndex)(capacity < 64U ? capacity - local : 64U - (local % 64U));
  }

  return table->slot_count;
}

/* TRUE when every text and list member of a value is zero, as appended structs must have them. */
static NEXUS_MAYBE_UNUSED boolean f_table_storage_is_clear(const FormaRuntime *runtime, FormaTypeDefinitionID type, const byte *value) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, forma_runtime_type_get(runtime, type)->base);
  uint32                            i;

  if (!definition->holds_storage) {
    return TRUE;
  }

  if (definition->representation == FFR_TEXT) {
    const FormaText *text = (const FormaText *)(const void *)value;

    return (boolean)(text->_block == 0U && text->length == 0U);
  }

  if (definition->representation == FFR_LIST) {
    const FormaList *list = (const FormaList *)(const void *)value;

    return (boolean)(list->_block == 0U && list->count == 0U);
  }

  if (definition->representation == FFR_ARRAY) {
    FormaTypeDefinitionID element = definition->info.array.element;
    uint32                size    = forma_runtime_type_get(runtime, element)->size;

    for (i = 0U; i < definition->info.array.count; i++) {
      if (!f_table_storage_is_clear(runtime, element, value + ((uint_large)i * size))) {
        return FALSE;
      }
    }

    return TRUE;
  }

  if (definition->representation == FFR_UNION) {
    uint32 variant = *(const uint32 *)(const void *)value;

    return (boolean)(variant >= definition->info.t_struct.ordered_fields_count ||
                     f_table_storage_is_clear(runtime, definition->info.t_struct.ordered_fields[variant].type_definition_id,
                                              value + definition->info.t_struct.offsets[variant]));
  }

  for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
    if (!f_table_storage_is_clear(runtime, definition->info.t_struct.ordered_fields[i].type_definition_id,
                                  value + definition->info.t_struct.offsets[i])) {
      return FALSE;
    }
  }

  return TRUE;
}

NexusError *forma_table_record_append(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex *out_index) {
  FormaTable      *table;
  NexusError      *error;
  byte            *record;
  FormaRecordIndex slot;
  uint32           segment;
  FormaRecordIndex local;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_index != NULL, "out_index must not be NULL");

  if (!handle->writable) {
    return f_table_read_only_error();
  }

  error = forma_storage_table_ensure(handle, type, &table);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (table->record_count < table->slot_count) {
    slot             = f_table_free_slot_find(table);
    table->free_hint = slot + 1U;
  } else {
    slot = table->slot_count;
  }

  if (slot == table->slot_count) {
    if (slot >= F_TABLE_SLOTS_MAX) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "the table is full");
    }

    error = forma_storage_table_reserve(handle, table, slot + 1U);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    table->slot_count++;
  }

  record = forma_storage_table_slot(table, slot, &segment, &local);

  error = forma_storage_value_initialize(handle, table->type, record);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    forma_storage_value_release(handle, table->type, record);
    nexus_memory_bytes_clear(record, table->stride);
    table->free_hint = slot < table->free_hint ? slot : table->free_hint;

    return error;
  }

  f_table_live_set(handle, table, segment, local, TRUE);
  forma_storage_dirty_mark(handle, table->segment_offsets[segment] + ((uint64)local * table->stride), table->stride);
  table->record_count++;

  *out_index = slot;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_table_records_append(FormaHandle *handle, FormaTypeDefinitionID type, const void *records, FormaRecordIndex count,
                                       FormaRecordIndex *out_first_index) {
  const FormaRuntimeTypeDefinition *definition;
  const byte                       *source = (const byte *)records;
  FormaTable                       *table;
  NexusError                       *error;
  FormaRecordIndex                  slot;
  FormaRecordIndex                  done;
  FormaRecordIndex                  i;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(records != NULL, "records must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_first_index != NULL, "out_first_index must not be NULL");

  if (!handle->writable) {
    return f_table_read_only_error();
  }

  error = forma_storage_table_ensure(handle, type, &table);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  definition = forma_runtime_type_get(handle->runtime, table->type);

  if (definition->holds_storage) {
    for (i = 0U; i < count; i++) {
      NEXUS_PROGRAM_PRECONDITION(f_table_storage_is_clear(handle->runtime, table->type, source + ((uint_large)i * table->stride)),
                                 "text and list members of appended records must be zero");
    }
  }

  if (count > F_TABLE_SLOTS_MAX - table->slot_count) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "the table cannot take %llu more records", (unsigned long long)count);
  }

  error = forma_storage_table_reserve(handle, table, table->slot_count + count);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  *out_first_index = table->slot_count;
  slot             = table->slot_count;

  for (done = 0U; done < count;) {
    uint64          *bits;
    byte            *target;
    uint32           segment;
    FormaRecordIndex local;
    FormaRecordIndex run;

    target = forma_storage_table_slot(table, slot, &segment, &local);
    run    = (FormaRecordIndex)(((uint64)1U << (table->shift + segment)) - local);
    run    = run > count - done ? count - done : run;

    nexus_memory_bytes_copy(source + ((uint_large)done * table->stride), target, (uint_large)run * table->stride);

    bits = forma_storage_table_live_bits(table, segment);
    for (i = local; i < local + run;) {
      uint32 offset = (uint32)(i % 64U);
      uint32 length = 64U - offset < local + run - i ? 64U - offset : (uint32)(local + run - i);

      bits[i / 64U] |= (length == 64U ? ~(uint64)0U : (((uint64)1U << length) - 1U)) << offset;
      i += length;
    }

    forma_storage_dirty_mark(handle, table->segment_offsets[segment] + ((uint64)local * table->stride), (uint64)run * table->stride);
    forma_storage_dirty_mark(handle, table->segment_offsets[segment] + (uint64)((byte *)(bits + (local / 64U)) - table->segments[segment]),
                             (uint64)(((local + run - 1U) / 64U) - (local / 64U) + 1U) * 8U);

    slot += run;
    done += run;
  }

  table->slot_count = slot;
  table->record_count += count;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_table_slots_append(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex count, FormaRecordIndex *out_first_index) {
  FormaTable      *table;
  NexusError      *error;
  FormaRecordIndex i;

  if (!handle->writable) {
    return f_table_read_only_error();
  }

  error = forma_storage_table_ensure(handle, type, &table);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (count > F_TABLE_SLOTS_MAX - table->slot_count) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "the table cannot take %llu more records", (unsigned long long)count);
  }

  error = forma_storage_table_reserve(handle, table, table->slot_count + count);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  *out_first_index = table->slot_count;

  for (i = 0U; i < count; i++) {
    byte            *record;
    uint32           segment;
    FormaRecordIndex local;

    record = forma_storage_table_slot(table, table->slot_count, &segment, &local);
    error  = forma_storage_value_initialize(handle, table->type, record);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    f_table_live_set(handle, table, segment, local, TRUE);
    forma_storage_dirty_mark(handle, table->segment_offsets[segment] + ((uint64)local * table->stride), table->stride);
    table->slot_count++;
    table->record_count++;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_table_records_copy(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex first_index, FormaRecordIndex count,
                                     void *out_records) {
  FormaTable      *table;
  byte            *target = (byte *)out_records;
  FormaRecordIndex done;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_records != NULL, "out_records must not be NULL");

  table = forma_storage_table_find(handle, type);

  if (table == NULL || first_index > table->slot_count || count > table->slot_count - first_index) {
    return f_table_missing_error(table == NULL ? first_index : table->slot_count);
  }

  for (done = 0U; done < count;) {
    const void      *run_start;
    FormaRecordIndex run = forma_table_span_get(handle, type, first_index + done, &run_start);

    run = run > count - done ? count - done : run;
    nexus_memory_bytes_copy(run_start, target + ((uint_large)done * table->stride), (uint_large)run * table->stride);
    done += run;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_table_record_remove(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index) {
  FormaTable      *table;
  byte            *record;
  uint32           segment;
  FormaRecordIndex local;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  if (!handle->writable) {
    return f_table_read_only_error();
  }

  record = f_table_record_find(handle, type, index, &table, &segment, &local);
  if (record == NULL) {
    return f_table_missing_error(index);
  }

  forma_storage_value_release(handle, table->type, record);
  nexus_memory_bytes_clear(record, table->stride);
  forma_storage_dirty_mark(handle, table->segment_offsets[segment] + ((uint64)local * table->stride), table->stride);
  f_table_live_set(handle, table, segment, local, FALSE);

  table->record_count--;
  table->free_hint = index < table->free_hint ? index : table->free_hint;

  if (handle->has_root && handle->root_type == table->type && handle->root_index == index) {
    handle->has_root = FALSE;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

byte *forma_table_record_find(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index) {
  FormaTable      *table;
  uint32           segment;
  FormaRecordIndex local;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  return f_table_record_find(handle, type, index, &table, &segment, &local);
}

const void *forma_table_record_get(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index) {
  return forma_table_record_find(handle, type, index);
}

void *forma_table_record_edit(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index) {
  FormaTable      *table;
  byte            *record;
  uint32           segment;
  FormaRecordIndex local;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  if (!handle->writable) {
    return NULL;
  }

  record = f_table_record_find(handle, type, index, &table, &segment, &local);
  if (record != NULL) {
    forma_storage_dirty_mark(handle, table->segment_offsets[segment] + ((uint64)local * table->stride), table->stride);
  }

  return record;
}

boolean forma_table_record_is_live(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index) {
  return (boolean)(forma_table_record_get(handle, type, index) != NULL);
}

FormaRecordIndex forma_table_slot_count_get(const FormaHandle *handle, FormaTypeDefinitionID type) {
  const FormaTable *table;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  table = forma_storage_table_peek(handle, type);

  return table == NULL ? 0U : table->slot_count;
}

FormaRecordIndex forma_table_record_count_get(const FormaHandle *handle, FormaTypeDefinitionID type) {
  const FormaTable *table;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  table = forma_storage_table_peek(handle, type);

  return table == NULL ? 0U : table->record_count;
}

FormaRecordIndex forma_table_span_get(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex first_index, const void **out_records) {
  FormaTable      *table;
  uint64           run;
  uint32           segment;
  FormaRecordIndex local;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_records != NULL, "out_records must not be NULL");

  table = forma_storage_table_find(handle, type);

  if (table == NULL || first_index >= table->slot_count) {
    *out_records = NULL;

    return 0U;
  }

  *out_records = forma_storage_table_slot(table, first_index, &segment, &local);
  run          = ((uint64)1U << (table->shift + segment)) - local;

  return run > table->slot_count - first_index ? table->slot_count - first_index : (FormaRecordIndex)run;
}

FormaRecordIndex forma_table_span_edit(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex first_index, void **out_records) {
  FormaTable      *table;
  const void      *records;
  FormaRecordIndex run;
  uint32           segment;
  FormaRecordIndex local;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_records != NULL, "out_records must not be NULL");

  *out_records = NULL;

  if (!handle->writable) {
    return 0U;
  }

  run = forma_table_span_get(handle, type, first_index, &records);
  if (run == 0U) {
    return 0U;
  }

  table        = forma_storage_table_find(handle, type);
  *out_records = forma_storage_table_slot(table, first_index, &segment, &local);
  forma_storage_dirty_mark(handle, table->segment_offsets[segment] + ((uint64)local * table->stride), (uint64)run * table->stride);

  return run;
}

FormaTableView forma_table_view_get(const FormaHandle *handle, FormaTypeDefinitionID type) {
  FormaTableView view = {NULL, 0U, 0U, 0U};
  FormaTable    *table;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  table = forma_storage_table_find(handle, type);

  if (table != NULL) {
    view._segments = table->segments;
    view._shift    = table->shift;
    view.stride    = table->stride;
    view.count     = table->slot_count;
  }

  return view;
}
