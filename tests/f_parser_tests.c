#include <nexus.h>

#include "../forma.h"
#include "./f_test.h"

static uint32 f_test_offset(FormaRuntime *runtime, const char *type, const char *field) {
  return f_test_field(runtime, f_test_type(runtime, type), field).offset;
}

FORMA_OPAQUE(FTestStamp, 6, 2);
FORMA_OPAQUE(FTestGuid, 16, 8);

typedef struct FTestSmall {
  uint8  flag;
  uint16 code;
  uint8  tail;
} FTestSmall;

typedef struct FTestChoice {
  uint32 variant;
  union {
    uint8     small;
    FormaText words;
    uint64    wide[2];
  } as;
} FTestChoice;

typedef struct FTestNarrow {
  uint32 variant;
  union {
    uint8 bytes[5];
  } as;
} FTestNarrow;

/* NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding): the padding is what is under test. */
typedef struct FTestLayout {
  uint8          a;
  uint64         b;
  uint16         c;
  FormaText      d;
  uint8          e;
  FormaList      f;
  boolean        g;
  FormaReference h;
  int32          i;
  uint128        j;
  FTestSmall     k[3];
  real32         l;
  FTestChoice    m;
  real64         n;
  uint8          o;
  FTestNarrow    p;
  FTestStamp     q;
  uint8          r;
  FTestGuid      s;
  int8           t;
  int16          u;
  uint64         v;
  int64          w;
  uint8          x;
} FTestLayout;

typedef struct FTestMember {
  const char *name;
  uint32      offset;
  uint32      size;
} FTestMember;

#define F_TEST_MEMBER(member) {#member, (uint32)NEXUS_OFFSETOF(FTestLayout, member), (uint32)NEXUS_SIZEOF(((const FTestLayout *)0)->member)}

static void f_test_type_matches(FormaRuntime *runtime, const char *name, uint_large size, uint_large alignment) {
  FormaTypeDefinition definition;

  F_TEST_OK(forma_runtime_type_definition_get_by_name(runtime, name, &definition));
  F_TEST_REQUIRE(definition.size == (uint32)size);
  F_TEST_REQUIRE(definition.alignment == (uint32)alignment);
}

/* The layout rules held against the C compiler's: these structs are what the declarations must mean. */
static void f_test_layout(void) {
  static const char *const parts     = "FORMA_OPAQUE(Stamp, 6, 2);\n"
                                       "FORMA_OPAQUE(Guid, 16, 8);\n"
                                       "enum Shade { DARK, LIGHT };\n"
                                       "struct Small { uint8_t flag; uint16_t code; uint8_t tail; };\n"
                                       "union Choice { uint8_t small; char *words; uint64_t wide[2]; };\n"
                                       "union Narrow { uint8_t bytes[5]; };\n";
  static const char *const whole     = "struct Layout {\n"
                                       "  uint8_t a; uint64_t b; uint16_t c; char *d; uint8_t e; list<uint32_t> f; bool g; ref<Small> h;\n"
                                       "  enum Shade i; uint128 j; struct Small k[3]; float l; union Choice m; double n; uint8_t o;\n"
                                       "  union Narrow p; Stamp q; uint8_t r; Guid s; int8_t t; int16_t u; timestamp v; int64_t w; uint8_t x;\n"
                                       "};\n";
  static const FTestMember members[] = {F_TEST_MEMBER(a), F_TEST_MEMBER(b), F_TEST_MEMBER(c), F_TEST_MEMBER(d), F_TEST_MEMBER(e), F_TEST_MEMBER(f),
                                        F_TEST_MEMBER(g), F_TEST_MEMBER(h), F_TEST_MEMBER(i), F_TEST_MEMBER(j), F_TEST_MEMBER(k), F_TEST_MEMBER(l),
                                        F_TEST_MEMBER(m), F_TEST_MEMBER(n), F_TEST_MEMBER(o), F_TEST_MEMBER(p), F_TEST_MEMBER(q), F_TEST_MEMBER(r),
                                        F_TEST_MEMBER(s), F_TEST_MEMBER(t), F_TEST_MEMBER(u), F_TEST_MEMBER(v), F_TEST_MEMBER(w), F_TEST_MEMBER(x)};

  FTestRuntime          test = f_test_runtime_create();
  FormaTypeDefinitionID layout;
  uint32                i;

  F_TEST_OK(forma_parser_declarations_register(test.runtime, parts, NULL));
  F_TEST_OK(forma_parser_declarations_register(test.runtime, whole, NULL));
  layout = f_test_type(test.runtime, "Layout");

  for (i = 0U; i < NEXUS_SIZEOF(members) / NEXUS_SIZEOF(members[0]); i++) {
    FormaField          field = f_test_field(test.runtime, layout, members[i].name);
    FormaTypeDefinition definition;

    F_TEST_OK(forma_runtime_type_definition_get(test.runtime, field.type_definition_id, &definition));

    if (field.offset != members[i].offset || definition.size != members[i].size) {
      (void)nexus_stdio_stderr_write_formatted("member %s: offset %u size %u, the compiler has %u and %u\n", members[i].name, field.offset,
                                               definition.size, members[i].offset, members[i].size);
    }
    F_TEST_REQUIRE(field.offset == members[i].offset);
    F_TEST_REQUIRE(definition.size == members[i].size);
  }

  f_test_type_matches(test.runtime, "Layout", NEXUS_SIZEOF(FTestLayout), NEXUS_ALIGNOF(FTestLayout));
  f_test_type_matches(test.runtime, "Small", NEXUS_SIZEOF(FTestSmall), NEXUS_ALIGNOF(FTestSmall));
  f_test_type_matches(test.runtime, "Choice", NEXUS_SIZEOF(FTestChoice), NEXUS_ALIGNOF(FTestChoice));
  f_test_type_matches(test.runtime, "Narrow", NEXUS_SIZEOF(FTestNarrow), NEXUS_ALIGNOF(FTestNarrow));
  f_test_type_matches(test.runtime, "Stamp", NEXUS_SIZEOF(FTestStamp), NEXUS_ALIGNOF(FTestStamp));
  f_test_type_matches(test.runtime, "Guid", NEXUS_SIZEOF(FTestGuid), NEXUS_ALIGNOF(FTestGuid));
  f_test_type_matches(test.runtime, "text", NEXUS_SIZEOF(FormaText), NEXUS_ALIGNOF(FormaText));
  f_test_type_matches(test.runtime, "list<uint32>", NEXUS_SIZEOF(FormaList), NEXUS_ALIGNOF(FormaList));
  f_test_type_matches(test.runtime, "ref<Small>", NEXUS_SIZEOF(FormaReference), NEXUS_ALIGNOF(FormaReference));

  f_test_runtime_destroy(test);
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

  F_TEST_OK(forma_parser_declarations_register(runtime, "typedef struct Node { int32_t x; } Unused;\n", NULL));
  F_TEST_REQUIRE(forma_runtime_type_definition_id_find(runtime, "Unused", &type));
  (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "%s%s", source, rest);

  {
    FTestRuntime other = f_test_runtime_create();

    F_TEST_OK(forma_parser_declarations_register(other.runtime, text, NULL));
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
    NexusError  *error = forma_parser_declarations_register(test.runtime, sources[i], NULL);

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
  f_test_layout();
  f_test_runtime_destroy(test);

  return f_test_failures == 0 ? 0 : 1;
}
