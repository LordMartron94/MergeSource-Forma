#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

#define F_JOURNAL_VERSION      1U
#define F_JOURNAL_HEADER_SIZE  56U
#define F_JOURNAL_CHECKED      48U /* bytes the header checksum covers */
#define F_JOURNAL_ENTRY_HEADER 16U
#define F_JOURNAL_ENTRY_SIZE   (F_JOURNAL_ENTRY_HEADER + F_PAGE_SIZE)
#define F_JOURNAL_BATCH        64U
#define F_JOURNAL_PAGE_MIX     0x9E3779B97F4A7C15ULL

static const byte f_journal_magic[8] = {'F', 'J', 'R', 'N', 'L', '\r', '\n', 0x1AU};

/* Ties a page's checksum to its commit, so entries left by an earlier one never pass. */
static uint64 f_journal_checksum(const byte *page, uint64 generation, uint64 page_index) {
  return nexus_hash_xxh3_64_seeded(page, F_PAGE_SIZE, generation ^ (page_index * F_JOURNAL_PAGE_MIX));
}

static boolean f_journal_page_is_dirty(const FormaHandle *handle, uint64 page) {
  return (boolean)((handle->dirty[page / 64U] & ((uint64)1U << (page % 64U))) != 0U);
}

/* Writes the pages [first, last) of the image to the file, one call per segment run. */
static NexusError *f_journal_pages_write(const FormaHandle *handle, uint64 first, uint64 last) {
  uint64 offset = first * F_PAGE_SIZE;
  uint64 end    = last * F_PAGE_SIZE;
  uint32 i;

  for (i = 0U; i < handle->segments_count && offset < end; i++) {
    const FormaSegment *segment = handle->segments + i;
    uint64              stop    = segment->offset + segment->size;
    NexusError         *error;

    if (stop <= offset) {
      continue;
    }

    stop = stop > end ? end : stop;
    error =
        nexus_filesystem_file_write_at(handle->file, segment->memory + (offset - segment->offset), (uint_large)(stop - offset), (uint_large)offset);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    offset = stop;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Writes the runs of changed pages in [first, limit) into the file. */
static NexusError *f_journal_dirty_write(const FormaHandle *handle, uint64 first, uint64 limit) {
  uint64 page = first;

  while (page < limit) {
    NexusError *error;
    uint64      last;

    if (handle->dirty[page / 64U] == 0U) {
      page = (page / 64U + 1U) * 64U;
      continue;
    }

    if (!f_journal_page_is_dirty(handle, page)) {
      page++;
      continue;
    }

    for (last = page + 1U; last < limit && f_journal_page_is_dirty(handle, last); last++) {
    }

    error = f_journal_pages_write(handle, page, last);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    page = last;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Records the changed pages below limit and makes the record durable. */
static NexusError *f_journal_record(const FormaHandle *handle, NexusFileHandle *journal, uint64 limit, uint64 new_size) {
  byte        header[F_JOURNAL_HEADER_SIZE];
  byte       *batch;
  NexusError *error  = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint64      count  = 0U;
  uint64      offset = F_JOURNAL_HEADER_SIZE;
  uint64      page;
  uint32      filled = 0U;

  batch = (byte *)nexus_memory_allocate((uint_large)F_JOURNAL_BATCH * F_JOURNAL_ENTRY_SIZE);

  for (page = 0U; page < limit; page++) {
    byte       *entry = batch + ((uint_large)filled * F_JOURNAL_ENTRY_SIZE);
    const byte *memory;

    /* A large document is mostly unchanged, so whole clear words are stepped over. */
    if (page % 64U == 0U && handle->dirty[page / 64U] == 0U) {
      page += 63U;
      continue;
    }

    if (!f_journal_page_is_dirty(handle, page)) {
      continue;
    }

    memory = forma_storage_pointer_get(handle, page * F_PAGE_SIZE, F_PAGE_SIZE);

    nexus_bits_uint64_to_bytes_lsb(entry, page);
    nexus_bits_uint64_to_bytes_lsb(entry + 8, f_journal_checksum(memory, handle->generation, page));
    nexus_memory_bytes_copy(memory, entry + F_JOURNAL_ENTRY_HEADER, F_PAGE_SIZE);
    count++;

    if (++filled == F_JOURNAL_BATCH) {
      error = nexus_filesystem_file_write_at(journal, batch, (uint_large)filled * F_JOURNAL_ENTRY_SIZE, (uint_large)offset);
      offset += (uint64)filled * F_JOURNAL_ENTRY_SIZE;
      filled = 0U;

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        break;
      }
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && filled > 0U) {
    error = nexus_filesystem_file_write_at(journal, batch, (uint_large)filled * F_JOURNAL_ENTRY_SIZE, (uint_large)offset);
  }

  nexus_memory_deallocate(batch);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  nexus_memory_bytes_copy(f_journal_magic, header, 8U);
  nexus_bits_uint32_to_bytes_lsb(header + 8, F_JOURNAL_VERSION);
  nexus_bits_uint32_to_bytes_lsb(header + 12, F_PAGE_SIZE);
  nexus_bits_uint64_to_bytes_lsb(header + 16, handle->identifier);
  nexus_bits_uint64_to_bytes_lsb(header + 24, handle->generation);
  nexus_bits_uint64_to_bytes_lsb(header + 32, new_size);
  nexus_bits_uint64_to_bytes_lsb(header + 40, count);
  nexus_bits_uint64_to_bytes_lsb(header + F_JOURNAL_CHECKED, nexus_hash_xxh3_64(header, F_JOURNAL_CHECKED));

  error = nexus_filesystem_file_write_at(journal, header, F_JOURNAL_HEADER_SIZE, 0U);

  return error->code != GLOBAL_NEXUS_ERROR_SUCCESS ? error : nexus_filesystem_file_sync(journal);
}

NexusError *forma_journal_path_get(const NexusPath *path, const char *suffix, NexusPath *out_path) {
  uint_large length = nexus_strings_string_length_get(suffix);

  if (path->path_length + length > NEXUS_FILESYSTEM_MAX_PATH_LENGTH) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "the path '%s' is too long", path->buffer);
  }

  *out_path = *path;
  nexus_memory_bytes_copy(suffix, out_path->buffer + path->path_length, length + 1U);
  out_path->path_length += length;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_journal_directory_sync(const NexusPath *path) {
  NexusPath parent = nexus_filesystem_path_parent(path);

  /* A bare file name is its own parent. */
  if (nexus_strings_string_equals(parent.buffer, path->buffer)) {
    parent = nexus_filesystem_path_create(".");
  }

  return nexus_filesystem_directory_sync(&parent);
}

NexusError *forma_journal_commit(FormaHandle *handle, uint64 new_size) {
  NexusPath        path;
  NexusFileHandle *journal;
  NexusError      *error;
  NexusError      *close_error;
  uint64           committed_pages = handle->committed_size / F_PAGE_SIZE;
  boolean          existed         = FALSE;

  /*
  Pages past the committed end are invisible until the header says otherwise, so they go straight in.
  Whatever a failed commit left there is cut off first: the new end is then a hole, which reads as
  zeros and takes no space, and only changed pages need writing into it.
  */
  if (new_size > handle->committed_size) {
    error = nexus_filesystem_file_resize(handle->file, (uint_large)handle->committed_size);
    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = nexus_filesystem_file_resize(handle->file, (uint_large)new_size);
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = f_journal_dirty_write(handle, committed_pages, new_size / F_PAGE_SIZE);
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = nexus_filesystem_file_sync(handle->file);
    }

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }
  }

  error = forma_journal_path_get(&handle->path, ".journal", &path);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_path_exists(&path, &existed, TRUE);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_file_open(&path, NFM_WRITE_BINARY, &journal);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error       = f_journal_record(handle, journal, committed_pages, new_size);
  close_error = nexus_filesystem_file_close(journal);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = close_error;
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !existed) {
    error = forma_journal_directory_sync(&path);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  /* The commit is durable from here: applying it can be repeated by recovery. */
  error = f_journal_dirty_write(handle, 0U, committed_pages);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_file_sync(handle->file);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  /* Emptied to save space; a stale journal would be harmless, so this need not be durable. */
  if (nexus_filesystem_file_open(&path, NFM_WRITE_BINARY, &journal)->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    (void)nexus_filesystem_file_close(journal);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* TRUE when the journal is whole and belongs to the document in the mapping. */
static boolean f_journal_is_valid(const byte *journal, uint64 journal_size, const byte *document, uint64 document_size) {
  FormaHeader header;
  uint64      generation;
  uint64      count;
  uint64      new_size;
  uint64      i;

  if (journal_size < F_JOURNAL_HEADER_SIZE || !nexus_memory_bytes_equal(journal, f_journal_magic, 8U) ||
      nexus_bits_uint32_from_bytes_lsb(journal + 8) != F_JOURNAL_VERSION || nexus_bits_uint32_from_bytes_lsb(journal + 12) != F_PAGE_SIZE ||
      nexus_bits_uint64_from_bytes_lsb(journal + F_JOURNAL_CHECKED) != nexus_hash_xxh3_64(journal, F_JOURNAL_CHECKED)) {
    return FALSE;
  }

  generation = nexus_bits_uint64_from_bytes_lsb(journal + 24);
  new_size   = nexus_bits_uint64_from_bytes_lsb(journal + 32);
  count      = nexus_bits_uint64_from_bytes_lsb(journal + 40);

  if (new_size > document_size || count > (journal_size - F_JOURNAL_HEADER_SIZE) / F_JOURNAL_ENTRY_SIZE) {
    return FALSE;
  }

  /* A readable header must be of this document and at this commit or the one before; a torn one is what the journal repairs. */
  if (forma_schema_header_read(document, document_size, &header)->code == GLOBAL_NEXUS_ERROR_SUCCESS &&
      (header.identifier != nexus_bits_uint64_from_bytes_lsb(journal + 16) ||
       (header.generation != generation && header.generation + 1U != generation))) {
    return FALSE;
  }

  for (i = 0U; i < count; i++) {
    const byte *entry = journal + F_JOURNAL_HEADER_SIZE + (i * F_JOURNAL_ENTRY_SIZE);
    uint64      page  = nexus_bits_uint64_from_bytes_lsb(entry);

    if (page >= new_size / F_PAGE_SIZE ||
        nexus_bits_uint64_from_bytes_lsb(entry + 8) != f_journal_checksum(entry + F_JOURNAL_ENTRY_HEADER, generation, page)) {
      return FALSE;
    }
  }

  return TRUE;
}

NexusError *forma_journal_recover(const NexusPath *path, NexusFileHandle *file, byte *mapping, uint64 mapping_size, boolean *out_applied) {
  NexusPath        journal_path;
  NexusFileHandle *journal;
  NexusError      *error;
  void            *journal_memory;
  uint_large       journal_size;
  uint_large       mapped_size;
  boolean          exists = FALSE;
  uint64           count;
  uint64           i;

  *out_applied = FALSE;

  error = forma_journal_path_get(path, ".journal", &journal_path);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_path_exists(&journal_path, &exists, TRUE);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || !exists) {
    return error;
  }

  error = nexus_filesystem_file_open(&journal_path, NFM_READ_BINARY, &journal);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_filesystem_file_size_get(journal, &journal_size);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || journal_size < F_JOURNAL_HEADER_SIZE) {
    (void)nexus_filesystem_file_close(journal);

    return error;
  }

  error = nexus_memory_map(journal, journal_size, NMP_READ, NMS_PRIVATE, &journal_memory, &mapped_size);
  (void)nexus_filesystem_file_close(journal);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (f_journal_is_valid((const byte *)journal_memory, journal_size, mapping, mapping_size)) {
    const byte *bytes = (const byte *)journal_memory;

    count = nexus_bits_uint64_from_bytes_lsb(bytes + 40);

    for (i = 0U; i < count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
      const byte *entry = bytes + F_JOURNAL_HEADER_SIZE + (i * F_JOURNAL_ENTRY_SIZE);
      uint64      page  = nexus_bits_uint64_from_bytes_lsb(entry);

      /* A writer repairs the file as well as its view of it; a reader only the view. */
      nexus_memory_bytes_copy(entry + F_JOURNAL_ENTRY_HEADER, mapping + (page * F_PAGE_SIZE), F_PAGE_SIZE);

      if (file != NULL) {
        error = nexus_filesystem_file_write_at(file, entry + F_JOURNAL_ENTRY_HEADER, F_PAGE_SIZE, (uint_large)(page * F_PAGE_SIZE));
      }
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && file != NULL) {
      error = nexus_filesystem_file_sync(file);

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS &&
          nexus_filesystem_file_open(&journal_path, NFM_WRITE_BINARY, &journal)->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        (void)nexus_filesystem_file_close(journal);
      }
    }

    *out_applied = (boolean)(error->code == GLOBAL_NEXUS_ERROR_SUCCESS);
  }

  (void)nexus_memory_unmap(journal_memory, mapped_size);

  return error;
}
