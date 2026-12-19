#include <nexus.h>
#include <logos.h>

#include "../../src/interface/fi_internal.h"
#include "./fi_test.h"

#ifndef FORMA_INTERFACE_TEST_GRAMMAR
#  error "FORMA_INTERFACE_TEST_GRAMMAR must name spec/fidl.gen"
#endif
#ifndef FORMA_INTERFACE_TEST_SPECIFICATION
#  error "FORMA_INTERFACE_TEST_SPECIFICATION must name FIDL.md"
#endif
#ifndef FORMA_INTERFACE_TEST_WRONG_GRAMMAR
#  error "FORMA_INTERFACE_TEST_WRONG_GRAMMAR must name a Genesis grammar of another language"
#endif

#define FI_PRODUCTIONS_MAX 64U
#define FI_NAME_MAX        48U

/* A source file with one module line in front of the text under test. */
#define H "module M; "

typedef struct FiProductions {
  char   names[FI_PRODUCTIONS_MAX][FI_NAME_MAX];
  uint32 count;
} FiProductions;

/* One production of the EBNF, a source that must be accepted and builds a node of that production, and one that must be rejected. */
typedef struct FiFixture {
  const char *production;
  const char *accepted;
  const char *rejected;
} FiFixture;

typedef struct FiVector {
  const char *name;
  const char *source;
  boolean     accepted;
} FiVector;

typedef struct FiExpression {
  const char *source;
  const char *expected;
} FiExpression;

static const FiFixture fi_fixtures[] = {
    {"file", "module M;", "const uint8 A = 1;"},
    {"file", H "const uint8 A = 1;", H "module N;"},
    {"item", H "\"\"\"d\"\"\" export const uint8 A = 1;", H "export;"},
    {"import", H "import A.B as C;", H "import ;"},
    {"import", H "from A import *;", H "from A import;"},
    {"import", H "from A import {x as y, z,};", H "from A import {};"},
    {"imported", H "from A import x as y;", H "from A import x as;"},
    {"qualified", "module A.B.C;", "module A..B;"},
    {"declaration", H "opaque struct O;", H "widget W;"},
    {"primitive", H "type size { bits: 64 };", H "type size;"},
    {"alias", H "alias A uint8 { x: 1 };", H "alias A;"},
    {"selection", H "alias A select C { 1: uint8, 2: uint16, };", H "alias A select C { };"},
    {"choice", H "alias A select C { 1 + 1: uint8 };", H "alias A select C { uint8 };"},
    {"record", H "struct S { uint8 a; } { x: 1 }; union U { uint8 a; };", H "struct S { uint8 a };"},
    {"field", H "struct S { uint8 a { x: 1 }; };", H "struct S { uint8; };"},
    {"opaque", H "opaque struct O;", H "opaque O;"},
    {"enumeration", H "enum E : uint8 { A = 1, B = 2, };", H "enum E : uint8 { };"},
    {"enum_member", H "enum E : uint8 { A = 1 << 2 };", H "enum E : uint8 { A };"},
    {"constant", H "const uint8 A = 1;", H "const uint8 A;"},
    {"configuration", H "config C : bool { default: true };", H "config C : bool;"},
    {"function", H "fn f[T: {a: uint8}](T x) -> (T);", H "fn f();"},
    {"callback", H "callback c(uint8 a) -> (uint8);", H "callback c[T: {a: uint8}]() -> ();"},
    {"resource", H "resource R { kind: handle };", H "resource R;"},
    {"variant", H "variant V : uint8 { A = 1, B = 2 (uint32), };", H "variant V : uint8 { };"},
    {"variant_case", H "variant V : uint8 { A = 1 (uint32) };", H "variant V : uint8 { A };"},
    {"parameters", H "fn f(uint8 a, uint8 b,) -> ();", H "fn f(uint8 a uint8 b) -> ();"},
    {"parameter", H "fn f(uint8* a { length: n }) -> ();", H "fn f(a) -> ();"},
    {"results", H "fn f() -> (uint8 a, uint8 b,);", H "fn f() -> uint8;"},
    {"result", H "fn f() -> (uint8 status { x: 1 });", H "fn f() -> (const);"},
    {"template", H "fn f[T: {a: uint8}, U: {b: uint16}](T x) -> ();", H "fn f[](uint8 a) -> ();"},
    {"template_arg", H "fn f[T: {a: uint8, b: uint16,}](T x) -> ();", H "fn f[T: uint8](T x) -> ();"},
    {"specialization", H "fn f[T: {a: uint8}](T x) -> ();", H "fn f[T: {uint8}](T x) -> ();"},
    {"conditional", H "when (A == 1) { const uint8 B = 1; } else { const uint8 B = 2; }", H "when A { }"},
    {"type_ref", H "alias P const uint8*[4]* const;", H "alias P uint8*[];"},
    {"properties", H "type t { a: 1, b: [1, 2], c: { d: \"x\" }, };", H "type t { a: };"},
    {"property", H "type t { a: 1 };", H "type t { : 1 };"},
    {"value", H "type t { v: [ { a: 1 }, \"s\", 2 + 3 ] };", H "type t { v: [ 1 2 ] };"},
};

/* Each pair of adjacent precedence levels, tighter first and looser first, then left associativity at every level. The shape is
   (operator operands...) with grouping parentheses dissolved into structure. */
static const FiExpression fi_expressions[] = {
    {"-1 * 2", "(* (- 1) 2)"},
    {"1 * -2", "(* 1 (- 2))"},
    {"!1 / 2", "(/ (! 1) 2)"},
    {"~1 % 2", "(% (~ 1) 2)"},
    {"+1 * 2", "(* (+ 1) 2)"},
    {"1 + 2 * 3", "(+ 1 (* 2 3))"},
    {"1 * 2 + 3", "(+ (* 1 2) 3)"},
    {"1 - 2 / 3", "(- 1 (/ 2 3))"},
    {"1 % 2 - 3", "(- (% 1 2) 3)"},
    {"1 << 2 + 3", "(<< 1 (+ 2 3))"},
    {"1 + 2 << 3", "(<< (+ 1 2) 3)"},
    {"1 >> 2 - 3", "(>> 1 (- 2 3))"},
    {"1 < 2 << 3", "(< 1 (<< 2 3))"},
    {"1 << 2 < 3", "(< (<< 1 2) 3)"},
    {"1 >= 2 >> 3", "(>= 1 (>> 2 3))"},
    {"1 == 2 < 3", "(== 1 (< 2 3))"},
    {"1 < 2 == 3", "(== (< 1 2) 3)"},
    {"1 != 2 <= 3", "(!= 1 (<= 2 3))"},
    {"1 > 2 != 3", "(!= (> 1 2) 3)"},
    {"1 & 2 == 3", "(& 1 (== 2 3))"},
    {"1 == 2 & 3", "(& (== 1 2) 3)"},
    {"1 & 2 != 3", "(& 1 (!= 2 3))"},
    {"1 ^ 2 & 3", "(^ 1 (& 2 3))"},
    {"1 & 2 ^ 3", "(^ (& 1 2) 3)"},
    {"1 | 2 ^ 3", "(| 1 (^ 2 3))"},
    {"1 ^ 2 | 3", "(| (^ 1 2) 3)"},
    {"1 && 2 | 3", "(&& 1 (| 2 3))"},
    {"1 | 2 && 3", "(&& (| 1 2) 3)"},
    {"1 || 2 && 3", "(|| 1 (&& 2 3))"},
    {"1 && 2 || 3", "(|| (&& 1 2) 3)"},
    {"1 * 2 * 3", "(* (* 1 2) 3)"},
    {"1 / 2 / 3", "(/ (/ 1 2) 3)"},
    {"1 % 2 % 3", "(% (% 1 2) 3)"},
    {"1 + 2 + 3", "(+ (+ 1 2) 3)"},
    {"1 - 2 - 3", "(- (- 1 2) 3)"},
    {"1 << 2 << 3", "(<< (<< 1 2) 3)"},
    {"1 >> 2 >> 3", "(>> (>> 1 2) 3)"},
    {"1 < 2 > 3", "(> (< 1 2) 3)"},
    {"1 <= 2 >= 3", "(>= (<= 1 2) 3)"},
    {"1 == 2 == 3", "(== (== 1 2) 3)"},
    {"1 == 2 != 3", "(!= (== 1 2) 3)"},
    {"1 & 2 & 3", "(& (& 1 2) 3)"},
    {"1 ^ 2 ^ 3", "(^ (^ 1 2) 3)"},
    {"1 | 2 | 3", "(| (| 1 2) 3)"},
    {"1 && 2 && 3", "(&& (&& 1 2) 3)"},
    {"1 || 2 || 3", "(|| (|| 1 2) 3)"},
    {"- - 1", "(- (- 1))"},
    {"! ~ 1", "(! (~ 1))"},
    {"(1 + 2) * 3", "(* (+ 1 2) 3)"},
    {"1 * (2 + 3)", "(* 1 (+ 2 3))"},
    {"((1))", "1"},
    {"A.B * 0x10 + 1.5e3", "(+ (* A.B 0x10) 1.5e3)"},
    {"true || null", "(|| true null)"},
    {"infinity - nan", "(- infinity nan)"},
};

/* Lexical rules: UTF-8, strings, comments, numbers and the reserved words, each with the verdict the specification gives. */
static const FiVector fi_vectors[] = {
    {"utf-8 in a line comment", H "// h\xC3\xA9llo \xE2\x9C\x93\nconst uint8 A = 1;", TRUE},
    {"utf-8 in a block comment", H "/* h\xC3\xA9llo \xE2\x9C\x93 \n * x */ const uint8 A = 1;", TRUE},
    {"utf-8 in documentation", H "\"\"\"h\xC3\xA9llo \xE2\x9C\x93 \"quoted\" and \"\"two\"\" \"\"\"\nconst uint8 A = 1;", TRUE},
    {"utf-8 in a string", H "type X { name: \"h\xC3\xA9llo \xE2\x9C\x93\" };", TRUE},
    {"utf-8 in an identifier", H "const uint8 h\xC3\xA9 = 1;", FALSE},
    {"utf-8 in a module name", "module m\xC3\xA9;", FALSE},
    {"the five string escapes", H "type X { a: \"\\\\ \\\" \\n \\r \\t\" };", TRUE},
    {"escape q", H "type X { a: \"\\q\" };", FALSE},
    {"escape u", H "type X { a: \"\\u0041\" };", FALSE},
    {"escape x", H "type X { a: \"\\x41\" };", FALSE},
    {"escape quote", H "type X { a: \"\\'\" };", FALSE},
    {"escape zero", H "type X { a: \"\\0\" };", FALSE},
    {"raw line break in a string", H "type X { a: \"ab\ncd\" };", FALSE},
    {"unterminated string", H "type X { a: \"abc };", FALSE},
    {"empty string", H "type X { a: \"\" };", TRUE},
    {"comment inside a block comment", H "/* a /* b */ const uint8 A = 1;", TRUE},
    {"block comments do not nest", H "/* a /* b */ c */ const uint8 A = 1;", FALSE},
    {"unterminated block comment", H "/* abc\nconst uint8 A = 1;", FALSE},
    {"unterminated documentation", H "\"\"\"abc\nconst uint8 A = 1;", FALSE},
    {"documentation before an item", H "\"\"\"d\"\"\" const uint8 A = 1;", TRUE},
    {"documentation before a field", H "struct S { \"\"\"d\"\"\" uint8 a; };", TRUE},
    {"documentation before an enum member", H "enum E : uint8 { \"\"\"d\"\"\" A = 1 };", TRUE},
    {"documentation before a variant case", H "variant V : uint8 { \"\"\"d\"\"\" A = 1 };", FALSE},
    {"documentation before a parameter", H "fn f(\"\"\"d\"\"\" uint8 a) -> ();", FALSE},
    {"documentation before a result", H "fn f() -> (\"\"\"d\"\"\" uint8 a);", FALSE},
    {"documentation after the last item", H "const uint8 A = 1; \"\"\"d\"\"\"", FALSE},
    {"decimal integer", H "const uint8 A = 12;", TRUE},
    {"hexadecimal integer", H "const uint8 A = 0xFf;", TRUE},
    {"capital hexadecimal prefix", H "const uint8 A = 0X1F;", TRUE},
    {"hexadecimal without digits", H "const uint8 A = 0x;", FALSE},
    {"decimal float", H "const real64 A = 1.5;", TRUE},
    {"float with exponent", H "const real64 A = 1.5e-3 + 2E+4 + 3e2;", TRUE},
    {"float without fraction digits", H "const real64 A = 1.;", FALSE},
    {"float without integer digits", H "const real64 A = .5;", FALSE},
    {"infinity nan null and booleans", H "const real64 A = infinity; const real64 B = nan; const uint8* C = null; const bool D = true || false;",
     TRUE},
    {"identifier holding a keyword", H "const uint8 format = 1; const uint8 type_x = 2; const uint8 _export = 3; const uint8 nullable = 4;", TRUE},
    {"identifier with digits and underscores", H "const uint8 _a1_B2 = 1;", TRUE},
    {"identifier starting with a digit", H "const uint8 1a = 1;", FALSE},
    {"whitespace and comments between every token", H "const /* a */ uint8 // b\n A /* c */ = /* d */ 1 /* e */ ; // f", TRUE},
    {"a call is not an expression", H "const uint8 A = f(1);", FALSE},
    {"an index is not an expression", H "const uint8 A = b[1];", FALSE},
    {"an assignment is not an expression", H "const uint8 A = B = 1;", FALSE},
    {"a conditional operator is not an expression", H "const uint8 A = B ? 1 : 2;", FALSE},
    {"a string is not an expression atom", H "const uint8 A = \"x\";", FALSE},
};

static const char *const fi_keywords[] = {"module", "import", "from", "as",    "export",   "type", "alias",    "select",   "struct",
                                          "union",  "opaque", "enum", "const", "config",   "fn",   "callback", "resource", "variant",
                                          "when",   "else",   "true", "false", "infinity", "nan",  "null"};

static char *fi_test_file_read(const char *path, uint_large *out_length) {
  NexusPath   file_path;
  NexusError *error;
  char       *text;

  file_path = nexus_filesystem_path_create(path);
  error     = nexus_filesystem_text_read_allocated(&file_path, &text, out_length);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "cannot read %s", path);

  return text;
}

/* The productions of the normative EBNF are the names that start a line of its code block. */
static void fi_test_productions_read(const char *specification, FiProductions *out_productions) {
  const char *line;
  const char *end;
  uint32      length;

  out_productions->count = 0U;
  line                   = nexus_strings_string_find(specification, "```ebnf\n");
  NEXUS_PROGRAM_ASSERT_ALWAYS(line != NULL, "FIDL.md has no ebnf block");
  line += 8;
  end = nexus_strings_string_find(line, "\n```");
  NEXUS_PROGRAM_ASSERT_ALWAYS(end != NULL, "the ebnf block is not closed");

  while (line < end) {
    if (*line >= 'a' && *line <= 'z') {
      length = 0U;

      while (line[length] == '_' || (line[length] >= 'a' && line[length] <= 'z')) {
        length++;
      }

      NEXUS_PROGRAM_ASSERT_ALWAYS(out_productions->count < FI_PRODUCTIONS_MAX && length < FI_NAME_MAX, "too many or too long productions");
      nexus_memory_bytes_copy(line, out_productions->names[out_productions->count], length);
      out_productions->names[out_productions->count][length] = '\0';
      out_productions->count++;
    }

    while (line < end && *line != '\n') {
      line++;
    }

    line++;
  }
}

/* True when the shape holds a node of the rule: "(name " or "(name)". */
static boolean fi_test_shape_has_rule(const char *shape, const char *name) {
  NexusStringBuilder needle;
  boolean            found;

  needle = nexus_strings_string_builder_create_growable(FI_NAME_MAX);
  NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_formatted(&needle, "(%s ", name)->code == GLOBAL_NEXUS_ERROR_SUCCESS, "append");
  found = nexus_strings_string_find(shape, needle.buffer) != NULL;
  nexus_strings_string_builder_reset(&needle);
  NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_formatted(&needle, "(%s)", name)->code == GLOBAL_NEXUS_ERROR_SUCCESS, "append");
  found = found || nexus_strings_string_find(shape, needle.buffer) != NULL;
  nexus_strings_string_builder_destroy(&needle);

  return found;
}

/* Parses text and returns its shape, or NULL when the source is not accepted. The caller destroys the builder. */
static boolean fi_test_shape_of(const FiTestContext *context, const char *text, NexusStringBuilder *out_shape) {
  LParserTree *tree;
  boolean      accepted;

  tree       = fi_test_parse(context, text, nexus_strings_string_length_get(text));
  accepted   = fi_test_tree_accepted(tree);
  *out_shape = nexus_strings_string_builder_create_growable(256);

  if (tree != NULL) {
    fi_test_shape_write(tree, logos_language_tooling_parsing_syntax_tree_root_get(tree), out_shape);
    logos_language_tooling_parsing_syntax_tree_destroy(tree);
  }

  return accepted;
}

static void fi_test_conformance(const FiTestContext *context) {
  FiProductions productions;
  char         *specification;
  uint_large    length;
  uint32        i;
  uint32        j;
  uint32        examples;
  const char   *cursor;

  specification = fi_test_file_read(FORMA_INTERFACE_TEST_SPECIFICATION, &length);
  fi_test_productions_read(specification, &productions);
  FI_TEST_REQUIRE(productions.count > 0U);

  /* Every production has fixtures that are accepted and rejected, and no fixture names a production the specification lacks. */
  for (i = 0U; i < productions.count; i++) {
    uint32 accepted_count;
    uint32 rejected_count;

    accepted_count = 0U;
    rejected_count = 0U;

    for (j = 0U; j < NEXUS_ARRAY_SIZE_ELEMENTS(fi_fixtures); j++) {
      if (nexus_strings_string_equals(fi_fixtures[j].production, productions.names[i])) {
        accepted_count += fi_fixtures[j].accepted != NULL ? 1U : 0U;
        rejected_count += fi_fixtures[j].rejected != NULL ? 1U : 0U;
      }
    }

    FI_TEST_REQUIRE_FOR(accepted_count > 0U, productions.names[i]);
    FI_TEST_REQUIRE_FOR(rejected_count > 0U, productions.names[i]);
  }

  for (j = 0U; j < NEXUS_ARRAY_SIZE_ELEMENTS(fi_fixtures); j++) {
    NexusStringBuilder shape;
    boolean            known;

    known = FALSE;

    for (i = 0U; i < productions.count; i++) {
      known = known || nexus_strings_string_equals(fi_fixtures[j].production, productions.names[i]);
    }

    FI_TEST_REQUIRE_FOR(known, fi_fixtures[j].production);

    /* An accepted fixture parses without a diagnostic and its tree holds a node named for the production. */
    FI_TEST_REQUIRE_FOR(fi_test_shape_of(context, fi_fixtures[j].accepted, &shape), fi_fixtures[j].accepted);
    FI_TEST_REQUIRE_FOR(fi_test_shape_has_rule(shape.buffer, fi_fixtures[j].production), fi_fixtures[j].accepted);
    nexus_strings_string_builder_destroy(&shape);
    FI_TEST_REQUIRE_FOR(!fi_test_source_accepted(context, fi_fixtures[j].rejected), fi_fixtures[j].rejected);
  }

  /* The fidl examples of the specification itself are accepted; one that is a fragment gets the module line it leaves out. */
  examples = 0U;
  cursor   = specification;

  for (;;) {
    const char        *start;
    const char        *end;
    NexusStringBuilder source;

    start = nexus_strings_string_find(cursor, "```fidl\n");

    if (start == NULL) {
      break;
    }

    start += 8;
    end = nexus_strings_string_find(start, "```");
    NEXUS_PROGRAM_ASSERT_ALWAYS(end != NULL, "a fidl block of FIDL.md is not closed");
    source = nexus_strings_string_builder_create_growable(1024);

    if (!nexus_strings_string_starts_with(start, "module")) {
      NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append(&source, "module T;\n")->code == GLOBAL_NEXUS_ERROR_SUCCESS, "append");
    }

    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_bytes(&source, (const byte *)start, (uint_large)(end - start))->code ==
                                    GLOBAL_NEXUS_ERROR_SUCCESS,
                                "append");
    FI_TEST_REQUIRE_FOR(fi_test_source_accepted(context, source.buffer), start);
    nexus_strings_string_builder_destroy(&source);
    examples++;
    cursor = end + 3;
  }

  FI_TEST_REQUIRE(examples > 0U);
  nexus_memory_deallocate(specification);
  (void)nexus_stdio_stdout_write_formatted("conformance: %u productions, %u fixtures, %u examples of the specification\n",
                                           (unsigned)productions.count, (unsigned)NEXUS_ARRAY_SIZE_ELEMENTS(fi_fixtures), (unsigned)examples);
}

/* Writes the text of every token below a node, without separators. */
static void fi_test_text_write(const LParserTree *tree, const LParserGreenNode *node, NexusStringBuilder *out) {
  const LParserGreenAlternative *alternative;
  const byte                    *text;
  uint_large                     size;
  uint32                         i;

  if (fi_test_node_is_trivia(tree, node)) {
    return;
  }

  if (logos_language_tooling_parsing_syntax_green_node_kind_get(node) == LPGK_TOKEN) {
    text = logos_language_tooling_parsing_syntax_green_node_text_get(tree, node, &size);
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_bytes(out, text, size)->code == GLOBAL_NEXUS_ERROR_SUCCESS, "append");

    return;
  }

  alternative = logos_language_tooling_parsing_syntax_green_node_alternative_first_get(tree, node);

  for (i = 0U; alternative != NULL && i < logos_language_tooling_parsing_syntax_alternative_child_count_get(alternative); i++) {
    fi_test_text_write(tree, logos_language_tooling_parsing_syntax_alternative_child_get(tree, alternative, i), out);
  }
}

static void fi_test_expression_write(const LParserTree *tree, const LParserGreenNode *node, NexusStringBuilder *out);

/* Splits what hangs below a node into its token text and its labelled children written as expressions, looking through the unlabelled
   groups Logos puts between them. */
static void fi_test_expression_collect(const LParserTree *tree, const LParserGreenNode *node, NexusStringBuilder *tokens,
                                       NexusStringBuilder *operands) {
  const LParserGreenAlternative *alternative;
  uint32                         i;

  alternative = logos_language_tooling_parsing_syntax_green_node_alternative_first_get(tree, node);

  for (i = 0U; alternative != NULL && i < logos_language_tooling_parsing_syntax_alternative_child_count_get(alternative); i++) {
    const LParserGreenNode *child;
    LParserGreenKind        kind;

    child = logos_language_tooling_parsing_syntax_alternative_child_get(tree, alternative, i);

    if (fi_test_node_is_trivia(tree, child)) {
      continue;
    }

    kind = logos_language_tooling_parsing_syntax_green_node_kind_get(child);

    if (kind == LPGK_TOKEN) {
      fi_test_text_write(tree, child, tokens);
    } else if ((kind == LPGK_RULE || kind == LPGK_EXPRESSION) && logos_language_tooling_parsing_syntax_green_node_label_get(tree, child) != NULL) {
      NexusStringBuilder part;

      part = nexus_strings_string_builder_create_growable(32);
      fi_test_expression_write(tree, child, &part);
      NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_formatted(operands, " %s", part.length != 0U ? part.buffer : "")->code ==
                                      GLOBAL_NEXUS_ERROR_SUCCESS,
                                  "append");
      nexus_strings_string_builder_destroy(&part);
    } else {
      fi_test_expression_collect(tree, child, tokens, operands);
    }
  }
}

/* Writes an expression as (operator operands...): an operator node holds its operator token and its operands, a number or a
   qualified name its text, and the rules around an expression only pass it on, so grouping parentheses show only as structure. */
static void fi_test_expression_write(const LParserTree *tree, const LParserGreenNode *node, NexusStringBuilder *out) {
  const char        *label;
  NexusStringBuilder tokens;
  NexusStringBuilder operands;

  label = logos_language_tooling_parsing_syntax_green_node_label_get(tree, node);

  if (label != NULL && (nexus_strings_string_equals(label, "number") || nexus_strings_string_equals(label, "qualified"))) {
    fi_test_text_write(tree, node, out);

    return;
  }

  tokens   = nexus_strings_string_builder_create_growable(8);
  operands = nexus_strings_string_builder_create_growable(32);
  fi_test_expression_collect(tree, node, &tokens, &operands);

  if (label != NULL && (nexus_strings_string_equals(label, "expression") || nexus_strings_string_equals(label, "atom"))) {
    /* The expression inside, or when there is none the literal keyword the atom is. */
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append(out, operands.length != 0U ? operands.buffer + 1 : tokens.buffer)->code ==
                                    GLOBAL_NEXUS_ERROR_SUCCESS,
                                "append");
  } else {
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_formatted(out, "(%s%s)", tokens.length != 0U ? tokens.buffer : "",
                                                                              operands.length != 0U ? operands.buffer : "")
                                        ->code == GLOBAL_NEXUS_ERROR_SUCCESS,
                                "append");
  }

  nexus_strings_string_builder_destroy(&operands);
  nexus_strings_string_builder_destroy(&tokens);
}

/* Finds the first node of a rule, depth first. */
static const LParserGreenNode *fi_test_rule_find(const LParserTree *tree, const LParserGreenNode *node, const char *name) {
  const LParserGreenAlternative *alternative;
  const char                    *label;
  uint32                         i;

  label = logos_language_tooling_parsing_syntax_green_node_label_get(tree, node);

  if (logos_language_tooling_parsing_syntax_green_node_kind_get(node) == LPGK_RULE && label != NULL && nexus_strings_string_equals(label, name)) {
    return node;
  }

  alternative = logos_language_tooling_parsing_syntax_green_node_alternative_first_get(tree, node);

  for (i = 0U; alternative != NULL && i < logos_language_tooling_parsing_syntax_alternative_child_count_get(alternative); i++) {
    const LParserGreenNode *found;

    found = fi_test_rule_find(tree, logos_language_tooling_parsing_syntax_alternative_child_get(tree, alternative, i), name);

    if (found != NULL) {
      return found;
    }
  }

  return NULL;
}

static void fi_test_expressions(const FiTestContext *context) {
  uint32 i;

  for (i = 0U; i < NEXUS_ARRAY_SIZE_ELEMENTS(fi_expressions); i++) {
    NexusStringBuilder      source;
    NexusStringBuilder      shape;
    LParserTree            *tree;
    const LParserGreenNode *expression;

    source = nexus_strings_string_builder_create_growable(64);
    shape  = nexus_strings_string_builder_create_growable(64);
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_formatted(&source, H "const uint8 A = %s;", fi_expressions[i].source)->code ==
                                    GLOBAL_NEXUS_ERROR_SUCCESS,
                                "append");
    tree = fi_test_parse(context, source.buffer, source.length);
    FI_TEST_REQUIRE_FOR(fi_test_tree_accepted(tree), fi_expressions[i].source);

    if (tree != NULL) {
      expression = fi_test_rule_find(tree, logos_language_tooling_parsing_syntax_tree_root_get(tree), "expression");
      FI_TEST_REQUIRE_FOR(expression != NULL, fi_expressions[i].source);

      if (expression != NULL) {
        fi_test_expression_write(tree, expression, &shape);

        if (!nexus_strings_string_equals(shape.buffer == NULL ? "" : shape.buffer, fi_expressions[i].expected)) {
          (void)nexus_stdio_stderr_write_formatted("%s: expected %s, got %s\n", fi_expressions[i].source, fi_expressions[i].expected,
                                                   shape.buffer == NULL ? "" : shape.buffer);
          fi_test_failures++;
        }
      }

      logos_language_tooling_parsing_syntax_tree_destroy(tree);
    }

    nexus_strings_string_builder_destroy(&shape);
    nexus_strings_string_builder_destroy(&source);
  }

  (void)nexus_stdio_stdout_write_formatted("expressions: %u precedence and associativity shapes\n",
                                           (unsigned)NEXUS_ARRAY_SIZE_ELEMENTS(fi_expressions));
}

static void fi_test_lexical(const FiTestContext *context) {
  NexusStringBuilder shape;
  uint32             i;

  for (i = 0U; i < NEXUS_ARRAY_SIZE_ELEMENTS(fi_vectors); i++) {
    FI_TEST_REQUIRE_FOR(fi_test_source_accepted(context, fi_vectors[i].source) == fi_vectors[i].accepted, fi_vectors[i].name);
  }

  /* A keyword is reserved: it names nothing, while a longer identifier that starts with it is fine. */
  for (i = 0U; i < NEXUS_ARRAY_SIZE_ELEMENTS(fi_keywords); i++) {
    NexusStringBuilder source;

    source = nexus_strings_string_builder_create_growable(64);
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_formatted(&source, H "const uint8 %s = 1;", fi_keywords[i])->code ==
                                    GLOBAL_NEXUS_ERROR_SUCCESS,
                                "append");
    FI_TEST_REQUIRE_FOR(!fi_test_source_accepted(context, source.buffer), fi_keywords[i]);
    nexus_strings_string_builder_reset(&source);
    NEXUS_PROGRAM_ASSERT_ALWAYS(
        nexus_strings_string_builder_append_formatted(&source, H "const uint8 %sx = 1; const uint8 _%s = 2;", fi_keywords[i], fi_keywords[i])->code ==
            GLOBAL_NEXUS_ERROR_SUCCESS,
        "append");
    FI_TEST_REQUIRE_FOR(fi_test_source_accepted(context, source.buffer), fi_keywords[i]);
    nexus_strings_string_builder_destroy(&source);
  }

  /* Documentation attaches to the item, the field or the enum member that follows it, as a child of that node. */
  FI_TEST_REQUIRE(fi_test_shape_of(context, H "\"\"\"d\"\"\" const uint8 A = 1;", &shape));
  FI_TEST_REQUIRE(nexus_strings_string_find(shape.buffer, "(item (doc") != NULL);
  nexus_strings_string_builder_destroy(&shape);
  FI_TEST_REQUIRE(fi_test_shape_of(context, H "struct S { \"\"\"d\"\"\" uint8 a; };", &shape));
  FI_TEST_REQUIRE(nexus_strings_string_find(shape.buffer, "(field (doc") != NULL);
  nexus_strings_string_builder_destroy(&shape);
  FI_TEST_REQUIRE(fi_test_shape_of(context, H "enum E : uint8 { \"\"\"d\"\"\" A = 1 };", &shape));
  FI_TEST_REQUIRE(nexus_strings_string_find(shape.buffer, "(enum_member (doc") != NULL);
  nexus_strings_string_builder_destroy(&shape);

  /* Literals keep their lexical kind: three number tokens, and the five literal keywords stay tokens of the expression. */
  FI_TEST_REQUIRE(fi_test_shape_of(context, H "const real64 A = 1 + 0x1F + 1.5;", &shape));
  FI_TEST_REQUIRE(nexus_strings_string_find(shape.buffer, "(number 1)") != NULL);
  FI_TEST_REQUIRE(nexus_strings_string_find(shape.buffer, "(number 0x1F)") != NULL);
  FI_TEST_REQUIRE(nexus_strings_string_find(shape.buffer, "(number 1.5)") != NULL);
  nexus_strings_string_builder_destroy(&shape);

  (void)nexus_stdio_stdout_write_formatted("lexical: %u vectors, %u keywords\n", (unsigned)NEXUS_ARRAY_SIZE_ELEMENTS(fi_vectors),
                                           (unsigned)NEXUS_ARRAY_SIZE_ELEMENTS(fi_keywords));
}

/* The grammar built into the library equals spec/fidl.gen byte for byte, and a grammar file can stand in for it. */
static void fi_test_embed(const FiTestContext *context) {
  const byte            *embedded;
  uint_large             embedded_size;
  char                  *file;
  uint_large             file_size;
  FiTestContext          override_context;
  FiTestContext          wrong;
  NexusError            *error;
  LogosRuntime          *logos;
  FormaInterfaceGrammar *grammar;
  NexusStringBuilder     embedded_shape;
  NexusStringBuilder     override_shape;

  embedded = forma_interface_grammar_text_get(&embedded_size);
  file     = fi_test_file_read(FORMA_INTERFACE_TEST_GRAMMAR, &file_size);
  FI_TEST_REQUIRE(embedded_size == file_size);
  FI_TEST_REQUIRE(embedded_size == file_size && nexus_memory_bytes_equal(embedded, file, file_size));
  nexus_memory_deallocate(file);

  override_context = fi_test_context_create(FORMA_INTERFACE_TEST_GRAMMAR);
  FI_TEST_REQUIRE(fi_test_shape_of(context, H "const uint8 A = 1 + 2 * 3;", &embedded_shape));
  FI_TEST_REQUIRE(fi_test_shape_of(&override_context, H "const uint8 A = 1 + 2 * 3;", &override_shape));
  FI_TEST_REQUIRE(nexus_strings_string_equals(embedded_shape.buffer, override_shape.buffer));
  nexus_strings_string_builder_destroy(&embedded_shape);
  nexus_strings_string_builder_destroy(&override_shape);
  fi_test_context_destroy(&override_context);

  /* A Genesis file of another language, and a file that is not there, are rejected with the grammar error and leave nothing behind. */
  wrong = *context;
  logos = wrong.logos;
  error = forma_interface_grammar_create(logos, FORMA_INTERFACE_TEST_WRONG_GRAMMAR, &grammar);
  FI_TEST_REQUIRE(error->code == GLOBAL_FORMA_INTERFACE_GRAMMAR_REJECTED && grammar == NULL);
  error = forma_interface_grammar_create(logos, FORMA_INTERFACE_TEST_GRAMMAR ".missing", &grammar);
  FI_TEST_REQUIRE(error->code == GLOBAL_FORMA_INTERFACE_GRAMMAR_REJECTED && grammar == NULL);

  (void)nexus_stdio_stdout_write_formatted("embed: %llu bytes equal the file\n", (unsigned long long)embedded_size);
}

/* Runs from a copy in another directory and needs nothing of the source tree: the grammar comes from the library. */
static void fi_test_relocated(const FiTestContext *context) {
  FI_TEST_REQUIRE(fi_test_source_accepted(context, "module Relocated.Check;\nfrom Nexus import {size};\nexport const size LIMIT = 4 * 1024;\n"));
  FI_TEST_REQUIRE(!fi_test_source_accepted(context, "module Relocated.Check; export const;"));
  (void)nexus_stdio_stdout_write_formatted("relocated: the built-in grammar parsed without the source tree\n");
}

/* Builds prefix, first_count times first, middle, second_count times second, suffix. */
static char *fi_test_pattern_build(const char *prefix, char first, uint_large first_count, const char *middle, char second, uint_large second_count,
                                   const char *suffix, uint_large *out_length) {
  uint_large prefix_length;
  uint_large middle_length;
  uint_large suffix_length;
  uint_large total;
  char      *text;

  prefix_length = nexus_strings_string_length_get(prefix);
  middle_length = nexus_strings_string_length_get(middle);
  suffix_length = nexus_strings_string_length_get(suffix);
  total         = prefix_length + first_count + middle_length + second_count + suffix_length;
  text          = (char *)nexus_memory_allocate(total + 1U);
  nexus_memory_bytes_copy(prefix, text, prefix_length);
  nexus_memory_bytes_set(text + prefix_length, first_count, (byte)first);
  nexus_memory_bytes_copy(middle, text + prefix_length + first_count, middle_length);
  nexus_memory_bytes_set(text + prefix_length + first_count + middle_length, second_count, (byte)second);
  nexus_memory_bytes_copy(suffix, text + prefix_length + first_count + middle_length + second_count, suffix_length);
  text[total] = '\0';
  *out_length = total;

  return text;
}

/* Parses a pathological source. It must end, and when it is wrong the end is a diagnostic or an error, never an acceptance. */
static void fi_test_limit_case(const FiTestContext *context, const char *name, const char *text, uint_large length, boolean must_be_diagnosed) {
  LParserTree *tree;
  uint_large   diagnostics;

  tree = fi_test_parse(context, text, length);

  if (tree == NULL) {
    (void)nexus_stdio_stdout_write_formatted("limits: %s: %llu bytes -> refused with an error\n", name, (unsigned long long)length);

    return;
  }

  diagnostics = logos_language_tooling_parsing_syntax_tree_diagnostic_count_get(tree);
  (void)nexus_stdio_stdout_write_formatted("limits: %s: %llu bytes -> status %d, %llu diagnostics\n", name, (unsigned long long)length,
                                           (int)logos_language_tooling_parsing_syntax_tree_status_get(tree), (unsigned long long)diagnostics);

  if (must_be_diagnosed) {
    FI_TEST_REQUIRE_FOR(!fi_test_tree_accepted(tree), name);
    FI_TEST_REQUIRE_FOR(diagnostics != 0U, name);
  }

  logos_language_tooling_parsing_syntax_tree_destroy(tree);
}

static void fi_test_limits(const FiTestContext *context) {
  char      *text;
  uint_large length;

  text = fi_test_pattern_build(H "const uint8 A = ", '(', 100000U, "1", ')', 100000U, ";", &length);
  fi_test_limit_case(context, "100000 nested parentheses", text, length, TRUE);
  nexus_memory_deallocate(text);

  text = fi_test_pattern_build(H "const uint8 ", 'a', (uint_large)16U * 1024U * 1024U, "", 'b', 0U, " = 1;", &length);
  fi_test_limit_case(context, "16 MiB identifier", text, length, TRUE);
  nexus_memory_deallocate(text);

  text = fi_test_pattern_build(H "\"\"\"never closed ", 'x', 1024U, "", 'x', 0U, "", &length);
  fi_test_limit_case(context, "unterminated documentation", text, length, TRUE);
  nexus_memory_deallocate(text);

  text = fi_test_pattern_build(H "/* never closed ", 'x', 1024U, "", 'x', 0U, "", &length);
  fi_test_limit_case(context, "unterminated block comment", text, length, TRUE);
  nexus_memory_deallocate(text);

  text = fi_test_pattern_build(H "type X { a: \"never closed ", 'x', 1024U, "", 'x', 0U, "", &length);
  fi_test_limit_case(context, "unterminated string", text, length, TRUE);
  nexus_memory_deallocate(text);

  fi_test_limit_case(context, "NUL byte in code", H "const uint8 A\0 = 1;", NEXUS_SIZEOF(H "const uint8 A\0 = 1;") - 1U, TRUE);
  fi_test_limit_case(context, "NUL byte in a line comment", H "// a\0b\nconst uint8 A = 1;", NEXUS_SIZEOF(H "// a\0b\nconst uint8 A = 1;") - 1U,
                     TRUE);
  fi_test_limit_case(context, "NUL byte in a block comment", H "/* a\0b */ const uint8 A = 1;", NEXUS_SIZEOF(H "/* a\0b */ const uint8 A = 1;") - 1U,
                     TRUE);
  fi_test_limit_case(context, "NUL byte in documentation", H "\"\"\"a\0b\"\"\" const uint8 A = 1;",
                     NEXUS_SIZEOF(H "\"\"\"a\0b\"\"\" const uint8 A = 1;") - 1U, TRUE);
  fi_test_limit_case(context, "NUL byte in a string", H "type X { a: \"a\0b\" };", NEXUS_SIZEOF(H "type X { a: \"a\0b\" };") - 1U, TRUE);
  fi_test_limit_case(context, "truncated UTF-8 in code", H "const uint8 A = 1;\xE2\x82", NEXUS_SIZEOF(H "const uint8 A = 1;\xE2\x82") - 1U, TRUE);
  fi_test_limit_case(context, "truncated UTF-8 in a comment", H "// a\xE2\x82", NEXUS_SIZEOF(H "// a\xE2\x82") - 1U, TRUE);
  fi_test_limit_case(context, "invalid UTF-8 lead byte in code", H "const uint8 A = 1;\xFF", NEXUS_SIZEOF(H "const uint8 A = 1;\xFF") - 1U, TRUE);
  fi_test_limit_case(context, "empty source", "", 0U, TRUE);
}

int main(int argc, char **argv) {
  FiTestContext context;
  const char   *mode;

  NEXUS_PROGRAM_ASSERT_ALWAYS(argc == 2, "usage: forma_interface_grammar_tests conformance|expressions|lexical|embed|limits|relocated");
  mode    = argv[1];
  context = fi_test_context_create(NULL);

  if (nexus_strings_string_equals(mode, "conformance")) {
    fi_test_conformance(&context);
  } else if (nexus_strings_string_equals(mode, "expressions")) {
    fi_test_expressions(&context);
  } else if (nexus_strings_string_equals(mode, "lexical")) {
    fi_test_lexical(&context);
  } else if (nexus_strings_string_equals(mode, "embed")) {
    fi_test_embed(&context);
  } else if (nexus_strings_string_equals(mode, "limits")) {
    fi_test_limits(&context);
  } else if (nexus_strings_string_equals(mode, "relocated")) {
    fi_test_relocated(&context);
  } else {
    NEXUS_PROGRAM_ASSERT_ALWAYS(FALSE, "unknown mode %s", mode);
  }

  fi_test_context_destroy(&context);

  return fi_test_failures == 0 ? 0 : 1;
}
