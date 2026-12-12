#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"

/* A document written with one set of types, read with a later one. */

static const char *const f_test_before = "enum Kind { PLAIN, SPECIAL, GONE };\n"
                                         "struct Part { int32_t size; char *label; };\n"
                                         "struct Thing {\n"
                                         "  int32_t count;\n"
                                         "  float ratio;\n"
                                         "  char *title;\n"
                                         "  enum Kind kind;\n"
                                         "  uint16_t dropped;\n"
                                         "  uint16_t codes[4];\n"
                                         "  list<struct Part> parts;\n"
                                         "  ref<Thing> next;\n"
                                         "};\n";

/* Widened, reordered and extended: nothing is lost. */
static const char *const f_test_wider = "enum Kind { PLAIN, SPECIAL, GONE, NEWER };\n"
                                        "struct Part { char *label; int64_t size; bool used FORMA_DEFAULT(true); };\n"
                                        "struct Thing {\n"
                                        "  uint16_t dropped;\n"
                                        "  char *title;\n"
                                        "  int64_t count;\n"
                                        "  double ratio;\n"
                                        "  uint32_t added FORMA_DEFAULT(9);\n"
                                        "  char *note FORMA_DEFAULT(\"fresh\");\n"
                                        "  enum Kind kind;\n"
                                        "  uint16_t codes[6] FORMA_DEFAULT((7, 7, 7, 7, 7, 7));\n"
                                        "  ref<Thing> next;\n"
                                        "  list<struct Part> parts;\n"
                                        "};\n";

/* A field is gone and a type is narrower, so data is dropped. */
static const char *const f_test_narrower = "enum Kind { PLAIN, SPECIAL };\n"
                                           "struct Part { int32_t size; };\n"
                                           "struct Thing {\n"
                                           "  int8_t count;\n"
                                           "  char *title;\n"
                                           "  enum Kind kind;\n"
                                           "  list<struct Part> parts;\n"
                                           "};\n";

typedef struct FTestSchema {
  FTestRuntime          test;
  FormaTypeDefinitionID thing;
  FormaTypeDefinitionID part;
} FTestSchema;

static FTestSchema f_test_schema_create(const char *source) {
  FTestSchema schema;

  schema.test = f_test_runtime_create();
  F_TEST_OK(forma_parser_declarations_register(schema.test.runtime, source));
  schema.thing = f_test_type(schema.test.runtime, "Thing");
  schema.part  = f_test_type(schema.test.runtime, "Part");

  return schema;
}

static real64 f_test_number(const FormaHandle *handle, const FTestSchema *schema, uint32 index, const char *path) {
  const void *record = forma_table_record_get(handle, schema->thing, index);

  F_TEST_REQUIRE(record != NULL);

  return record == NULL ? -1.0 : forma_field_number_get(record, f_test_field(schema->test.runtime, schema->thing, path));
}

static const char *f_test_text(const FormaHandle *handle, const FTestSchema *schema, uint32 index, const char *path) {
  const byte *record = (const byte *)forma_table_record_get(handle, schema->thing, index);
  FormaField  field  = f_test_field(schema->test.runtime, schema->thing, path);

  return record == NULL ? "" : forma_string_get(handle, *(const FormaText *)(const void *)(record + field.offset));
}

static void f_test_parts_check(const FormaHandle *handle, const FTestSchema *schema, uint32 index, uint32 expected) {
  const byte         *record = (const byte *)forma_table_record_get(handle, schema->thing, index);
  FormaField          field  = f_test_field(schema->test.runtime, schema->thing, "parts");
  FormaList           list;
  const byte         *parts;
  FormaTypeDefinition definition;
  uint32              i;

  F_TEST_REQUIRE(record != NULL);
  if (record == NULL) {
    return;
  }

  F_TEST_OK(forma_runtime_type_definition_get(schema->test.runtime, schema->part, &definition));
  list  = *(const FormaList *)(const void *)(record + field.offset);
  parts = (const byte *)forma_list_get(handle, field.type_definition_id, list);
  F_TEST_REQUIRE(list.count == expected);

  for (i = 0U; i < list.count && parts != NULL; i++) {
    const byte *part = parts + ((uint_large)i * definition.size);

    F_TEST_REQUIRE(forma_field_number_get(part, f_test_field(schema->test.runtime, schema->part, "size")) == (real64)(i + 1U));
  }
}

int main(void) {
  FTestSchema before   = f_test_schema_create(f_test_before);
  FTestSchema wider    = f_test_schema_create(f_test_wider);
  FTestSchema narrower = f_test_schema_create(f_test_narrower);

  FormaOpenDescriptor write = {FOM_WRITE, FVL_FULL, FALSE};
  FormaOpenDescriptor lossy = {FOM_WRITE, FVL_FULL, TRUE};
  NexusPath           path;
  const char         *file = f_test_path("evolution.forma", &path);
  FormaHandle        *handle;
  uint32              index;
  uint32              i;

  handle = forma_handle_create(before.test.runtime);

  for (i = 0U; i < 4U; i++) {
    byte      *record;
    FormaField field;
    uint32     j;

    F_TEST_OK(forma_table_record_append(handle, before.thing, &index));
    record = (byte *)forma_table_record_edit(handle, before.thing, index);
    forma_field_number_set(record, f_test_field(before.test.runtime, before.thing, "count"), (real64)(1000 + (int)i));
    forma_field_number_set(record, f_test_field(before.test.runtime, before.thing, "ratio"), 0.25);
    forma_field_number_set(record, f_test_field(before.test.runtime, before.thing, "kind"), i == 3U ? 2.0 : 1.0);
    forma_field_number_set(record, f_test_field(before.test.runtime, before.thing, "dropped"), 33.0);
    forma_field_number_set(record, f_test_field(before.test.runtime, before.thing, "next"), (real64)forma_reference_make((i + 1U) % 4U));
    ((uint16 *)(void *)(record + f_test_field(before.test.runtime, before.thing, "codes").offset))[3] = 4U;
    field = f_test_field(before.test.runtime, before.thing, "title");
    F_TEST_OK(forma_string_set(handle, (FormaText *)(void *)(record + field.offset), "a title"));
    field = f_test_field(before.test.runtime, before.thing, "parts");

    for (j = 0U; j < i; j++) {
      void *part;

      F_TEST_OK(forma_list_append(handle, field.type_definition_id, (FormaList *)(void *)(record + field.offset), &part));
      forma_field_number_set(part, f_test_field(before.test.runtime, before.part, "size"), (real64)(j + 1U));
      F_TEST_OK(forma_string_set(handle, (FormaText *)forma_field_pointer_get(part, f_test_field(before.test.runtime, before.part, "label")), "p"));
    }
  }

  F_TEST_OK(forma_table_record_remove(handle, before.thing, 1U));
  F_TEST_OK(forma_handle_root_set(handle, before.thing, 2U));
  F_TEST_OK(forma_handle_save_as(handle, file));
  forma_handle_destroy(handle);

  /* Read with the wider types: every value survives. */
  F_TEST_OK(forma_handle_open(wider.test.runtime, file, NULL, &handle));
  if (handle != NULL) {
    FormaTypeDefinitionID root = 0U;

    F_TEST_REQUIRE(!forma_handle_data_loss_get(handle));
    F_TEST_REQUIRE(forma_handle_root_get(handle, &root, &index) && root == wider.thing && index == 2U);
    F_TEST_REQUIRE(forma_table_record_count_get(handle, wider.thing) == 3U);
    F_TEST_REQUIRE(!forma_table_record_is_live(handle, wider.thing, 1U));
    F_TEST_REQUIRE(f_test_number(handle, &wider, 2U, "count") == 1002.0);
    F_TEST_REQUIRE(f_test_number(handle, &wider, 2U, "ratio") == 0.25);
    F_TEST_REQUIRE(f_test_number(handle, &wider, 2U, "added") == 9.0);
    F_TEST_REQUIRE(f_test_number(handle, &wider, 3U, "kind") == 2.0);
    F_TEST_REQUIRE(f_test_number(handle, &wider, 2U, "dropped") == 33.0);
    F_TEST_REQUIRE(f_test_number(handle, &wider, 2U, "next") == (real64)forma_reference_make(3U));
    F_TEST_REQUIRE(nexus_strings_string_equals(f_test_text(handle, &wider, 2U, "title"), "a title"));
    F_TEST_REQUIRE(nexus_strings_string_equals(f_test_text(handle, &wider, 2U, "note"), "fresh"));

    {
      const byte   *record = (const byte *)forma_table_record_get(handle, wider.thing, 2U);
      const uint16 *codes  = (const uint16 *)(const void *)(record + f_test_field(wider.test.runtime, wider.thing, "codes").offset);

      F_TEST_REQUIRE(codes[0] == 0U && codes[3] == 4U && codes[4] == 7U && codes[5] == 7U);
    }

    f_test_parts_check(handle, &wider, 2U, 2U);
    f_test_parts_check(handle, &wider, 3U, 3U);
    F_TEST_OK(forma_verify_handle(handle));
    forma_handle_destroy(handle);
  }

  /* Read with the narrower types: it opens, says data was dropped, and refuses to commit unasked. */
  F_TEST_OK(forma_handle_open(narrower.test.runtime, file, &write, &handle));
  if (handle != NULL) {
    F_TEST_REQUIRE(forma_handle_data_loss_get(handle));
    F_TEST_REQUIRE(f_test_number(handle, &narrower, 2U, "count") == 127.0);
    f_test_parts_check(handle, &narrower, 3U, 3U);
    F_TEST_FAILS(forma_handle_commit(handle), GLOBAL_FORMA_HANDLE_DATA_LOSS);
    forma_handle_destroy(handle);
  }

  /* The wider types commit their conversion, and the next open needs none. */
  F_TEST_OK(forma_handle_open(wider.test.runtime, file, &write, &handle));
  if (handle != NULL) {
    F_TEST_OK(forma_handle_commit(handle));
    forma_handle_destroy(handle);
  }

  F_TEST_OK(forma_handle_open(wider.test.runtime, file, NULL, &handle));
  if (handle != NULL) {
    F_TEST_REQUIRE(f_test_number(handle, &wider, 2U, "added") == 9.0);
    f_test_parts_check(handle, &wider, 3U, 3U);
    forma_handle_destroy(handle);
  }

  F_TEST_OK(forma_handle_open(narrower.test.runtime, file, &lossy, &handle));
  if (handle != NULL) {
    F_TEST_OK(forma_handle_commit(handle));
    forma_handle_destroy(handle);
  }

  F_TEST_OK(forma_handle_open(narrower.test.runtime, file, NULL, &handle));
  if (handle != NULL) {
    F_TEST_REQUIRE(!forma_handle_data_loss_get(handle));
    F_TEST_REQUIRE(f_test_number(handle, &narrower, 2U, "count") == 127.0);
    forma_handle_destroy(handle);
  }

  f_test_runtime_destroy(before.test);
  f_test_runtime_destroy(wider.test);
  f_test_runtime_destroy(narrower.test);

  return f_test_failures == 0 ? 0 : 1;
}
