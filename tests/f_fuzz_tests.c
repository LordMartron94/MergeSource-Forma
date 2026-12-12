#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"
#include "./f_world.h"

/*
Opens damaged documents. Every one must be refused or yield a document that can be read and
changed without fault. Checksums are repaired after the damage, so it reaches the parsers.
*/

#define F_TEST_PAGE       4096U
#define F_TEST_ITERATIONS 20000U

static uint64 f_test_seed = 0x5EED0F0A2D15C0DEULL;

static uint32 f_test_random(uint32 below) {
  return (uint32)(nexus_random_splitmix64_next(&f_test_seed) % below);
}

static void f_test_checksums_repair(byte *image, uint_large size) {
  uint64 meta_offset = nexus_bits_uint64_from_bytes_lsb(image + 40);
  uint64 meta_size   = nexus_bits_uint64_from_bytes_lsb(image + 48);

  if (meta_offset <= size && meta_size <= size - meta_offset) {
    nexus_bits_uint64_to_bytes_lsb(image + 56, nexus_hash_xxh3_64(image + meta_offset, (uint_large)meta_size));
  }

  nexus_bits_uint64_to_bytes_lsb(image + 64, nexus_hash_xxh3_64(image, 64U));
}

static void f_test_damage(byte *image, uint_large size) {
  uint64 meta_offset = nexus_bits_uint64_from_bytes_lsb(image + 40);
  uint64 meta_size   = nexus_bits_uint64_from_bytes_lsb(image + 48);
  uint32 region      = f_test_random(10U);
  uint32 changes     = 1U + f_test_random(4U);
  uint32 i;

  for (i = 0U; i < changes; i++) {
    uint_large at;
    uint32     kind = f_test_random(6U);

    if (region < 4U) {
      at = (uint_large)(meta_offset + f_test_random((uint32)meta_size));
    } else if (region == 4U) {
      at = 16U + f_test_random(48U);
    } else {
      at = F_TEST_PAGE + f_test_random((uint32)(size - F_TEST_PAGE));

      /* Most of an image is unused: aim at bytes that hold something. */
      while (image[at] == 0U && f_test_random(20U) != 0U) {
        at = F_TEST_PAGE + f_test_random((uint32)(size - F_TEST_PAGE));
      }
    }

    if (kind == 0U) {
      image[at] ^= (byte)(1U << f_test_random(8U));
    } else if (kind == 1U) {
      image[at] = 0xFFU;
    } else if (kind == 2U) {
      image[at] = 0U;
    } else if (kind == 3U) {
      image[at] = (byte)f_test_random(256U);
    } else if (kind == 4U) {
      image[at] = (byte)(image[at] + 1U);
    } else if (at + 4U <= size) {
      /* A whole word taken from elsewhere: a valid-looking offset, count or index. */
      uint_large from = F_TEST_PAGE + f_test_random((uint32)(size - F_TEST_PAGE - 4U));

      nexus_memory_bytes_move(image + from, image + at, 4U);
    }
  }

  f_test_checksums_repair(image, size);
}

/* Changes a document the way a program would, which exercises the allocator it brought with it. */
static void f_test_use(FormaHandle *handle, const FTestWorld *world) {
  uint32 slots = forma_table_slot_count_get(handle, world->agent);
  uint32 i;

  for (i = 0U; i < slots && i < 8U; i++) {
    byte *agent = (byte *)forma_table_record_edit(handle, world->agent, i);
    void *element;

    if (agent == NULL) {
      continue;
    }

    (void)forma_string_set(handle, F_TEST_TEXT(agent, world->name), "a replacement name that needs a block of its own");

    if (F_TEST_LIST(agent, world->items)->count < 100U &&
        forma_list_append(handle, world->items_list, F_TEST_LIST(agent, world->items), &element)->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      (void)forma_string_set(handle, F_TEST_TEXT(element, world->item_name), "new");
    }

    if (i % 3U == 0U) {
      (void)forma_table_record_remove(handle, world->agent, i);
    }
  }

  for (i = 0U; i < 6U; i++) {
    uint32 index = 0U;

    if (forma_table_record_append(handle, world->agent, &index)->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      byte *agent = (byte *)forma_table_record_edit(handle, world->agent, index);

      if (agent != NULL) {
        (void)forma_string_set(handle, F_TEST_TEXT(agent, world->name), "appended");
      }
    }
  }
}

int main(void) {
  FTestRuntime test  = f_test_runtime_create();
  FTestWorld   world = f_test_world_register(test.runtime);
  FormaHandle *handle;
  uint_large   size;
  byte        *image;
  byte        *damaged;
  uint32       accepted = 0U;
  uint16       types;
  uint32       i;

  handle = forma_handle_create(test.runtime);
  f_test_world_fill(handle, &world, 60U);
  F_TEST_OK(forma_table_record_remove(handle, world.agent, 9U));
  F_TEST_OK(forma_table_record_remove(handle, world.agent, 14U));
  F_TEST_OK(forma_handle_root_set(handle, world.agent, 1U));
  size  = forma_handle_image_size_get(handle);
  image = (byte *)nexus_memory_allocate(size);
  forma_handle_image_write(handle, image);
  forma_handle_destroy(handle);
  damaged = (byte *)nexus_memory_allocate(size);
  types   = forma_runtime_type_definition_count_get(test.runtime);

  for (i = 0U; i < F_TEST_ITERATIONS; i++) {
    FormaHandle *opened = NULL;

    /* Refused documents leave their errors pooled. */
    nexus_program_errors_pool_reset();

    /* A document may name types of its own, which opening registers. */
    if (forma_runtime_type_definition_count_get(test.runtime) != types) {
      f_test_runtime_destroy(test);
      test  = f_test_runtime_create();
      world = f_test_world_register(test.runtime);
    }

    nexus_memory_bytes_copy(image, damaged, size);
    f_test_damage(damaged, size);

    if (forma_handle_open_image(test.runtime, damaged, size, NULL, &opened)->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      F_TEST_REQUIRE(opened == NULL);
      continue;
    }

    accepted++;

    {
      NexusStringBuilder builder = nexus_strings_string_builder_create_growable(4096U);
      NexusError        *error   = forma_format_write(opened, &builder);

      /* A damaged name need not be one that source text can spell. */
      if (error->code != GLOBAL_FORMA_SOURCE_UNSUPPORTED) {
        F_TEST_OK(error);
      }
      nexus_strings_string_builder_destroy(&builder);
    }

    f_test_use(opened, &world);
    F_TEST_OK(forma_verify_handle(opened));

    if (f_test_failures != 0) {
      (void)nexus_stdio_stderr_write_formatted("at iteration %u\n", i);
      forma_handle_destroy(opened);
      break;
    }

    forma_handle_destroy(opened);
  }

  (void)nexus_stdio_stdout_write_formatted("accepted %u of %u\n", accepted, i);

  nexus_memory_deallocate(damaged);
  nexus_memory_deallocate(image);
  f_test_runtime_destroy(test);

  return f_test_failures == 0 ? 0 : 1;
}
