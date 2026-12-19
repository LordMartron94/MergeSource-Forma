#pragma once

#include <nexus.h>
#include <echo.h>
#include <logos.h>

#include "../../src/interface/fi_internal.h"

/* A small harness of the interface tests. It does not use f_test.h, which needs the document runtime that the interface library does not link. */

static int fi_test_failures = 0;

#define FI_TEST_REQUIRE(condition)                                                                                                                   \
  do {                                                                                                                                               \
    if (!(condition)) {                                                                                                                              \
      (void)nexus_stdio_stderr_write_formatted("%s:%d: %s\n", __FILE__, __LINE__, #condition);                                                       \
      fi_test_failures++;                                                                                                                            \
    }                                                                                                                                                \
  } while (0)

/* Requires a condition and names the fixture it concerns when it fails. */
#define FI_TEST_REQUIRE_FOR(condition, name)                                                                                                         \
  do {                                                                                                                                               \
    if (!(condition)) {                                                                                                                              \
      (void)nexus_stdio_stderr_write_formatted("%s:%d: %s: %s\n", __FILE__, __LINE__, (name), #condition);                                           \
      fi_test_failures++;                                                                                                                            \
    }                                                                                                                                                \
  } while (0)

typedef struct FiTestContext {
  EchoRuntime           *echo;
  LogosRuntime          *logos;
  FormaInterfaceGrammar *grammar;
} FiTestContext;

/* Creates the Logos runtime and the grammar: the built-in one, or the Genesis file given. */
static NEXUS_MAYBE_UNUSED FiTestContext fi_test_context_create(const char *override_path) {
  FiTestContext context;
  NexusError   *error;

  error = echo_runtime_create(NULL, &context.echo);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "echo_runtime_create failed");
  context.logos = logos_runtime_create(context.echo, NULL);
  error         = forma_interface_grammar_create(context.logos, override_path, &context.grammar);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "forma_interface_grammar_create failed");

  return context;
}

static NEXUS_MAYBE_UNUSED void fi_test_context_destroy(FiTestContext *context) {
  NexusError *error;

  forma_interface_grammar_destroy(context->grammar);
  logos_runtime_destroy(context->logos);
  error = echo_runtime_close(context->echo);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "echo_runtime_close failed");
  echo_runtime_destroy(context->echo);
}

/* Parses text; the tree is destroyed by the caller. A parse that fails with an error returns NULL. */
static LParserTree *fi_test_parse(const FiTestContext *context, const char *text, uint_large size) {
  LParserTree *tree;
  NexusError  *error;

  error = forma_interface_grammar_source_parse(context->grammar, (const byte *)text, size, &tree);

  return error->code == GLOBAL_NEXUS_ERROR_SUCCESS ? tree : NULL;
}

/* A tree is accepted when its parse ended in LPS_ACCEPTED and nothing was diagnosed. */
static NEXUS_MAYBE_UNUSED boolean fi_test_tree_accepted(const LParserTree *tree) {
  return tree != NULL && logos_language_tooling_parsing_syntax_tree_status_get(tree) == LPS_ACCEPTED &&
         logos_language_tooling_parsing_syntax_tree_diagnostic_count_get(tree) == 0;
}

/* Parses text and reports whether it is accepted. */
static NEXUS_MAYBE_UNUSED boolean fi_test_source_accepted(const FiTestContext *context, const char *text) {
  LParserTree *tree;
  boolean      accepted;

  tree     = fi_test_parse(context, text, nexus_strings_string_length_get(text));
  accepted = fi_test_tree_accepted(tree);

  if (tree != NULL) {
    logos_language_tooling_parsing_syntax_tree_destroy(tree);
  }

  return accepted;
}

/* Whitespace and comments are the grammar's global trivia; a shape leaves them out. */
static NEXUS_MAYBE_UNUSED boolean fi_test_node_is_trivia(const LParserTree *tree, const LParserGreenNode *node) {
  const char *label;

  label = logos_language_tooling_parsing_syntax_green_node_label_get(tree, node);

  return label != NULL && (nexus_strings_string_equals(label, "trivia") || nexus_strings_string_equals(label, "whitespace") ||
                           nexus_strings_string_equals(label, "line_comment"));
}

/* Writes a node as an s-expression: rules and operators as (label children), tokens as their text. */
static NEXUS_MAYBE_UNUSED void fi_test_shape_write(const LParserTree *tree, const LParserGreenNode *node, NexusStringBuilder *out) {
  const LParserGreenAlternative *alternative;
  LParserGreenKind               kind;
  const char                    *label;
  const byte                    *text;
  uint_large                     size;
  uint32                         i;
  boolean                        wrapped;

  if (fi_test_node_is_trivia(tree, node)) {
    return;
  }

  kind    = logos_language_tooling_parsing_syntax_green_node_kind_get(node);
  label   = logos_language_tooling_parsing_syntax_green_node_label_get(tree, node);
  wrapped = (kind == LPGK_RULE || kind == LPGK_EXPRESSION) && label != NULL;

  if (kind == LPGK_TOKEN) {
    text = logos_language_tooling_parsing_syntax_green_node_text_get(tree, node, &size);
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_bytes(out, text, size)->code == GLOBAL_NEXUS_ERROR_SUCCESS, "append failed");

    return;
  }

  if (wrapped) {
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_formatted(out, "(%s", label)->code == GLOBAL_NEXUS_ERROR_SUCCESS,
                                "append failed");
  }

  alternative = logos_language_tooling_parsing_syntax_green_node_alternative_first_get(tree, node);

  for (i = 0; alternative != NULL && i < logos_language_tooling_parsing_syntax_alternative_child_count_get(alternative); i++) {
    const LParserGreenNode *child;
    NexusStringBuilder      part;

    child = logos_language_tooling_parsing_syntax_alternative_child_get(tree, alternative, i);
    part  = nexus_strings_string_builder_create_growable(32);
    fi_test_shape_write(tree, child, &part);

    if (part.length != 0U) {
      if (wrapped || out->length != 0U) {
        NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append(out, " ")->code == GLOBAL_NEXUS_ERROR_SUCCESS, "append failed");
      }

      NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append(out, part.buffer)->code == GLOBAL_NEXUS_ERROR_SUCCESS, "append failed");
    }

    nexus_strings_string_builder_destroy(&part);
  }

  if (wrapped) {
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append(out, ")")->code == GLOBAL_NEXUS_ERROR_SUCCESS, "append failed");
  }
}
