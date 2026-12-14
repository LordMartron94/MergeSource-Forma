#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"

#include "f_codegen_generated.h"

/* A runtime set up by the generated registration, used through the generated structs and accessors. */
static void f_test_accessors(const char *file) {
  FTestRuntime test = f_test_runtime_create();
  GameTypes    types;
  FormaHandle *handle;
  Agent       *agent;
  const Agent *read;
  Item        *item;
  int32       *score;
  uint32       index = 0U;
  uint32       i;

  nexus_memory_bytes_clear(&types, NEXUS_SIZEOF(types));
  F_TEST_OK(game_types_register(test.runtime, &types));

  /* Registering again finds what is there. */
  F_TEST_OK(game_types_register(test.runtime, &types));

  handle = forma_handle_create(test.runtime);
  F_TEST_OK(game_agent_append(handle, &types, &index));
  agent = game_agent_edit(handle, &types, index);
  F_TEST_REQUIRE(agent != NULL);
  if (agent == NULL) {
    return;
  }

  F_TEST_REQUIRE(agent->awake == TRUE && agent->position[0] == 1.0 && agent->position[2] == 3.0 && agent->mood == Mood_MOOD_CALM);
  F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(handle, agent->name), "nobody"));

  agent->id         = 17U;
  agent->mood       = Mood_MOOD_ALERT;
  agent->grid[1][3] = -5;
  agent->friend_of  = forma_reference_make(index);
  agent->big.hi     = 99U;
  agent->energy     = (f_real)2.5;
  F_TEST_OK(forma_string_set(handle, &agent->name, "Ada"));
  F_TEST_OK(forma_string_set(handle, &agent->held.name, "lamp"));

  for (i = 0U; i < 10U; i++) {
    F_TEST_OK(game_agent_items_append(handle, &types, agent, &item));
    F_TEST_REQUIRE(item->weight == 1.5f);
    item->weight = (real32)i;
    F_TEST_OK(forma_string_set(handle, &item->name, "coin"));
    F_TEST_OK(game_agent_scores_append(handle, &types, agent, &score));
    *score = (int32)i * 7;
  }

  F_TEST_OK(game_payload_words_select(handle, &types, &agent->payload));
  F_TEST_REQUIRE(agent->payload.variant == Payload_variant_words);
  F_TEST_OK(forma_string_set(handle, &agent->payload.as.words, "said"));
  F_TEST_OK(game_payload_item_select(handle, &types, &agent->payload));
  F_TEST_OK(forma_string_set(handle, &agent->payload.as.item.name, "boxed"));

  F_TEST_OK(forma_handle_root_set(handle, types.Agent, index));
  F_TEST_OK(forma_verify_handle(handle));
  F_TEST_OK(forma_handle_save_as(handle, file));
  forma_handle_destroy(handle);

  F_TEST_OK(forma_handle_open(test.runtime, file, NULL, &handle));
  if (handle != NULL) {
    read = game_agent_get(handle, &types, 0U);
    F_TEST_REQUIRE(read != NULL);

    if (read != NULL) {
      const Item  *items  = game_agent_items_get(handle, &types, read);
      const int32 *scores = game_agent_scores_get(handle, &types, read);

      F_TEST_REQUIRE(read->id == 17U && read->grid[1][3] == -5 && read->big.hi == 99U && read->energy == (f_real)2.5);
      F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(handle, read->name), "Ada"));
      F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(handle, read->held.name), "lamp"));
      F_TEST_REQUIRE(read->items.count == 10U && items != NULL && items[9].weight == 9.0f);
      F_TEST_REQUIRE(read->scores.count == 10U && scores != NULL && scores[9] == 63);
      F_TEST_REQUIRE(nexus_strings_string_equals(forma_string_get(handle, read->payload.as.item.name), "boxed"));
    }

    forma_handle_destroy(handle);
  }

  f_test_runtime_destroy(test);
}

/* The types registered from the source are the same as the generated ones: nothing converts. */
static void f_test_matches_source(const char *file) {
  FTestRuntime test = f_test_runtime_create();
  GameTypes    types;
  FormaHandle *handle;
  NexusPath    path   = nexus_filesystem_path_create(FORMA_TEST_SOURCE);
  char        *source = NULL;
  uint_large   length = 0U;

  F_TEST_OK(nexus_filesystem_text_read_allocated(&path, &source, &length));
  if (source == NULL) {
    return;
  }

  F_TEST_OK(forma_parser_declarations_register(test.runtime, source, NULL));
  nexus_memory_deallocate(source);

  nexus_memory_bytes_clear(&types, NEXUS_SIZEOF(types));
  F_TEST_OK(game_types_register(test.runtime, &types));

  F_TEST_OK(forma_handle_open(test.runtime, file, NULL, &handle));
  if (handle != NULL) {
    const Agent *read = game_agent_get(handle, &types, 0U);

    F_TEST_REQUIRE(!forma_handle_data_loss_get(handle));
    F_TEST_REQUIRE(read != NULL && read->id == 17U && read->items.count == 10U);
    forma_handle_destroy(handle);
  }

  f_test_runtime_destroy(test);
}

int main(void) {
  NexusPath   path;
  const char *file = f_test_path("codegen.forma", &path);

  f_test_accessors(file);
  f_test_matches_source(file);

  return f_test_failures == 0 ? 0 : 1;
}
