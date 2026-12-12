#include <nexus.h>
#include <echo.h>

#include "../forma.h"
#include "./f_internal.h"

/* Heap block: a size class and a state, then the data. A freed block's data starts with the next free block. */

#define F_STORAGE_PAGE_SHIFT    12U
#define F_STORAGE_BITS_MAPPED   0x4000U   /* words from which a bitmap takes its own mapping */
#define F_STORAGE_LARGE_PAGES   0x200000U /* segments this large are worth large pages */
#define F_STORAGE_SEGMENTS_HELD 0x10000U  /* room left for segments while tables wait to be converted */

uint64 forma_storage_block_size_get(uint32 size_class) {
  return (uint64)(size_class % 2U == 0U ? 16U : 24U) << (size_class / 2U);
}

/* Class sizes are 16, 24, 32, 48, 64, 96, ...: two per doubling, so at most a third of a block is slack. */
static uint32 f_storage_class_find(uint64 total) {
  uint32 power;

  if (total <= 16U) {
    return 0U;
  }

  power = 64U - nexus_bits_uint64_leading_zeros(total - 1U);

  return ((uint64)3U << (power - 2U)) >= total ? (2U * (power - 4U)) - 1U : 2U * (power - 4U);
}

static void f_storage_dirty_cover(FormaHandle *handle) {
  uint_large words = (uint_large)(((handle->image_size >> F_STORAGE_PAGE_SHIFT) + 63U) / 64U);
  uint64    *dirty;

  if (words <= handle->dirty_words) {
    return;
  }

  words = words < handle->dirty_words * 2U ? handle->dirty_words * 2U : words;
  dirty = forma_storage_bits_create(words);

  /* Only words that are set are copied, so a large map stays as empty as it was. */
  if (handle->dirty != NULL) {
    uint_large i;

    for (i = 0U; i < handle->dirty_words; i++) {
      if (handle->dirty[i] != 0U) {
        dirty[i] = handle->dirty[i];
      }
    }

    forma_storage_bits_destroy(handle->dirty, handle->dirty_words);
  }

  handle->dirty       = dirty;
  handle->dirty_words = words;
}

/* The segment holding a file offset, or NULL. */
static FormaSegment *f_storage_segment_find(const FormaHandle *handle, uint64 offset) {
  uint32 low  = 0U;
  uint32 high = handle->segments_count;

  while (low < high) {
    uint32 middle = low + ((high - low) / 2U);

    if (handle->segments[middle].offset + handle->segments[middle].size <= offset) {
      low = middle + 1U;
    } else {
      high = middle;
    }
  }

  return low < handle->segments_count && handle->segments[low].offset <= offset ? handle->segments + low : NULL;
}

/* Marks a table's record segments free for another use. */
static void f_storage_table_segments_release(FormaHandle *handle, const FormaTable *table) {
  uint32 i;

  for (i = 0U; i < table->segments_count; i++) {
    FormaSegment *segment = f_storage_segment_find(handle, table->segment_offsets[i]);

    if (segment != NULL) {
      segment->kind = (uint32)FSK_FREE;
    }
  }
}

uint64 *forma_storage_bits_create(uint_large words) {
  NexusError *error;
  uint64     *bits;
  void       *memory;
  uint_large  mapped_size;

  if (words < F_STORAGE_BITS_MAPPED) {
    bits = (uint64 *)nexus_memory_allocate(words * NEXUS_SIZEOF(*bits));
    nexus_memory_bytes_clear(bits, words * NEXUS_SIZEOF(*bits));

    return bits;
  }

  /* A large bitmap is mostly clear, and a mapping's clear pages cost nothing. */
  error = nexus_memory_map(NULL, words * NEXUS_SIZEOF(*bits), NMP_READ_WRITE, NMS_PRIVATE_UNRESERVED, &memory, &mapped_size);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  return (uint64 *)memory;
}

void forma_storage_bits_destroy(uint64 *bits, uint_large words) {
  if (words < F_STORAGE_BITS_MAPPED) {
    nexus_memory_deallocate(bits);
  } else {
    (void)nexus_memory_unmap(bits, words * NEXUS_SIZEOF(*bits));
  }
}

FormaHandle *forma_storage_handle_create(FormaRuntime *runtime) {
  FormaHandle *handle;
  NexusError  *error;

  handle = (FormaHandle *)nexus_memory_allocate(NEXUS_SIZEOF(*handle));
  nexus_memory_bytes_clear(handle, NEXUS_SIZEOF(*handle));
  handle->self = handle;

  handle->runtime           = runtime;
  handle->writable          = TRUE;
  handle->rewrite_on_commit = TRUE;
  handle->heap_growth       = F_HEAP_SEGMENT_FIRST;
  handle->meta_segment      = UINT32_MAX_VAL;

  error = nexus_entropy_system_fill((byte *)&handle->identifier, NEXUS_SIZEOF(handle->identifier));
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  return handle;
}

void forma_storage_handle_destroy(FormaHandle *handle) {
  uint32 i;

  for (i = 0U; i < handle->segments_count; i++) {
    if (handle->segments[i].owned) {
      (void)nexus_memory_unmap(handle->segments[i].memory, (uint_large)handle->segments[i].size);
    }
  }

  if (handle->mapping != NULL) {
    (void)nexus_memory_unmap(handle->mapping, (uint_large)handle->mapping_size);
  }

  if (handle->file != NULL) {
    (void)nexus_filesystem_file_close(handle->file);
  }

  for (i = 0U; i < handle->tables_capacity; i++) {
    if (handle->tables[i] != NULL) {
      nexus_memory_deallocate(handle->tables[i]);
    }

    if (handle->stored_tables != NULL && handle->stored_tables[i] != NULL) {
      nexus_memory_deallocate(handle->stored_tables[i]);
    }
  }

  if (handle->tables != NULL) {
    nexus_memory_deallocate((void *)handle->tables);
  }

  if (handle->stored_tables != NULL) {
    nexus_memory_deallocate((void *)handle->stored_tables);
    nexus_memory_deallocate(handle->stored_adopted);
    forma_runtime_destroy(handle->stored_runtime);
    nexus_threads_mutex_destroy(handle->conversion_lock);
  }

  if (handle->segments != NULL) {
    nexus_memory_deallocate(handle->segments);
  }

  if (handle->dirty != NULL) {
    forma_storage_bits_destroy(handle->dirty, handle->dirty_words);
  }

  nexus_memory_deallocate(handle);
}

void forma_storage_segments_hold(FormaHandle *handle) {
  uint32        capacity = handle->segments_count > F_STORAGE_SEGMENTS_HELD / 2U ? handle->segments_count * 2U : F_STORAGE_SEGMENTS_HELD;
  FormaSegment *segments;

  if (capacity <= handle->segments_capacity) {
    return;
  }

  segments = (FormaSegment *)nexus_memory_allocate(capacity * NEXUS_SIZEOF(*segments));

  if (handle->segments != NULL) {
    nexus_memory_bytes_copy(handle->segments, segments, handle->segments_count * NEXUS_SIZEOF(*segments));
    nexus_memory_deallocate(handle->segments);
  }

  handle->segments          = segments;
  handle->segments_capacity = capacity;
}

void forma_storage_segment_attach(FormaHandle *handle, const FormaSegment *segment) {
  if (handle->segments_count == handle->segments_capacity) {
    uint32        capacity = handle->segments_capacity == 0U ? 16U : handle->segments_capacity * 2U;
    FormaSegment *segments = (FormaSegment *)nexus_memory_allocate(capacity * NEXUS_SIZEOF(*segments));

    if (handle->segments != NULL) {
      nexus_memory_bytes_copy(handle->segments, segments, handle->segments_count * NEXUS_SIZEOF(*segments));
      nexus_memory_deallocate(handle->segments);
    }

    handle->segments          = segments;
    handle->segments_capacity = capacity;
  }

  /* The entry is in place before the count admits it, for readers running beside a conversion. */
  handle->segments[handle->segments_count] = *segment;
  nexus_threads_atomic_uint32_store((NexusAtomicUint32 *)(void *)&handle->segments_count, handle->segments_count + 1U);
  handle->image_size = segment->offset + segment->size;

  f_storage_dirty_cover(handle);
}

NexusError *forma_storage_segment_add(FormaHandle *handle, uint64 size, FormaSegmentKind kind, uint32 *out_index) {
  FormaSegment segment;
  NexusError  *error;
  void        *memory;
  uint_large   mapped_size;
  uint32       i;

  size = (size + F_PAGE_SIZE - 1U) & ~(uint64)(F_PAGE_SIZE - 1U);

  for (i = 0U; i < handle->segments_count; i++) {
    if (handle->segments[i].kind == FSK_FREE && handle->segments[i].size == size) {
      handle->segments[i].kind = (uint32)kind;
      nexus_memory_bytes_clear(handle->segments[i].memory, (uint_large)size);
      forma_storage_dirty_mark(handle, handle->segments[i].offset, size);
      *out_index = i;

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }
  }

  /* A segment list that readers are searching cannot be moved to a larger one. */
  if (size > F_IMAGE_SIZE_MAX - handle->image_size || size > (uint64)UINT_LARGE_MAX_VAL ||
      (handle->conversion_lock != NULL && handle->segments_count == handle->segments_capacity)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "the document cannot grow by %llu bytes", (unsigned long long)size);
  }

  /* Reserving nothing lets a document be far larger than memory; what is written takes it. */
  error = nexus_memory_map(NULL, (uint_large)size, NMP_READ_WRITE, NMS_PRIVATE_UNRESERVED, &memory, &mapped_size);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (size >= F_STORAGE_LARGE_PAGES) {
    nexus_memory_large_pages_advise(memory, mapped_size);
  }

  segment.offset = handle->image_size;
  segment.size   = size;
  segment.memory = (byte *)memory;
  segment.kind   = (uint32)kind;
  segment.owned  = TRUE;

  *out_index = handle->segments_count;
  forma_storage_segment_attach(handle, &segment);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

byte *forma_storage_pointer_get(const FormaHandle *handle, uint64 offset, uint64 size) {
  const FormaSegment *segment = f_storage_segment_find(handle, offset);

  if (segment == NULL || size > segment->offset + segment->size - offset) {
    return NULL;
  }

  return segment->memory + (offset - segment->offset);
}

void forma_storage_dirty_mark(FormaHandle *handle, uint64 offset, uint64 size) {
  uint64 page = offset >> F_STORAGE_PAGE_SHIFT;
  uint64 last = (offset + size - 1U) >> F_STORAGE_PAGE_SHIFT;

  for (; page <= last; page++) {
    handle->dirty[page / 64U] |= (uint64)1U << (page % 64U);
  }
}

FormaTable *forma_storage_table_resolve(const FormaHandle *handle, FormaTypeDefinitionID type) {
  /* Converting on first use changes what the handle holds, not what the document says. */
  FormaHandle *owner = handle->self;
  FormaTable  *table;
  NexusError  *error;
  boolean      data_loss = FALSE;

  if (type >= handle->runtime->types_count) {
    return NULL;
  }

  type = forma_runtime_type_get(handle->runtime, type)->base;
  if (type >= handle->tables_capacity) {
    return NULL;
  }

  /* Stored tables are never taken out, so a type without one needs no lock. */
  table = (FormaTable *)nexus_threads_atomic_pointer_load((NexusAtomicPointer *)(void *)&handle->tables[type]);
  if (table != NULL || handle->stored_tables == NULL || handle->stored_tables[type] == NULL) {
    return table;
  }

  error = nexus_threads_mutex_lock(handle->conversion_lock);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  table = handle->tables[type];

  if (table == NULL) {
    error = forma_transform_table_convert(owner, handle->stored_tables[type], &table, &data_loss);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      f_storage_table_segments_release(owner, handle->stored_tables[type]);
      owner->data_loss = (boolean)(handle->data_loss || data_loss);
      forma_storage_table_publish(owner, table);
    } else {
      table = NULL;

      if (handle->runtime->echo != NULL) {
        echo_error(handle->runtime->log_context, "A table could not be converted: %s", error->message);
      }
    }
  }

  error = nexus_threads_mutex_unlock(handle->conversion_lock);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  return table;
}

const FormaTable *forma_storage_table_peek(const FormaHandle *handle, FormaTypeDefinitionID type) {
  const FormaTable *table;

  if (type >= handle->runtime->types_count) {
    return NULL;
  }

  type = forma_runtime_type_get(handle->runtime, type)->base;
  if (type >= handle->tables_capacity) {
    return NULL;
  }

  table = handle->tables[type];

  /* A converted table's stored entry stays and has the same counts, so no order of looking can miss both. */
  if (table == NULL && handle->stored_tables != NULL) {
    table = handle->stored_tables[type];
    table = table != NULL ? table : handle->tables[type];
  }

  return table;
}

FormaTable *forma_storage_table_create(const FormaHandle *handle, FormaTypeDefinitionID type) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(handle->runtime, type);
  FormaTable                       *table      = (FormaTable *)nexus_memory_allocate(NEXUS_SIZEOF(*table));
  uint32                            shift;

  nexus_memory_bytes_clear(table, NEXUS_SIZEOF(*table));
  table->type   = type;
  table->stride = definition->size;

  /* The most records, as a power of two, that keep the first segment within its target. */
  for (shift = 0U; shift < F_TABLE_SHIFT_MAX; shift++) {
    uint64 capacity = (uint64)2U << shift;

    if ((capacity * definition->size) + (((capacity + 63U) / 64U) * 8U) > F_TABLE_SEGMENT_FIRST) {
      break;
    }
  }

  table->shift = shift;

  return table;
}

void forma_storage_table_publish(FormaHandle *handle, FormaTable *table) {
  FormaTypeDefinitionID type = table->type;

  if (type >= handle->tables_capacity) {
    uint32       capacity = handle->tables_capacity == 0U ? 32U : handle->tables_capacity;
    FormaTable **tables;

    while (capacity <= type) {
      capacity *= 2U;
    }

    tables = (FormaTable **)nexus_memory_allocate(capacity * NEXUS_SIZEOF(*tables));
    nexus_memory_bytes_clear((void *)tables, capacity * NEXUS_SIZEOF(*tables));

    if (handle->tables != NULL) {
      nexus_memory_bytes_copy((const void *)handle->tables, (void *)tables, handle->tables_capacity * NEXUS_SIZEOF(*tables));
      nexus_memory_deallocate((void *)handle->tables);
    }

    handle->tables = tables;

    /* Only a writer, alone with the handle, adds a type this late. */
    if (handle->stored_tables != NULL) {
      tables = (FormaTable **)nexus_memory_allocate(capacity * NEXUS_SIZEOF(*tables));
      nexus_memory_bytes_clear((void *)tables, capacity * NEXUS_SIZEOF(*tables));
      nexus_memory_bytes_copy((const void *)handle->stored_tables, (void *)tables, handle->tables_capacity * NEXUS_SIZEOF(*tables));
      nexus_memory_deallocate((void *)handle->stored_tables);
      handle->stored_tables = tables;
    }

    handle->tables_capacity = capacity;
  }

  nexus_threads_atomic_pointer_store((NexusAtomicPointer *)(void *)&handle->tables[type], table);
}

void forma_storage_table_discard(FormaHandle *handle, FormaTable *table) {
  f_storage_table_segments_release(handle, table);
  nexus_memory_deallocate(table);
}

NexusError *forma_storage_table_ensure(FormaHandle *handle, FormaTypeDefinitionID type, FormaTable **out_table) {
  const FormaRuntimeTypeDefinition *definition;
  FormaTable                       *table;

  if (type >= nexus_data_slabbed_list_length_get(handle->runtime->type_definitions)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type ID '%u' is invalid", (uint32)type);
  }

  type       = forma_runtime_type_get(handle->runtime, type)->base;
  definition = forma_runtime_type_get(handle->runtime, type);

  if (definition->definition_kind != FTDK_STRUCT) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "'%s' is not a struct", definition->definition_name);
  }

  if (definition->size == 0U) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INCOMPLETE, "'%s' has no fields yet", definition->definition_name);
  }

  table = forma_storage_table_find(handle, type);

  if (table == NULL) {
    /* An empty table must not take the place of records that are there and could not be converted. */
    if (handle->stored_tables != NULL && type < handle->tables_capacity && handle->stored_tables[type] != NULL) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "the records of '%s' could not be converted", definition->definition_name);
    }

    table = forma_storage_table_create(handle, type);
    forma_storage_table_publish(handle, table);
  }

  *out_table = table;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

uint64 forma_storage_table_segment_size_get(const FormaTable *table, uint32 segment) {
  uint64 capacity = (uint64)1U << (table->shift + segment);
  uint64 size     = ((capacity * table->stride + 7U) & ~(uint64)7U) + (((capacity + 63U) / 64U) * 8U);

  return (size + F_PAGE_SIZE - 1U) & ~(uint64)(F_PAGE_SIZE - 1U);
}

NexusError *forma_storage_table_reserve(FormaHandle *handle, FormaTable *table, FormaRecordIndex slot_count) {
  while ((((uint64)1U << table->segments_count) - 1U) << table->shift < slot_count) {
    NexusError *error;
    uint32      index;

    if (table->segments_count == F_TABLE_SEGMENTS_MAX) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "a table cannot hold %llu records", (unsigned long long)slot_count);
    }

    error = forma_storage_segment_add(handle, forma_storage_table_segment_size_get(table, table->segments_count), FSK_RECORDS, &index);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    table->segment_offsets[table->segments_count] = handle->segments[index].offset;
    table->segments[table->segments_count]        = handle->segments[index].memory;
    table->segments_count++;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

boolean forma_storage_heap_range_is(const FormaHandle *handle, uint64 offset, uint64 size) {
  const FormaSegment *segment = f_storage_segment_find(handle, offset);

  return (boolean)(segment != NULL && segment->kind == FSK_HEAP && size <= segment->offset + segment->size - offset);
}

NexusError *forma_storage_block_allocate(FormaHandle *handle, uint64 size, uint64 *out_block, byte **out_data) {
  uint32  size_class;
  uint64  total;
  uint64  block;
  uint32 *header;

  if (size > forma_storage_block_size_get(F_HEAP_CLASSES - 1U) - F_HEAP_BLOCK_HEADER) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "a text or list cannot take %llu bytes", (unsigned long long)size);
  }

  size_class = f_storage_class_find(size + F_HEAP_BLOCK_HEADER);
  total      = forma_storage_block_size_get(size_class);
  block      = handle->heap_free[size_class];
  header     = NULL;

  if (block != 0U) {
    /* The list comes from the file: an entry must name room in a heap segment. */
    if (block <= F_IMAGE_SIZE_MAX / F_HEAP_UNIT && forma_storage_heap_range_is(handle, block * F_HEAP_UNIT, total)) {
      header = (uint32 *)(void *)forma_storage_pointer_get(handle, block * F_HEAP_UNIT, total);
    }

    /* A block that is not a free one of this class means the list is damaged; drop it. */
    if (header == NULL || header[0] != size_class || header[1] != F_HEAP_BLOCK_FREE) {
      header                        = NULL;
      handle->heap_free[size_class] = 0U;
    } else {
      handle->heap_free[size_class] = *(const uint64 *)(const void *)(header + 2);
      nexus_memory_bytes_clear(header + 2, (uint_large)(total - F_HEAP_BLOCK_HEADER));
    }
  }

  if (header == NULL) {
    if (total > handle->heap_end - handle->heap_bump) {
      uint64      segment_size = handle->heap_growth > total ? handle->heap_growth : total;
      NexusError *error;
      uint32      index = 0U;

      error = forma_storage_segment_add(handle, segment_size, FSK_HEAP, &index);
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }

      handle->heap_bump = handle->segments[index].offset;
      handle->heap_end  = handle->segments[index].offset + handle->segments[index].size;

      if (handle->heap_growth < F_HEAP_SEGMENT_GROWTH) {
        handle->heap_growth *= 2U;
      }
    }

    block  = handle->heap_bump / F_HEAP_UNIT;
    header = (uint32 *)(void *)forma_storage_pointer_get(handle, handle->heap_bump, total);
    handle->heap_bump += total;
  }

  header[0] = size_class;
  header[1] = F_HEAP_BLOCK_LIVE;
  forma_storage_dirty_mark(handle, block * F_HEAP_UNIT, total);

  *out_block = block;
  *out_data  = (byte *)(header + 2);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

byte *forma_storage_block_get(const FormaHandle *handle, uint64 block, uint64 *out_capacity) {
  const FormaSegment *segment;
  uint64              offset = block * F_HEAP_UNIT;
  uint64              room;
  uint32             *header;
  uint64              total;

  if (block == 0U || block > F_IMAGE_SIZE_MAX / F_HEAP_UNIT) {
    return NULL;
  }

  segment = f_storage_segment_find(handle, offset);
  if (segment == NULL || segment->kind != FSK_HEAP) {
    return NULL;
  }

  room = segment->offset + segment->size - offset;
  if (room < F_HEAP_BLOCK_HEADER) {
    return NULL;
  }

  header = (uint32 *)(void *)(segment->memory + (offset - segment->offset));
  if (header[0] >= F_HEAP_CLASSES || header[1] != F_HEAP_BLOCK_LIVE) {
    return NULL;
  }

  total = forma_storage_block_size_get(header[0]);
  if (total > room) {
    return NULL;
  }

  *out_capacity = total - F_HEAP_BLOCK_HEADER;

  return (byte *)(header + 2);
}

/* Puts a block already taken out of use on its class's list. */
static void f_storage_block_link(FormaHandle *handle, uint64 block, byte *data) {
  uint32 *header = (uint32 *)(void *)data - 2;

  header[1]                    = F_HEAP_BLOCK_FREE;
  *(uint64 *)(void *)data      = handle->heap_free[header[0]];
  handle->heap_free[header[0]] = block;
  forma_storage_dirty_mark(handle, block * F_HEAP_UNIT, F_HEAP_BLOCK_HEADER + 8U);
}

void forma_storage_block_release(FormaHandle *handle, uint64 block) {
  uint64 capacity;
  byte  *data = forma_storage_block_get(handle, block, &capacity);

  if (data != NULL) {
    f_storage_block_link(handle, block, data);
  }
}

static void f_storage_value_release_deep(FormaHandle *handle, FormaTypeDefinitionID type, byte *value, uint32 depth) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, type)->base);
  uint32                            i;

  if (!definition->holds_storage) {
    return;
  }

  switch (definition->representation) {
  case FFR_TEXT: {
    FormaText *text = (FormaText *)(void *)value;

    forma_storage_block_release(handle, text->_block);
    text->_block = 0U;
    text->length = 0U;
    break;
  }
  case FFR_LIST: {
    FormaList                        *list    = (FormaList *)(void *)value;
    FormaTypeDefinitionID             element = definition->info.list.element;
    const FormaRuntimeTypeDefinition *element_definition;
    uint64                            capacity;
    uint64                            block = list->_block;
    uint32                            count = list->count;
    byte                             *data;

    /* Both are read once: in a damaged document, releasing the elements can write over the list itself. */
    data = forma_storage_block_get(handle, block, &capacity);
    if (data != NULL) {
      element_definition = forma_runtime_type_get(handle->runtime, element);

      /* Taken out of use before its elements, so a damaged self-reference stops here. */
      ((uint32 *)(void *)data - 2)[1] = F_HEAP_BLOCK_FREE;

      /* Beyond the depth verification accepts, blocks are left unused rather than walked. */
      if (element_definition->holds_storage && depth < F_LIST_DEPTH_MAX && count <= capacity / element_definition->size) {
        for (i = 0U; i < count; i++) {
          f_storage_value_release_deep(handle, element, data + ((uint_large)i * element_definition->size), depth + 1U);
        }
      }

      f_storage_block_link(handle, block, data);
    }

    list->_block = 0U;
    list->count  = 0U;
    break;
  }
  case FFR_STRUCT:
    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      f_storage_value_release_deep(handle, definition->info.t_struct.ordered_fields[i].type_definition_id,
                                   value + definition->info.t_struct.offsets[i], depth);
    }
    break;
  case FFR_UNION: {
    uint32 variant = *(uint32 *)(void *)value;

    if (variant < definition->info.t_struct.ordered_fields_count) {
      f_storage_value_release_deep(handle, definition->info.t_struct.ordered_fields[variant].type_definition_id,
                                   value + definition->info.t_struct.offsets[variant], depth);
    }
    break;
  }
  case FFR_ARRAY: {
    FormaTypeDefinitionID element = definition->info.array.element;
    uint32                size    = forma_runtime_type_get(handle->runtime, element)->size;

    for (i = 0U; i < definition->info.array.count; i++) {
      f_storage_value_release_deep(handle, element, value + ((uint_large)i * size), depth);
    }
    break;
  }
  default:
    break;
  }
}

void forma_storage_value_release(FormaHandle *handle, FormaTypeDefinitionID type, byte *value) {
  f_storage_value_release_deep(handle, type, value, 0U);
}

NexusError *forma_storage_value_initialize(FormaHandle *handle, FormaTypeDefinitionID type, byte *value) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(handle->runtime, type);
  uint32                            i;

  if (definition->template_bytes != NULL) {
    nexus_memory_bytes_copy(definition->template_bytes, value, definition->size);
  } else {
    nexus_memory_bytes_clear(value, definition->size);
  }

  /* Stored directly: converting a table of a document open for reading initializes values too. */
  for (i = 0U; i < definition->text_defaults_count; i++) {
    const char *source = definition->text_defaults[i].text;
    uint_large  length = nexus_strings_string_length_get(source);
    FormaText  *text   = (FormaText *)(void *)(value + definition->text_defaults[i].offset);
    NexusError *error;
    byte       *data;
    uint64      block;

    if (length == 0U) {
      continue;
    }

    error = forma_storage_block_allocate(handle, (uint64)length + 1U, &block, &data);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    /* NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage): the allocator sets data whenever it succeeds. */
    nexus_memory_bytes_copy(source, data, length);
    data[length] = 0U;
    text->_block = block;
    text->length = (uint32)length;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
