#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"
#include "./f_world.h"

#define F_TEST_AGENTS 3000U

static void f_test_round_trip(FormaRuntime *runtime, const FTestWorld *world) {
  FormaOpenDescriptor write = {FOM_WRITE, FVL_FULL, FALSE};
  NexusPath           path;
  const char         *file = f_test_path("round_trip.forma", &path);
  FormaHandle        *handle;
  FormaHandle        *second;
  uint32              i;
  FormaRecordIndex    index;

  handle = forma_handle_create(runtime);
  F_TEST_FAILS(forma_handle_commit(handle), GLOBAL_FORMA_HANDLE_NO_PATH);
  f_test_world_fill(handle, world, F_TEST_AGENTS);
  F_TEST_OK(forma_handle_root_set(handle, world->agent, 7U));
  F_TEST_OK(forma_verify_handle(handle));

  for (i = 0U; i < F_TEST_AGENTS; i++) {
    f_test_world_check(handle, world, i);
  }

  F_TEST_OK(forma_handle_save_as(handle, file));
  forma_handle_destroy(handle);

  F_TEST_OK(forma_handle_open(runtime, file, NULL, &handle));
  if (handle == NULL) {
    return;
  }

  {
    FormaTypeDefinitionID root = 0U;

    F_TEST_REQUIRE(forma_handle_root_get(handle, &root, &index) && root == world->agent && index == 7U);
  }

  F_TEST_REQUIRE(forma_table_record_count_get(handle, world->agent) == F_TEST_AGENTS);
  for (i = 0U; i < F_TEST_AGENTS; i++) {
    f_test_world_check(handle, world, i);
  }

  F_TEST_REQUIRE(forma_table_record_edit(handle, world->agent, 0U) == NULL);
  F_TEST_FAILS(forma_table_record_append(handle, world->agent, &index), GLOBAL_FORMA_HANDLE_READ_ONLY);
  F_TEST_FAILS(forma_handle_commit(handle), GLOBAL_FORMA_HANDLE_READ_ONLY);

  /* Readers share the file and keep writers out. */
  F_TEST_OK(forma_handle_open(runtime, file, NULL, &second));
  forma_handle_destroy(second);
  F_TEST_FAILS(forma_handle_open(runtime, file, &write, &second), GLOBAL_FORMA_HANDLE_LOCKED);
  forma_handle_destroy(handle);

  F_TEST_OK(forma_handle_open(runtime, file, &write, &handle));
  if (handle == NULL) {
    return;
  }

  F_TEST_FAILS(forma_handle_open(runtime, file, NULL, &second), GLOBAL_FORMA_HANDLE_LOCKED);

  /* Committing with nothing changed writes nothing. */
  F_TEST_OK(forma_handle_commit(handle));

  /* Several commits in one session, growing the file between them. */
  for (i = 0U; i < 3U; i++) {
    byte *agent = (byte *)forma_table_record_edit(handle, world->agent, 1U);

    F_TEST_OK(forma_string_set(handle, F_TEST_TEXT(agent, world->name), i == 0U ? "first" : i == 1U ? "second" : "agent 1"));
    f_test_world_fill(handle, world, 500U);
    F_TEST_OK(forma_handle_commit(handle));
  }

  F_TEST_OK(forma_verify_handle(handle));
  forma_handle_destroy(handle);

  F_TEST_OK(forma_handle_open(runtime, file, &write, &handle));
  if (handle == NULL) {
    return;
  }

  F_TEST_REQUIRE(forma_table_record_count_get(handle, world->agent) == F_TEST_AGENTS + 1500U);
  for (i = 0U; i < F_TEST_AGENTS; i++) {
    f_test_world_check(handle, world, i);
  }

  /* A removed record's index is used again. */
  F_TEST_OK(forma_table_record_remove(handle, world->agent, 10U));
  F_TEST_REQUIRE(!forma_table_record_is_live(handle, world->agent, 10U));
  F_TEST_REQUIRE(forma_table_record_get(handle, world->agent, 10U) == NULL);
  F_TEST_FAILS(forma_table_record_remove(handle, world->agent, 10U), GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND);
  F_TEST_OK(forma_table_record_append(handle, world->agent, &index));
  F_TEST_REQUIRE(index == 10U);
  F_TEST_OK(forma_handle_commit(handle));
  F_TEST_OK(forma_verify_handle(handle));
  forma_handle_destroy(handle);

  F_TEST_OK(forma_handle_open(runtime, file, NULL, &handle));
  if (handle == NULL) {
    return;
  }

  F_TEST_REQUIRE(forma_table_record_is_live(handle, world->agent, 10U));
  f_test_world_check(handle, world, 11U);
  forma_handle_destroy(handle);
}

static void f_test_create_mode(FormaRuntime *runtime, const FTestWorld *world) {
  FormaOpenDescriptor create = {FOM_CREATE, FVL_STRUCTURE, FALSE};
  NexusPath           path;
  const char         *file = f_test_path("create.forma", &path);
  FormaHandle        *handle;

  F_TEST_REQUIRE(forma_handle_open(runtime, file, NULL, &handle)->code != GLOBAL_NEXUS_ERROR_SUCCESS);
  F_TEST_OK(forma_handle_open(runtime, file, &create, &handle));
  if (handle == NULL) {
    return;
  }

  f_test_world_fill(handle, world, 20U);
  F_TEST_OK(forma_handle_commit(handle));
  forma_handle_destroy(handle);

  F_TEST_OK(forma_handle_open(runtime, file, &create, &handle));
  if (handle == NULL) {
    return;
  }

  F_TEST_REQUIRE(forma_table_record_count_get(handle, world->agent) == 20U);
  f_test_world_check(handle, world, 19U);

  /* Saving onto its own file is what commit is for. */
  F_TEST_FAILS(forma_handle_save_as(handle, file), GLOBAL_FORMA_HANDLE_LOCKED);
  forma_handle_destroy(handle);
}

static void f_test_image(FormaRuntime *runtime, const FTestWorld *world) {
  FormaHandle *handle = forma_handle_create(runtime);
  FormaHandle *copy;
  uint_large   size;
  byte        *image;
  uint32       i;

  f_test_world_fill(handle, world, 100U);
  size  = forma_handle_image_size_get(handle);
  image = (byte *)nexus_memory_allocate(size);
  forma_handle_image_write(handle, image);
  forma_handle_destroy(handle);

  F_TEST_OK(forma_handle_open_image(runtime, image, size, NULL, &copy));
  if (copy != NULL) {
    for (i = 0U; i < 100U; i++) {
      f_test_world_check(copy, world, i);
    }

    F_TEST_FAILS(forma_handle_commit(copy), GLOBAL_FORMA_HANDLE_NO_PATH);
    forma_handle_destroy(copy);
  }

  F_TEST_FAILS(forma_handle_open_image(runtime, image, 100U, NULL, &copy), GLOBAL_FORMA_HANDLE_CORRUPT);
  image[0] ^= 1U;
  F_TEST_FAILS(forma_handle_open_image(runtime, image, size, NULL, &copy), GLOBAL_FORMA_HANDLE_CORRUPT);

  nexus_memory_deallocate(image);
}

/* Bulk paths: records in and out as arrays, spans, views and client structs. */
static void f_test_bulk(FormaRuntime *runtime) {
  typedef struct Point {
    uint32 key;
    uint32 padding;
    real64 value;
  } Point;

  typedef struct Client {
    real32      value;
    uint16      key;
    const char *label;
  } Client;

  FormaBinding          bindings[3] = {{"value", 0U, FFR_REAL32}, {"key", 0U, FFR_UINT16}, {"label", 0U, FFR_TEXT}};
  Point                 points[5000];
  Point                 back[5000];
  Client                clients[3] = {{1.5f, 1U, "one"}, {2.5f, 2U, "two"}, {3.5f, 3U, NULL}};
  Client                out[3];
  FormaHandle          *handle;
  FormaTransform       *transform = NULL;
  FormaTableView        view;
  const void           *run;
  FormaTypeDefinitionID point;
  FormaTypeDefinitionID labelled;
  FormaRecordIndex      first = 0U;
  uint32                seen  = 0U;
  uint32                count;
  uint32                i;

  F_TEST_OK(forma_parser_declarations_register(runtime,
                                               "struct Point { uint32_t key; double value; };\n"
                                               "struct Labelled { uint64_t key; double value; char *label; int8_t small; };",
                                               NULL));
  point    = f_test_type(runtime, "Point");
  labelled = f_test_type(runtime, "Labelled");
  handle   = forma_handle_create(runtime);

  nexus_memory_bytes_clear(points, NEXUS_SIZEOF(points));
  for (i = 0U; i < 5000U; i++) {
    points[i].key   = i;
    points[i].value = (real64)i * 0.5;
  }

  F_TEST_OK(forma_table_records_append(handle, point, points, 5000U, &first));
  F_TEST_REQUIRE(first == 0U);
  F_TEST_REQUIRE(forma_table_slot_count_get(handle, point) == 5000U);
  F_TEST_OK(forma_table_records_copy(handle, point, 0U, 5000U, back));
  F_TEST_REQUIRE(nexus_memory_bytes_equal(points, back, NEXUS_SIZEOF(points)));
  F_TEST_FAILS(forma_table_records_copy(handle, point, 4999U, 2U, back), GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND);

  for (i = 0U; (count = forma_table_span_get(handle, point, i, &run)) > 0U; i += count) {
    uint32 j;

    for (j = 0U; j < count; j++) {
      seen += ((const Point *)run)[j].key == i + j ? 1U : 0U;
    }
  }

  F_TEST_REQUIRE(seen == 5000U);

  view = forma_table_view_get(handle, point);
  F_TEST_REQUIRE(view.count == 5000U);
  for (i = 0U, seen = 0U; i < view.count; i++) {
    seen += ((const Point *)forma_table_view_record_get(view, i))->key == i ? 1U : 0U;
  }

  F_TEST_REQUIRE(seen == 5000U);

  bindings[0].offset = (uint32)NEXUS_OFFSETOF(Client, value);
  bindings[1].offset = (uint32)NEXUS_OFFSETOF(Client, key);
  bindings[2].offset = (uint32)NEXUS_OFFSETOF(Client, label);

  F_TEST_OK(forma_transform_create(runtime, labelled, bindings, 3U, (uint32)NEXUS_SIZEOF(Client), &transform));
  if (transform != NULL) {
    F_TEST_OK(forma_transform_records_import(transform, handle, clients, 3U, &first));
    nexus_memory_bytes_clear(out, NEXUS_SIZEOF(out));
    F_TEST_OK(forma_transform_records_export(transform, handle, first, 3U, out));
    F_TEST_REQUIRE(out[0].value == 1.5f && out[1].key == 2U && nexus_strings_string_equals(out[1].label, "two"));
    F_TEST_REQUIRE(out[2].value == 3.5f && nexus_strings_string_equals(out[2].label, ""));
    F_TEST_FAILS(forma_transform_records_export(transform, handle, 2U, 3U, out), GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND);
    forma_transform_destroy(transform);
  }

  bindings[0].field_name = "missing";
  F_TEST_REQUIRE(forma_transform_create(runtime, labelled, bindings, 3U, (uint32)NEXUS_SIZEOF(Client), &transform)->code !=
                 GLOBAL_NEXUS_ERROR_SUCCESS);

  F_TEST_OK(forma_verify_handle(handle));
  forma_handle_destroy(handle);
}

/* Large records make segments of a few slots, where reusing removed ones once went wrong. */
static void f_test_reuse(FormaRuntime *runtime) {
  FormaTypeDefinitionID wide;
  FormaHandle          *handle;
  FormaField            key;
  FormaRecordIndex      index = 0U;
  uint32                shape;
  uint32                i;

  F_TEST_OK(forma_parser_declarations_register(runtime, "struct Wide { uint32_t key; uint8_t fill[900]; };", NULL));
  wide   = f_test_type(runtime, "Wide");
  key    = f_test_field(runtime, wide, "key");
  handle = forma_handle_create(runtime);

  for (i = 0U; i < 500U; i++) {
    F_TEST_OK(forma_table_record_append(handle, wide, &index));
    forma_field_real_set(forma_table_record_edit(handle, wide, index), key, (real64)index);
  }

  /* Remove in a few patterns, then refill: every record must come back exactly once. */
  for (shape = 2U; shape < 9U; shape++) {
    uint32 removed = 0U;

    for (i = shape; i < 500U; i += shape) {
      F_TEST_OK(forma_table_record_remove(handle, wide, i));
      removed++;
    }

    for (i = 0U; i < removed; i++) {
      F_TEST_OK(forma_table_record_append(handle, wide, &index));
      F_TEST_REQUIRE(index < 500U && index % shape == 0U && index != 0U);
      F_TEST_REQUIRE(forma_field_real_get(forma_table_record_get(handle, wide, index), key) == 0.0);
      forma_field_real_set(forma_table_record_edit(handle, wide, index), key, (real64)index);
    }

    F_TEST_REQUIRE(forma_table_slot_count_get(handle, wide) == 500U);
    F_TEST_REQUIRE(forma_table_record_count_get(handle, wide) == 500U);

    for (i = 0U; i < 500U; i++) {
      F_TEST_REQUIRE(forma_field_real_get(forma_table_record_get(handle, wide, i), key) == (real64)i);
    }

    F_TEST_OK(forma_verify_handle(handle));
  }

  forma_handle_destroy(handle);
}

static void f_test_list_set(FormaRuntime *runtime, const FTestWorld *world) {
  const int32      numbers[] = {7, -8, 9};
  FormaHandle     *handle    = forma_handle_create(runtime);
  FormaRecordIndex index     = 0U;
  FormaList       *row;
  const int32     *stored;
  byte            *agent;
  void            *element;

  F_TEST_OK(forma_table_record_append(handle, world->agent, &index));
  agent = (byte *)forma_table_record_edit(handle, world->agent, index);
  F_TEST_OK(forma_list_append(handle, world->rows_list, F_TEST_LIST(agent, world->rows), &element));
  row = (FormaList *)element;

  F_TEST_OK(forma_list_set(handle, world->row_list, row, numbers, 3U));
  stored = (const int32 *)forma_list_get(handle, world->row_list, *row);
  F_TEST_REQUIRE(row->count == 3U && stored != numbers && stored[0] == 7 && stored[1] == -8 && stored[2] == 9);

  F_TEST_OK(forma_list_set(handle, world->row_list, row, &numbers[2], 1U));
  stored = (const int32 *)forma_list_get(handle, world->row_list, *row);
  F_TEST_REQUIRE(row->count == 1U && stored[0] == 9);

  F_TEST_OK(forma_list_set(handle, world->row_list, row, NULL, 0U));
  F_TEST_REQUIRE(row->count == 0U && forma_list_get(handle, world->row_list, *row) == NULL);
  F_TEST_OK(forma_verify_handle(handle));

  forma_handle_destroy(handle);
}

int main(void) {
  FTestRuntime test  = f_test_runtime_create();
  FTestWorld   world = f_test_world_register(test.runtime);

  f_test_round_trip(test.runtime, &world);
  f_test_create_mode(test.runtime, &world);
  f_test_image(test.runtime, &world);
  f_test_bulk(test.runtime);
  f_test_reuse(test.runtime);
  f_test_list_set(test.runtime, &world);

  f_test_runtime_destroy(test);

  return f_test_failures == 0 ? 0 : 1;
}
