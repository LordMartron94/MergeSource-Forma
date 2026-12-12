#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"

/*
Stops a commit part way by building the files it would have left: the journal format below is the
one forma_handle_commit writes.
*/

#define F_TEST_PAGE    4096U
#define F_TEST_HEADER  56U
#define F_TEST_ENTRY   (16U + F_TEST_PAGE)
#define F_TEST_RECORDS 2000U

static void f_test_file_read(const char *name, char **out_bytes, uint_large *out_size) {
  NexusPath path = nexus_filesystem_path_create(name);

  F_TEST_OK(nexus_filesystem_text_read_allocated(&path, out_bytes, out_size));
}

static void f_test_file_write(const char *name, const void *bytes, uint_large size) {
  NexusPath path = nexus_filesystem_path_create(name);

  F_TEST_OK(nexus_filesystem_text_write(&path, (const char *)bytes, size));
}

/* The journal that turns before into after, as far as before's own pages reach. */
static byte *f_test_journal_make(const byte *before, uint_large before_size, const byte *after, uint_large after_size, uint_large *out_size) {
  uint_large pages      = before_size / F_TEST_PAGE;
  byte      *journal    = (byte *)nexus_memory_allocate(F_TEST_HEADER + (pages * F_TEST_ENTRY));
  uint64     generation = nexus_bits_uint64_from_bytes_lsb(after + 24);
  uint64     count      = 0U;
  uint_large page;

  for (page = 0U; page < pages; page++) {
    byte *entry = journal + F_TEST_HEADER + (count * F_TEST_ENTRY);

    if (nexus_memory_bytes_equal(before + (page * F_TEST_PAGE), after + (page * F_TEST_PAGE), F_TEST_PAGE)) {
      continue;
    }

    nexus_bits_uint64_to_bytes_lsb(entry, page);
    nexus_bits_uint64_to_bytes_lsb(entry + 8,
                                   nexus_hash_xxh3_64_seeded(after + (page * F_TEST_PAGE), F_TEST_PAGE, generation ^ (page * 0x9E3779B97F4A7C15ULL)));
    nexus_memory_bytes_copy(after + (page * F_TEST_PAGE), entry + 16, F_TEST_PAGE);
    count++;
  }

  nexus_memory_bytes_copy("FJRNL\r\n\x1a", journal, 8U);
  nexus_bits_uint32_to_bytes_lsb(journal + 8, 1U);
  nexus_bits_uint32_to_bytes_lsb(journal + 12, F_TEST_PAGE);
  nexus_bits_uint64_to_bytes_lsb(journal + 16, nexus_bits_uint64_from_bytes_lsb(after + 16));
  nexus_bits_uint64_to_bytes_lsb(journal + 24, generation);
  nexus_bits_uint64_to_bytes_lsb(journal + 32, after_size);
  nexus_bits_uint64_to_bytes_lsb(journal + 40, count);
  nexus_bits_uint64_to_bytes_lsb(journal + 48, nexus_hash_xxh3_64(journal, 48U));

  F_TEST_REQUIRE(count > 2U);
  *out_size = F_TEST_HEADER + ((uint_large)count * F_TEST_ENTRY);

  return journal;
}

/* Every record holds the same value: the commit's state, never a mix. */
static uint32 f_test_state_get(FormaRuntime *runtime, const char *file, const FormaOpenDescriptor *descriptor, FormaTypeDefinitionID row) {
  FormaHandle *handle;
  FormaField   field = f_test_field(runtime, row, "state");
  uint32       state;
  uint32       i;

  F_TEST_OK(forma_handle_open(runtime, file, descriptor, &handle));
  if (handle == NULL) {
    return 0U;
  }

  F_TEST_REQUIRE(forma_table_record_count_get(handle, row) == F_TEST_RECORDS);
  state = (uint32)forma_field_number_get(forma_table_record_get(handle, row, 0U), field);

  for (i = 1U; i < F_TEST_RECORDS; i++) {
    F_TEST_REQUIRE((uint32)forma_field_number_get(forma_table_record_get(handle, row, i), field) == state);
  }

  forma_handle_destroy(handle);

  return state;
}

int main(void) {
  FTestRuntime          test  = f_test_runtime_create();
  FormaOpenDescriptor   write = {FOM_WRITE, FVL_FULL, FALSE};
  NexusPath             path;
  NexusPath             journal_path;
  const char           *file = f_test_path("journal.forma", &path);
  FormaTypeDefinitionID row;
  FormaHandle          *handle;
  FormaField            field;
  char                 *before;
  char                 *after;
  byte                 *journal;
  byte                 *torn;
  uint_large            before_size;
  uint_large            after_size;
  uint_large            journal_size;
  uint32                index;
  uint32                i;

  F_TEST_OK(forma_parser_declarations_register(test.runtime, "struct Row { uint32_t state; uint32_t fill[15]; };"));
  row   = f_test_type(test.runtime, "Row");
  field = f_test_field(test.runtime, row, "state");

  journal_path = path;
  nexus_memory_bytes_copy(".journal", journal_path.buffer + journal_path.path_length, 9U);
  journal_path.path_length += 8U;

  handle = forma_handle_create(test.runtime);
  for (i = 0U; i < F_TEST_RECORDS; i++) {
    F_TEST_OK(forma_table_record_append(handle, row, &index));
    forma_field_number_set(forma_table_record_edit(handle, row, index), field, 1.0);
  }

  F_TEST_OK(forma_handle_save_as(handle, file));
  forma_handle_destroy(handle);
  f_test_file_read(file, &before, &before_size);

  F_TEST_OK(forma_handle_open(test.runtime, file, &write, &handle));
  for (i = 0U; i < F_TEST_RECORDS; i++) {
    forma_field_number_set(forma_table_record_edit(handle, row, i), field, 2.0);
  }

  F_TEST_OK(forma_handle_commit(handle));
  forma_handle_destroy(handle);
  f_test_file_read(file, &after, &after_size);
  F_TEST_REQUIRE(after_size >= before_size);

  journal = f_test_journal_make((const byte *)before, before_size, (const byte *)after, after_size, &journal_size);

  /* The crash came after the journal and before anything was applied. */
  torn = (byte *)nexus_memory_allocate(after_size);
  nexus_memory_bytes_copy(after, torn, after_size);
  nexus_memory_bytes_copy(before, torn, before_size);
  f_test_file_write(file, torn, after_size);
  f_test_file_write(journal_path.buffer, journal, journal_size);

  /* A reader sees the finished commit and leaves the files alone. */
  F_TEST_REQUIRE(f_test_state_get(test.runtime, file, NULL, row) == 2U);
  F_TEST_REQUIRE(f_test_state_get(test.runtime, file, NULL, row) == 2U);

  /* A writer finishes it. */
  F_TEST_REQUIRE(f_test_state_get(test.runtime, file, &write, row) == 2U);
  F_TEST_OK(nexus_filesystem_file_delete(&journal_path));
  F_TEST_REQUIRE(f_test_state_get(test.runtime, file, NULL, row) == 2U);

  /* The crash came while pages were being applied: the header page is half written. */
  nexus_memory_bytes_copy(before, torn, before_size);
  nexus_memory_bytes_copy(after, torn, 20U);
  nexus_memory_bytes_copy(after + F_TEST_PAGE, torn + F_TEST_PAGE, (uint_large)3U * F_TEST_PAGE);
  f_test_file_write(file, torn, after_size);
  f_test_file_write(journal_path.buffer, journal, journal_size);
  F_TEST_REQUIRE(f_test_state_get(test.runtime, file, &write, row) == 2U);

  /* The journal itself was not finished: the previous commit stands. */
  nexus_memory_bytes_copy(before, torn, before_size);
  f_test_file_write(file, torn, after_size);
  journal[journal_size - 100U] ^= 1U;
  f_test_file_write(journal_path.buffer, journal, journal_size);
  F_TEST_REQUIRE(f_test_state_get(test.runtime, file, NULL, row) == 1U);
  journal[journal_size - 100U] ^= 1U;
  f_test_file_write(journal_path.buffer, journal, journal_size - F_TEST_ENTRY);
  F_TEST_REQUIRE(f_test_state_get(test.runtime, file, &write, row) == 1U);

  /* A journal for another document is not applied. */
  nexus_bits_uint64_to_bytes_lsb(journal + 16, nexus_bits_uint64_from_bytes_lsb(journal + 16) ^ 1U);
  nexus_bits_uint64_to_bytes_lsb(journal + 48, nexus_hash_xxh3_64(journal, 48U));
  f_test_file_write(journal_path.buffer, journal, journal_size);
  F_TEST_REQUIRE(f_test_state_get(test.runtime, file, NULL, row) == 1U);
  F_TEST_OK(nexus_filesystem_file_delete(&journal_path));

  nexus_memory_deallocate(torn);
  nexus_memory_deallocate(journal);
  nexus_memory_deallocate(before);
  nexus_memory_deallocate(after);
  f_test_runtime_destroy(test);

  return f_test_failures == 0 ? 0 : 1;
}
