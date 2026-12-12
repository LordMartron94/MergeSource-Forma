#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

#define F_HANDLE_TEMPORARY_SUFFIX_SIZE 24U

/* A new document starts as its header page. */
static FormaHandle *f_handle_new(FormaRuntime *runtime) {
  FormaHandle *handle = forma_storage_handle_create(runtime);
  NexusError  *error;
  uint32       index;

  error = forma_storage_segment_add(handle, F_PAGE_SIZE, FSK_HEADER, &index);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  return handle;
}

static boolean f_handle_is_dirty(const FormaHandle *handle) {
  uint_large i;

  for (i = 0U; i < handle->dirty_words; i++) {
    if (handle->dirty[i] != 0U) {
      return TRUE;
    }
  }

  return FALSE;
}

/*
Binds a freshly read document to the client's types. When they store values identically the document
is used where it lies; otherwise it is converted into new storage, and *io_handle is replaced.
*/
static NexusError *f_handle_bind(FormaHandle **io_handle, FormaRuntime *runtime) {
  FormaHandle           *handle = *io_handle;
  const FormaRuntime    *file   = handle->runtime;
  FormaTypeDefinitionID *types;
  FormaHandle           *converted;
  FormaTable           **tables;
  NexusError            *error;
  FormaTypeDefinitionID  root_type = 0U;
  uint32                 capacity;
  uint32                 i;
  uint32                 j;
  boolean                matched = TRUE;

  types = (FormaTypeDefinitionID *)nexus_memory_allocate((handle->tables_capacity + 1U) * NEXUS_SIZEOF(*types));
  error = NEXUS_PROGRAM_ERROR_SUCCESS();

  for (i = 0U; i < handle->tables_capacity && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    if (handle->tables[i] == NULL) {
      continue;
    }

    error = forma_schema_types_adopt(runtime, file, (FormaTypeDefinitionID)i, &types[i]);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      break;
    }

    if (!forma_transform_types_match(file, (FormaTypeDefinitionID)i, runtime, types[i])) {
      matched = FALSE;
      continue;
    }

    types[i] = forma_runtime_type_get(runtime, types[i])->base;

    /* Two tables the client now sees as one type cannot stay where they are. */
    for (j = 0U; j < i; j++) {
      if (handle->tables[j] != NULL && types[j] == types[i]) {
        matched = FALSE;
      }
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && matched) {
    if (handle->has_root) {
      error     = forma_schema_types_adopt(runtime, file, handle->root_type, &root_type);
      root_type = error->code == GLOBAL_NEXUS_ERROR_SUCCESS ? forma_runtime_type_get(runtime, root_type)->base : root_type;
    }
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    nexus_memory_deallocate(types);

    return error;
  }

  if (matched) {
    capacity = 32U;

    for (i = 0U; i < handle->tables_capacity; i++) {
      while (handle->tables[i] != NULL && capacity <= types[i]) {
        capacity *= 2U;
      }
    }

    tables = (FormaTable **)nexus_memory_allocate(capacity * NEXUS_SIZEOF(*tables));
    nexus_memory_bytes_clear((void *)tables, capacity * NEXUS_SIZEOF(*tables));

    for (i = 0U; i < handle->tables_capacity; i++) {
      if (handle->tables[i] != NULL) {
        handle->tables[i]->type = types[i];
        tables[types[i]]        = handle->tables[i];
      }
    }

    if (handle->tables != NULL) {
      nexus_memory_deallocate((void *)handle->tables);
    }

    handle->tables          = tables;
    handle->tables_capacity = capacity;
    handle->root_type       = root_type;
    handle->runtime         = runtime;
    nexus_memory_deallocate(types);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  nexus_memory_deallocate(types);

  /* Conversion follows links and lists, so the source is checked first whatever was asked. */
  error = forma_verify_handle(handle);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  converted = f_handle_new(runtime);
  error     = forma_transform_document_copy(handle, converted, &converted->data_loss);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    forma_storage_handle_destroy(converted);

    return error;
  }

  converted->identifier = handle->identifier;
  converted->generation = handle->generation;
  *io_handle            = converted;
  forma_storage_handle_destroy(handle);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Turns mapped document bytes into a handle, which owns the mapping; on failure it is released. */
static NexusError *f_handle_load(FormaRuntime *runtime, byte *mapping, uint64 mapping_size, FormaVerificationLevel level, FormaHandle **out_handle) {
  FormaHeader   header;
  FormaRuntime *file;
  FormaHandle  *handle;
  NexusError   *error;

  error = forma_schema_header_read(mapping, mapping_size, &header);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS &&
      nexus_hash_xxh3_64(mapping + header.meta_offset, (uint_large)header.meta_size) != header.meta_checksum) {
    error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "the type and table list does not match its checksum");
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    (void)nexus_memory_unmap(mapping, (uint_large)mapping_size);

    return error;
  }

  file   = forma_runtime_registry_create();
  handle = forma_storage_handle_create(file);

  handle->mapping        = mapping;
  handle->mapping_size   = mapping_size;
  handle->identifier     = header.identifier;
  handle->generation     = header.generation;
  handle->committed_size = header.image_size;

  error = forma_schema_read(handle, &header, mapping + header.meta_offset);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    forma_verify_bytes_swap(handle, TRUE);
    handle->rewrite_on_commit = FALSE;
    error                     = f_handle_bind(&handle, runtime);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && level == FVL_FULL) {
    error = forma_verify_handle(handle);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    *out_handle = handle;
  } else {
    forma_storage_handle_destroy(handle);
  }

  forma_runtime_destroy(file);

  return error;
}

/* Writes the whole image beside path and renames it over, keeping the new file locked. */
static NexusError *f_handle_rewrite(FormaHandle *handle) {
  NexusFileHandle *file;
  NexusPath        temporary;
  NexusPath        journal;
  NexusError      *error;
  char             suffix[F_HANDLE_TEMPORARY_SUFFIX_SIZE];
  boolean          locked = FALSE;
  uint32           i;

  /* Named after the document, so two writers creating one path do not share a file. */
  (void)nexus_strings_string_format_with_truncation(suffix, NEXUS_SIZEOF(suffix), ".tmp-%016llx", (unsigned long long)handle->identifier);

  error = forma_journal_path_get(&handle->path, suffix, &temporary);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_file_open(&temporary, NFM_WRITE_BINARY_PLUS, &file);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_filesystem_file_lock(file, TRUE, &locked);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !locked) {
    error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_LOCKED, "another writer holds '%s'", temporary.buffer);
  }

  for (i = 0U; i < handle->segments_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    error = nexus_filesystem_file_write_at(file, handle->segments[i].memory, (uint_large)handle->segments[i].size,
                                           (uint_large)handle->segments[i].offset);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_file_sync(file);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_path_rename(&temporary, &handle->path);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    (void)nexus_filesystem_file_close(file);
    (void)nexus_filesystem_file_delete(&temporary);

    return error;
  }

  /* The replaced file stays locked, so a writer that opened it before the rename cannot take it over. */
  if (handle->file != NULL) {
    if (handle->replaced_file != NULL) {
      (void)nexus_filesystem_file_close(handle->replaced_file);
    }

    handle->replaced_file = handle->file;
  }

  handle->file = file;

  error = forma_journal_directory_sync(&handle->path);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = forma_journal_path_get(&handle->path, ".journal", &journal);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_file_delete(&journal);
  }

  return error;
}

static NexusError *f_handle_path_create(const char *path, NexusPath *out_path) {
  if (path[0] == '\0' || nexus_strings_string_length_get(path) > NEXUS_FILESYSTEM_MAX_PATH_LENGTH) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_NO_PATH, "the path is empty or too long");
  }

  *out_path = nexus_filesystem_path_create(path);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

FormaHandle *forma_handle_create(FormaRuntime *runtime) {
  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");

  return f_handle_new(runtime);
}

void forma_handle_destroy(FormaHandle *handle) {
  NexusFileHandle *replaced_file;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  replaced_file = handle->replaced_file;
  forma_storage_handle_destroy(handle);

  if (replaced_file != NULL) {
    (void)nexus_filesystem_file_close(replaced_file);
  }
}

NexusError *forma_handle_open(FormaRuntime *runtime, const char *path, const FormaOpenDescriptor *descriptor, FormaHandle **out_handle) {
  FormaOpenDescriptor defaults = {FOM_READ, FVL_FULL, FALSE};
  NexusFileHandle    *file;
  FormaHandle        *handle = NULL;
  NexusPath           document;
  NexusError         *error;
  void               *mapping;
  uint_large          size;
  uint_large          mapped_size;
  boolean             exists = FALSE;
  boolean             locked;
  boolean             applied;
  boolean             writable;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(path != NULL, "path must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_handle != NULL, "out_handle must not be NULL");

  *out_handle = NULL;
  descriptor  = descriptor == NULL ? &defaults : descriptor;
  writable    = (boolean)(descriptor->mode != FOM_READ);

  error = f_handle_path_create(path, &document);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_path_exists(&document, &exists, TRUE);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (!exists && descriptor->mode == FOM_CREATE) {
    handle           = f_handle_new(runtime);
    handle->path     = document;
    handle->has_path = TRUE;
    *out_handle      = handle;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = nexus_filesystem_file_open(&document, writable ? NFM_READ_BINARY_PLUS : NFM_READ_BINARY, &file);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_filesystem_file_lock(file, writable, &locked);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !locked) {
    error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_LOCKED, "'%s' is in use", path);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_file_size_get(file, &size);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && size == 0U && descriptor->mode == FOM_CREATE) {
    handle = f_handle_new(runtime);
  } else if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && size < F_PAGE_SIZE) {
    error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "'%s' is not a Forma document", path);
  } else if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_memory_map(file, size, NMP_READ_WRITE, NMS_PRIVATE, &mapping, &mapped_size);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = forma_journal_recover(&document, writable ? file : NULL, (byte *)mapping, mapped_size, &applied);

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        (void)nexus_memory_unmap(mapping, mapped_size);
      } else {
        error = f_handle_load(runtime, (byte *)mapping, mapped_size, descriptor->verification, &handle);
      }
    }
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    (void)nexus_filesystem_file_close(file);

    return error;
  }

  NEXUS_PROGRAM_POSTCONDITION(handle != NULL, "a loaded document has a handle");
  handle->file            = file;
  handle->path            = document;
  handle->has_path        = TRUE;
  handle->writable        = writable;
  handle->allow_data_loss = descriptor->allow_data_loss;
  *out_handle             = handle;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_handle_open_image(FormaRuntime *runtime, const byte *image, uint_large image_size, const FormaOpenDescriptor *descriptor,
                                    FormaHandle **out_handle) {
  FormaHandle *handle = NULL;
  NexusError  *error;
  void        *mapping;
  uint_large   mapped_size;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(image != NULL, "image must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_handle != NULL, "out_handle must not be NULL");

  *out_handle = NULL;

  if (image_size < F_PAGE_SIZE) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "not a Forma document");
  }

  error = nexus_memory_map(NULL, image_size, NMP_READ_WRITE, NMS_PRIVATE, &mapping, &mapped_size);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  nexus_memory_bytes_copy(image, mapping, image_size);

  error = f_handle_load(runtime, (byte *)mapping, mapped_size, descriptor == NULL ? FVL_FULL : descriptor->verification, &handle);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  NEXUS_PROGRAM_POSTCONDITION(handle != NULL, "a loaded document has a handle");
  handle->rewrite_on_commit = TRUE;
  handle->allow_data_loss   = descriptor == NULL ? FALSE : descriptor->allow_data_loss;
  *out_handle               = handle;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_handle_commit(FormaHandle *handle) {
  NexusError *error;
  uint_large  i;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  if (!handle->writable) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_READ_ONLY, "the document is open for reading");
  }

  if (!handle->has_path) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_NO_PATH, "the document has no file; use forma_handle_save_as");
  }

  if (handle->data_loss && !handle->allow_data_loss) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_DATA_LOSS, "converting '%s' dropped data; committing needs allow_data_loss",
                                       handle->path.buffer);
  }

  if (!handle->rewrite_on_commit && !f_handle_is_dirty(handle)) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  handle->generation++;

  error = forma_schema_seal(handle);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    handle->generation--;

    return error;
  }

  forma_verify_bytes_swap(handle, FALSE);
  error = handle->rewrite_on_commit ? f_handle_rewrite(handle) : forma_journal_commit(handle, handle->image_size);
  forma_verify_bytes_swap(handle, TRUE);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    /* A journal or a tail may be half written; writing the whole file anew is safe from any state. */
    handle->rewrite_on_commit = TRUE;

    return error;
  }

  for (i = 0U; i < handle->dirty_words; i++) {
    handle->dirty[i] = 0U;
  }

  handle->committed_size    = handle->image_size;
  handle->rewrite_on_commit = FALSE;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_handle_save_as(FormaHandle *handle, const char *path) {
  NexusFileHandle *target_file = NULL;
  FormaHandle     *copy;
  NexusPath        target;
  NexusError      *error;
  boolean          exists    = FALSE;
  boolean          locked    = FALSE;
  boolean          data_loss = FALSE;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(path != NULL, "path must not be NULL");

  error = f_handle_path_create(path, &target);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (handle->has_path && nexus_strings_string_equals(handle->path.buffer, target.buffer)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_LOCKED, "'%s' is this document's own file; use forma_handle_commit", path);
  }

  error = nexus_filesystem_path_exists(&target, &exists, TRUE);

  /* Held until the new file is in place, so an open writer is never replaced under its feet. */
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && exists) {
    error = nexus_filesystem_file_open(&target, NFM_READ_BINARY, &target_file);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = nexus_filesystem_file_lock(target_file, TRUE, &locked);

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !locked) {
        error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_LOCKED, "'%s' is in use", path);
      }
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    copy  = f_handle_new(handle->runtime);
    error = forma_transform_document_copy(handle, copy, &data_loss);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      copy->path     = target;
      copy->has_path = TRUE;
      error          = forma_handle_commit(copy);
    }

    forma_handle_destroy(copy);
  }

  if (target_file != NULL) {
    (void)nexus_filesystem_file_close(target_file);
  }

  return error;
}

uint_large forma_handle_image_size_get(FormaHandle *handle) {
  NexusError *error;

  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  error = forma_schema_seal(handle);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }

  return (uint_large)handle->image_size;
}

void forma_handle_image_write(FormaHandle *handle, byte *buffer) {
  uint32 i;

  NEXUS_PROGRAM_PRECONDITION(buffer != NULL, "buffer must not be NULL");

  (void)forma_handle_image_size_get(handle);
  forma_verify_bytes_swap(handle, FALSE);

  for (i = 0U; i < handle->segments_count; i++) {
    nexus_memory_bytes_copy(handle->segments[i].memory, buffer + handle->segments[i].offset, (uint_large)handle->segments[i].size);
  }

  forma_verify_bytes_swap(handle, TRUE);
}

boolean forma_handle_data_loss_get(const FormaHandle *handle) {
  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  return handle->data_loss;
}

NexusError *forma_handle_root_set(FormaHandle *handle, FormaTypeDefinitionID type, uint32 index) {
  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  if (!handle->writable) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_READ_ONLY, "the document is open for reading");
  }

  if (!forma_table_record_is_live(handle, type, index)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND, "there is no record %u to make the root", index);
  }

  handle->root_type  = forma_runtime_type_get(handle->runtime, type)->base;
  handle->root_index = index;
  handle->has_root   = TRUE;
  forma_storage_dirty_mark(handle, 0U, F_PAGE_SIZE);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

boolean forma_handle_root_get(const FormaHandle *handle, FormaTypeDefinitionID *out_type, uint32 *out_index) {
  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_type != NULL && out_index != NULL, "outputs must not be NULL");

  if (!handle->has_root || !forma_table_record_is_live(handle, handle->root_type, handle->root_index)) {
    return FALSE;
  }

  *out_type  = handle->root_type;
  *out_index = handle->root_index;

  return TRUE;
}
