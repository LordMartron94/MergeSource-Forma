#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

const char *forma_string_get(const FormaHandle *handle, FormaText value) {
  const byte *data;
  uint64      capacity;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  if (value._block == 0U) {
    return value.length == 0U ? "" : NULL;
  }

  data = forma_storage_block_get(handle, value._block, &capacity);

  return data != NULL && value.length < capacity && data[value.length] == 0U ? (const char *)data : NULL;
}

NexusError *forma_string_set(FormaHandle *handle, FormaText *value, const char *text) {
  NexusError *error;
  byte       *data;
  uint_large  length;
  uint64      capacity;
  uint64      block;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(value != NULL, "value must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(text != NULL, "text must not be NULL");

  if (!handle->writable) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_READ_ONLY, "the document is open for reading");
  }

  length = nexus_strings_string_length_get(text);

  if (length == 0U) {
    forma_storage_block_release(handle, value->_block);
    value->_block = 0U;
    value->length = 0U;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (length >= UINT32_MAX_VAL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "the text is too long");
  }

  data = forma_storage_block_get(handle, value->_block, &capacity);

  if (data != NULL && length < capacity) {
    /* The source may lie inside this block. */
    nexus_memory_bytes_move(text, data, length);
    data[length]  = 0U;
    value->length = (uint32)length;
    forma_storage_dirty_mark(handle, value->_block * F_HEAP_UNIT, capacity + 8U);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = forma_storage_block_allocate(handle, (uint64)length + 1U, &block, &data);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  /* Copied before the old block is freed, as the source may lie in it. A damaged heap can make them overlap. */
  nexus_memory_bytes_move(text, data, length);
  data[length] = 0U;

  forma_storage_block_release(handle, value->_block);
  value->_block = block;
  value->length = (uint32)length;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
