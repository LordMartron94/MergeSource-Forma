#pragma once

#include "./f_test.h"

/* The types the document tests share. */
static const char *const f_test_world_source = "enum Mood { CALM, ALERT = 4 };\n"
                                               "struct Item { char *name; float weight FORMA_DEFAULT(1.5) FORMA_UNIT(\"kg\"); };\n"
                                               "union Payload { int64_t number; char *words; struct Item item; };\n"
                                               "struct Agent {\n"
                                               "  uint32_t id;\n"
                                               "  char *name FORMA_DEFAULT(\"nobody\");\n"
                                               "  enum Mood mood;\n"
                                               "  bool awake FORMA_DEFAULT(true);\n"
                                               "  double position[3] FORMA_DEFAULT((1, 2.5, -3));\n"
                                               "  list<struct Item> items;\n"
                                               "  list<list<int32_t>> rows;\n"
                                               "  ref<Agent> friend_of;\n"
                                               "  union Payload payload;\n"
                                               "};\n";

typedef struct FTestWorld {
  FormaTypeDefinitionID agent;
  FormaTypeDefinitionID item;
  FormaTypeDefinitionID payload;
  FormaTypeDefinitionID items_list;
  FormaTypeDefinitionID rows_list;
  FormaTypeDefinitionID row_list;

  FormaField id;
  FormaField name;
  FormaField mood;
  FormaField awake;
  FormaField position;
  FormaField items;
  FormaField rows;
  FormaField friend_of;
  FormaField payload_field;
  FormaField item_name;
  FormaField item_weight;

  uint32 agent_size;
  uint32 item_size;
  uint32 payload_offset; /* of a variant within the union */
} FTestWorld;

/* Registers a version of the shared types; every version keeps the names used here. */
static NEXUS_MAYBE_UNUSED FTestWorld f_test_world_register_source(FormaRuntime *runtime, const char *source) {
  FormaTypeDefinition definition;
  FTestWorld          world;

  nexus_memory_bytes_clear(&world, NEXUS_SIZEOF(world));
  F_TEST_OK(forma_parser_declarations_register(runtime, source));

  world.agent   = f_test_type(runtime, "Agent");
  world.item    = f_test_type(runtime, "Item");
  world.payload = f_test_type(runtime, "Payload");

  world.id            = f_test_field(runtime, world.agent, "id");
  world.name          = f_test_field(runtime, world.agent, "name");
  world.mood          = f_test_field(runtime, world.agent, "mood");
  world.awake         = f_test_field(runtime, world.agent, "awake");
  world.position      = f_test_field(runtime, world.agent, "position");
  world.items         = f_test_field(runtime, world.agent, "items");
  world.rows          = f_test_field(runtime, world.agent, "rows");
  world.friend_of     = f_test_field(runtime, world.agent, "friend_of");
  world.payload_field = f_test_field(runtime, world.agent, "payload");
  world.item_name     = f_test_field(runtime, world.item, "name");
  world.item_weight   = f_test_field(runtime, world.item, "weight");

  world.items_list = world.items.type_definition_id;
  world.rows_list  = world.rows.type_definition_id;

  F_TEST_OK(forma_runtime_type_definition_get(runtime, world.rows_list, &definition));
  world.row_list = definition.info.list.element;
  F_TEST_OK(forma_runtime_type_definition_get(runtime, world.agent, &definition));
  world.agent_size = definition.size;
  F_TEST_OK(forma_runtime_type_definition_get(runtime, world.item, &definition));
  world.item_size = definition.size;
  F_TEST_OK(forma_runtime_type_definition_get(runtime, world.payload, &definition));
  world.payload_offset = definition.info.t_struct.offsets[0];

  return world;
}

static NEXUS_MAYBE_UNUSED FTestWorld f_test_world_register(FormaRuntime *runtime) {
  return f_test_world_register_source(runtime, f_test_world_source);
}

#define F_TEST_TEXT(record, field) ((FormaText *)forma_field_pointer_get((record), (field)))
#define F_TEST_LIST(record, field) ((FormaList *)forma_field_pointer_get((record), (field)))

/* Fills a document with count agents, each with items, rows and a payload that depend on its index. */
static NEXUS_MAYBE_UNUSED void f_test_world_fill(FormaHandle *handle, const FTestWorld *world, uint32 count) {
  uint32 i;

  for (i = 0U; i < count; i++) {
    char             text[64];
    byte            *agent;
    void            *element;
    FormaRecordIndex index = 0U;
    uint32           j;

    F_TEST_OK(forma_table_record_append(handle, world->agent, &index));
    agent = (byte *)forma_table_record_edit(handle, world->agent, index);
    F_TEST_REQUIRE(agent != NULL);

    forma_field_number_set(agent, world->id, (real64)index);
    forma_field_number_set(agent, world->mood, i % 2U == 0U ? 0.0 : 4.0);
    forma_field_number_set(agent, world->friend_of, (real64)forma_reference_make(i == 0U ? 0U : index - 1U));
    (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "agent %u", index);
    F_TEST_OK(forma_string_set(handle, F_TEST_TEXT(agent, world->name), text));

    for (j = 0U; j < i % 5U; j++) {
      F_TEST_OK(forma_list_append(handle, world->items_list, F_TEST_LIST(agent, world->items), &element));
      (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "item %u of %u", j, index);
      F_TEST_OK(forma_string_set(handle, F_TEST_TEXT(element, world->item_name), text));
      forma_field_number_set(element, world->item_weight, (real64)(index + j));
    }

    for (j = 0U; j < i % 3U; j++) {
      FormaList *row;
      uint32     k;

      F_TEST_OK(forma_list_append(handle, world->rows_list, F_TEST_LIST(agent, world->rows), &element));
      row = (FormaList *)element;

      for (k = 0U; k <= j; k++) {
        F_TEST_OK(forma_list_append(handle, world->row_list, row, &element));
        *(int32 *)element = (int32)((index * 100U) + ((FormaRecordIndex)j * 10U) + k);
      }
    }

    F_TEST_OK(forma_union_select(handle, world->payload, forma_field_pointer_get(agent, world->payload_field), i % 3U));

    {
      byte *payload = (byte *)forma_field_pointer_get(agent, world->payload_field) + world->payload_offset;

      if (i % 3U == 0U) {
        *(int64 *)(void *)payload = -(int64)index;
      } else if (i % 3U == 1U) {
        (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "words %u", index);
        F_TEST_OK(forma_string_set(handle, (FormaText *)(void *)payload, text));
      } else {
        F_TEST_OK(forma_string_set(handle, F_TEST_TEXT(payload, world->item_name), "held"));
      }
    }
  }
}

/* Checks everything f_test_world_fill wrote for the agent at index i. */
static NEXUS_MAYBE_UNUSED void f_test_world_check(const FormaHandle *handle, const FTestWorld *world, uint32 i) {
  const byte *agent = (const byte *)forma_table_record_get(handle, world->agent, i);
  const byte *payload;
  const byte *items;
  FormaList   list;
  char        text[64];
  uint32      j;

  F_TEST_REQUIRE(agent != NULL);
  if (agent == NULL) {
    return;
  }

  F_TEST_REQUIRE(forma_field_number_get(agent, world->id) == (real64)i);
  F_TEST_REQUIRE(forma_field_number_get(agent, world->mood) == (i % 2U == 0U ? 0.0 : 4.0));
  F_TEST_REQUIRE(forma_field_number_get(agent, world->awake) == 1.0);
  F_TEST_REQUIRE(((const real64 *)(const void *)(agent + world->position.offset))[1] == 2.5);
  F_TEST_REQUIRE(forma_field_number_get(agent, world->friend_of) == (real64)forma_reference_make(i == 0U ? 0U : i - 1U));
  (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "agent %u", i);
  F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(handle, *(const FormaText *)(const void *)(agent + world->name.offset)), text));

  list  = *(const FormaList *)(const void *)(agent + world->items.offset);
  items = (const byte *)forma_list_get(handle, world->items_list, list);
  F_TEST_REQUIRE(list.count == i % 5U);

  for (j = 0U; j < list.count && items != NULL; j++) {
    const byte *item = items + ((uint_large)j * world->item_size);

    (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "item %u of %u", j, i);
    F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(handle, *(const FormaText *)(const void *)(item + world->item_name.offset)), text));
    F_TEST_REQUIRE(forma_field_number_get(item, world->item_weight) == (real64)(i + j));
  }

  list  = *(const FormaList *)(const void *)(agent + world->rows.offset);
  items = (const byte *)forma_list_get(handle, world->rows_list, list);
  F_TEST_REQUIRE(list.count == i % 3U);

  for (j = 0U; j < list.count && items != NULL; j++) {
    FormaList    row     = ((const FormaList *)(const void *)items)[j];
    const int32 *numbers = (const int32 *)forma_list_get(handle, world->row_list, row);

    F_TEST_REQUIRE(row.count == j + 1U);
    F_TEST_REQUIRE(numbers != NULL && numbers[j] == (int32)((i * 100U) + (j * 10U) + j));
  }

  payload = agent + world->payload_field.offset;
  F_TEST_REQUIRE(*(const uint32 *)(const void *)payload == i % 3U);
  payload += world->payload_offset;

  if (i % 3U == 0U) {
    F_TEST_REQUIRE(*(const int64 *)(const void *)payload == -(int64)i);
  } else if (i % 3U == 1U) {
    (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "words %u", i);
    F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(handle, *(const FormaText *)(const void *)payload), text));
  } else {
    F_TEST_REQUIRE(
        nexus_strings_string_equals(forma_string_get(handle, *(const FormaText *)(const void *)(payload + world->item_name.offset)), "held"));
  }
}
