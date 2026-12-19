#include <nexus.h>

#include <forma_interface.h>

#include "./fi_internal.h"

NexusError *forma_interface_source_path_probe(const char *path, FiSourceKind *out_kind) {
  NexusPath     nexus_path;
  NexusPathType type = NPT_UNKNOWN;
  NexusError   *error;
  uint_large    length;
  boolean       exists = FALSE;

  NEXUS_PROGRAM_PRECONDITION(path != NULL, "forma_interface_source_path_probe: NULL path");
  NEXUS_PROGRAM_PRECONDITION(out_kind != NULL, "forma_interface_source_path_probe: NULL out_kind");

  *out_kind = FI_SOURCE_MISSING;
  length    = nexus_strings_string_length_get(path);

  if (length > (uint_large)NEXUS_FILESYSTEM_MAX_PATH_LENGTH) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_COMPILATION_PATH_TOO_LONG,
                                       "the path of %llu bytes is longer than the limit of %u: %.64s...", (unsigned long long)length,
                                       (unsigned int)NEXUS_FILESYSTEM_MAX_PATH_LENGTH, path);
  }

  nexus_path = nexus_filesystem_path_create(path);
  error      = nexus_filesystem_path_exists(&nexus_path, &exists, FALSE);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (!exists) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = nexus_filesystem_path_type_get(&nexus_path, &type);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  *out_kind = type == NPT_FILE ? FI_SOURCE_REGULAR : FI_SOURCE_OTHER;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Closes a handle on a path that is being reported as unreadable; the first error is the one worth reporting. */
static NexusError *fi_source_unreadable(const char *path, NexusFileHandle *handle, NexusError *cause, const char *what) {
  NexusError *error;

  if (handle != NULL) {
    (void)nexus_filesystem_file_close(handle);
  }

  if (cause != NULL) {
    error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE, "cannot %s '%s': %s", what, path, cause->message);
  } else {
    error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE, "cannot %s '%s'", what, path);
  }

  return error;
}

NexusError *forma_interface_source_file_read(const char *path, uint_large limit, byte **out_text, uint_large *out_size) {
  NexusPath        nexus_path;
  NexusFileHandle *handle;
  NexusError      *error;
  byte            *buffer;
  uint_large       size;
  uint_large       total;
  uint_large       count;
  boolean          reached_eof;

  NEXUS_PROGRAM_PRECONDITION(path != NULL, "forma_interface_source_file_read: NULL path");
  NEXUS_PROGRAM_PRECONDITION(out_text != NULL, "forma_interface_source_file_read: NULL out_text");
  NEXUS_PROGRAM_PRECONDITION(out_size != NULL, "forma_interface_source_file_read: NULL out_size");

  *out_text  = NULL;
  *out_size  = 0U;
  handle     = NULL;
  nexus_path = nexus_filesystem_path_create(path);
  error      = nexus_filesystem_file_open(&nexus_path, NFM_READ_BINARY, &handle);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return fi_source_unreadable(path, NULL, error, "open");
  }

  error = nexus_filesystem_file_size_get(handle, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return fi_source_unreadable(path, handle, error, "measure");
  }

  *out_size = size;

  if (size > limit) {
    (void)nexus_filesystem_file_close(handle);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  buffer = (byte *)nexus_memory_allocate(size + 1U);
  total  = 0U;

  while (total < size) {
    reached_eof = FALSE;
    count       = 0U;
    error       = nexus_filesystem_file_read(handle, buffer + total, size - total, &count, &reached_eof);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      nexus_memory_deallocate(buffer);

      return fi_source_unreadable(path, handle, error, "read");
    }

    total += count;

    if (reached_eof || count == 0U) {
      break;
    }
  }

  if (total != size) {
    nexus_memory_deallocate(buffer);

    return fi_source_unreadable(path, handle, NULL, "read all of");
  }

  buffer[size] = 0U;
  (void)nexus_filesystem_file_close(handle);
  *out_text = buffer;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

uint32 *forma_interface_source_line_index_build(NexusDataArena *arena, const byte *text, uint_large size, uint32 *out_count) {
  uint32    *starts;
  uint_large i;
  uint32     lines;
  uint32     next;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL, "forma_interface_source_line_index_build: NULL arena");
  NEXUS_PROGRAM_PRECONDITION(text != NULL || size == 0U, "forma_interface_source_line_index_build: NULL text");
  NEXUS_PROGRAM_PRECONDITION(out_count != NULL, "forma_interface_source_line_index_build: NULL out_count");
  NEXUS_PROGRAM_PRECONDITION(size <= FORMA_INTERFACE_LIMIT_SOURCE_SIZE_MAXIMUM, "forma_interface_source_line_index_build: source over 32 bits");

  lines = 1U;

  for (i = 0U; i < size; i++) {
    if (text[i] == (byte)'\n') {
      lines += 1U;
    }
  }

  starts    = (uint32 *)nexus_data_arena_allocate(arena, (uint_large)lines * NEXUS_SIZEOF(uint32));
  starts[0] = 0U;
  next      = 1U;

  for (i = 0U; i < size; i++) {
    if (text[i] == (byte)'\n') {
      starts[next] = (uint32)(i + 1U);
      next += 1U;
    }
  }

  *out_count = lines;

  return starts;
}

void forma_interface_source_position_find(const uint32 *starts, uint32 count, uint_large offset, FormaInterfacePosition *out_position) {
  uint32 low;
  uint32 high;
  uint32 middle;

  NEXUS_PROGRAM_PRECONDITION(starts != NULL, "forma_interface_source_position_find: NULL starts");
  NEXUS_PROGRAM_PRECONDITION(count != 0U, "forma_interface_source_position_find: no lines");
  NEXUS_PROGRAM_PRECONDITION(out_position != NULL, "forma_interface_source_position_find: NULL out_position");

  /* The last line that starts at or before the offset: the invariant is starts[low] <= offset < starts[high]. */
  low  = 0U;
  high = count;

  while (high - low > 1U) {
    middle = low + ((high - low) / 2U);

    if ((uint_large)starts[middle] <= offset) {
      low = middle;
    } else {
      high = middle;
    }
  }

  out_position->byte_offset = offset;
  out_position->line        = low + 1U;
  out_position->column      = (uint32)(offset - (uint_large)starts[low]) + 1U;
}
