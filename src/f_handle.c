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

/* Converts a whole document at once, into new storage, and puts that in *io_handle's place. */
static NexusError *f_handle_document_convert(FormaHandle **io_handle, FormaRuntime *runtime) {
  FormaHandle *handle = *io_handle;
  FormaHandle *converted;
  NexusError  *error;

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

/* Gives the handle what converting a table on first use needs. It takes the document's registry. */
static NexusError *f_handle_conversion_prepare(FormaHandle *handle, FormaRuntime *file, const FormaRuntime *runtime, FormaTable **stored) {
  char        name[F_NAME_SIZE_MAX + 32U];
  NexusError *error;
  uint32      i;

  error = nexus_threads_mutex_create(&handle->conversion_lock);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  handle->stored_runtime = file;
  handle->stored_tables  = stored;
  handle->stored_adopted = (FormaTypeDefinitionID *)nexus_memory_allocate(file->types_count * NEXUS_SIZEOF(*handle->stored_adopted));

  for (i = 0U; i < file->types_count; i++) {
    FormaTypeDefinitionID found;

    forma_schema_name_get(file, (FormaTypeDefinitionID)i, name);
    handle->stored_adopted[i] = forma_runtime_type_definition_id_find(runtime, name, &found)
                                    ? forma_runtime_type_get(runtime, found)->base
                                    : (FormaTypeDefinitionID)FORMA_TYPE_DEFINITIONS_REGISTERED_MAX;
  }

  /* Readers search the segment list while another converts, so it must not move from here on. */
  forma_storage_segments_hold(handle);

  return error;
}

/*
Binds a freshly read document to the client's types. A table whose type stores values identically is
used where it lies; any other stays as the document has it until it is first used. Only a document
whose tables no longer map one to one onto the program's types is converted whole, replacing
*io_handle. None of this reads a record.
*/
static NexusError *f_handle_bind(FormaHandle **io_handle, FormaRuntime *runtime) {
  FormaHandle           *handle = *io_handle;
  FormaRuntime          *file   = handle->runtime;
  FormaTypeDefinitionID *types;
  FormaTable           **tables;
  FormaTable           **stored;
  boolean               *matched;
  NexusError            *error     = NEXUS_PROGRAM_ERROR_SUCCESS();
  FormaTypeDefinitionID  root_type = 0U;
  uint32                 count     = handle->tables_capacity;
  uint32                 capacity  = 32U;
  uint32                 i;
  uint32                 j;
  boolean                whole = FALSE;
  boolean                stale = FALSE;

  types   = (FormaTypeDefinitionID *)nexus_memory_allocate((count + 1U) * NEXUS_SIZEOF(*types));
  matched = (boolean *)nexus_memory_allocate((count + 1U) * NEXUS_SIZEOF(*matched));

  for (i = 0U; i < count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    const FormaRuntimeTypeDefinition *definition;

    if (handle->tables[i] == NULL) {
      continue;
    }

    error = forma_schema_types_adopt(runtime, file, (FormaTypeDefinitionID)i, &types[i]);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      break;
    }

    matched[i] = forma_transform_types_match(file, (FormaTypeDefinitionID)i, runtime, types[i]);
    stale      = (boolean)(stale || !matched[i]);
    types[i]   = forma_runtime_type_get(runtime, types[i])->base;
    definition = forma_runtime_type_get(runtime, types[i]);
    whole      = (boolean)(whole || definition->definition_kind != FTDK_STRUCT || definition->size == 0U);

    /* Two tables the client now sees as one type cannot stay where they are. */
    for (j = 0U; j < i; j++) {
      whole = (boolean)(whole || (handle->tables[j] != NULL && types[j] == types[i]));
    }

    while (capacity <= types[i]) {
      capacity *= 2U;
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !whole && handle->has_root) {
    error = forma_schema_types_adopt(runtime, file, handle->root_type, &root_type);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      root_type = forma_runtime_type_get(runtime, root_type)->base;
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && whole) {
    error = f_handle_document_convert(io_handle, runtime);
  } else if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    tables = (FormaTable **)nexus_memory_allocate(capacity * NEXUS_SIZEOF(*tables));
    stored = (FormaTable **)nexus_memory_allocate(capacity * NEXUS_SIZEOF(*stored));
    nexus_memory_bytes_clear((void *)tables, capacity * NEXUS_SIZEOF(*tables));
    nexus_memory_bytes_clear((void *)stored, capacity * NEXUS_SIZEOF(*stored));

    for (i = 0U; i < count; i++) {
      FormaTable *table = handle->tables[i];

      if (table != NULL) {
        table->type = types[i];

        if (matched[i]) {
          tables[types[i]] = table;
        } else {
          stored[types[i]] = table;
        }
      }
    }

    if (handle->tables != NULL) {
      nexus_memory_deallocate((void *)handle->tables);
    }

    handle->tables          = tables;
    handle->tables_capacity = capacity;
    handle->root_type       = root_type;
    handle->runtime         = runtime;

    if (stale) {
      error = f_handle_conversion_prepare(handle, file, runtime, stored);
    }

    if (!stale || error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      for (i = 0U; i < capacity; i++) {
        if (stored[i] != NULL) {
          nexus_memory_deallocate(stored[i]);
        }
      }

      nexus_memory_deallocate((void *)stored);
    }
  }

  nexus_memory_deallocate(types);
  nexus_memory_deallocate(matched);

  return error;
}

/* Turns mapped document bytes into a handle, which owns the mapping; on failure it is released. */
static NexusError *f_handle_load(FormaRuntime *runtime, byte *mapping, uint64 mapping_size, FormaVerificationLevel level, FormaHandle **out_handle) {
  FormaHeader   header;
  FormaRuntime *file;
  FormaHandle  *handle;
  NexusError   *error;
  boolean       owns_file;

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

  /* A handle with tables still to convert holds the document's types, and releases them itself. */
  owns_file = (boolean)(handle->stored_runtime != file);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    *out_handle = handle;
  } else {
    forma_storage_handle_destroy(handle);
  }

  if (owns_file) {
    forma_runtime_destroy(file);
  }

  return error;
}

/*
Writes the whole image beside path, with header as its first page, and renames it over. The new file
comes back open and locked.
*/
static NexusError *f_handle_file_write(const FormaHandle *handle, const NexusPath *path, uint64 identifier, const byte *header,
                                       NexusFileHandle **out_file) {
  NexusFileHandle *file;
  NexusPath        temporary;
  NexusError      *error;
  char             suffix[F_HANDLE_TEMPORARY_SUFFIX_SIZE];
  boolean          locked = FALSE;
  uint32           i;

  /* Named after the document, so two writers creating one path do not share a file. */
  (void)nexus_strings_string_format_with_truncation(suffix, NEXUS_SIZEOF(suffix), ".tmp-%016llx", (unsigned long long)identifier);

  error = forma_journal_path_get(path, suffix, &temporary);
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
    error = nexus_filesystem_file_write_at(file, i == 0U ? header : handle->segments[i].memory, (uint_large)handle->segments[i].size,
                                           (uint_large)handle->segments[i].offset);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_file_sync(file);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_path_rename(&temporary, path);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    (void)nexus_filesystem_file_close(file);
    (void)nexus_filesystem_file_delete(&temporary);

    return error;
  }

  *out_file = file;

  return error;
}

/* Makes a renamed file durable and removes a journal that belonged to the one it replaced. */
static NexusError *f_handle_rename_settle(const NexusPath *path) {
  NexusPath   journal;
  NexusError *error = forma_journal_directory_sync(path);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = forma_journal_path_get(path, ".journal", &journal);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_file_delete(&journal);
  }

  return error;
}

/* Writes the whole image over the document's file, keeping the new file locked. */
static NexusError *f_handle_rewrite(FormaHandle *handle) {
  NexusFileHandle *file = NULL;
  NexusError      *error;

  error = f_handle_file_write(handle, &handle->path, handle->identifier, handle->segments[0].memory, &file);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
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

  return f_handle_rename_settle(&handle->path);
}

/* TRUE when the image as it stands wastes no room on anything removed or released. */
static boolean f_handle_is_compact(const FormaHandle *handle) {
  uint32 i;

  for (i = 0U; i < handle->segments_count; i++) {
    if (handle->segments[i].kind == FSK_FREE) {
      return FALSE;
    }
  }

  for (i = 0U; i < F_HEAP_CLASSES; i++) {
    if (handle->heap_free[i] != 0U) {
      return FALSE;
    }
  }

  for (i = 0U; i < handle->tables_capacity; i++) {
    const FormaTable *table = handle->tables[i];

    if (table == NULL && handle->stored_tables != NULL) {
      table = handle->stored_tables[i];
    }

    if (table != NULL && table->record_count != table->slot_count) {
      return FALSE;
    }
  }

  return TRUE;
}

/* Saves the image as it stands to another path, as a document of its own. */
static NexusError *f_handle_image_save(FormaHandle *handle, const NexusPath *path) {
  NexusFileHandle *file;
  NexusError      *error;
  byte             header[F_PAGE_SIZE];
  uint64           identifier;

  error = nexus_entropy_system_fill((byte *)&identifier, NEXUS_SIZEOF(identifier));
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = forma_schema_seal(handle);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  /* A journal of the document this came from must never be applied to the new file. */
  nexus_memory_bytes_copy(handle->segments[0].memory, header, F_PAGE_SIZE);
  forma_schema_header_identify(header, identifier);

  forma_verify_bytes_swap(handle, FALSE);
  error = f_handle_file_write(handle, path, identifier, header, &file);
  forma_verify_bytes_swap(handle, TRUE);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = f_handle_rename_settle(path);
  (void)nexus_filesystem_file_close(file);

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
  FormaOpenDescriptor defaults = {FOM_READ, FVL_STRUCTURE, FALSE};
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
    /* Private, so edits stay in memory until committed; unreserved, as a document may exceed it. */
    error = nexus_memory_map(file, size, NMP_READ_WRITE, NMS_PRIVATE_UNRESERVED, &mapping, &mapped_size);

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

  error = nexus_memory_map(NULL, image_size, NMP_READ_WRITE, NMS_PRIVATE_UNRESERVED, &mapping, &mapped_size);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  nexus_memory_bytes_copy(image, mapping, image_size);

  error = f_handle_load(runtime, (byte *)mapping, mapped_size, descriptor == NULL ? FVL_STRUCTURE : descriptor->verification, &handle);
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

  /* Only set words are written, so a large map stays as empty as it was. */
  for (i = 0U; i < handle->dirty_words; i++) {
    if (handle->dirty[i] != 0U) {
      handle->dirty[i] = 0U;
    }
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

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && f_handle_is_compact(handle)) {
    error = f_handle_image_save(handle, &target);
  } else if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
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

NexusError *forma_handle_root_set(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index) {
  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");

  if (!handle->writable) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_READ_ONLY, "the document is open for reading");
  }

  if (!forma_table_record_is_live(handle, type, index)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND, "there is no record %llu to make the root", (unsigned long long)index);
  }

  handle->root_type  = forma_runtime_type_get(handle->runtime, type)->base;
  handle->root_index = index;
  handle->has_root   = TRUE;
  forma_storage_dirty_mark(handle, 0U, F_PAGE_SIZE);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

boolean forma_handle_root_get(const FormaHandle *handle, FormaTypeDefinitionID *out_type, FormaRecordIndex *out_index) {
  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_type != NULL && out_index != NULL, "outputs must not be NULL");

  if (!handle->has_root || !forma_table_record_is_live(handle, handle->root_type, handle->root_index)) {
    return FALSE;
  }

  *out_type  = handle->root_type;
  *out_index = handle->root_index;

  return TRUE;
}
