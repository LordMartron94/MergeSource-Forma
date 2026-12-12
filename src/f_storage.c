#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

/* Heap block: a size class and a state, then the data. A freed block's data starts with the next free block. */

#define F_STORAGE_PAGE_SHIFT 12U

uint32 forma_storage_block_size_get(uint32 size_class) {
  return (size_class % 2U == 0U ? 16U : 24U) << (size_class / 2U);
}

/* Class sizes are 16, 24, 32, 48, 64, 96, ...: two per doubling, so at most a third of a block is slack. */
static uint32 f_storage_class_find(uint32 total) {
  uint32 power;

  if (total <= 16U) {
    return 0U;
  }

  power = 32U - nexus_bits_uint32_leading_zeros(total - 1U);

  return (3U << (power - 2U)) >= total ? (2U * (power - 4U)) - 1U : 2U * (power - 4U);
}

static void f_storage_dirty_cover(FormaHandle *handle) {
  uint_large words = (uint_large)(((handle->image_size >> F_STORAGE_PAGE_SHIFT) + 63U) / 64U);
  uint64    *dirty;

  if (words <= handle->dirty_words) {
    return;
  }

  words = words < handle->dirty_words * 2U ? handle->dirty_words * 2U : words;
  dirty = (uint64 *)nexus_memory_allocate(words * NEXUS_SIZEOF(*dirty));
  nexus_memory_bytes_clear(dirty, words * NEXUS_SIZEOF(*dirty));

  if (handle->dirty != NULL) {
    nexus_memory_bytes_copy(handle->dirty, dirty, handle->dirty_words * NEXUS_SIZEOF(*dirty));
    nexus_memory_deallocate(handle->dirty);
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

FormaHandle *forma_storage_handle_create(FormaRuntime *runtime) {
  FormaHandle *handle;
  NexusError  *error;

  handle = (FormaHandle *)nexus_memory_allocate(NEXUS_SIZEOF(*handle));
  nexus_memory_bytes_clear(handle, NEXUS_SIZEOF(*handle));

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
  }

  if (handle->tables != NULL) {
    nexus_memory_deallocate((void *)handle->tables);
  }

  if (handle->segments != NULL) {
    nexus_memory_deallocate(handle->segments);
  }

  if (handle->dirty != NULL) {
    nexus_memory_deallocate(handle->dirty);
  }

  nexus_memory_deallocate(handle);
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

  handle->segments[handle->segments_count++] = *segment;
  handle->image_size                         = segment->offset + segment->size;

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

  if (size > F_IMAGE_SIZE_MAX - handle->image_size || size > (uint64)UINT_LARGE_MAX_VAL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "the document cannot grow by %llu bytes", (unsigned long long)size);
  }

  error = nexus_memory_map(NULL, (uint_large)size, NMP_READ_WRITE, NMS_PRIVATE, &memory, &mapped_size);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  segment.offset = handle->image_size;
  segment.size   = size;
  segment.memory = (byte *)memory;
  segment.kind   = (uint32)kind;
  segment.owned  = TRUE;

  *out_index = handle->segments_count;
  forma_storage_segment_attach(handle, &segment);
  forma_storage_dirty_mark(handle, segment.offset, size);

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

FormaTable *forma_storage_table_find(const FormaHandle *handle, FormaTypeDefinitionID type) {
  if (type >= nexus_data_slabbed_list_length_get(handle->runtime->type_definitions)) {
    return NULL;
  }

  type = forma_runtime_type_get(handle->runtime, type)->base;

  return type < handle->tables_capacity ? handle->tables[type] : NULL;
}

NexusError *forma_storage_table_ensure(FormaHandle *handle, FormaTypeDefinitionID type, FormaTable **out_table) {
  const FormaRuntimeTypeDefinition *definition;
  FormaTable                       *table;
  uint32                            shift;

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

    handle->tables          = tables;
    handle->tables_capacity = capacity;
  }

  table = handle->tables[type];

  if (table == NULL) {
    table = (FormaTable *)nexus_memory_allocate(NEXUS_SIZEOF(*table));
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

    table->shift         = shift;
    handle->tables[type] = table;
  }

  *out_table = table;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

uint64 forma_storage_table_segment_size_get(const FormaTable *table, uint32 segment, uint32 *out_capacity) {
  uint64 capacity = (uint64)1U << (table->shift + segment);
  uint64 size     = ((capacity * table->stride + 7U) & ~(uint64)7U) + (((capacity + 63U) / 64U) * 8U);

  *out_capacity = capacity > UINT32_MAX_VAL ? UINT32_MAX_VAL : (uint32)capacity;

  return (size + F_PAGE_SIZE - 1U) & ~(uint64)(F_PAGE_SIZE - 1U);
}

NexusError *forma_storage_table_reserve(FormaHandle *handle, FormaTable *table, uint32 slot_count) {
  while ((((uint64)1U << table->segments_count) - 1U) << table->shift < slot_count) {
    NexusError *error;
    uint64      size;
    uint32      capacity;
    uint32      index;

    if (table->segments_count == F_TABLE_SEGMENTS_MAX) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "a table cannot hold %u records", slot_count);
    }

    size  = forma_storage_table_segment_size_get(table, table->segments_count, &capacity);
    error = forma_storage_segment_add(handle, size, FSK_RECORDS, &index);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    table->segment_offsets[table->segments_count] = handle->segments[index].offset;
    table->segments[table->segments_count]        = handle->segments[index].memory;
    table->segments_count++;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

byte *forma_storage_table_slot(const FormaTable *table, uint32 slot, uint32 *out_segment, uint32 *out_local) {
  uint32 segment = 31U - nexus_bits_uint32_leading_zeros((slot >> table->shift) + 1U);
  uint32 local   = slot - (((1U << segment) - 1U) << table->shift);

  *out_segment = segment;
  *out_local   = local;

  return table->segments[segment] + ((uint_large)local * table->stride);
}

uint64 *forma_storage_table_live_bits(const FormaTable *table, uint32 segment) {
  uint64 capacity = (uint64)1U << (table->shift + segment);

  return (uint64 *)(void *)(table->segments[segment] + (uint_large)((capacity * table->stride + 7U) & ~(uint64)7U));
}

boolean forma_storage_heap_range_is(const FormaHandle *handle, uint64 offset, uint64 size) {
  const FormaSegment *segment = f_storage_segment_find(handle, offset);

  return (boolean)(segment != NULL && segment->kind == FSK_HEAP && size <= segment->offset + segment->size - offset);
}

NexusError *forma_storage_block_allocate(FormaHandle *handle, uint64 size, uint32 *out_block, byte **out_data) {
  uint32  size_class;
  uint32  total;
  uint32  block;
  uint32 *header;

  if (size > forma_storage_block_size_get(F_HEAP_CLASSES - 1U) - F_HEAP_BLOCK_HEADER) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "a text or list cannot take %llu bytes", (unsigned long long)size);
  }

  size_class = f_storage_class_find((uint32)size + F_HEAP_BLOCK_HEADER);
  total      = forma_storage_block_size_get(size_class);
  block      = handle->heap_free[size_class];
  header     = NULL;

  if (block != 0U) {
    header = (uint32 *)(void *)forma_storage_pointer_get(handle, (uint64)block * F_HEAP_UNIT, total);

    /* A block that is not a free one of this class means the list is damaged; drop it. */
    if (header == NULL || header[0] != size_class || header[1] != F_HEAP_BLOCK_FREE) {
      header                        = NULL;
      handle->heap_free[size_class] = 0U;
    } else {
      handle->heap_free[size_class] = header[2];
      nexus_memory_bytes_clear(header + 2, total - F_HEAP_BLOCK_HEADER);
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

    block  = (uint32)(handle->heap_bump / F_HEAP_UNIT);
    header = (uint32 *)(void *)forma_storage_pointer_get(handle, handle->heap_bump, total);
    handle->heap_bump += total;
  }

  header[0] = size_class;
  header[1] = F_HEAP_BLOCK_LIVE;
  forma_storage_dirty_mark(handle, (uint64)block * F_HEAP_UNIT, total);

  *out_block = block;
  *out_data  = (byte *)(header + 2);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

byte *forma_storage_block_get(const FormaHandle *handle, uint32 block, uint32 *out_capacity) {
  const FormaSegment *segment;
  uint64              offset = (uint64)block * F_HEAP_UNIT;
  uint64              room;
  uint32             *header;
  uint32              total;

  if (block == 0U) {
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
static void f_storage_block_link(FormaHandle *handle, uint32 block, byte *data) {
  uint32 *header = (uint32 *)(void *)data - 2;

  header[1]                    = F_HEAP_BLOCK_FREE;
  header[2]                    = handle->heap_free[header[0]];
  handle->heap_free[header[0]] = block;
  forma_storage_dirty_mark(handle, (uint64)block * F_HEAP_UNIT, F_HEAP_BLOCK_HEADER + 4U);
}

void forma_storage_block_release(FormaHandle *handle, uint32 block) {
  uint32 capacity;
  byte  *data = forma_storage_block_get(handle, block, &capacity);

  if (data != NULL) {
    f_storage_block_link(handle, block, data);
  }
}

void forma_storage_value_release(FormaHandle *handle, FormaTypeDefinitionID type, byte *value) {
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
    uint32                            capacity;
    byte                             *data;

    data = forma_storage_block_get(handle, list->_block, &capacity);
    if (data != NULL) {
      element_definition = forma_runtime_type_get(handle->runtime, element);

      /* Taken out of use before its elements, so a damaged self-reference stops here. */
      ((uint32 *)(void *)data - 2)[1] = F_HEAP_BLOCK_FREE;

      if (element_definition->holds_storage && list->count <= capacity / element_definition->size) {
        for (i = 0U; i < list->count; i++) {
          forma_storage_value_release(handle, element, data + ((uint_large)i * element_definition->size));
        }
      }

      f_storage_block_link(handle, list->_block, data);
    }

    list->_block = 0U;
    list->count  = 0U;
    break;
  }
  case FFR_STRUCT:
    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      forma_storage_value_release(handle, definition->info.t_struct.ordered_fields[i].type_definition_id,
                                  value + definition->info.t_struct.offsets[i]);
    }
    break;
  case FFR_UNION: {
    uint32 variant = *(uint32 *)(void *)value;

    if (variant < definition->info.t_struct.ordered_fields_count) {
      forma_storage_value_release(handle, definition->info.t_struct.ordered_fields[variant].type_definition_id,
                                  value + definition->info.t_struct.offsets[variant]);
    }
    break;
  }
  case FFR_ARRAY: {
    FormaTypeDefinitionID element = definition->info.array.element;
    uint32                size    = forma_runtime_type_get(handle->runtime, element)->size;

    for (i = 0U; i < definition->info.array.count; i++) {
      forma_storage_value_release(handle, element, value + ((uint_large)i * size));
    }
    break;
  }
  default:
    break;
  }
}

NexusError *forma_storage_value_initialize(FormaHandle *handle, FormaTypeDefinitionID type, byte *value) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(handle->runtime, type);
  uint32                            i;

  if (definition->template_bytes != NULL) {
    nexus_memory_bytes_copy(definition->template_bytes, value, definition->size);
  } else {
    nexus_memory_bytes_clear(value, definition->size);
  }

  for (i = 0U; i < definition->text_defaults_count; i++) {
    NexusError *error =
        forma_string_set(handle, (FormaText *)(void *)(value + definition->text_defaults[i].offset), definition->text_defaults[i].text);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
