#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

#define F_CODEGEN_NAME_SIZE      ((uint_large)F_NAME_LENGTH_MAX * 2U)
#define F_CODEGEN_DIMENSIONS_MAX 64U

typedef struct FormaCodegen {
  FormaRuntime       *runtime;
  NexusStringBuilder *builder;
  NexusError         *error; /* the first failure; later writes are skipped */
  const char         *prefix;
  char                pascal[F_NAME_LENGTH_MAX + 1U]; /* the prefix as the start of a type name */

  uint32 temporaries; /* derived type IDs the registration function needs */
} FormaCodegen;

static const char *const f_codegen_builtin_ids[FBTD_COUNT] = {"FBTD_UINT8",  "FBTD_UINT16", "FBTD_UINT32",  "FBTD_UINT64",    "FBTD_UINT128",
                                                              "FBTD_INT8",   "FBTD_INT16",  "FBTD_INT32",   "FBTD_INT64",     "FBTD_REAL32",
                                                              "FBTD_REAL64", "FBTD_REAL",   "FBTD_BOOLEAN", "FBTD_TIMESTAMP", "FBTD_TEXT"};

static const char *const f_codegen_builtin_types[FBTD_COUNT] = {"uint8", "uint16", "uint32", "uint64", "uint128", "int8",   "int16",    "int32",
                                                                "int64", "real32", "real64", "f_real", "boolean", "uint64", "FormaText"};

/* Remembers the first failed write, so writers need not check every call. */
static void f_codegen_keep(FormaCodegen *out, NexusError *error) {
  if (out->error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    out->error = error;
  }
}

static void f_codegen_put(FormaCodegen *out, const char *text) {
  f_codegen_keep(out, nexus_strings_string_builder_append(out->builder, text));
}

/* An int32 as an expression; the lowest one has no literal of its own in C90. */
static void f_codegen_int32_put(FormaCodegen *out, int32 value) {
  if (value == INT32_MIN_VAL) {
    f_codegen_put(out, "(-2147483647 - 1)");
  } else {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "%d", value));
  }
}

static void f_codegen_real_put(FormaCodegen *out, real64 value) {
  char       text[40];
  uint_large i;

  if (!(value >= -REAL64_MAX_VAL && value <= REAL64_MAX_VAL)) {
    value = value > 0.0 ? 1.7976931348623157e308 : -1.7976931348623157e308;
  }

  (void)nexus_strings_string_format_with_truncation(text, NEXUS_SIZEOF(text), "%.17g", value);

  for (i = 0U; text[i] != '\0' && text[i] != '.' && text[i] != 'e'; i++) {
  }

  f_codegen_put(out, text);
  f_codegen_put(out, text[i] == '\0' ? ".0" : "");
}

/* A name in snake case, for function names: "PlayerState" becomes "player_state". */
static void f_codegen_snake_make(const char *name, char *out_snake, uint_large size) {
  uint_large length = 0U;
  uint_large i;

  for (i = 0U; name[i] != '\0' && length + 2U < size; i++) {
    char    character = name[i];
    boolean upper     = (boolean)(character >= 'A' && character <= 'Z');

    if (upper && i > 0U && name[i - 1U] != '_' &&
        ((name[i - 1U] >= 'a' && name[i - 1U] <= 'z') || (name[i - 1U] >= '0' && name[i - 1U] <= '9') ||
         (name[i + 1U] >= 'a' && name[i + 1U] <= 'z'))) {
      out_snake[length++] = '_';
    }

    out_snake[length++] = (char)(upper ? character - 'A' + 'a' : character);
  }

  out_snake[length] = '\0';
}

static void f_codegen_identifier_check(FormaCodegen *out, const char *name) {
  uint_large i;

  for (i = 0U; name[i] != '\0'; i++) {
    if (!((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= 'A' && name[i] <= 'Z') || name[i] == '_' ||
          (i > 0U && name[i] >= '0' && name[i] <= '9'))) {
      break;
    }
  }

  if ((i == 0U || name[i] != '\0') && out->error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    out->error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_UNSUPPORTED, "'%s' is not a C identifier", name);
  }
}

/* A C string literal, or an initializer list when it is longer than C90 promises to accept. */
static void f_codegen_string_put(FormaCodegen *out, const char *text) {
  uint_large length = nexus_strings_string_length_get(text);
  uint_large i;

  if (length >= 500U) {
    f_codegen_put(out, "{");

    for (i = 0U; i <= length; i++) {
      const char *separator = i % 24U == 23U ? ",\n " : ",";

      f_codegen_keep(out,
                     nexus_strings_string_builder_append_formatted(out->builder, "%d%s", (int)(signed char)text[i], i == length ? "}" : separator));
    }

    return;
  }

  f_codegen_put(out, "\"");

  for (i = 0U; i < length; i++) {
    byte character = (byte)text[i];

    if (character == '"' || character == '\\' || character == '?') {
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "\\%c", (int)character));
    } else if (character < 0x20U || character >= 0x7FU) {
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "\\%03o", (unsigned)character));
    } else {
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "%c", (int)character));
    }
  }

  f_codegen_put(out, "\"");
}

static void f_codegen_comment_put(FormaCodegen *out, const char *indent, const char *comment) {
  uint_large i;

  f_codegen_put(out, indent);
  f_codegen_put(out, "/* ");

  for (i = 0U; comment[i] != '\0'; i++) {
    char piece[3];

    piece[0] = comment[i];
    piece[1] = (comment[i] == '*' && comment[i + 1U] == '/') || (comment[i] == '/' && comment[i + 1U] == '*') ? ' ' : '\0';
    piece[2] = '\0';
    f_codegen_put(out, piece);
  }

  f_codegen_put(out, " */\n");
}

/* The C spelling of a type, with array lengths returned for after the declarator. */
static const char *f_codegen_type_spell(const FormaCodegen *out, FormaTypeDefinitionID type, uint32 *dimensions, uint32 *dimensions_count) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(out->runtime, type);

  while (definition->definition_kind == FTDK_ARRAY && *dimensions_count < F_CODEGEN_DIMENSIONS_MAX) {
    dimensions[(*dimensions_count)++] = definition->info.array.count;
    type                              = definition->info.array.element;
    definition                        = forma_runtime_type_get(out->runtime, type);
  }

  if (type < FBTD_COUNT) {
    return f_codegen_builtin_types[type];
  }

  if (definition->definition_kind == FTDK_LIST) {
    return "FormaList";
  }

  return definition->definition_kind == FTDK_REFERENCE ? "FormaReference" : definition->definition_name;
}

static void f_codegen_declarator_put(FormaCodegen *out, FormaTypeDefinitionID type, const char *name) {
  uint32      dimensions[F_CODEGEN_DIMENSIONS_MAX];
  uint32      count    = 0U;
  const char *spelling = f_codegen_type_spell(out, type, dimensions, &count);
  uint32      i;

  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "%s %s", spelling, name));

  for (i = 0U; i < count; i++) {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "[%u]", dimensions[i]));
  }
}

static void f_codegen_padding_put(FormaCodegen *out, uint32 size, uint32 *count) {
  if (size > 0U) {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  byte forma_padding_%u[%u];\n", (*count)++, size));
  }
}

/* "typedef char check[condition ? 1 : -1];", which fails to compile when the layout differs. */
static void f_codegen_check_put(FormaCodegen *out, const char *type, const char *member, uint32 expected) {
  if (member == NULL) {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                            out->builder, "typedef char %s_check_%s_size[NEXUS_SIZEOF(%s) == %uU ? 1 : -1];\n", out->prefix, type, type, expected));
  } else {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder,
                                                                      "typedef char %s_check_%s_%s[NEXUS_OFFSETOF(%s, %s) == %uU ? 1 : -1];\n",
                                                                      out->prefix, type, member, type, member, expected));
  }
}

static void f_codegen_type_put(FormaCodegen *out, FormaTypeDefinitionID type) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(out->runtime, type);
  const char                       *name       = definition->definition_name;
  uint32                            padding    = 0U;
  uint32                            position   = 0U;
  uint32                            i;

  if (definition->definition_kind == FTDK_ARRAY || definition->definition_kind == FTDK_LIST || definition->definition_kind == FTDK_REFERENCE ||
      definition->size == 0U) {
    return;
  }

  f_codegen_identifier_check(out, name);
  f_codegen_put(out, "\n");

  switch (definition->definition_kind) {
  case FTDK_ALIAS:
    f_codegen_put(out, "typedef ");
    f_codegen_declarator_put(out, definition->info.alias.alias_of, name);
    f_codegen_put(out, ";\n");
    break;
  case FTDK_ENUM:
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "typedef int32 %s;\nenum {\n", name));

    for (i = 0U; i < definition->info.t_enum.values_count; i++) {
      f_codegen_identifier_check(out, definition->info.t_enum.values[i].name);
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  %s_%s = ", name, definition->info.t_enum.values[i].name));
      f_codegen_int32_put(out, definition->info.t_enum.values[i].value);
      f_codegen_put(out, i + 1U == definition->info.t_enum.values_count ? "\n" : ",\n");
    }

    f_codegen_put(out, "};\n");
    break;
  case FTDK_STRUCT:
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "struct %s {\n", name));

    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      const FormaStructFieldDefinition *field    = definition->info.t_struct.ordered_fields + i;
      const FormaFieldMetadata         *metadata = field->metadata;

      f_codegen_identifier_check(out, field->name);
      f_codegen_padding_put(out, definition->info.t_struct.offsets[i] - position, &padding);

      if (metadata != NULL && metadata->comment != NULL) {
        f_codegen_comment_put(out, "  ", metadata->comment);
      }

      if (metadata != NULL && metadata->unit != NULL) {
        f_codegen_comment_put(out, "  ", metadata->unit);
      }

      f_codegen_put(out, "  ");
      f_codegen_declarator_put(out, field->type_definition_id, field->name);
      f_codegen_put(out, ";\n");
      position = definition->info.t_struct.offsets[i] + forma_runtime_type_get(out->runtime, field->type_definition_id)->size;
    }

    f_codegen_padding_put(out, definition->size - position, &padding);
    f_codegen_put(out, "};\n");
    break;
  case FTDK_UNION: {
    uint32 payload = definition->info.t_struct.offsets[0];

    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "typedef struct %s {\n  uint32 variant;\n", name));
    f_codegen_padding_put(out, payload - 4U, &padding);
    f_codegen_keep(out,
                   nexus_strings_string_builder_append_formatted(out->builder, "  union {\n    byte forma_bytes[%u];\n", definition->size - payload));

    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      f_codegen_identifier_check(out, definition->info.t_struct.ordered_fields[i].name);
      f_codegen_put(out, "    ");
      f_codegen_declarator_put(out, definition->info.t_struct.ordered_fields[i].type_definition_id, definition->info.t_struct.ordered_fields[i].name);
      f_codegen_put(out, ";\n");
    }

    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  } as;\n} %s;\nenum {\n", name));

    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  %s_variant_%s = %u%s\n", name,
                                                                        definition->info.t_struct.ordered_fields[i].name, i,
                                                                        i + 1U == definition->info.t_struct.ordered_fields_count ? "" : ","));
    }

    f_codegen_put(out, "};\n");
    break;
  }
  case FTDK_OPAQUE:
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "typedef %s %s {\n  byte bytes[%u];\n",
                                                                      definition->alignment > 1U ? "union" : "struct", name, definition->size));

    if (definition->alignment > 1U) {
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  uint%u forma_alignment;\n", definition->alignment * 8U));
    }

    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "} %s;\n", name));
    break;
  default:
    break;
  }

  f_codegen_check_put(out, name, NULL, definition->size);

  if (definition->definition_kind == FTDK_STRUCT) {
    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      f_codegen_check_put(out, name, definition->info.t_struct.ordered_fields[i].name, definition->info.t_struct.offsets[i]);
    }
  }
}

/* ---------------------------------------------------------------------------- */
/* REGISTRATION                                                                 */
/* ---------------------------------------------------------------------------- */

#define F_CODEGEN_CHECK "  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {\n    return error;\n  }\n"

/* A derived type has no name of its own in a header: it is spelled where it is used. */
static boolean f_codegen_is_derived(const FormaRuntime *runtime, FormaTypeDefinitionID type) {
  FormaTypeDefinitionKind kind = forma_runtime_type_get(runtime, type)->definition_kind;

  return (boolean)(type >= FBTD_COUNT && (kind == FTDK_ARRAY || kind == FTDK_LIST || kind == FTDK_REFERENCE));
}

/* A type the header declares and registers. */
static boolean f_codegen_is_named(const FormaRuntime *runtime, FormaTypeDefinitionID type) {
  return (boolean)(type >= FBTD_COUNT && !f_codegen_is_derived(runtime, type) && forma_runtime_type_get(runtime, type)->size != 0U);
}

/* The type a derived type is made from. */
static FormaTypeDefinitionID f_codegen_argument_get(const FormaRuntimeTypeDefinition *definition) {
  if (definition->definition_kind == FTDK_ARRAY) {
    return definition->info.array.element;
  }

  return definition->definition_kind == FTDK_LIST ? definition->info.list.element : definition->info.reference.target;
}

/*
Writes the statements that compute a derived type's ID; expression receives what names the
type afterwards.
*/
static void f_codegen_id_put(FormaCodegen *out, FormaTypeDefinitionID type, char *expression, uint32 depth) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(out->runtime, type);
  char                              inner[F_CODEGEN_NAME_SIZE];
  const char                       *call;

  if (type < FBTD_COUNT) {
    (void)nexus_strings_string_format_with_truncation(expression, F_CODEGEN_NAME_SIZE, "%s", f_codegen_builtin_ids[type]);

    return;
  }

  if (!f_codegen_is_derived(out->runtime, type) || depth >= F_CODEGEN_DIMENSIONS_MAX) {
    (void)nexus_strings_string_format_with_truncation(expression, F_CODEGEN_NAME_SIZE, "types->%s", definition->definition_name);

    return;
  }

  f_codegen_id_put(out, f_codegen_argument_get(definition), inner, depth + 1U);
  (void)nexus_strings_string_format_with_truncation(expression, F_CODEGEN_NAME_SIZE, "derived_%u", out->temporaries++);

  call = "reference";

  if (definition->definition_kind == FTDK_ARRAY) {
    call = "array";
  } else if (definition->definition_kind == FTDK_LIST) {
    call = "list";
  }

  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  error = forma_runtime_type_definition_register_%s(runtime, %s, ",
                                                                    call, inner));

  if (definition->definition_kind == FTDK_ARRAY) {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "%uU, ", definition->info.array.count));
  }

  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "&%s);\n" F_CODEGEN_CHECK, expression));
}

/* The number of derived IDs f_codegen_id_put will compute for a type. */
static uint32 f_codegen_derived_count(const FormaRuntime *runtime, FormaTypeDefinitionID type) {
  uint32 count = 0U;

  while (f_codegen_is_derived(runtime, type) && count < F_CODEGEN_DIMENSIONS_MAX) {
    type = f_codegen_argument_get(forma_runtime_type_get(runtime, type));
    count++;
  }

  return count;
}

/* The file-scope constants a struct's registration refers to. */
static void f_codegen_constants_put(FormaCodegen *out, const FormaRuntimeTypeDefinition *definition) {
  static const char *const labels[3] = {"default", "unit", "comment"};
  const char              *name      = definition->definition_name;
  uint32                   i;

  for (i = 0U; definition->definition_kind == FTDK_STRUCT && i < definition->info.t_struct.ordered_fields_count; i++) {
    const FormaStructFieldDefinition *field    = definition->info.t_struct.ordered_fields + i;
    const FormaFieldMetadata         *metadata = field->metadata;
    const char                       *strings[3];
    uint32                            j;

    if (metadata == NULL) {
      continue;
    }

    strings[0] = metadata->default_value;
    strings[1] = metadata->unit;
    strings[2] = metadata->comment;

    for (j = 0U; j < 3U; j++) {
      if (strings[j] != NULL) {
        f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "static const char %s_%s_%s_%s[] = ", out->prefix, name,
                                                                          field->name, labels[j]));
        f_codegen_string_put(out, strings[j]);
        f_codegen_put(out, ";\n");
      }
    }

    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "static const FormaFieldMetadata %s_%s_%s_metadata = {",
                                                                      out->prefix, name, field->name));

    for (j = 0U; j < 3U; j++) {
      if (strings[j] != NULL) {
        f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "%s_%s_%s_%s, ", out->prefix, name, field->name, labels[j]));
      } else {
        f_codegen_put(out, "NULL, ");
      }
    }

    f_codegen_real_put(out, metadata->has_minimum ? metadata->minimum : 0.0);
    f_codegen_put(out, ", ");
    f_codegen_real_put(out, metadata->has_maximum ? metadata->maximum : 0.0);
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, ", %s, %s};\n", metadata->has_minimum ? "TRUE" : "FALSE",
                                                                      metadata->has_maximum ? "TRUE" : "FALSE"));
  }
}

/* Writes the function that registers one named type unless the runtime already has it. */
static void f_codegen_register_put(FormaCodegen *out, FormaTypeDefinitionID type) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(out->runtime, type);
  FormaTypeDefinitionKind           kind       = definition->definition_kind;
  const char                       *name       = definition->definition_name;
  boolean                           members    = (boolean)(kind == FTDK_STRUCT || kind == FTDK_UNION);
  uint32                            derived    = 0U;
  uint32                            count      = 0U;
  char                              snake[F_CODEGEN_NAME_SIZE];
  char                              expression[F_CODEGEN_NAME_SIZE];
  const char                       *indent;
  uint32                            i;

  f_codegen_snake_make(name, snake, NEXUS_SIZEOF(snake));

  if (members) {
    count = definition->info.t_struct.ordered_fields_count;

    for (i = 0U; i < count; i++) {
      derived += f_codegen_derived_count(out->runtime, definition->info.t_struct.ordered_fields[i].type_definition_id);
    }
  } else if (kind == FTDK_ALIAS) {
    derived = f_codegen_derived_count(out->runtime, definition->info.alias.alias_of);
  } else if (kind == FTDK_ENUM) {
    count = definition->info.t_enum.values_count;
  }

  f_codegen_put(out, "\n");
  f_codegen_constants_put(out, definition);
  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                          out->builder, "static NEXUS_MAYBE_UNUSED NexusError *%s_%s_register(FormaRuntime *runtime, %sTypes *types) {\n",
                          out->prefix, snake, out->pascal));
  f_codegen_put(out, "  FormaTypeDefinition existing;\n  NexusError         *error;\n");

  if (members) {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  FormaStructFieldDefinition fields[%u];\n", count));
  } else if (kind == FTDK_ENUM) {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  FormaEnumValueDefinition values[%u];\n", count));
  } else if (kind == FTDK_OPAQUE) {
    f_codegen_put(out, "  FormaOpaqueDescriptor descriptor;\n");
  }

  for (i = 0U; i < derived; i++) {
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  FormaTypeDefinitionID derived_%u;\n", i));
  }

  /* A type that is already there is taken as it is, provided it has this layout. */
  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                          out->builder,
                          "\n  if (forma_runtime_type_definition_id_find(runtime, \"%s\", &types->%s)) {\n"
                          "    error = forma_runtime_type_definition_get(runtime, types->%s, &existing);\n"
                          "    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || existing.size == %uU) {\n      return error;\n    }\n",
                          name, name, name, definition->size));

  /* A struct may only have been declared so far. */
  indent = kind == FTDK_STRUCT ? "      " : "    ";
  f_codegen_put(out, kind == FTDK_STRUCT ? "    if (existing.size != 0U) {\n" : "");
  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                          out->builder,
                          "%sreturn NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE, \"'%%s' has another layout\", \"%s\");\n",
                          indent, name));
  f_codegen_put(out, kind == FTDK_STRUCT ? "    }\n  }\n\n" : "  }\n\n");

  out->temporaries = 0U;

  if (members) {
    for (i = 0U; i < count; i++) {
      const FormaStructFieldDefinition *field = definition->info.t_struct.ordered_fields + i;

      f_codegen_id_put(out, field->type_definition_id, expression, 0U);
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                              out->builder, "  fields[%u].name = \"%s\";\n  fields[%u].type_definition_id = %s;\n  fields[%u].metadata = ", i,
                              field->name, i, expression, i));

      if (field->metadata != NULL && kind == FTDK_STRUCT) {
        f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "&%s_%s_%s_metadata;\n", out->prefix, name, field->name));
      } else {
        f_codegen_put(out, "NULL;\n");
      }
    }

    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                            out->builder, "\n  return forma_runtime_type_definition_register_%s(runtime, \"%s\", fields, %uU, &types->%s);\n}\n",
                            kind == FTDK_UNION ? "union" : "struct", name, count, name));
  } else if (kind == FTDK_ENUM) {
    for (i = 0U; i < count; i++) {
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  values[%u].name = \"%s\";\n  values[%u].value = ", i,
                                                                        definition->info.t_enum.values[i].name, i));
      f_codegen_int32_put(out, definition->info.t_enum.values[i].value);
      f_codegen_put(out, ";\n");
    }

    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                            out->builder, "\n  return forma_runtime_type_definition_register_enum(runtime, \"%s\", values, %uU, &types->%s);\n}\n",
                            name, count, name));
  } else if (kind == FTDK_ALIAS) {
    f_codegen_id_put(out, definition->info.alias.alias_of, expression, 0U);
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                            out->builder, "  return forma_runtime_type_definition_register_alias(runtime, \"%s\", %s, %s, &types->%s);\n}\n", name,
                            expression, definition->info.alias.strict ? "TRUE" : "FALSE", name));
  } else {
    /* Hooks cannot be generated: a type that needs them is registered before this runs. */
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                            out->builder,
                            "  nexus_memory_bytes_clear(&descriptor, NEXUS_SIZEOF(descriptor));\n  descriptor.name      = \"%s\";\n"
                            "  descriptor.size      = %uU;\n  descriptor.alignment = %uU;\n\n"
                            "  return forma_runtime_type_definition_register_opaque(runtime, &descriptor, &types->%s);\n}\n",
                            name, definition->size, definition->alignment, name));
  }
}

/* ---------------------------------------------------------------------------- */
/* ACCESSORS                                                                    */
/* ---------------------------------------------------------------------------- */

static void f_codegen_accessors_put(FormaCodegen *out, FormaTypeDefinitionID type) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(out->runtime, type);
  const char                       *name       = definition->definition_name;
  const char                       *prefix     = out->prefix;
  const char                       *types      = out->pascal;
  char                              snake[F_CODEGEN_NAME_SIZE];
  uint32                            i;

  if (definition->definition_kind != FTDK_STRUCT && definition->definition_kind != FTDK_UNION) {
    return;
  }

  f_codegen_snake_make(name, snake, NEXUS_SIZEOF(snake));

  if (definition->definition_kind == FTDK_UNION) {
    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      const char *member = definition->info.t_struct.ordered_fields[i].name;

      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                              out->builder,
                              "\nstatic NEXUS_MAYBE_UNUSED NexusError *%s_%s_%s_select(FormaHandle *handle, const %sTypes *types, %s *value) {\n"
                              "  return forma_union_select(handle, types->%s, value, %s_variant_%s);\n}\n",
                              prefix, snake, member, types, name, name, name, member));
    }

    return;
  }

  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                          out->builder,
                          "\nstatic NEXUS_MAYBE_UNUSED const %s *%s_%s_get(const FormaHandle *handle, const %sTypes *types, FormaRecordIndex index) {\n"
                          "  return (const %s *)forma_table_record_get(handle, types->%s, index);\n}\n",
                          name, prefix, snake, types, name, name));
  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                          out->builder,
                          "\nstatic NEXUS_MAYBE_UNUSED %s *%s_%s_edit(FormaHandle *handle, const %sTypes *types, FormaRecordIndex index) {\n"
                          "  return (%s *)forma_table_record_edit(handle, types->%s, index);\n}\n",
                          name, prefix, snake, types, name, name));
  f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                          out->builder,
                          "\nstatic NEXUS_MAYBE_UNUSED NexusError *%s_%s_append(FormaHandle *handle, const %sTypes *types, FormaRecordIndex *out_index) {\n"
                          "  return forma_table_record_append(handle, types->%s, out_index);\n}\n",
                          prefix, snake, types, name));

  for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
    const FormaStructFieldDefinition *field      = definition->info.t_struct.ordered_fields + i;
    const FormaRuntimeTypeDefinition *field_type = forma_runtime_type_get(out->runtime, field->type_definition_id);
    uint32                            dimensions[F_CODEGEN_DIMENSIONS_MAX];
    uint32                            count = 0U;
    const char                       *element;

    if (field_type->definition_kind != FTDK_LIST) {
      continue;
    }

    /* Lists of arrays are reached through forma_list_get: their pointer types read badly. */
    element = f_codegen_type_spell(out, field_type->info.list.element, dimensions, &count);
    if (count != 0U) {
      continue;
    }

    f_codegen_keep(out,
                   nexus_strings_string_builder_append_formatted(
                       out->builder,
                       "\nstatic NEXUS_MAYBE_UNUSED const %s *%s_%s_%s_get(const FormaHandle *handle, const %sTypes *types, const %s *record) {\n"
                       "  return (const %s *)forma_list_get(handle, types->list_%s_%s, record->%s);\n}\n",
                       element, prefix, snake, field->name, types, name, element, name, field->name, field->name));
    f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                            out->builder,
                            "\nstatic NEXUS_MAYBE_UNUSED NexusError *%s_%s_%s_append(FormaHandle *handle, const %sTypes *types, %s *record, "
                            "%s **out_element) {\n"
                            "  void       *added = NULL;\n"
                            "  NexusError *error = forma_list_append(handle, types->list_%s_%s, &record->%s, &added);\n\n"
                            "  *out_element = (%s *)added;\n\n  return error;\n}\n",
                            prefix, snake, field->name, types, name, element, name, field->name, field->name, element));
  }
}

/* The Types struct members for the list fields of a struct, or the statements that fill them. */
static void f_codegen_list_members_put(FormaCodegen *out, FormaTypeDefinitionID type, boolean assign) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(out->runtime, type);
  const char                       *name       = definition->definition_name;
  uint32                            i;

  for (i = 0U; definition->definition_kind == FTDK_STRUCT && i < definition->info.t_struct.ordered_fields_count; i++) {
    const FormaStructFieldDefinition *field = definition->info.t_struct.ordered_fields + i;

    if (forma_runtime_type_get(out->runtime, field->type_definition_id)->definition_kind != FTDK_LIST) {
      continue;
    }

    if (!assign) {
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(out->builder, "  FormaTypeDefinitionID list_%s_%s;\n", name, field->name));
    } else {
      /* The field's own list type, read from the struct that is registered. */
      f_codegen_keep(out, nexus_strings_string_builder_append_formatted(
                              out->builder,
                              "  error = forma_runtime_type_definition_get(runtime, types->%s, &existing);\n" F_CODEGEN_CHECK
                              "  types->list_%s_%s = existing.info.t_struct.ordered_fields[%u].type_definition_id;\n",
                              name, name, field->name, i));
    }
  }
}

NexusError *forma_codegen_header_write(FormaRuntime *runtime, const FormaTypeDefinitionID *types, uint16 types_count, const char *prefix,
                                       NexusStringBuilder *builder) {
  FormaCodegen           out;
  FormaTypeDefinitionID *order;
  uint32                 order_count;
  uint32                 total;
  uint32                 i;
  boolean                has_lists = FALSE;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(types != NULL, "types must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(prefix != NULL, "prefix must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(builder != NULL, "out must not be NULL");

  total = (uint32)nexus_data_slabbed_list_length_get(runtime->type_definitions);

  for (i = 0U; i < types_count; i++) {
    if (types[i] >= total) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "type ID '%u' is invalid", (uint32)types[i]);
    }
  }

  out.runtime     = runtime;
  out.builder     = builder;
  out.error       = NEXUS_PROGRAM_ERROR_SUCCESS();
  out.prefix      = prefix;
  out.temporaries = 0U;

  f_codegen_identifier_check(&out, prefix);
  if (out.error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return out.error;
  }

  (void)nexus_strings_string_format_with_truncation(out.pascal, NEXUS_SIZEOF(out.pascal), "%s", prefix);
  out.pascal[0] = (char)(out.pascal[0] >= 'a' && out.pascal[0] <= 'z' ? out.pascal[0] - 'a' + 'A' : out.pascal[0]);

  order = (FormaTypeDefinitionID *)nexus_memory_allocate((total + 1U) * NEXUS_SIZEOF(*order));
  forma_format_types_order(runtime, types, types_count, order, &order_count);

  f_codegen_put(&out, "/* Generated by forma_codegen_header_write. Do not edit. */\n#pragma once\n\n#include <nexus.h>\n#include <forma.h>\n\n");

  /* Lists and links may name a struct before its body. */
  for (i = 0U; i < order_count; i++) {
    const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, order[i]);

    if (definition->definition_kind == FTDK_STRUCT && f_codegen_is_named(runtime, order[i])) {
      f_codegen_keep(&out, nexus_strings_string_builder_append_formatted(builder, "typedef struct %s %s;\n", definition->definition_name,
                                                                         definition->definition_name));
    }
  }

  for (i = 0U; i < order_count; i++) {
    if (order[i] >= FBTD_COUNT) {
      f_codegen_type_put(&out, order[i]);
    }
  }

  for (i = 0U; i < order_count && !has_lists; i++) {
    const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, order[i]);
    uint32                            field;

    for (field = 0U; definition->definition_kind == FTDK_STRUCT && field < definition->info.t_struct.ordered_fields_count; field++) {
      FormaTypeDefinitionID type = definition->info.t_struct.ordered_fields[field].type_definition_id;

      has_lists = (boolean)(has_lists || forma_runtime_type_get(runtime, type)->definition_kind == FTDK_LIST);
    }
  }

  f_codegen_keep(&out, nexus_strings_string_builder_append_formatted(
                           builder, "\n/* The runtime IDs of the types above. */\ntypedef struct %sTypes {\n", out.pascal));

  for (i = 0U; i < order_count; i++) {
    if (f_codegen_is_named(runtime, order[i])) {
      f_codegen_keep(&out, nexus_strings_string_builder_append_formatted(builder, "  FormaTypeDefinitionID %s;\n",
                                                                         forma_runtime_type_get(runtime, order[i])->definition_name));
      f_codegen_list_members_put(&out, order[i], FALSE);
    }
  }

  f_codegen_keep(&out, nexus_strings_string_builder_append_formatted(builder, "} %sTypes;\n", out.pascal));

  for (i = 0U; i < order_count; i++) {
    if (f_codegen_is_named(runtime, order[i])) {
      f_codegen_register_put(&out, order[i]);
    }
  }

  f_codegen_keep(&out, nexus_strings_string_builder_append_formatted(
                           builder,
                           "\n/* Registers every type above and fills in their IDs. */\n"
                           "static NEXUS_MAYBE_UNUSED NexusError *%s_types_register(FormaRuntime *runtime, %sTypes *types) {\n"
                           "%s  NexusError *error;\n\n",
                           prefix, out.pascal, has_lists ? "  FormaTypeDefinition existing;\n" : ""));

  for (i = 0U; i < order_count; i++) {
    const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, order[i]);

    if (definition->definition_kind == FTDK_STRUCT && f_codegen_is_named(runtime, order[i])) {
      f_codegen_keep(&out, nexus_strings_string_builder_append_formatted(
                               builder, "  error = forma_runtime_type_definition_declare_struct(runtime, \"%s\", &types->%s);\n" F_CODEGEN_CHECK,
                               definition->definition_name, definition->definition_name));
    }
  }

  for (i = 0U; i < order_count; i++) {
    if (f_codegen_is_named(runtime, order[i])) {
      char snake[F_CODEGEN_NAME_SIZE];

      f_codegen_snake_make(forma_runtime_type_get(runtime, order[i])->definition_name, snake, NEXUS_SIZEOF(snake));
      f_codegen_keep(
          &out, nexus_strings_string_builder_append_formatted(builder, "  error = %s_%s_register(runtime, types);\n" F_CODEGEN_CHECK, prefix, snake));
    }
  }

  for (i = 0U; i < order_count; i++) {
    if (f_codegen_is_named(runtime, order[i])) {
      f_codegen_list_members_put(&out, order[i], TRUE);
    }
  }

  f_codegen_put(&out, "\n  return NEXUS_PROGRAM_ERROR_SUCCESS();\n}\n");

  for (i = 0U; i < order_count; i++) {
    if (f_codegen_is_named(runtime, order[i])) {
      f_codegen_accessors_put(&out, order[i]);
    }
  }

  nexus_memory_deallocate(order);

  return out.error;
}
