#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

typedef struct FormaVerifyWalk {
  const FormaHandle  *handle;
  const FormaRuntime *runtime; /* whose types describe the table being walked: the program's, or the document's */
  uint64             *claimed; /* one bit per heap unit */
  uint_large          words;
} FormaVerifyWalk;

static NexusError *f_verify_fault(const FormaVerifyWalk *walk, FormaTypeDefinitionID type, const char *what) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "a value of '%s' %s", forma_runtime_type_get(walk->runtime, type)->definition_name,
                                     what);
}

static uint_large f_verify_claim_words_get(const FormaHandle *handle) {
  return (uint_large)((handle->image_size / F_HEAP_UNIT / 64U) + 1U);
}

/* Takes a block's bit: FALSE when there is none to take, so each block has one owner. */
static boolean f_verify_take(uint64 *bits, uint64 block, const FormaHandle *handle) {
  uint64 bit;

  if (block >= handle->image_size / F_HEAP_UNIT) {
    return FALSE;
  }

  bit = (uint64)1U << (block % 64U);
  if ((bits[block / 64U] & bit) == 0U) {
    return FALSE;
  }

  bits[block / 64U] &= ~bit;

  return TRUE;
}

/* The table a link leads into, its type named in the walk's own types. */
static const FormaTable *f_verify_target_find(const FormaVerifyWalk *walk, FormaTypeDefinitionID target) {
  return forma_storage_table_peek(walk->handle, walk->runtime == walk->handle->runtime ? target : walk->handle->stored_adopted[target]);
}

static boolean f_verify_slot_is_live(const FormaTable *table, FormaRecordIndex index) {
  uint32           segment;
  FormaRecordIndex local;

  if (table == NULL || index >= table->slot_count) {
    return FALSE;
  }

  (void)forma_storage_table_slot(table, index, &segment, &local);

  return (boolean)((forma_storage_table_live_bits(table, segment)[local / 64U] & ((uint64)1U << (local % 64U))) != 0U);
}

/*
Walks every heap segment's blocks, marking where the live and free ones start, then checks that
what the allocator will use next agrees: the free lists and the unused end. A value or list may
then only name a marked start, so nothing the allocator hands out can overlap a block in use.
*/
static NexusError *f_verify_heap(const FormaHandle *handle, uint64 *live) {
  uint_large  words = f_verify_claim_words_get(handle);
  uint64     *freed = forma_storage_bits_create(words);
  NexusError *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint32      size_class;
  uint32      i;

  for (i = 0U; i < handle->segments_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    const FormaSegment *segment = handle->segments + i;
    uint64              limit   = segment->size;
    uint64              offset  = 0U;
    boolean             current;

    if (segment->kind != FSK_HEAP) {
      continue;
    }

    /* Where the next block will be cut: the blocks before it must run up to it exactly. */
    current = (boolean)(handle->heap_bump < handle->heap_end && handle->heap_bump >= segment->offset &&
                        handle->heap_bump < segment->offset + segment->size);
    limit   = current ? handle->heap_bump - segment->offset : limit;

    while (limit - offset >= F_HEAP_BLOCK_HEADER) {
      const uint32 *header = (const uint32 *)(const void *)(segment->memory + offset);
      uint64        block  = (segment->offset + offset) / F_HEAP_UNIT;
      uint64        bit    = (uint64)1U << (block % 64U);

      if (header[1] == 0U) {
        break;
      }

      if (header[0] >= F_HEAP_CLASSES || (header[1] != F_HEAP_BLOCK_LIVE && header[1] != F_HEAP_BLOCK_FREE) ||
          forma_storage_block_size_get(header[0]) > limit - offset) {
        error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "a heap block is damaged");
        break;
      }

      (header[1] == F_HEAP_BLOCK_LIVE ? live : freed)[block / 64U] |= bit;
      offset += forma_storage_block_size_get(header[0]);
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && current && offset != limit) {
      error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "the heap's blocks do not reach its unused end");
    }
  }

  /* Taking each listed block's bit rejects strangers, repeats and cycles alike. */
  for (size_class = 0U; size_class < F_HEAP_CLASSES && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; size_class++) {
    uint64 block = handle->heap_free[size_class];

    while (block != 0U) {
      const uint32 *header;

      if (!f_verify_take(freed, block, handle)) {
        error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "a list of free blocks is damaged");
        break;
      }

      header = (const uint32 *)(const void *)forma_storage_pointer_get(handle, block * F_HEAP_UNIT, F_HEAP_BLOCK_HEADER + 8U);
      if (header == NULL || header[0] != size_class) {
        error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "a list of free blocks is damaged");
        break;
      }

      block = *(const uint64 *)(const void *)(header + 2);
    }
  }

  forma_storage_bits_destroy(freed, words);

  return error;
}

static NexusError *f_verify_value(const FormaVerifyWalk *walk, FormaTypeDefinitionID type, const byte *value, uint32 depth) {
  const FormaRuntime               *runtime = walk->runtime;
  const FormaRuntimeTypeDefinition *own     = forma_runtime_type_get(runtime, type);
  const FormaRuntimeTypeDefinition *definition;
  NexusError                       *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint32                            i;

  if (!own->constrained) {
    return error;
  }

  if (own->is_boolean) {
    return *value <= 1U ? error : f_verify_fault(walk, type, "is neither TRUE nor FALSE");
  }

  definition = forma_runtime_type_get(runtime, own->base);

  switch (definition->representation) {
  case FFR_ENUM: {
    int32 number = *(const int32 *)(const void *)value;

    for (i = 0U; i < definition->info.t_enum.values_count; i++) {
      if (definition->info.t_enum.values[i].value == number) {
        return error;
      }
    }

    return f_verify_fault(walk, type, "is none of the enum's values");
  }
  case FFR_REFERENCE: {
    uint64            reference = definition->size == 8U ? *(const uint64 *)(const void *)value : *(const uint32 *)(const void *)value;
    const FormaTable *table     = f_verify_target_find(walk, definition->info.reference.target);

    if (reference == FORMA_REFERENCE_NULL || (table != NULL && reference - 1U < table->slot_count)) {
      return error;
    }

    return f_verify_fault(walk, type, "links past the end of its table");
  }
  case FFR_TEXT: {
    const FormaText *text = (const FormaText *)(const void *)value;
    const byte      *data;
    uint64           capacity;

    if (text->_block == 0U) {
      return text->length == 0U ? error : f_verify_fault(walk, type, "has a length but no text");
    }

    data = forma_storage_block_get(walk->handle, text->_block, &capacity);

    if (data == NULL || text->length >= capacity || data[text->length] != 0U) {
      return f_verify_fault(walk, type, "does not name a terminated text");
    }

    return f_verify_take(walk->claimed, text->_block, walk->handle) ? error : f_verify_fault(walk, type, "shares its text or names no block");
  }
  case FFR_LIST: {
    const FormaList                  *list    = (const FormaList *)(const void *)value;
    FormaTypeDefinitionID             element = definition->info.list.element;
    const FormaRuntimeTypeDefinition *element_definition;
    const byte                       *data;
    uint64                            capacity;

    if (list->_block == 0U) {
      return list->count == 0U ? error : f_verify_fault(walk, type, "has a count but no elements");
    }

    element_definition = forma_runtime_type_get(runtime, element);
    data               = forma_storage_block_get(walk->handle, list->_block, &capacity);

    if (data == NULL || element_definition->size == 0U || list->count > capacity / element_definition->size) {
      return f_verify_fault(walk, type, "does not name its elements");
    }

    if (!f_verify_take(walk->claimed, list->_block, walk->handle)) {
      return f_verify_fault(walk, type, "shares its elements or names no block");
    }

    if (depth >= F_LIST_DEPTH_MAX) {
      return f_verify_fault(walk, type, "nests lists too deeply");
    }

    for (i = 0U; element_definition->constrained && i < list->count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
      error = f_verify_value(walk, element, data + ((uint_large)i * element_definition->size), depth + 1U);
    }

    return error;
  }
  case FFR_STRUCT:
    for (i = 0U; i < definition->info.t_struct.ordered_fields_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
      error =
          f_verify_value(walk, definition->info.t_struct.ordered_fields[i].type_definition_id, value + definition->info.t_struct.offsets[i], depth);
    }

    return error;
  case FFR_UNION: {
    uint32 variant = *(const uint32 *)(const void *)value;

    if (variant >= definition->info.t_struct.ordered_fields_count) {
      return f_verify_fault(walk, type, "selects a variant that does not exist");
    }

    return f_verify_value(walk, definition->info.t_struct.ordered_fields[variant].type_definition_id,
                          value + definition->info.t_struct.offsets[variant], depth);
  }
  case FFR_ARRAY: {
    FormaTypeDefinitionID element = definition->info.array.element;
    uint32                size    = forma_runtime_type_get(runtime, element)->size;

    for (i = 0U; i < definition->info.array.count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
      error = f_verify_value(walk, element, value + ((uint_large)i * size), depth);
    }

    return error;
  }
  case FFR_OPAQUE:
    if (definition->info.opaque.validate != NULL && !definition->info.opaque.validate(value, definition->info.opaque.user_data)) {
      return f_verify_fault(walk, type, "was rejected by its validator");
    }

    return error;
  default:
    return error;
  }
}

static NexusError *f_verify_table(const FormaVerifyWalk *walk, const FormaTable *table, FormaTypeDefinitionID type) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(walk->runtime, type);
  NexusError                       *error      = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint64                            live       = 0U;
  uint64                            first      = 0U;
  uint32                            segment;

  for (segment = 0U; segment < table->segments_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; segment++) {
    const uint64 *bits     = forma_storage_table_live_bits(table, segment);
    uint64        capacity = (uint64)1U << (table->shift + segment);
    uint64        word;

    for (word = 0U; word * 64U < capacity && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; word++) {
      uint64 rest = bits[word];

      while (rest != 0U && error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        uint64 local = (word * 64U) + nexus_bits_uint64_trailing_zeros(rest);

        rest &= rest - 1U;

        if (local >= capacity || first + local >= table->slot_count) {
          return f_verify_fault(walk, type, "lives past the end of its table");
        }

        live++;

        if (definition->constrained) {
          error = f_verify_value(walk, type, table->segments[segment] + ((uint_large)local * table->stride), 0U);
        }
      }
    }

    first += capacity;
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && live != table->record_count) {
    return f_verify_fault(walk, type, "is missing from its table's count");
  }

  return error;
}

NexusError *forma_verify_handle(const FormaHandle *handle) {
  FormaVerifyWalk walk;
  NexusError     *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint32          i;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  walk.handle  = handle;
  walk.runtime = handle->runtime;
  walk.words   = f_verify_claim_words_get(handle);
  walk.claimed = forma_storage_bits_create(walk.words);
  error        = f_verify_heap(handle, walk.claimed);

  for (i = 0U; i < handle->tables_capacity && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    if (handle->tables[i] != NULL) {
      walk.runtime = handle->runtime;
      error        = f_verify_table(&walk, handle->tables[i], handle->tables[i]->type);
    } else if (handle->stored_tables != NULL && handle->stored_tables[i] != NULL) {
      /* Not yet converted: checked as the document stores it, and left so. */
      walk.runtime = handle->stored_runtime;
      error        = f_verify_table(&walk, handle->stored_tables[i], handle->stored_tables[i]->stored_type);
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && handle->has_root &&
      !f_verify_slot_is_live(forma_storage_table_peek(handle, handle->root_type), handle->root_index)) {
    error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "the root is not a record");
  }

  forma_storage_bits_destroy(walk.claimed, walk.words);

  return error;
}

#if FORMA_BYTE_SWAP

/* FALSE when the block was marked before. */
static boolean f_verify_claim(uint64 *claims, uint64 block) {
  uint64 bit = (uint64)1U << (block % 64U);

  if ((claims[block / 64U] & bit) != 0U) {
    return FALSE;
  }

  claims[block / 64U] |= bit;

  return TRUE;
}

static void f_verify_word_swap(byte *value, uint32 size) {
  uint32 i;

  for (i = 0U; i < size / 2U; i++) {
    byte held = value[i];

    value[i]             = value[size - 1U - i];
    value[size - 1U - i] = held;
  }
}

/* Reverses a 32-bit word and returns whichever reading of it is in host order. */
static uint32 f_verify_index_swap(byte *value, boolean to_host) {
  uint32 before = *(uint32 *)(void *)value;

  f_verify_word_swap(value, 4U);

  return to_host ? *(uint32 *)(void *)value : before;
}

/* As f_verify_index_swap, for a block number, which may be only four-byte aligned. */
static uint64 f_verify_block_swap(byte *value, boolean to_host) {
  uint64 before;
  uint64 after;

  nexus_memory_bytes_copy(value, &before, 8U);
  f_verify_word_swap(value, 8U);
  nexus_memory_bytes_copy(value, &after, 8U);

  return to_host ? after : before;
}

static void f_verify_value_swap(FormaVerifyWalk *walk, FormaTypeDefinitionID type, byte *value, boolean to_host, uint32 depth) {
  const FormaRuntime               *runtime    = walk->runtime;
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, forma_runtime_type_get(runtime, type)->base);
  uint32                            i;

  switch (definition->representation) {
  case FFR_UINT16:
  case FFR_INT16:
    f_verify_word_swap(value, 2U);
    break;
  case FFR_UINT32:
  case FFR_INT32:
  case FFR_REAL32:
  case FFR_ENUM:
    f_verify_word_swap(value, 4U);
    break;
  case FFR_REFERENCE:
    f_verify_word_swap(value, definition->size);
    break;
  case FFR_UINT64:
  case FFR_INT64:
  case FFR_REAL64:
    f_verify_word_swap(value, 8U);
    break;
  case FFR_TEXT:
    f_verify_word_swap(value, 8U);
    f_verify_word_swap(value + 8, 4U);
    break;
  case FFR_LIST: {
    FormaTypeDefinitionID element = definition->info.list.element;
    uint32                size    = forma_runtime_type_get(runtime, element)->size;
    uint64                block   = f_verify_block_swap(value, to_host);
    uint32                count   = f_verify_index_swap(value + 8, to_host);
    uint64                capacity;
    byte                 *data = forma_storage_block_get(walk->handle, block, &capacity);

    /* Each block is swapped once; a second reference to one is left for verification to reject. */
    if (data != NULL && size != 0U && count <= capacity / size && depth < F_LIST_DEPTH_MAX && f_verify_claim(walk->claimed, block)) {
      for (i = 0U; i < count; i++) {
        f_verify_value_swap(walk, element, data + ((uint_large)i * size), to_host, depth + 1U);
      }
    }
    break;
  }
  case FFR_STRUCT:
    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      f_verify_value_swap(walk, definition->info.t_struct.ordered_fields[i].type_definition_id, value + definition->info.t_struct.offsets[i], to_host,
                          depth);
    }
    break;
  case FFR_UNION: {
    uint32 variant = f_verify_index_swap(value, to_host);

    if (variant < definition->info.t_struct.ordered_fields_count) {
      f_verify_value_swap(walk, definition->info.t_struct.ordered_fields[variant].type_definition_id,
                          value + definition->info.t_struct.offsets[variant], to_host, depth);
    }
    break;
  }
  case FFR_ARRAY: {
    FormaTypeDefinitionID element = definition->info.array.element;
    uint32                size    = forma_runtime_type_get(runtime, element)->size;

    for (i = 0U; i < definition->info.array.count; i++) {
      f_verify_value_swap(walk, element, value + ((uint_large)i * size), to_host, depth);
    }
    break;
  }
  case FFR_OPAQUE:
    if (definition->info.opaque.byte_swap != NULL) {
      definition->info.opaque.byte_swap(value, definition->info.opaque.user_data);
    }
    break;
  default:
    break;
  }
}

/* The heap's block headers, walked in order until the unused remainder of each segment. */
static void f_verify_headers_swap(FormaHandle *handle, boolean to_host) {
  uint32 i;

  for (i = 0U; i < handle->segments_count; i++) {
    const FormaSegment *segment = handle->segments + i;
    uint64              offset  = 0U;

    while (segment->kind == FSK_HEAP && segment->size - offset >= 16U) {
      byte  *header     = segment->memory + offset;
      uint32 size_class = f_verify_index_swap(header, to_host);
      uint32 state      = f_verify_index_swap(header + 4, to_host);
      uint64 total;

      if (state == 0U || size_class >= F_HEAP_CLASSES) {
        break;
      }

      total = forma_storage_block_size_get(size_class);
      if (total > segment->size - offset) {
        break;
      }

      if (state == F_HEAP_BLOCK_FREE) {
        f_verify_word_swap(header + 8, 8U);
      }

      offset += total;
    }
  }
}

static void f_verify_table_swap(FormaVerifyWalk *walk, const FormaTable *table, FormaTypeDefinitionID type, boolean to_host) {
  uint32 segment;

  for (segment = 0U; segment < table->segments_count; segment++) {
    uint64 *bits     = forma_storage_table_live_bits(table, segment);
    uint64  capacity = (uint64)1U << (table->shift + segment);
    uint64  local;

    if (to_host) {
      for (local = 0U; local < capacity; local += 64U) {
        f_verify_word_swap((byte *)(bits + (local / 64U)), 8U);
      }
    }

    for (local = 0U; local < capacity; local++) {
      if ((bits[local / 64U] & ((uint64)1U << (local % 64U))) != 0U) {
        f_verify_value_swap(walk, type, table->segments[segment] + ((uint_large)local * table->stride), to_host, 0U);
      }
    }

    if (!to_host) {
      for (local = 0U; local < capacity; local += 64U) {
        f_verify_word_swap((byte *)(bits + (local / 64U)), 8U);
      }
    }
  }
}

static void f_verify_tables_swap(FormaVerifyWalk *walk, boolean to_host) {
  const FormaHandle *handle = walk->handle;
  uint32             i;

  for (i = 0U; i < handle->tables_capacity; i++) {
    if (handle->tables[i] != NULL) {
      walk->runtime = handle->runtime;
      f_verify_table_swap(walk, handle->tables[i], handle->tables[i]->type, to_host);
    } else if (handle->stored_tables != NULL && handle->stored_tables[i] != NULL) {
      walk->runtime = handle->stored_runtime;
      f_verify_table_swap(walk, handle->stored_tables[i], handle->stored_tables[i]->stored_type, to_host);
    }
  }
}

void forma_verify_bytes_swap(FormaHandle *handle, boolean to_host) {
  FormaVerifyWalk walk;

  walk.handle  = handle;
  walk.runtime = handle->runtime;
  walk.words   = f_verify_claim_words_get(handle);
  walk.claimed = forma_storage_bits_create(walk.words);

  /* Values need host-order headers to find their blocks. */
  if (to_host) {
    f_verify_headers_swap(handle, TRUE);
    f_verify_tables_swap(&walk, TRUE);
  } else {
    f_verify_tables_swap(&walk, FALSE);
    f_verify_headers_swap(handle, FALSE);
  }

  forma_storage_bits_destroy(walk.claimed, walk.words);
}

#else

void forma_verify_bytes_swap(FormaHandle *handle, boolean to_host) {
  (void)handle;
  (void)to_host;
}

#endif
