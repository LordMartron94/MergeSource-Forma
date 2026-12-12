#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"

static uint32 f_test_offset(FormaRuntime *runtime, const char *type, const char *field) {
  return f_test_field(runtime, f_test_type(runtime, type), field).offset;
}

static void f_test_accepted(FormaRuntime *runtime) {
  static const char *const source = "#include <stdint.h>\n"
                                    "// line comment\n"
                                    "typedef unsigned char Flag;\n"
                                    "typedef struct Node Node;\n"
                                    "typedef struct tag_Edge { Node *from; struct Node *to; } Edge;\n"
                                    "enum Level { LOW = 1, MIDDLE, HIGH = 0x10 };\n";
  static const char *const rest   = "struct Node {\n"
                                    "  /* leading comment */\n"
                                    "  unsigned int a, b[2];\n"
                                    "  short c; /* trailing comment */\n"
                                    "  signed char d;\n"
                                    "  long long e;\n"
                                    "  unsigned long long f;\n"
                                    "  const char *g FORMA_DEFAULT(\"x\") FORMA_UNIT(\"m/s\");\n"
                                    "  FORMA_LIST(struct tag_Edge) edges;\n"
                                    "  FORMA_REF(Node) self;\n"
                                    "  list<char *> words;\n"
                                    "  list<Flag[4]> flags;\n"
                                    "  int levels[HIGH];\n"
                                    "  Edge edge;\n"
                                    "};\n";
  FormaTypeDefinition      definition;
  char                     text[2048];
  FormaTypeDefinitionID    type;

  F_TEST_OK(forma_parser_declarations_register(runtime, "typedef struct Node { int32_t x; } Unused;\n"));
  F_TEST_REQUIRE(forma_runtime_type_definition_id_find(runtime, "Unused", &type));
  (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "%s%s", source, rest);

  {
    FTestRuntime other = f_test_runtime_create();
    F_TEST_OK(forma_parser_declarations_register(other.runtime, text));
    F_TEST_REQUIRE(f_test_offset(other.runtime, "Node", "a") == 0U);
    F_TEST_REQUIRE(f_test_offset(other.runtime, "Node", "b") == 4U);
    F_TEST_REQUIRE(f_test_offset(other.runtime, "Node", "c") == 12U);
    F_TEST_REQUIRE(f_test_offset(other.runtime, "Node", "d") == 14U);
    F_TEST_REQUIRE(f_test_offset(other.runtime, "Node", "e") == 16U);

    F_TEST_OK(forma_runtime_type_definition_get_by_name(other.runtime, "Node", &definition));
    F_TEST_REQUIRE(definition.info.t_struct.ordered_fields_count == 13U);
    F_TEST_REQUIRE(nexus_strings_string_equals(definition.info.t_struct.ordered_fields[0].metadata->comment, "leading comment"));
    F_TEST_REQUIRE(nexus_strings_string_equals(definition.info.t_struct.ordered_fields[1].metadata->comment, "leading comment"));
    F_TEST_REQUIRE(nexus_strings_string_equals(definition.info.t_struct.ordered_fields[2].metadata->comment, "trailing comment"));
    F_TEST_REQUIRE(nexus_strings_string_equals(definition.info.t_struct.ordered_fields[6].metadata->unit, "m/s"));
    f_test_runtime_destroy(other);
  }
}

static void f_test_rejected(void) {
  static const char *const sources[] = {
      "struct A { long x; };",
      "struct A {\n size_t x; };",
      "struct A { int x : 3; };",
      "struct A { Missing x; };",
      "struct A { int **x; };",
      "struct A { void *x; };",
      "struct A { int x; }",
      "struct A { int x[0]; };",
      "struct A { int x; int x; };",
      "union U { int a; }; struct A { union U *u; };",
      "int x;",
      "struct A { struct B b; };",
      "enum E { };",
      "struct A { };",
      "typedef struct { int x; } ;",
      "struct A { int x FORMA_DEFAULT(oops); };",
      "enum D { P = 1, Q = 1 };",
  };

  uint32 i;

  for (i = 0U; i < NEXUS_SIZEOF(sources) / NEXUS_SIZEOF(sources[0]); i++) {
    FTestRuntime test  = f_test_runtime_create();
    NexusError  *error = forma_parser_declarations_register(test.runtime, sources[i]);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      (void)nexus_stdio_stderr_write_formatted("accepted: %s\n", sources[i]);
      f_test_failures++;
    }

    f_test_runtime_destroy(test);
  }
}

int main(void) {
  FTestRuntime test = f_test_runtime_create();

  f_test_accepted(test.runtime);
  f_test_rejected();
  f_test_runtime_destroy(test);

  return f_test_failures == 0 ? 0 : 1;
}
