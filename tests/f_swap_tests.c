#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"

/*
Built only against the sources with byte swapping forced on: a value must reach the file in the
other order and still read back as it was written.
*/

static const byte f_test_written[4] = {0x11U, 0x22U, 0x33U, 0x44U};

/* How often the four bytes appear, in this order or reversed. */
static uint32 f_test_occurrences(const byte *image, uint_large size, boolean reversed) {
  uint32     count = 0U;
  uint_large at;
  uint32     i;

  for (at = 0U; at + 4U <= size; at++) {
    for (i = 0U; i < 4U && image[at + i] == f_test_written[reversed ? 3U - i : i]; i++) {
    }

    count += i == 4U ? 1U : 0U;
  }

  return count;
}

int main(void) {
  FTestRuntime          test = f_test_runtime_create();
  FormaTypeDefinitionID marked;
  FormaHandle          *handle;
  FormaField            number;
  byte                 *image;
  uint_large            size;
  NexusPath             path;
  uint32                index = 0U;
  uint32                value;
  boolean               little;

  /* Which of the two orders the other machine's is depends on this one's. */
  value  = 1U;
  little = (boolean)(*(const byte *)(const void *)&value == 1U);
  value  = little ? 0x44332211U : 0x11223344U;

  F_TEST_OK(forma_parser_declarations_register(test.runtime, "struct Marked { uint32_t number; };", NULL));
  marked = f_test_type(test.runtime, "Marked");
  number = f_test_field(test.runtime, marked, "number");
  handle = forma_handle_create(test.runtime);

  F_TEST_OK(forma_table_record_append(handle, marked, &index));
  *(uint32 *)(void *)((byte *)forma_table_record_edit(handle, marked, index) + number.offset) = value;

  F_TEST_OK(forma_handle_save_as(handle, f_test_path("marked.forma", &path)));
  F_TEST_REQUIRE(*(const uint32 *)(const void *)((const byte *)forma_table_record_get(handle, marked, index) + number.offset) == value);

  size  = forma_handle_image_size_get(handle);
  image = (byte *)nexus_memory_allocate(size);
  forma_handle_image_write(handle, image);
  forma_handle_destroy(handle);

  /* The value was 11 22 33 44 in memory on either kind of host, so the file holds 44 33 22 11. */
  F_TEST_REQUIRE(f_test_occurrences(image, size, TRUE) == 1U);
  F_TEST_REQUIRE(f_test_occurrences(image, size, FALSE) == 0U);
  nexus_memory_deallocate(image);

  F_TEST_OK(forma_handle_open(test.runtime, path.buffer, NULL, &handle));
  F_TEST_REQUIRE(*(const uint32 *)(const void *)((const byte *)forma_table_record_get(handle, marked, index) + number.offset) == value);
  forma_handle_destroy(handle);

  f_test_runtime_destroy(test);

  return f_test_failures == 0 ? 0 : 1;
}
