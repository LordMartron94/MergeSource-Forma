#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"

/* Everything the parser takes that C programmers write: defines, inline types, "[]" and qualifiers. */
static const char *const f_test_record_defines = "#ifndef AGENT_H\n"
                                                 "#define AGENT_H\n"
                                                 "#define SQUARE(x) ((x) * (x))\n"
                                                 "#define SLOTS ((16))\n"
                                                 "#define ENERGY 100 /* a new agent's */\n"
                                                 "#define START_ENERGY ENERGY\n";

static const char *const f_test_record_types = "struct Item { char const *name; float weight; };\n"
                                               "struct Agent {\n"
                                               "  uint64_t id;\n"
                                               "  char *const name;\n"
                                               "  int32_t energy FORMA_DEFAULT(START_ENERGY);\n"
                                               "  bool awake;\n"
                                               "  enum { CALM, ALERT } mood;\n"
                                               "  struct { float x, y; } position;\n"
                                               "  uint8_t tag[SLOTS];\n"
                                               "  int16_t grid[2][3];\n"
                                               "  struct Item items[];\n"
                                               "  int32_t rows[][];\n"
                                               "  union { int32_t number; char *words; struct Item item; } payload;\n"
                                               "  struct Agent *best_friend;\n"
                                               "};\n";

static const char *const f_test_record_person = "struct Person { char *name; enum { CALM, ALERT } mood; struct { char *code; } badge; };";

#define F_TEST_RECORD_ROUNDS 4U
#define F_TEST_RECORD_BATCH  500U

static boolean f_test_record_text_is(FormaRecord record, const char *path, const char *expected) {
  const char *text = forma_record_text_get(record, path);

  return (boolean)(text != NULL && nexus_strings_string_equals(text, expected));
}

static void f_test_record_write(FormaRecord ada, FormaRecord bob) {
  FormaRecord  found;
  const int16 *row;

  F_TEST_REQUIRE(forma_record_int_get(ada, "energy") == 100);

  F_TEST_OK(forma_record_uint_set(ada, "id", UINT64_MAX_VAL - 1U));
  F_TEST_REQUIRE(forma_record_uint_get(ada, "id") == UINT64_MAX_VAL - 1U);
  F_TEST_REQUIRE(forma_record_int_get(ada, "id") == INT64_MAX_VAL);

  F_TEST_OK(forma_record_int_set(ada, "energy", -7));
  F_TEST_REQUIRE(forma_record_int_get(ada, "energy") == -7);
  F_TEST_REQUIRE(forma_record_uint_get(ada, "energy") == 0U);
  F_TEST_OK(forma_record_int_set(ada, "tag[15]", 1000));
  F_TEST_REQUIRE(forma_record_int_get(ada, "tag[-1]") == 255);
  F_TEST_OK(forma_record_int_set(ada, "awake", 5));
  F_TEST_REQUIRE(forma_record_int_get(ada, "awake") == 1);

  F_TEST_OK(forma_record_text_set(ada, "name", "Ada"));
  F_TEST_OK(forma_record_text_set(ada, "mood", "ALERT"));
  F_TEST_FAILS(forma_record_text_set(ada, "mood", "ANGRY"), GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND);
  F_TEST_REQUIRE(f_test_record_text_is(ada, "mood", "ALERT"));
  F_TEST_REQUIRE(forma_record_int_get(ada, "mood") == 1);
  F_TEST_OK(forma_record_real_set(ada, "position.y", 2.5));
  F_TEST_REQUIRE(forma_record_real_get(ada, "position.y") == 2.5);

  F_TEST_OK(forma_record_int_set(ada, "grid[1][2]", -3));
  F_TEST_REQUIRE(forma_record_list_count_get(ada, "grid") == 2U);
  F_TEST_REQUIRE(forma_record_list_count_get(ada, "grid[0]") == 3U);
  row = (const int16 *)forma_record_value_get(ada, "grid[1]");
  F_TEST_REQUIRE(row != NULL && row[2] == -3);

  F_TEST_REQUIRE(forma_record_list_count_get(ada, "items") == 0U);
  F_TEST_OK(forma_record_text_set(ada, "items[+].name", "sword"));
  F_TEST_OK(forma_record_real_set(ada, "items[-1].weight", 3.0));
  F_TEST_OK(forma_record_text_set(ada, "items[+].name", "lamp"));
  F_TEST_REQUIRE(forma_record_list_count_get(ada, "items") == 2U);
  F_TEST_REQUIRE(f_test_record_text_is(ada, "items[0].name", "sword"));
  F_TEST_REQUIRE(f_test_record_text_is(ada, "items[-1].name", "lamp"));
  F_TEST_REQUIRE(forma_record_real_get(ada, "items[0].weight") == 3.0);

  F_TEST_OK(forma_record_list_resize(ada, "rows", 2U));
  F_TEST_OK(forma_record_int_set(ada, "rows[1][+]", 41));
  F_TEST_OK(forma_record_int_set(ada, "rows[1][+]", 42));
  F_TEST_REQUIRE(forma_record_list_count_get(ada, "rows[0]") == 0U);
  F_TEST_REQUIRE(forma_record_list_count_get(ada, "rows[1]") == 2U);
  F_TEST_REQUIRE(forma_record_int_get(ada, "rows[-1][-1]") == 42);

  F_TEST_REQUIRE(nexus_strings_string_equals(forma_record_variant_get(ada, "payload"), "number"));
  F_TEST_OK(forma_record_text_set(ada, "payload.words", "hello"));
  F_TEST_REQUIRE(nexus_strings_string_equals(forma_record_variant_get(ada, "payload"), "words"));
  F_TEST_REQUIRE(f_test_record_text_is(ada, "payload.words", "hello"));
  F_TEST_OK(forma_record_real_set(ada, "payload.item.weight", 1.5));
  F_TEST_OK(forma_record_text_set(ada, "payload.item.name", "held"));
  F_TEST_REQUIRE(forma_record_real_get(ada, "payload.item.weight") == 1.5);

  F_TEST_REQUIRE(!forma_record_link_get(ada, "best_friend", &found));
  F_TEST_OK(forma_record_link_set(ada, "best_friend", &bob));
  F_TEST_REQUIRE(forma_record_link_get(ada, "best_friend", &found) && found.index == bob.index && found.type == bob.type);
  F_TEST_OK(forma_record_text_set(found, "name", "Bob"));
  F_TEST_OK(forma_record_link_set(bob, "best_friend", &ada));
  F_TEST_OK(forma_record_link_set(bob, "best_friend", NULL));
  F_TEST_REQUIRE(!forma_record_link_get(bob, "best_friend", &found));
}

/* Appends in place and changes one element across commits, which is what marking only elements must get right. */
static void f_test_record_commits(FTestRuntime test, FormaTypeDefinitionID agent, const char *file) {
  FormaOpenDescriptor descriptor = {FOM_WRITE, FVL_FULL, FALSE};
  FormaHandle        *handle     = NULL;
  FormaRecord         ada;
  char                text[64];
  uint32              round;
  uint32              i;

  F_TEST_OK(forma_handle_open(test.runtime, file, &descriptor, &handle));

  if (handle == NULL) {
    return;
  }

  ada = forma_record_make(handle, agent, 0U);

  for (round = 0U; round < F_TEST_RECORD_ROUNDS; round++) {
    for (i = 0U; i < F_TEST_RECORD_BATCH; i++) {
      uint32 number = (round * F_TEST_RECORD_BATCH) + i;

      F_TEST_OK(forma_record_int_set(ada, "rows[0][+]", (int64)number));
      (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "item %u", number);
      F_TEST_OK(forma_record_text_set(ada, "items[+].name", text));
    }

    F_TEST_OK(forma_handle_commit(handle));
  }

  F_TEST_OK(forma_record_real_set(ada, "items[700].weight", 7.5));
  F_TEST_OK(forma_record_int_set(ada, "rows[0][1234]", -1234));
  F_TEST_OK(forma_handle_commit(handle));
  F_TEST_OK(forma_record_list_resize(ada, "rows[0]", 1500U));
  F_TEST_OK(forma_handle_commit(handle));
  F_TEST_OK(forma_record_list_resize(ada, "rows[0]", 1600U));
  F_TEST_OK(forma_handle_commit(handle));
  forma_handle_destroy(handle);

  descriptor.mode = FOM_READ;
  F_TEST_OK(forma_handle_open(test.runtime, file, &descriptor, &handle));

  if (handle == NULL) {
    return;
  }

  ada = forma_record_make(handle, agent, 0U);
  F_TEST_REQUIRE(forma_record_list_count_get(ada, "items") == 2U + (F_TEST_RECORD_ROUNDS * F_TEST_RECORD_BATCH));
  F_TEST_REQUIRE(forma_record_list_count_get(ada, "rows[0]") == 1600U);
  F_TEST_REQUIRE(forma_record_real_get(ada, "items[700].weight") == 7.5);
  F_TEST_REQUIRE(forma_record_int_get(ada, "rows[0][1234]") == -1234);
  F_TEST_REQUIRE(forma_record_int_get(ada, "rows[0][1499]") == 1499);
  F_TEST_REQUIRE(forma_record_int_get(ada, "rows[0][1500]") == 0);
  F_TEST_REQUIRE(f_test_record_text_is(ada, "items[-1].name", "item 1999"));
  F_TEST_REQUIRE(f_test_record_text_is(ada, "name", "Ada"));

  F_TEST_FAILS(forma_record_int_set(ada, "energy", 1), GLOBAL_FORMA_HANDLE_READ_ONLY);
  F_TEST_FAILS(forma_record_text_set(ada, "items[+].name", "no"), GLOBAL_FORMA_HANDLE_READ_ONLY);
  F_TEST_REQUIRE(forma_record_value_edit(ada, "energy") == NULL);
  forma_handle_destroy(handle);
}

/* The same fixes on fields resolved once. */
static void f_test_record_fields(FTestRuntime test, FormaTypeDefinitionID agent, FormaHandle *handle) {
  FormaField  id      = f_test_field(test.runtime, agent, "id");
  FormaField  name    = f_test_field(test.runtime, agent, "name");
  FormaField  items   = f_test_field(test.runtime, agent, "items");
  FormaField  payload = f_test_field(test.runtime, agent, "payload");
  const void *record  = forma_table_record_get(handle, agent, 0U);
  void       *writable;
  void       *element = NULL;
  uint32      count   = 0U;
  uint32      variant = 0U;

  F_TEST_REQUIRE(forma_field_uint_get(record, id) == UINT64_MAX_VAL - 1U);
  F_TEST_REQUIRE(nexus_strings_string_equals(forma_field_text_get(handle, record, name), "Ada"));
  F_TEST_REQUIRE(forma_field_list_get(handle, record, items, &count) != NULL && count == 2U);
  F_TEST_REQUIRE(forma_field_union_get(handle, record, payload, &variant) != NULL && variant == 2U);

  writable = forma_table_record_edit(handle, agent, 0U);
  F_TEST_OK(forma_field_text_set(handle, writable, name, "Ada"));
  F_TEST_OK(forma_field_list_append(handle, writable, items, &element));
  F_TEST_REQUIRE(element != NULL);
  F_TEST_REQUIRE(forma_field_list_edit(handle, writable, items, &count) != NULL && count == 3U);
  F_TEST_OK(forma_field_list_resize(handle, writable, items, 2U));
  F_TEST_OK(forma_field_union_select(handle, writable, payload, 2U, &element));
  F_TEST_REQUIRE(element != NULL);
}

static void f_test_record_paths(void) {
  FTestRuntime          test   = f_test_runtime_create();
  FormaTypeDefinitionID agent  = 0U;
  FormaTypeDefinitionID unused = 0U;
  FormaHandle          *handle;
  FormaRecord           ada;
  FormaRecord           bob;
  NexusPath             path;
  const char           *file;
  char                  source[2048];

  (void)nexus_strings_string_format_with_truncation(source, NEXUS_SIZEOF(source), "%s%s", f_test_record_defines, f_test_record_types);
  F_TEST_OK(forma_parser_declarations_register(test.runtime, source, &agent));
  F_TEST_REQUIRE(agent == f_test_type(test.runtime, "Agent"));
  (void)f_test_type(test.runtime, "Agent_mood");
  (void)f_test_type(test.runtime, "Agent_position");
  (void)f_test_type(test.runtime, "Agent_payload");
  F_TEST_FAILS(forma_parser_declarations_register(test.runtime, "enum Only { ONE };", &unused), GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND);

  handle = forma_handle_create(test.runtime);
  F_TEST_OK(forma_record_append(handle, agent, &ada));
  F_TEST_OK(forma_record_append(handle, agent, &bob));
  f_test_record_write(ada, bob);
  f_test_record_fields(test, agent, handle);

  /* The field calls left the union started over. */
  F_TEST_OK(forma_record_text_set(ada, "payload.item.name", "held"));

  file = f_test_path("f_record_tests.forma", &path);
  F_TEST_OK(forma_handle_save_as(handle, file));
  forma_handle_destroy(handle);

  f_test_record_commits(test, agent, file);
  f_test_runtime_destroy(test);
}

/* A large integer turned into a real loses digits, which a commit must not do silently. */
static void f_test_record_precision(void) {
  FTestRuntime          before     = f_test_runtime_create();
  FTestRuntime          after      = f_test_runtime_create();
  FormaTypeDefinitionID type       = 0U;
  FormaTypeDefinitionID changed    = 0U;
  FormaOpenDescriptor   descriptor = {FOM_WRITE, FVL_STRUCTURE, FALSE};
  FormaHandle          *handle;
  FormaRecord           record;
  NexusPath             path;
  const char           *file;

  F_TEST_OK(forma_parser_declarations_register(before.runtime, "struct Big { uint64_t value; };", &type));
  F_TEST_OK(forma_parser_declarations_register(after.runtime, "struct Big { double value; };", &changed));

  handle = forma_handle_create(before.runtime);
  F_TEST_OK(forma_record_append(handle, type, &record));
  F_TEST_OK(forma_record_uint_set(record, "value", ((uint64)1U << 53U) + 1U));
  file = f_test_path("f_record_precision.forma", &path);
  F_TEST_OK(forma_handle_save_as(handle, file));
  forma_handle_destroy(handle);

  handle = NULL;
  F_TEST_OK(forma_handle_open(after.runtime, file, &descriptor, &handle));

  if (handle != NULL) {
    record = forma_record_make(handle, changed, 0U);
    F_TEST_REQUIRE(forma_record_real_get(record, "value") == 9007199254740992.0);
    F_TEST_FAILS(forma_handle_commit(handle), GLOBAL_FORMA_HANDLE_DATA_LOSS);
    forma_handle_destroy(handle);
  }

  f_test_runtime_destroy(before);
  f_test_runtime_destroy(after);
}

static void f_test_record_texts(void) {
  static const char *const paths[]  = {"name", "mood", "badge.code"};
  static const char *const values[] = {"Ada", "ALERT", "A-1"};
  static const char *const partly[] = {NULL, "CALM", NULL};
  static const char *const wrong[]  = {"Bob", "ANGRY", "B-2"};

  FTestRuntime          test = f_test_runtime_create();
  FormaTypeDefinitionID type = 0U;
  FormaHandle          *handle;
  FormaRecord           person;

  F_TEST_OK(forma_parser_declarations_register(test.runtime, f_test_record_person, &type));
  handle = forma_handle_create(test.runtime);
  F_TEST_OK(forma_record_append(handle, type, &person));

  F_TEST_OK(forma_record_texts_set(person, paths, values, 3U));
  F_TEST_REQUIRE(f_test_record_text_is(person, "name", "Ada"));
  F_TEST_REQUIRE(f_test_record_text_is(person, "mood", "ALERT"));
  F_TEST_REQUIRE(f_test_record_text_is(person, "badge.code", "A-1"));

  /* NULL leaves a field as it is. */
  F_TEST_OK(forma_record_texts_set(person, paths, partly, 3U));
  F_TEST_REQUIRE(f_test_record_text_is(person, "name", "Ada"));
  F_TEST_REQUIRE(f_test_record_text_is(person, "mood", "CALM"));
  F_TEST_REQUIRE(f_test_record_text_is(person, "badge.code", "A-1"));

  /* The first failure stops the call, with what came before it written. */
  F_TEST_FAILS(forma_record_texts_set(person, paths, wrong, 3U), GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND);
  F_TEST_REQUIRE(f_test_record_text_is(person, "name", "Bob"));
  F_TEST_REQUIRE(f_test_record_text_is(person, "mood", "CALM"));
  F_TEST_REQUIRE(f_test_record_text_is(person, "badge.code", "A-1"));

  forma_handle_destroy(handle);
  f_test_runtime_destroy(test);
}

static void f_test_record_find(void) {
  static const char *const paths[]     = {"name", "badge.code"};
  static const char *const people[][2] = {{"Ada", "A-1"}, {"Bob", "B-2"}, {"Ada", "C-3"}, {"", "D-4"}};

  FTestRuntime          test = f_test_runtime_create();
  FormaTypeDefinitionID type = 0U;
  FormaHandle          *handle;
  FormaRecord           person;
  FormaRecord           found;
  uint32                i;

  F_TEST_OK(forma_parser_declarations_register(test.runtime, f_test_record_person, &type));
  handle = forma_handle_create(test.runtime);
  F_TEST_REQUIRE(!forma_record_text_find(handle, type, "name", "Ada", 0U, &found));

  for (i = 0U; i < 4U; i++) {
    F_TEST_OK(forma_record_append(handle, type, &person));
    F_TEST_OK(forma_record_texts_set(person, paths, people[i], 2U));
  }

  found = forma_record_make(handle, type, 99U);
  F_TEST_REQUIRE(!forma_record_text_find(handle, type, "name", "Ad", 0U, &found));
  F_TEST_REQUIRE(found.index == 99U);

  F_TEST_REQUIRE(forma_record_text_find(handle, type, "badge.code", "B-2", 0U, &found));
  F_TEST_REQUIRE(found.index == 1U && found.type == type && found.handle == handle);
  F_TEST_REQUIRE(forma_record_text_find(handle, type, "name", "", 0U, &found) && found.index == 3U);

  /* Starting past a match gives the next one. */
  F_TEST_REQUIRE(forma_record_text_find(handle, type, "name", "Ada", 0U, &found) && found.index == 0U);
  F_TEST_REQUIRE(forma_record_text_find(handle, type, "name", "Ada", found.index + 1U, &found) && found.index == 2U);
  F_TEST_REQUIRE(!forma_record_text_find(handle, type, "name", "Ada", found.index + 1U, &found));

  /* A removed record is not found. */
  F_TEST_OK(forma_table_record_remove(handle, type, 0U));
  F_TEST_REQUIRE(forma_record_text_find(handle, type, "name", "Ada", 0U, &found) && found.index == 2U);

  forma_handle_destroy(handle);
  f_test_runtime_destroy(test);
}

int main(void) {
  f_test_record_find();
  f_test_record_texts();
  f_test_record_paths();
  f_test_record_precision();

  return f_test_failures == 0 ? 0 : 1;
}
