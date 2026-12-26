#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

/* The element type of a list type, which the caller must pass. */
static FormaTypeDefinitionID f_list_element_get(const FormaHandle *handle, FormaTypeDefinitionID list_type) {
  const FormaRuntimeTypeDefinition *definition;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(list_type < nexus_data_slabbed_list_length_get(handle->runtime->type_definitions), "list_type must be registered");

  definition = forma_runtime_type_get(handle->runtime, forma_runtime_type_get(handle->runtime, list_type)->base);
  NEXUS_PROGRAM_PRECONDITION(definition->representation == FFR_LIST, "list_type must be a list type");

  return definition->info.list.element;
}

byte *forma_list_data_find(const FormaHandle *handle, uint32 element_size, FormaList list, uint64 *out_capacity) {
  uint64 capacity;
  byte  *data = forma_storage_block_get(handle, list._block, &capacity);

  if (data == NULL || element_size == 0U || list.count > capacity / element_size) {
    return NULL;
  }

  *out_capacity = capacity;

  return data;
}

const void *forma_list_get(const FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList list) {
  FormaTypeDefinitionID element = f_list_element_get(handle, list_type);
  uint64                capacity;

  return list.count == 0U ? NULL : forma_list_data_find(handle, forma_runtime_type_get(handle->runtime, element)->size, list, &capacity);
}

void *forma_list_edit(FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList list) {
  FormaTypeDefinitionID element = f_list_element_get(handle, list_type);
  uint32                size    = forma_runtime_type_get(handle->runtime, element)->size;
  uint64                capacity;
  byte                 *data;

  if (!handle->writable || list.count == 0U) {
    return NULL;
  }

  data = forma_list_data_find(handle, size, list, &capacity);
  if (data != NULL) {
    forma_storage_dirty_mark(handle, list._block * F_HEAP_UNIT, ((uint64)list.count * size) + 8U);
  }

  return data;
}

NexusError *forma_list_resize(FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList *list, uint32 count) {
  const FormaRuntimeTypeDefinition *element_definition;
  FormaTypeDefinitionID             element;
  NexusError                       *error;
  byte                             *data;
  byte                             *grown;
  uint32                            size;
  uint64                            capacity;
  uint64                            block;
  uint32                            old_count;
  uint32                            i;

  element = f_list_element_get(handle, list_type);
  NEXUS_PROGRAM_PRECONDITION(list != NULL, "list must not be NULL");

  if (!handle->writable) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_READ_ONLY, "the document is open for reading");
  }

  element_definition = forma_runtime_type_get(handle->runtime, element);
  size               = element_definition->size;

  if (size == 0U) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INCOMPLETE, "'%s' has no fields yet", element_definition->definition_name);
  }

  if (count > UINT32_MAX_VAL / size) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "a list cannot hold %u elements", count);
  }

  capacity  = 0U;
  data      = list->count == 0U && list->_block == 0U ? NULL : forma_list_data_find(handle, size, *list, &capacity);
  old_count = data == NULL ? 0U : list->count;

  if (count <= old_count) {
    if (element_definition->holds_storage) {
      for (i = count; i < old_count; i++) {
        forma_storage_value_release(handle, element, data + ((uint_large)i * size));
      }
    }

    if (count == 0U) {
      forma_storage_block_release(handle, list->_block);
      list->_block = 0U;
    } else {
      nexus_memory_bytes_clear(data + ((uint_large)count * size), (uint_large)(old_count - count) * size);
      forma_storage_dirty_mark(handle, (list->_block * F_HEAP_UNIT) + F_HEAP_BLOCK_HEADER + ((uint64)count * size),
                               (uint64)(old_count - count) * size);
    }

    list->count = count;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (data == NULL || count > capacity / size) {
    uint64 wanted = (uint64)count * size;

    /* At least doubling keeps repeated appends amortized constant. */
    if (data != NULL && wanted < capacity * 2U) {
      wanted = capacity * 2U;
    }

    error = forma_storage_block_allocate(handle, wanted, &block, &grown);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    if (old_count > 0U) {
      /* A damaged heap can hand out room that overlaps the old block. */
      nexus_memory_bytes_move(data, grown, (uint_large)old_count * size);
    }

    /* The elements moved, so only the old block goes back. */
    forma_storage_block_release(handle, data == NULL ? 0U : list->_block);
    list->_block = block;
    data         = grown;
  }

  if (element_definition->template_bytes != NULL || element_definition->text_defaults_count > 0U) {
    for (i = old_count; i < count; i++) {
      error = forma_storage_value_initialize(handle, element, data + ((uint_large)i * size));
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        list->count = i + 1U;
        (void)forma_list_resize(handle, list_type, list, old_count);

        return error;
      }
    }
  } else {
    nexus_memory_bytes_clear(data + ((uint_large)old_count * size), (uint_large)(count - old_count) * size);
  }

  list->count = count;

  /* Only the new elements: a block that moved was marked whole when it was allocated, and marking the
     whole list on every append would make appending in a loop quadratic. */
  forma_storage_dirty_mark(handle, (list->_block * F_HEAP_UNIT) + F_HEAP_BLOCK_HEADER + ((uint64)old_count * size),
                           (uint64)(count - old_count) * size);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_list_set(FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList *list, const void *elements, uint32 count) {
  const FormaRuntimeTypeDefinition *element_definition;
  const void                       *current;
  NexusError                       *error;
  uint_large                        size;
  boolean                           overlaps;

  element_definition = forma_runtime_type_get(handle->runtime, f_list_element_get(handle, list_type));
  NEXUS_PROGRAM_PRECONDITION(list != NULL, "list must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(elements != NULL || count == 0U, "elements must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(!element_definition->holds_storage, "elements that hold text or a list cannot be copied");

  size     = element_definition->size;
  current  = forma_list_get(handle, list_type, *list);
  overlaps = current != NULL && count > 0U && nexus_memory_ranges_overlap(current, (size_t)list->count * size, elements, (size_t)count * size);
  NEXUS_PROGRAM_PRECONDITION(!overlaps, "elements must not overlap the list's own");

  error = forma_list_resize(handle, list_type, list, count);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && count > 0U) {
    nexus_memory_bytes_copy(elements, forma_list_edit(handle, list_type, *list), (uint_large)count * size);
  }

  return error;
}

NexusError *forma_list_append(FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList *list, void **out_element) {
  NexusError *error;
  byte       *data;
  uint32      size;
  uint64      capacity;

  NEXUS_PROGRAM_PRECONDITION(list != NULL, "list must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_element != NULL, "out_element must not be NULL");

  if (list->count == UINT32_MAX_VAL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "the list is full");
  }

  error = forma_list_resize(handle, list_type, list, list->count + 1U);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  size         = forma_runtime_type_get(handle->runtime, f_list_element_get(handle, list_type))->size;
  data         = forma_list_data_find(handle, size, *list, &capacity);
  *out_element = data + ((uint_large)(list->count - 1U) * size);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
