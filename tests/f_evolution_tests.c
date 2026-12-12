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

/*
Fields that keep their places beside each other are copied as one run, so the runs are broken in
every way here: a field put between them, one taken out, and two runs trading places.
*/
static void f_test_runs(void) {
  static const char *const before  = "struct Plain { uint32_t a; float b; float c; uint8_t d; double e; uint16_t f[3]; };";
  static const char *const after[] = {
      "struct Plain { uint32_t a; float b; uint32_t extra FORMA_DEFAULT(5); float c; uint8_t d; double e; uint16_t f[3]; };",
      "struct Plain { uint32_t a; float b; uint8_t d; double e; uint16_t f[3]; };",
      "struct Plain { double e; uint16_t f[3]; uint32_t a; float b; float c; uint8_t d; };",
      "struct Plain { uint32_t a; float b; float c; uint8_t d; double e; uint16_t f[3]; };"};
  FTestRuntime          first = f_test_runtime_create();
  FormaTypeDefinitionID type;
  FormaHandle          *handle;
  NexusPath             path;
  NexusPath             copy_path;
  const char           *file  = f_test_path("runs.forma", &path);
  const char           *copy  = f_test_path("runs_copy.forma", &copy_path);
  FormaRecordIndex index = 0U;
  uint32                i;
  uint32                shape;

  F_TEST_OK(forma_parser_declarations_register(first.runtime, before));
  type   = f_test_type(first.runtime, "Plain");
  handle = forma_handle_create(first.runtime);

  for (i = 0U; i < 1000U; i++) {
    byte *record;

    F_TEST_OK(forma_table_record_append(handle, type, &index));
    record = (byte *)forma_table_record_edit(handle, type, index);
    forma_field_number_set(record, f_test_field(first.runtime, type, "a"), (real64)i);
    forma_field_number_set(record, f_test_field(first.runtime, type, "b"), (real64)i + 0.5);
    forma_field_number_set(record, f_test_field(first.runtime, type, "c"), (real64)i + 0.25);
    forma_field_number_set(record, f_test_field(first.runtime, type, "d"), (real64)(i % 200U));
    forma_field_number_set(record, f_test_field(first.runtime, type, "e"), (real64)i * 3.0);
    ((uint16 *)(void *)(record + f_test_field(first.runtime, type, "f").offset))[2] = (uint16)i;
  }

  for (i = 0U; i < 1000U; i += 3U) {
    F_TEST_OK(forma_table_record_remove(handle, type, i));
  }

  F_TEST_OK(forma_handle_save_as(handle, file));

  /* A compacted copy of an unchanged plain table takes it segment by segment. */
  {
    FormaHandle *saved = NULL;

    F_TEST_OK(forma_handle_open(first.runtime, file, NULL, &saved));
    F_TEST_OK(forma_handle_save_as(saved, copy));
    forma_handle_destroy(saved);
  }

  forma_handle_destroy(handle);

  for (shape = 0U; shape < 4U; shape++) {
    FTestRuntime later = f_test_runtime_create();
    boolean      has_c = (boolean)(shape != 1U);

    F_TEST_OK(forma_parser_declarations_register(later.runtime, after[shape]));
    type = f_test_type(later.runtime, "Plain");
    F_TEST_OK(forma_handle_open(later.runtime, copy, NULL, &handle));
    F_TEST_REQUIRE(forma_table_slot_count_get(handle, type) == 1000U);
    F_TEST_REQUIRE(forma_table_record_count_get(handle, type) == 666U);

    for (i = 0U; i < 1000U; i++) {
      const byte *record = (const byte *)forma_table_record_get(handle, type, i);

      F_TEST_REQUIRE((record == NULL) == (i % 3U == 0U));
      if (record == NULL) {
        continue;
      }

      F_TEST_REQUIRE(forma_field_number_get(record, f_test_field(later.runtime, type, "a")) == (real64)i);
      F_TEST_REQUIRE(forma_field_number_get(record, f_test_field(later.runtime, type, "b")) == (real64)i + 0.5);
      F_TEST_REQUIRE(!has_c || forma_field_number_get(record, f_test_field(later.runtime, type, "c")) == (real64)i + 0.25);
      F_TEST_REQUIRE(forma_field_number_get(record, f_test_field(later.runtime, type, "d")) == (real64)(i % 200U));
      F_TEST_REQUIRE(forma_field_number_get(record, f_test_field(later.runtime, type, "e")) == (real64)i * 3.0);
      F_TEST_REQUIRE(((const uint16 *)(const void *)(record + f_test_field(later.runtime, type, "f").offset))[2] == (uint16)i);
      F_TEST_REQUIRE(shape != 0U || forma_field_number_get(record, f_test_field(later.runtime, type, "extra")) == 5.0);
    }

    /* Known once the table has been converted, which its first record did. */
    F_TEST_REQUIRE(forma_handle_data_loss_get(handle) == (boolean)!has_c);

    F_TEST_OK(forma_verify_handle(handle));
    forma_handle_destroy(handle);
    f_test_runtime_destroy(later);
  }

  f_test_runtime_destroy(first);
}

static const char *const f_test_log_first = "struct Item { uint32_t id; char *name; };\n"
                                            "struct Log { uint16_t code; list<struct Item> items; ref<Item> first; };\n";

static const char *const f_test_log_later = "struct Item { uint64_t id; char *name; uint8_t flags FORMA_DEFAULT(3); };\n"
                                            "struct Log { uint32_t code; list<struct Item> items; ref<Item> first; };\n";

/* The logs and items written below, as whichever program reads them sees them. */
static void f_test_log_check(const FormaHandle *handle, const FTestRuntime *test, boolean items) {
  FormaTypeDefinitionID item = f_test_type(test->runtime, "Item");
  FormaTypeDefinitionID log  = f_test_type(test->runtime, "Log");
  FormaField            name = f_test_field(test->runtime, item, "name");
  uint32                i;

  F_TEST_REQUIRE(forma_table_record_count_get(handle, item) == 5U);

  for (i = 0U; items && i < 5U; i++) {
    const byte *record = (const byte *)forma_table_record_get(handle, item, i);
    char        text[32];

    F_TEST_REQUIRE(record != NULL);
    if (record == NULL) {
      return;
    }

    (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "item %u", i);
    F_TEST_REQUIRE(forma_field_number_get(record, f_test_field(test->runtime, item, "id")) == (real64)(100U + i));
    F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(handle, *(const FormaText *)(const void *)(record + name.offset)), text));
  }

  for (i = 0U; i < 3U; i++) {
    const byte         *record = (const byte *)forma_table_record_get(handle, log, i);
    FormaTypeDefinition definition;
    FormaList           list;
    const byte         *elements;
    FormaField          held;

    F_TEST_REQUIRE(record != NULL);
    if (record == NULL) {
      return;
    }

    held = f_test_field(test->runtime, log, "items");
    list = *(const FormaList *)(const void *)(record + held.offset);
    F_TEST_OK(forma_runtime_type_definition_get(test->runtime, item, &definition));
    elements = (const byte *)forma_list_get(handle, held.type_definition_id, list);

    F_TEST_REQUIRE(forma_field_number_get(record, f_test_field(test->runtime, log, "code")) == (real64)(10U + i));
    F_TEST_REQUIRE(forma_field_number_get(record, f_test_field(test->runtime, log, "first")) == (real64)forma_reference_make(i));
    F_TEST_REQUIRE(list.count == i + 1U && elements != NULL);

    if (elements != NULL) {
      F_TEST_REQUIRE(forma_field_number_get(elements + ((uint_large)i * definition.size), f_test_field(test->runtime, item, "id")) == (real64)i);
    }
  }
}

/*
Tables convert one at a time, when first used. A document with some converted and some not has to
commit, save and read under either program.
*/
static void f_test_partly_converted(void) {
  FTestRuntime          first = f_test_runtime_create();
  FTestRuntime          later = f_test_runtime_create();
  FormaOpenDescriptor   write = {FOM_WRITE, FVL_STRUCTURE, FALSE};
  FormaOpenDescriptor   full  = {FOM_READ, FVL_FULL, FALSE};
  NexusPath             path;
  NexusPath             other;
  const char           *file = f_test_path("partly.forma", &path);
  const char           *copy = f_test_path("partly-copy.forma", &other);
  FormaHandle          *handle;
  FormaTypeDefinitionID item;
  FormaTypeDefinitionID log;
  FormaField            field;
  FormaRecordIndex      index;
  uint32                i;
  uint32                j;

  F_TEST_OK(forma_parser_declarations_register(first.runtime, f_test_log_first));
  F_TEST_OK(forma_parser_declarations_register(later.runtime, f_test_log_later));
  item = f_test_type(first.runtime, "Item");
  log  = f_test_type(first.runtime, "Log");

  handle = forma_handle_create(first.runtime);

  for (i = 0U; i < 5U; i++) {
    byte *record;
    char  text[32];

    F_TEST_OK(forma_table_record_append(handle, item, &index));
    record = (byte *)forma_table_record_edit(handle, item, index);
    forma_field_number_set(record, f_test_field(first.runtime, item, "id"), (real64)(100U + i));
    (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "item %u", i);
    field = f_test_field(first.runtime, item, "name");
    F_TEST_OK(forma_string_set(handle, (FormaText *)(void *)(record + field.offset), text));
  }

  for (i = 0U; i < 3U; i++) {
    byte *record;
    void *element;

    F_TEST_OK(forma_table_record_append(handle, log, &index));
    record = (byte *)forma_table_record_edit(handle, log, index);
    forma_field_number_set(record, f_test_field(first.runtime, log, "code"), (real64)(10U + i));
    forma_field_number_set(record, f_test_field(first.runtime, log, "first"), (real64)forma_reference_make(i));
    field = f_test_field(first.runtime, log, "items");

    for (j = 0U; j <= i; j++) {
      F_TEST_OK(forma_list_append(handle, field.type_definition_id, (FormaList *)(void *)(record + field.offset), &element));
      forma_field_number_set(element, f_test_field(first.runtime, item, "id"), (real64)j);
    }
  }

  F_TEST_OK(forma_handle_root_set(handle, item, 2U));
  F_TEST_OK(forma_handle_save_as(handle, file));
  forma_handle_destroy(handle);

  /* The later program uses only the logs, and commits: the items stay as the first one wrote them. */
  F_TEST_OK(forma_handle_open(later.runtime, file, &write, &handle));
  F_TEST_REQUIRE(handle != NULL);
  if (handle != NULL) {
    log = f_test_type(later.runtime, "Log");
    f_test_log_check(handle, &later, FALSE);
    F_TEST_OK(forma_table_record_append(handle, log, &index));
    F_TEST_REQUIRE(index == 3U);
    F_TEST_OK(forma_table_record_remove(handle, log, index));
    F_TEST_OK(forma_handle_commit(handle));
    F_TEST_OK(forma_verify_handle(handle));
    forma_handle_destroy(handle);
  }

  /* Both programs read what is now a document of two definitions, and each saves it elsewhere. */
  for (i = 0U; i < 2U; i++) {
    const FTestRuntime *program = i == 0U ? &first : &later;

    F_TEST_OK(forma_handle_open(program->runtime, file, &full, &handle));
    F_TEST_REQUIRE(handle != NULL);
    if (handle != NULL) {
      F_TEST_OK(forma_handle_save_as(handle, copy));
      f_test_log_check(handle, program, TRUE);
      /* The first program has no place for the flags the later one added to the items in the logs. */
      F_TEST_REQUIRE(forma_handle_data_loss_get(handle) == (boolean)(i == 0U));
      F_TEST_OK(forma_verify_handle(handle));
      forma_handle_destroy(handle);
    }

    F_TEST_OK(forma_handle_open(program->runtime, copy, &full, &handle));
    F_TEST_REQUIRE(handle != NULL);
    if (handle != NULL) {
      f_test_log_check(handle, program, TRUE);
      F_TEST_OK(forma_verify_handle(handle));
      forma_handle_destroy(handle);
    }
  }

  /* Once the items are used too, the commit leaves nothing of the first definitions. */
  F_TEST_OK(forma_handle_open(later.runtime, file, &write, &handle));
  F_TEST_REQUIRE(handle != NULL);
  if (handle != NULL) {
    FormaTypeDefinitionID root = 0U;

    item = f_test_type(later.runtime, "Item");
    F_TEST_REQUIRE(forma_handle_root_get(handle, &root, &index) && root == item && index == 2U);
    f_test_log_check(handle, &later, TRUE);
    F_TEST_REQUIRE(forma_field_number_get(forma_table_record_get(handle, item, 0U), f_test_field(later.runtime, item, "flags")) == 3.0);
    F_TEST_OK(forma_handle_commit(handle));
    forma_handle_destroy(handle);
  }

  F_TEST_OK(forma_handle_open(later.runtime, file, &full, &handle));
  F_TEST_REQUIRE(handle != NULL);
  if (handle != NULL) {
    f_test_log_check(handle, &later, TRUE);
    forma_handle_destroy(handle);
  }

  f_test_runtime_destroy(first);
  f_test_runtime_destroy(later);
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
  FormaRecordIndex index;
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
    F_TEST_REQUIRE(f_test_number(handle, &narrower, 2U, "count") == 127.0);
    F_TEST_REQUIRE(forma_handle_data_loss_get(handle));
    f_test_parts_check(handle, &narrower, 3U, 3U);
    F_TEST_FAILS(forma_handle_commit(handle), GLOBAL_FORMA_HANDLE_DATA_LOSS);
    forma_handle_destroy(handle);
  }

  /* The wider types commit what they converted, and the next open needs no conversion of it. */
  F_TEST_OK(forma_handle_open(wider.test.runtime, file, &write, &handle));
  if (handle != NULL) {
    F_TEST_REQUIRE(f_test_number(handle, &wider, 2U, "count") == 1002.0);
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
    F_TEST_REQUIRE(f_test_number(handle, &narrower, 2U, "count") == 127.0);
    F_TEST_OK(forma_handle_commit(handle));
    forma_handle_destroy(handle);
  }

  F_TEST_OK(forma_handle_open(narrower.test.runtime, file, NULL, &handle));
  if (handle != NULL) {
    F_TEST_REQUIRE(f_test_number(handle, &narrower, 2U, "count") == 127.0);
    F_TEST_REQUIRE(!forma_handle_data_loss_get(handle));
    forma_handle_destroy(handle);
  }

  f_test_runtime_destroy(before.test);
  f_test_runtime_destroy(wider.test);
  f_test_runtime_destroy(narrower.test);

  f_test_runs();
  f_test_partly_converted();

  return f_test_failures == 0 ? 0 : 1;
}
