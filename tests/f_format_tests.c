#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"
#include "./f_world.h"

static const char *f_test_write(const FormaHandle *handle, NexusStringBuilder *builder) {
  *builder = nexus_strings_string_builder_create_growable(4096U);
  F_TEST_OK(forma_format_write(handle, builder));

  return nexus_strings_string_builder_string_get(builder);
}

/* Writing, reading and writing again gives the same text and the same values. */
static void f_test_round_trip(FormaRuntime *runtime, const FTestWorld *world) {
  NexusStringBuilder first;
  NexusStringBuilder second;
  FormaHandle       *handle = forma_handle_create(runtime);
  FormaHandle       *read   = NULL;
  const char        *text;
  uint32             i;

  f_test_world_fill(handle, world, 40U);
  F_TEST_OK(forma_table_record_remove(handle, world->agent, 3U));
  F_TEST_OK(forma_table_record_remove(handle, world->agent, 39U));
  F_TEST_OK(forma_handle_root_set(handle, world->agent, 5U));
  text = f_test_write(handle, &first);

  F_TEST_OK(forma_format_read(runtime, text, &read));
  if (read != NULL) {
    FormaTypeDefinitionID root  = 0U;
    uint32                index = 0U;

    F_TEST_REQUIRE(forma_table_record_count_get(read, world->agent) == 38U);
    F_TEST_REQUIRE(!forma_table_record_is_live(read, world->agent, 3U));
    F_TEST_REQUIRE(forma_handle_root_get(read, &root, &index) && root == world->agent && index == 5U);

    for (i = 4U; i < 39U; i++) {
      f_test_world_check(read, world, i);
    }

    F_TEST_OK(forma_verify_handle(read));
    F_TEST_REQUIRE(nexus_strings_string_equals(f_test_write(read, &second), text));
    nexus_strings_string_builder_destroy(&second);

    /* A runtime that has none of the types takes them from the text. */
    {
      FTestRuntime other = f_test_runtime_create();
      FormaHandle *fresh = NULL;

      F_TEST_OK(forma_format_read(other.runtime, text, &fresh));
      if (fresh != NULL) {
        F_TEST_REQUIRE(nexus_strings_string_equals(f_test_write(fresh, &second), text));
        nexus_strings_string_builder_destroy(&second);
        forma_handle_destroy(fresh);
      }

      f_test_runtime_destroy(other);
    }

    forma_handle_destroy(read);
  }

  nexus_strings_string_builder_destroy(&first);
  forma_handle_destroy(handle);
}

static void f_test_values(FormaRuntime *runtime) {
  static const char *const awkward = "quote \" backslash \\ newline \n tab \t bell \a delete \x7f caf\xc3\xa9 end";
  NexusStringBuilder       builder;
  FormaHandle             *handle;
  FormaHandle             *read = NULL;
  FormaTypeDefinitionID    edge;
  const byte              *record;
  byte                    *written;
  uint32                   index = 0U;
  const char              *text;

  F_TEST_OK(forma_parser_declarations_register(
      runtime, "typedef uint32_t Handle FORMA_STRICT;\n"
               "FORMA_OPAQUE(Guid, 8, 4);\n"
               "struct Edge { double a; double b; double c; float d; int64_t low; uint64_t high; int8_t small; char *words;\n"
               "  float half[2] FORMA_DEFAULT((0.5, 0.5)); Handle handle; Guid guid; uint128 big; };"));
  edge   = f_test_type(runtime, "Edge");
  handle = forma_handle_create(runtime);
  F_TEST_OK(forma_table_record_append(handle, edge, &index));
  written = (byte *)forma_table_record_edit(handle, edge, index);

  forma_field_number_set(written, f_test_field(runtime, edge, "small"), -1000.0);
  *(real64 *)(void *)(written + f_test_field(runtime, edge, "a").offset)    = 0.1;
  *(real64 *)(void *)(written + f_test_field(runtime, edge, "b").offset)    = 1.0e308 * 10.0;
  *(real64 *)(void *)(written + f_test_field(runtime, edge, "c").offset)    = -5e-324;
  *(real32 *)(void *)(written + f_test_field(runtime, edge, "d").offset)    = 1.0f / 3.0f;
  *(int64 *)(void *)(written + f_test_field(runtime, edge, "low").offset)   = INT64_MIN_VAL;
  *(uint64 *)(void *)(written + f_test_field(runtime, edge, "high").offset) = UINT64_MAX_VAL;
  *(uint32 *)(void *)(written + f_test_field(runtime, edge, "guid").offset) = 0xDEADBEEFU;
  F_TEST_OK(forma_string_set(handle, (FormaText *)(void *)(written + f_test_field(runtime, edge, "words").offset), awkward));

  text = f_test_write(handle, &builder);
  F_TEST_OK(forma_format_read(runtime, text, &read));

  if (read != NULL) {
    record = (const byte *)forma_table_record_get(read, edge, 0U);
    F_TEST_REQUIRE(record != NULL);

    if (record != NULL) {
      F_TEST_REQUIRE(nexus_memory_bytes_equal(record, written, (uint_large)f_test_field(runtime, edge, "words").offset));
      F_TEST_REQUIRE(nexus_strings_string_equals(
          forma_string_get(read, *(const FormaText *)(const void *)(record + f_test_field(runtime, edge, "words").offset)), awkward));
      F_TEST_REQUIRE(
          nexus_memory_bytes_equal(record + f_test_field(runtime, edge, "half").offset, written + f_test_field(runtime, edge, "half").offset, 8U));
      F_TEST_REQUIRE(*(const uint32 *)(const void *)(record + f_test_field(runtime, edge, "guid").offset) == 0xDEADBEEFU);
    }

    forma_handle_destroy(read);
  }

  nexus_strings_string_builder_destroy(&builder);
  forma_handle_destroy(handle);
}

/*
Whole numbers take a shorter road than other reals when written, and text is gathered in chunks,
so the edges of both are pinned: the spelling each number gets, and a text far larger than a chunk.
*/
static void f_test_numbers(FormaRuntime *runtime) {
  static const real64      values[] = {0.0, -0.0, 1.0, -1.0, 999999999.0, -999999999.0, 1000000000.0, -1000000000.0, 0.5, 16777216.0};
  static const char *const spelled  = ".all = {0, -0, 1, -1, 999999999, -999999999, 1000000000, -1000000000, 0.5, 16777216}";
  NexusStringBuilder       builder;
  FormaHandle             *handle;
  FormaHandle             *read = NULL;
  FormaTypeDefinitionID    numbers;
  byte                    *record;
  char                    *words;
  uint32                   offset;
  uint32                   index = 0U;
  uint32                   i;
  uint32                   j;
  const char              *text;

  F_TEST_OK(forma_parser_declarations_register(runtime, "struct Numbers { double all[10]; char *words; };"));
  numbers = f_test_type(runtime, "Numbers");
  handle  = forma_handle_create(runtime);
  words   = (char *)nexus_memory_allocate(20001U);

  for (i = 0U; i < 20000U; i++) {
    words[i] = (char)('a' + (i % 26U));
  }

  words[20000] = '\0';

  for (i = 0U; i < 300U; i++) {
    F_TEST_OK(forma_table_record_append(handle, numbers, &index));
    record = (byte *)forma_table_record_edit(handle, numbers, index);
    offset = f_test_field(runtime, numbers, "all").offset;
    nexus_memory_bytes_copy(values, record + offset, NEXUS_SIZEOF(values));
    offset = f_test_field(runtime, numbers, "words").offset;
    F_TEST_OK(forma_string_set(handle, (FormaText *)(void *)(record + offset), i == 150U ? words : "w"));
  }

  text = f_test_write(handle, &builder);
  F_TEST_REQUIRE(nexus_strings_string_find(text, spelled) != NULL);
  F_TEST_OK(forma_format_read(runtime, text, &read));

  if (read != NULL) {
    offset = f_test_field(runtime, numbers, "all").offset;

    for (j = 0U; j < 300U; j++) {
      const byte *read_record = (const byte *)forma_table_record_get(read, numbers, j);

      F_TEST_REQUIRE(read_record != NULL && nexus_memory_bytes_equal(read_record + offset, values, NEXUS_SIZEOF(values)));
    }

    record = (byte *)forma_table_record_edit(read, numbers, 150U);
    offset = f_test_field(runtime, numbers, "words").offset;
    F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(read, *(const FormaText *)(const void *)(record + offset)), words));
    forma_handle_destroy(read);
  }

  nexus_memory_deallocate(words);
  nexus_strings_string_builder_destroy(&builder);
  forma_handle_destroy(handle);
}

/* Each mistake fails with its code and a line number, and gives no document. */
static void f_test_errors(FormaRuntime *runtime) {
  static const char *const declarations = "struct Bounded { int32_t n FORMA_RANGE(1, 10); char *s; };\n";

  static const char *const bodies[] = {
      "records Bounded { [0] = {.n = 11}, }",
      "records Bounded { [0] = {.m = 1}, }",
      "records Missing { }",
      "records Bounded { [0] = {.n = } }",
      "records Bounded { [0] = {.s = unquoted} }",
      "records Bounded { [0] = {.s = \"open} }",
      "records Bounded { [0] = {.n = 1} } records Bounded { }",
      "records Bounded { [99999999] = {.n = 1} }",
      "root Bounded 4",
      "nonsense",
  };

  NexusErrorCode codes[10];
  uint32         i;

  codes[0] = GLOBAL_FORMA_SOURCE_VALUE_OUT_OF_RANGE;
  codes[1] = GLOBAL_FORMA_SOURCE_UNKNOWN_NAME;
  codes[2] = GLOBAL_FORMA_SOURCE_UNKNOWN_NAME;
  codes[3] = GLOBAL_FORMA_SOURCE_SYNTAX;
  codes[4] = GLOBAL_FORMA_SOURCE_SYNTAX;
  codes[5] = GLOBAL_FORMA_SOURCE_SYNTAX;
  codes[6] = GLOBAL_FORMA_SOURCE_SYNTAX;
  codes[7] = GLOBAL_FORMA_SOURCE_VALUE_OUT_OF_RANGE;
  codes[8] = GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND;
  codes[9] = GLOBAL_FORMA_SOURCE_SYNTAX;

  for (i = 0U; i < 10U; i++) {
    char         text[512];
    FormaHandle *handle = NULL;
    NexusError  *error;

    (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "%s%s", declarations, bodies[i]);
    error = forma_format_read(runtime, text, &handle);

    if (error->code != codes[i] || handle != NULL) {
      (void)nexus_stdio_stderr_write_formatted("case %u: %s\n", i, bodies[i]);
      f_test_error_report(error, __FILE__, __LINE__);
    }
  }
}

int main(void) {
  FTestRuntime test  = f_test_runtime_create();
  FTestWorld   world = f_test_world_register(test.runtime);

  f_test_round_trip(test.runtime, &world);
  f_test_values(test.runtime);
  f_test_numbers(test.runtime);
  f_test_errors(test.runtime);

  f_test_runtime_destroy(test);

  return f_test_failures == 0 ? 0 : 1;
}
