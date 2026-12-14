#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

#define F_PARSER_DIMENSIONS_MAX 8U

/* A struct tag that names a type registered under its typedef name. */
typedef struct FormaParserTag {
  char                  name[F_NAME_LENGTH_MAX + 1U];
  FormaTypeDefinitionID type;
} FormaParserTag;

typedef struct FormaParser {
  FormaRuntime       *runtime;
  const FormaRuntime *fallback;
  FormaLexer         *lexer;

  NexusDataList *tags;    /* FormaParserTag */
  char          *scratch; /* strings of the declaration being read */
  uint_large     scratch_size;
  uint_large     scratch_capacity;
} FormaParser;

/* One field as read, before its pointers can be fixed. */
typedef struct FormaParserField {
  uint_large            name; /* offsets into the scratch strings; 0 means none */
  uint_large            default_value;
  uint_large            unit;
  uint_large            comment;
  FormaTypeDefinitionID type;
  FormaFieldMetadata    metadata;
  boolean               has_metadata;
} FormaParserField;

static NexusError *f_parser_syntax_error(FormaToken token, const char *expected) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_SYNTAX, "line %u: expected %s, found '%.*s'", token.line, expected, (int)token.length,
                                     token.start);
}

static NexusError *f_parser_unsupported_error(uint32 line, const char *what) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_UNSUPPORTED, "line %u: %s", line, what);
}

/* Keeps a copy of length bytes and returns where, as an offset that survives growth. */
static uint_large f_parser_string_keep(FormaParser *parser, const char *start, uint_large length) {
  uint_large at = parser->scratch_size;

  if (at + length + 1U > parser->scratch_capacity) {
    uint_large capacity = (at + length + 1U) * 2U;
    char      *scratch  = (char *)nexus_memory_allocate(capacity);

    nexus_memory_bytes_copy(parser->scratch, scratch, at);
    nexus_memory_deallocate(parser->scratch);
    parser->scratch          = scratch;
    parser->scratch_capacity = capacity;
  }

  nexus_memory_bytes_copy(start, parser->scratch + at, length);
  parser->scratch[at + length] = '\0';
  parser->scratch_size         = at + length + 1U;

  return at;
}

static NexusError *f_parser_punctuation_expect(FormaParser *parser, const char *punctuation) {
  FormaToken token = forma_lexer_next(parser->lexer);

  return forma_lexer_token_is(token, punctuation) ? NEXUS_PROGRAM_ERROR_SUCCESS() : f_parser_syntax_error(token, punctuation);
}

static boolean f_parser_punctuation_take(FormaParser *parser, const char *punctuation) {
  if (!forma_lexer_token_is(forma_lexer_peek(parser->lexer), punctuation)) {
    return FALSE;
  }

  (void)forma_lexer_next(parser->lexer);

  return TRUE;
}

static NexusError *f_parser_name_read(FormaParser *parser, char *out_name) {
  FormaToken token = forma_lexer_next(parser->lexer);

  if (token.kind != FTK_IDENTIFIER || !forma_lexer_token_copy(token, out_name, F_NAME_LENGTH_MAX + 1U)) {
    return f_parser_syntax_error(token, "a name");
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* A non-negative integer: decimal, hexadecimal or the name of an enum value read earlier. */
static NexusError *f_parser_integer_read(FormaParser *parser, int64 minimum, int64 maximum, int64 *out_value) {
  FormaToken token = forma_lexer_next(parser->lexer);
  char       text[F_NAME_LENGTH_MAX + 1U];
  uint_large i;
  int64      value    = 0;
  boolean    negative = FALSE;

  if (!forma_lexer_token_copy(token, text, NEXUS_SIZEOF(text))) {
    return f_parser_syntax_error(token, "a number");
  }

  if (token.kind == FTK_IDENTIFIER) {
    uint_large count = nexus_data_slabbed_list_length_get(parser->runtime->type_definitions);

    for (i = FBTD_COUNT; i < count; i++) {
      const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(parser->runtime, (FormaTypeDefinitionID)i);
      uint16                            j;

      for (j = 0U; definition->definition_kind == FTDK_ENUM && j < definition->info.t_enum.values_count; j++) {
        if (nexus_strings_string_equals(definition->info.t_enum.values[j].name, text)) {
          value = definition->info.t_enum.values[j].value;
          goto check;
        }
      }
    }

    return f_parser_syntax_error(token, "a number or an enum value");
  }

  if (token.kind != FTK_NUMBER) {
    return f_parser_syntax_error(token, "a number");
  }

  i        = text[0] == '-' || text[0] == '+' ? 1U : 0U;
  negative = (boolean)(text[0] == '-');

  if (text[i] == '0' && (text[i + 1U] == 'x' || text[i + 1U] == 'X')) {
    for (i += 2U; text[i] != '\0' && value <= INT32_MAX_VAL; i++) {
      char  digit = text[i];
      int64 number;

      if (digit >= '0' && digit <= '9') {
        number = digit - '0';
      } else if (digit >= 'a' && digit <= 'f') {
        number = digit - 'a' + 10;
      } else if (digit >= 'A' && digit <= 'F') {
        number = digit - 'A' + 10;
      } else {
        break;
      }

      value = (value * 16) + number;
    }
  } else {
    for (; text[i] >= '0' && text[i] <= '9' && value <= INT32_MAX_VAL; i++) {
      value = (value * 10) + (text[i] - '0');
    }
  }

  /* C integer suffixes. */
  while (text[i] == 'u' || text[i] == 'U' || text[i] == 'l' || text[i] == 'L') {
    i++;
  }

  if (text[i] != '\0') {
    return f_parser_syntax_error(token, "a number");
  }

  value = negative ? -value : value;

check:
  if (value < minimum || value > maximum) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_VALUE_OUT_OF_RANGE, "line %u: %s is out of range", token.line, text);
  }

  *out_value = value;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_parser_type_find(FormaRuntime *runtime, const FormaRuntime *fallback, const char *name, uint32 line,
                                   FormaTypeDefinitionID *out_type) {
  FormaTypeDefinitionID found;

  if (forma_runtime_type_definition_id_find(runtime, name, out_type)) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (fallback != NULL && forma_runtime_type_definition_id_find(fallback, name, &found)) {
    return forma_schema_types_adopt(runtime, fallback, found, out_type);
  }

  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_SOURCE_UNKNOWN_NAME, "line %u: unknown type '%s'", line, name);
}

/* The struct a tag or name stands for, declaring it when it is new. */
static NexusError *f_parser_struct_find(FormaParser *parser, const char *name, uint32 line, FormaTypeDefinitionID *out_type) {
  uint_large            i;
  FormaTypeDefinitionID found;

  for (i = 0U; i < nexus_data_list_length_get(parser->tags); i++) {
    const FormaParserTag *tag = (const FormaParserTag *)nexus_data_list_data_get(parser->tags) + i;

    if (nexus_strings_string_equals(tag->name, name)) {
      *out_type = tag->type;

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }
  }

  if (!forma_runtime_type_definition_id_find(parser->runtime, name, &found) && parser->fallback != NULL &&
      forma_runtime_type_definition_id_find(parser->fallback, name, &found)) {
    return forma_parser_type_find(parser->runtime, parser->fallback, name, line, out_type);
  }

  return forma_runtime_type_definition_declare_struct(parser->runtime, name, out_type);
}

/* The fixed-width type a C or Nexus spelling stands for. */
static boolean f_parser_scalar_find(const char *name, FormaTypeDefinitionID *out_type) {
  static const struct {
    const char           *name;
    FormaTypeDefinitionID type;
  } scalars[] = {{"uint8_t", FBTD_UINT8}, {"uint16_t", FBTD_UINT16}, {"uint32_t", FBTD_UINT32}, {"uint64_t", FBTD_UINT64}, {"int8_t", FBTD_INT8},
                 {"int16_t", FBTD_INT16}, {"int32_t", FBTD_INT32},   {"int64_t", FBTD_INT64},   {"byte", FBTD_UINT8},      {"float", FBTD_REAL32},
                 {"double", FBTD_REAL64}, {"f_real", FBTD_REAL},     {"bool", FBTD_BOOLEAN},    {"_Bool", FBTD_BOOLEAN},   {"FormaText", FBTD_TEXT}};
  uint32 i;

  for (i = 0U; i < NEXUS_SIZEOF(scalars) / NEXUS_SIZEOF(scalars[0]); i++) {
    if (nexus_strings_string_equals(name, scalars[i].name)) {
      *out_type = scalars[i].type;

      return TRUE;
    }
  }

  return FALSE;
}

static NexusError *f_parser_dimensions_apply(FormaParser *parser, FormaTypeDefinitionID *type);
static NexusError *f_parser_members_register(FormaParser *parser, const char *name, boolean is_union, uint32 line, FormaTypeDefinitionID *out_type,
                                             uint32 depth);
static NexusError *f_parser_enum_register(FormaParser *parser, const char *name, FormaTypeDefinitionID *out_type);
static NexusError *f_parser_base_read(FormaParser *parser, FormaToken token, FormaTypeDefinitionID *out_type, boolean *out_is_char, uint32 depth);

/*
Reads a type: everything before the declarator's stars and name. out_is_char marks the spelling
that makes "char *" mean text.
*/
static NexusError *f_parser_type_read(FormaParser *parser, FormaToken token, FormaTypeDefinitionID *out_type, boolean *out_is_char, uint32 depth) {
  NexusError *error;
  char        name[F_NAME_LENGTH_MAX + 1U];
  uint32      longs       = 0U;
  boolean     is_unsigned = FALSE;
  boolean     is_signed   = FALSE;
  boolean     is_short    = FALSE;
  boolean     is_char     = FALSE;
  boolean     is_int      = FALSE;

  *out_is_char = FALSE;

  if (depth >= F_VALUE_DEPTH_MAX) {
    return f_parser_unsupported_error(token.line, "types nest too deeply");
  }

  while (forma_lexer_token_is(token, "const") || forma_lexer_token_is(token, "volatile")) {
    token = forma_lexer_next(parser->lexer);
  }

  if (token.kind != FTK_IDENTIFIER) {
    return f_parser_syntax_error(token, "a type");
  }

  if (forma_lexer_token_is(token, "struct")) {
    error = f_parser_name_read(parser, name);

    return error->code != GLOBAL_NEXUS_ERROR_SUCCESS ? error : f_parser_struct_find(parser, name, token.line, out_type);
  }

  if (forma_lexer_token_is(token, "union") || forma_lexer_token_is(token, "enum")) {
    error = f_parser_name_read(parser, name);

    return error->code != GLOBAL_NEXUS_ERROR_SUCCESS ? error : forma_parser_type_find(parser->runtime, parser->fallback, name, token.line, out_type);
  }

  if (forma_lexer_token_is(token, "list") || forma_lexer_token_is(token, "FORMA_LIST") || forma_lexer_token_is(token, "ref") ||
      forma_lexer_token_is(token, "FORMA_REF")) {
    boolean               is_list = (boolean)(forma_lexer_token_is(token, "list") || forma_lexer_token_is(token, "FORMA_LIST"));
    const char           *close   = token.start[0] == 'F' ? ")" : ">";
    FormaTypeDefinitionID inner;
    FormaToken            next;
    boolean               inner_is_char;

    error = f_parser_punctuation_expect(parser, token.start[0] == 'F' ? "(" : "<");
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    next = forma_lexer_next(parser->lexer);

    if (!is_list) {
      /* A link's target may be declared later. */
      if (forma_lexer_token_is(next, "struct")) {
        next = forma_lexer_next(parser->lexer);
      }

      if (next.kind != FTK_IDENTIFIER || !forma_lexer_token_copy(next, name, NEXUS_SIZEOF(name))) {
        return f_parser_syntax_error(next, "a struct name");
      }

      error = f_parser_struct_find(parser, name, next.line, &inner);
    } else {
      error = f_parser_base_read(parser, next, &inner, &inner_is_char, depth + 1U);

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && f_parser_punctuation_take(parser, "*")) {
        if (inner_is_char) {
          inner = FBTD_TEXT;
        } else {
          error = forma_runtime_type_definition_register_reference(parser->runtime, inner, &inner);
        }
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_parser_dimensions_apply(parser, &inner);
      }
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = f_parser_punctuation_expect(parser, close);
    }

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    return is_list ? forma_runtime_type_definition_register_list(parser->runtime, inner, out_type)
                   : forma_runtime_type_definition_register_reference(parser->runtime, inner, out_type);
  }

  for (;;) {
    if (forma_lexer_token_is(token, "unsigned")) {
      is_unsigned = TRUE;
    } else if (forma_lexer_token_is(token, "signed")) {
      is_signed = TRUE;
    } else if (forma_lexer_token_is(token, "short")) {
      is_short = TRUE;
    } else if (forma_lexer_token_is(token, "long")) {
      longs++;
    } else if (forma_lexer_token_is(token, "char")) {
      is_char = TRUE;
    } else if (forma_lexer_token_is(token, "int")) {
      is_int = TRUE;
    } else {
      return f_parser_syntax_error(token, "a type");
    }

    token = forma_lexer_peek(parser->lexer);

    if (!(forma_lexer_token_is(token, "unsigned") || forma_lexer_token_is(token, "signed") || forma_lexer_token_is(token, "short") ||
          forma_lexer_token_is(token, "long") || forma_lexer_token_is(token, "char") || forma_lexer_token_is(token, "int"))) {
      break;
    }

    token = forma_lexer_next(parser->lexer);
  }

  if (longs == 1U) {
    return f_parser_unsupported_error(token.line, "'long' differs in size between machines; use a fixed width");
  }

  *out_is_char = (boolean)(is_char && !is_unsigned && !is_signed);

  if (is_char) {
    *out_type = is_unsigned ? FBTD_UINT8 : FBTD_INT8;
  } else if (is_short) {
    *out_type = is_unsigned ? FBTD_UINT16 : FBTD_INT16;
  } else if (longs == 2U) {
    *out_type = is_unsigned ? FBTD_UINT64 : FBTD_INT64;
  } else if (is_int || is_unsigned || is_signed) {
    *out_type = is_unsigned ? FBTD_UINT32 : FBTD_INT32;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* As f_parser_type_read, also resolving single-word names. */
static NexusError *f_parser_base_read(FormaParser *parser, FormaToken token, FormaTypeDefinitionID *out_type, boolean *out_is_char, uint32 depth) {
  static const char *const rejected[] = {"size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t", "wchar_t", "uint_large", "int_large", "void"};
  char                     name[F_NAME_LENGTH_MAX + 1U];
  uint_large               i;

  while (forma_lexer_token_is(token, "const") || forma_lexer_token_is(token, "volatile")) {
    token = forma_lexer_next(parser->lexer);
  }

  if (token.kind != FTK_IDENTIFIER || !forma_lexer_token_copy(token, name, NEXUS_SIZEOF(name))) {
    return f_parser_syntax_error(token, "a type");
  }

  if (nexus_strings_string_equals(name, "struct") || nexus_strings_string_equals(name, "union") || nexus_strings_string_equals(name, "enum") ||
      nexus_strings_string_equals(name, "list") || nexus_strings_string_equals(name, "ref") || nexus_strings_string_equals(name, "FORMA_LIST") ||
      nexus_strings_string_equals(name, "FORMA_REF") || nexus_strings_string_equals(name, "unsigned") ||
      nexus_strings_string_equals(name, "signed") || nexus_strings_string_equals(name, "short") || nexus_strings_string_equals(name, "long") ||
      nexus_strings_string_equals(name, "char") || nexus_strings_string_equals(name, "int")) {
    return f_parser_type_read(parser, token, out_type, out_is_char, depth);
  }

  *out_is_char = FALSE;

  for (i = 0U; i < NEXUS_SIZEOF(rejected) / NEXUS_SIZEOF(rejected[0]); i++) {
    if (nexus_strings_string_equals(name, rejected[i])) {
      return f_parser_unsupported_error(token.line, "this type's size or meaning differs between machines; use a fixed width");
    }
  }

  if (f_parser_scalar_find(name, out_type)) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (forma_runtime_type_definition_id_find(parser->runtime, name, out_type)) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  for (i = 0U; i < nexus_data_list_length_get(parser->tags); i++) {
    const FormaParserTag *tag = (const FormaParserTag *)nexus_data_list_data_get(parser->tags) + i;

    if (nexus_strings_string_equals(tag->name, name)) {
      *out_type = tag->type;

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }
  }

  return forma_parser_type_find(parser->runtime, parser->fallback, name, token.line, out_type);
}

/* Applies the "[n]" and "[]" suffixes that follow, the leftmost being the outermost; "[]" is a list. */
static NexusError *f_parser_dimensions_apply(FormaParser *parser, FormaTypeDefinitionID *type) {
  int64       counts[F_PARSER_DIMENSIONS_MAX] = {0}; /* 0 is a list */
  NexusError *error                           = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint32      count                           = 0U;

  while (f_parser_punctuation_take(parser, "[")) {
    if (count == F_PARSER_DIMENSIONS_MAX) {
      return f_parser_unsupported_error(parser->lexer->line, "too many array dimensions");
    }

    if (!f_parser_punctuation_take(parser, "]")) {
      error = f_parser_integer_read(parser, 1, FORMA_TYPE_DEFINITION_SIZE_MAX, &counts[count]);

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_parser_punctuation_expect(parser, "]");
      }

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }
    }

    count++;
  }

  while (count > 0U && error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    count--;
    error = counts[count] == 0 ? forma_runtime_type_definition_register_list(parser->runtime, *type, type)
                               : forma_runtime_type_definition_register_array(parser->runtime, *type, (uint32)counts[count], type);
  }

  return error;
}

/* Reads the FORMA_ annotations that follow or precede a declarator. */
static NexusError *f_parser_annotations_read(FormaParser *parser, FormaParserField *field) {
  for (;;) {
    FormaToken  token = forma_lexer_peek(parser->lexer);
    NexusError *error;

    if (forma_lexer_token_is(token, "FORMA_DEFAULT")) {
      NexusDataList *defines;
      const char    *start;
      const char    *end;
      const char    *kept;
      uint_large     at;
      uint32         depth = 1U;

      (void)forma_lexer_next(parser->lexer);
      error = f_parser_punctuation_expect(parser, "(");
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }

      /* The value is kept as written, so the lexer must not put defines' values in place of it. */
      defines                = parser->lexer->defines;
      parser->lexer->defines = NULL;
      token                  = forma_lexer_next(parser->lexer);
      start                  = token.start;
      end                    = token.start;
      kept                   = token.start;
      at                     = parser->scratch_size;

      while (token.kind != FTK_END && (depth > 1U || !forma_lexer_token_is(token, ")"))) {
        const FormaLexerDefine *define = token.kind == FTK_IDENTIFIER && defines != NULL ? forma_lexer_define_find(defines, token) : NULL;

        depth += forma_lexer_token_is(token, "(") ? 1U : 0U;
        depth -= forma_lexer_token_is(token, ")") ? 1U : 0U;
        end = token.start + token.length;

        /* Each piece drops the NUL the one before it ended with. */
        if (define != NULL) {
          (void)f_parser_string_keep(parser, kept, (uint_large)(token.start - kept));
          parser->scratch_size--;
          (void)f_parser_string_keep(parser, define->value, define->value_length);
          parser->scratch_size--;
          kept = end;
        }

        token = forma_lexer_next(parser->lexer);
      }

      parser->lexer->defines = defines;

      if (token.kind == FTK_END || end == start) {
        return f_parser_syntax_error(token, "a default value and ')'");
      }

      (void)f_parser_string_keep(parser, kept, (uint_large)(end - kept));
      field->default_value = at;
    } else if (forma_lexer_token_is(token, "FORMA_UNIT")) {
      char      *decoded;
      uint_large length;

      (void)forma_lexer_next(parser->lexer);
      error = f_parser_punctuation_expect(parser, "(");
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }

      token   = forma_lexer_next(parser->lexer);
      decoded = (char *)nexus_memory_allocate(token.length + 1U);

      if (!forma_lexer_string_decode(token, decoded, &length)) {
        nexus_memory_deallocate(decoded);

        return f_parser_syntax_error(token, "a quoted unit");
      }

      field->unit = f_parser_string_keep(parser, decoded, length);
      nexus_memory_deallocate(decoded);

      error = f_parser_punctuation_expect(parser, ")");
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }
    } else if (forma_lexer_token_is(token, "FORMA_RANGE")) {
      uint32 bound;

      (void)forma_lexer_next(parser->lexer);
      error = f_parser_punctuation_expect(parser, "(");
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }

      for (bound = 0U; bound < 2U; bound++) {
        char   text[64];
        real64 number;

        token = forma_lexer_next(parser->lexer);

        if (!forma_lexer_token_copy(token, text, NEXUS_SIZEOF(text)) ||
            nexus_strings_string_to_real64(text, &number)->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
          return f_parser_syntax_error(token, "a number");
        }

        if (bound == 0U) {
          field->metadata.minimum     = number;
          field->metadata.has_minimum = TRUE;
          error                       = f_parser_punctuation_expect(parser, ",");
        } else {
          field->metadata.maximum     = number;
          field->metadata.has_maximum = TRUE;
          error                       = f_parser_punctuation_expect(parser, ")");
        }

        if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
          return error;
        }
      }
    } else {
      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    field->has_metadata = TRUE;
  }
}

/* Keeps a comment's text without the space around it; 0 when nothing is left. */
static uint_large f_parser_comment_keep(FormaParser *parser) {
  const char *start  = parser->lexer->comment;
  uint_large  length = parser->lexer->comment_length;

  while (length > 0U && (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r' || *start == '*')) {
    start++;
    length--;
  }

  while (length > 0U && (start[length - 1U] == ' ' || start[length - 1U] == '\t' || start[length - 1U] == '\n' || start[length - 1U] == '\r')) {
    length--;
  }

  return length == 0U ? 0U : f_parser_string_keep(parser, start, length);
}

static void f_parser_qualifiers_skip(FormaParser *parser) {
  while (f_parser_punctuation_take(parser, "const") || f_parser_punctuation_take(parser, "volatile")) {
  }
}

/* Passes the braced body the lookahead stands before and returns the token after it. */
static FormaToken f_parser_body_skip(FormaLexer *ahead) {
  FormaToken token;
  uint32     depth = 0U;

  do {
    token = forma_lexer_next(ahead);
    depth += forma_lexer_token_is(token, "{") ? 1U : 0U;
    depth -= forma_lexer_token_is(token, "}") ? 1U : 0U;
  } while (token.kind != FTK_END && depth > 0U);

  return forma_lexer_next(ahead);
}

/* The name of a type declared without a tag inside owner: "Owner_member", from the first declarator. */
static NexusError *f_parser_member_type_name_make(const FormaParser *parser, const char *owner, char *out_name) {
  FormaLexer ahead        = *parser->lexer;
  FormaToken token        = f_parser_body_skip(&ahead);
  uint_large owner_length = nexus_strings_string_length_get(owner);

  while (forma_lexer_token_is(token, "*") || forma_lexer_token_is(token, "FORMA_DEFAULT") || forma_lexer_token_is(token, "FORMA_UNIT") ||
         forma_lexer_token_is(token, "FORMA_RANGE")) {
    if (forma_lexer_token_is(token, "*")) {
      token = forma_lexer_next(&ahead);
    } else {
      while (token.kind != FTK_END && !forma_lexer_token_is(token, ")")) {
        token = forma_lexer_next(&ahead);
      }

      token = forma_lexer_next(&ahead);
    }
  }

  if (token.kind != FTK_IDENTIFIER) {
    return f_parser_syntax_error(token, "a member name after '}'");
  }

  if (owner_length + 1U + token.length > F_NAME_LENGTH_MAX) {
    return f_parser_unsupported_error(token.line, "the name made for a nested type is too long; give it a tag");
  }

  nexus_memory_bytes_copy(owner, out_name, owner_length);
  out_name[owner_length] = '_';
  nexus_memory_bytes_copy(token.start, out_name + owner_length + 1U, token.length);
  out_name[owner_length + 1U + token.length] = '\0';

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/*
Reads a member's type. A struct, union or enum with a body is declared here, under its tag or a
name made from owner and the member.
*/
static NexusError *f_parser_member_type_read(FormaParser *parser, const char *owner, FormaToken token, FormaTypeDefinitionID *out_type,
                                             boolean *out_is_char, uint32 depth) {
  NexusError *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  char        name[F_NAME_LENGTH_MAX + 1U];
  FormaLexer  ahead;
  FormaToken  next;

  while (forma_lexer_token_is(token, "const") || forma_lexer_token_is(token, "volatile")) {
    token = forma_lexer_next(parser->lexer);
  }

  if (!(forma_lexer_token_is(token, "struct") || forma_lexer_token_is(token, "union") || forma_lexer_token_is(token, "enum"))) {
    return f_parser_base_read(parser, token, out_type, out_is_char, depth);
  }

  ahead = *parser->lexer;
  next  = forma_lexer_next(&ahead);

  if (next.kind == FTK_IDENTIFIER) {
    next = forma_lexer_next(&ahead);
  }

  if (!forma_lexer_token_is(next, "{")) {
    return f_parser_base_read(parser, token, out_type, out_is_char, depth);
  }

  *out_is_char = FALSE;

  if (depth + 1U >= F_VALUE_DEPTH_MAX) {
    return f_parser_unsupported_error(token.line, "types nest too deeply");
  }

  if (forma_lexer_token_is(forma_lexer_peek(parser->lexer), "{")) {
    error = f_parser_member_type_name_make(parser, owner, name);
  } else {
    error = f_parser_name_read(parser, name);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  return forma_lexer_token_is(token, "enum")
             ? f_parser_enum_register(parser, name, out_type)
             : f_parser_members_register(parser, name, forma_lexer_token_is(token, "union"), token.line, out_type, depth + 1U);
}

/* Reads "{ fields }" into fields. */
static NexusError *f_parser_members_read(FormaParser *parser, const char *owner, NexusDataList *fields, uint32 depth) {
  NexusError *error = f_parser_punctuation_expect(parser, "{");

  while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    FormaParserField      field;
    FormaToken            token   = forma_lexer_next(parser->lexer);
    FormaTypeDefinitionID base    = 0U;
    boolean               is_char = FALSE;
    uint_large            comment = 0U;

    /* A comment on the previous line's end belongs to the field before. */
    if (parser->lexer->comment != NULL) {
      if (parser->lexer->comment_leads) {
        comment = f_parser_comment_keep(parser);
      } else if (nexus_data_list_length_get(fields) > 0U) {
        FormaParserField *previous = (FormaParserField *)nexus_data_list_data_get(fields) + (nexus_data_list_length_get(fields) - 1U);

        previous->comment      = f_parser_comment_keep(parser);
        previous->has_metadata = (boolean)(previous->has_metadata || previous->comment != 0U);
      }
    }

    if (forma_lexer_token_is(token, "}")) {
      break;
    }

    nexus_memory_bytes_clear(&field, NEXUS_SIZEOF(field));
    field.comment      = comment;
    field.has_metadata = (boolean)(comment != 0U);

    error = f_parser_member_type_read(parser, owner, token, &base, &is_char, depth);

    while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      FormaParserField declared = field;
      uint32           stars    = 0U;
      char             name[F_NAME_LENGTH_MAX + 1U];

      declared.type = base;
      f_parser_qualifiers_skip(parser);
      error = f_parser_annotations_read(parser, &declared);

      while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && f_parser_punctuation_take(parser, "*")) {
        stars++;
        f_parser_qualifiers_skip(parser);
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_parser_name_read(parser, name);
      }

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        break;
      }

      if (stars == 1U && is_char) {
        declared.type = FBTD_TEXT;
      } else if (stars == 1U &&
                 forma_runtime_type_get(parser->runtime, forma_runtime_type_get(parser->runtime, base)->base)->definition_kind == FTDK_STRUCT) {
        error = forma_runtime_type_definition_register_reference(parser->runtime, base, &declared.type);
      } else if (stars != 0U) {
        error = f_parser_unsupported_error(token.line, "only 'char *' and pointers to structs have a meaning here");
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_parser_dimensions_apply(parser, &declared.type);
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && f_parser_punctuation_take(parser, ":")) {
        error = f_parser_unsupported_error(token.line, "bit fields have no fixed layout");
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_parser_annotations_read(parser, &declared);
      }

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        break;
      }

      declared.name = f_parser_string_keep(parser, name, nexus_strings_string_length_get(name));
      (void)nexus_data_list_append(fields, &declared);

      if (!f_parser_punctuation_take(parser, ",")) {
        error = f_parser_punctuation_expect(parser, ";");
        break;
      }
    }
  }

  return error;
}

/* Registers a struct or union from its members. */
static NexusError *f_parser_members_register(FormaParser *parser, const char *name, boolean is_union, uint32 line, FormaTypeDefinitionID *out_type,
                                             uint32 depth) {
  NexusDataList              *fields = nexus_data_list_create(NEXUS_SIZEOF(FormaParserField), 16U);
  FormaStructFieldDefinition *definitions;
  NexusError                 *error;
  uint_large                  count;
  uint_large                  i;
  uint_large                  mark = parser->scratch_size; /* a type declared inside another leaves its strings */

  error = f_parser_members_read(parser, name, fields, depth);
  count = nexus_data_list_length_get(fields);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && (count == 0U || count > UINT16_MAX_VAL)) {
    error = f_parser_unsupported_error(line, "a struct or union needs between 1 and 65535 fields");
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    FormaParserField *read = (FormaParserField *)nexus_data_list_data_get(fields);

    definitions = (FormaStructFieldDefinition *)nexus_memory_allocate(count * NEXUS_SIZEOF(*definitions));

    for (i = 0U; i < count; i++) {
      read[i].metadata.default_value = read[i].default_value == 0U ? NULL : parser->scratch + read[i].default_value;
      read[i].metadata.unit          = read[i].unit == 0U ? NULL : parser->scratch + read[i].unit;
      read[i].metadata.comment       = read[i].comment == 0U ? NULL : parser->scratch + read[i].comment;

      definitions[i].name               = parser->scratch + read[i].name;
      definitions[i].type_definition_id = read[i].type;
      definitions[i].metadata           = read[i].has_metadata ? &read[i].metadata : NULL;
    }

    error = is_union ? forma_runtime_type_definition_register_union(parser->runtime, name, definitions, (uint16)count, out_type)
                     : forma_runtime_type_definition_register_struct(parser->runtime, name, definitions, (uint16)count, out_type);
    nexus_memory_deallocate(definitions);
  }

  nexus_data_list_destroy(fields);
  parser->scratch_size = mark;

  return error;
}

static NexusError *f_parser_enum_register(FormaParser *parser, const char *name, FormaTypeDefinitionID *out_type) {
  NexusDataList            *values = nexus_data_list_create(NEXUS_SIZEOF(FormaEnumValueDefinition), 16U);
  NexusDataList            *names  = nexus_data_list_create(NEXUS_SIZEOF(uint_large), 16U);
  FormaEnumValueDefinition *read;
  NexusError               *error = f_parser_punctuation_expect(parser, "{");
  int64                     next  = 0;
  uint_large                count;
  uint_large                i;
  uint_large                mark = parser->scratch_size;

  while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !f_parser_punctuation_take(parser, "}")) {
    FormaEnumValueDefinition value;
    char                     text[F_NAME_LENGTH_MAX + 1U];
    uint_large               kept;

    error = f_parser_name_read(parser, text);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      break;
    }

    if (f_parser_punctuation_take(parser, "=")) {
      error = f_parser_integer_read(parser, INT32_MIN_VAL, INT32_MAX_VAL, &next);
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        break;
      }
    } else if (next > INT32_MAX_VAL) {
      error = f_parser_unsupported_error(parser->lexer->line, "an enum value does not fit in 32 bits");
      break;
    }

    kept        = f_parser_string_keep(parser, text, nexus_strings_string_length_get(text));
    value.name  = NULL;
    value.value = (int32)next;
    (void)nexus_data_list_append(values, &value);
    (void)nexus_data_list_append(names, &kept);
    next++;

    if (!f_parser_punctuation_take(parser, ",")) {
      error = f_parser_punctuation_expect(parser, "}");
      break;
    }
  }

  count = nexus_data_list_length_get(values);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && (count == 0U || count > UINT16_MAX_VAL)) {
    error = f_parser_unsupported_error(parser->lexer->line, "an enum needs between 1 and 65535 values");
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    read = (FormaEnumValueDefinition *)nexus_data_list_data_get(values);

    for (i = 0U; i < count; i++) {
      read[i].name = parser->scratch + ((const uint_large *)nexus_data_list_data_get(names))[i];
    }

    error = forma_runtime_type_definition_register_enum(parser->runtime, name, read, (uint16)count, out_type);
  }

  nexus_data_list_destroy(values);
  nexus_data_list_destroy(names);
  parser->scratch_size = mark;

  return error;
}

/* The name that follows a braced body, found without consuming anything. */
static NexusError *f_parser_trailing_name_find(const FormaParser *parser, char *out_name) {
  FormaLexer ahead = *parser->lexer;
  FormaToken token = f_parser_body_skip(&ahead);

  if (token.kind != FTK_IDENTIFIER || !forma_lexer_token_copy(token, out_name, F_NAME_LENGTH_MAX + 1U)) {
    return f_parser_syntax_error(token, "a type name after '}'");
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static NexusError *f_parser_typedef_read(FormaParser *parser, FormaTypeDefinitionID *out_struct) {
  FormaToken            token = forma_lexer_next(parser->lexer);
  FormaTypeDefinitionID type  = 0U;
  NexusError           *error;
  char                  name[F_NAME_LENGTH_MAX + 1U];
  char                  tag[F_NAME_LENGTH_MAX + 1U];
  boolean               is_char   = FALSE;
  boolean               is_struct = forma_lexer_token_is(token, "struct");
  boolean               is_union  = forma_lexer_token_is(token, "union");
  boolean               is_enum   = forma_lexer_token_is(token, "enum");

  tag[0] = '\0';

  if (is_struct || is_union || is_enum) {
    FormaToken next = forma_lexer_peek(parser->lexer);

    if (next.kind == FTK_IDENTIFIER) {
      error = f_parser_name_read(parser, tag);
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }

      next = forma_lexer_peek(parser->lexer);
    }

    if (forma_lexer_token_is(next, "{")) {
      error = f_parser_trailing_name_find(parser, name);

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && is_struct) {
        error = forma_runtime_type_definition_declare_struct(parser->runtime, name, &type);

        if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && tag[0] != '\0' && !nexus_strings_string_equals(tag, name)) {
          FormaParserTag entry;

          nexus_memory_bytes_copy(tag, entry.name, NEXUS_SIZEOF(entry.name));
          entry.type = type;
          (void)nexus_data_list_append(parser->tags, &entry);
        }
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = is_enum ? f_parser_enum_register(parser, name, &type) : f_parser_members_register(parser, name, is_union, token.line, &type, 0U);
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        if (is_struct && out_struct != NULL) {
          *out_struct = type;
        }

        (void)forma_lexer_next(parser->lexer);
        error = f_parser_punctuation_expect(parser, ";");
      }

      return error;
    }

    if (tag[0] == '\0') {
      return f_parser_syntax_error(next, "a tag or '{'");
    }

    /* "typedef struct Tag Name;" names an existing or coming type. */
    error = is_struct ? f_parser_struct_find(parser, tag, token.line, &type)
                      : forma_parser_type_find(parser->runtime, parser->fallback, tag, token.line, &type);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    is_char = FALSE;
  } else {
    error = f_parser_base_read(parser, token, &type, &is_char, 0U);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }
  }

  f_parser_qualifiers_skip(parser);

  if (f_parser_punctuation_take(parser, "*")) {
    f_parser_qualifiers_skip(parser);

    if (is_char) {
      type = FBTD_TEXT;
    } else {
      error = forma_runtime_type_definition_register_reference(parser->runtime, type, &type);
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }
    }
  }

  error = f_parser_name_read(parser, name);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_parser_dimensions_apply(parser, &type);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (tag[0] != '\0' && nexus_strings_string_equals(tag, name) && !f_parser_punctuation_take(parser, "FORMA_STRICT")) {
    return f_parser_punctuation_expect(parser, ";");
  }

  {
    boolean               strict = f_parser_punctuation_take(parser, "FORMA_STRICT");
    FormaTypeDefinitionID alias;

    /* An alias of a struct with no fields yet becomes another name for it here. */
    if (forma_runtime_type_get(parser->runtime, type)->size == 0U) {
      FormaParserTag entry;

      nexus_memory_bytes_copy(name, entry.name, NEXUS_SIZEOF(entry.name));
      entry.type = type;
      (void)nexus_data_list_append(parser->tags, &entry);
    } else {
      error = forma_runtime_type_definition_register_alias(parser->runtime, name, type, strict, &alias);
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }
    }
  }

  return f_parser_punctuation_expect(parser, ";");
}

static NexusError *f_parser_opaque_read(FormaParser *parser) {
  FormaOpaqueDescriptor descriptor;
  NexusError           *error = f_parser_punctuation_expect(parser, "(");
  char                  name[F_NAME_LENGTH_MAX + 1U];
  int64                 size      = 0;
  int64                 alignment = 0;

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_parser_name_read(parser, name);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_parser_punctuation_expect(parser, ",");
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_parser_integer_read(parser, 1, FORMA_TYPE_DEFINITION_SIZE_MAX, &size);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_parser_punctuation_expect(parser, ",");
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_parser_integer_read(parser, 1, 8, &alignment);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_parser_punctuation_expect(parser, ")");
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_parser_punctuation_expect(parser, ";");
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  nexus_memory_bytes_clear(&descriptor, NEXUS_SIZEOF(descriptor));
  descriptor.name      = name;
  descriptor.size      = (uint32)size;
  descriptor.alignment = (uint32)alignment;

  return forma_runtime_type_definition_register_opaque(parser->runtime, &descriptor, NULL);
}

NexusError *forma_parser_declarations_parse(FormaRuntime *target, const FormaRuntime *fallback, FormaLexer *lexer, FormaTypeDefinitionID *out_type) {
  FormaParser parser;
  NexusError *error = NEXUS_PROGRAM_ERROR_SUCCESS();

  parser.runtime          = target;
  parser.fallback         = fallback;
  parser.lexer            = lexer;
  parser.tags             = nexus_data_list_create(NEXUS_SIZEOF(FormaParserTag), 4U);
  parser.scratch_capacity = 1024U;
  parser.scratch          = (char *)nexus_memory_allocate(parser.scratch_capacity);
  parser.scratch_size     = 1U;
  parser.scratch[0]       = '\0';

  while (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    FormaToken            token = forma_lexer_peek(lexer);
    FormaTypeDefinitionID type  = 0U;
    char                  name[F_NAME_LENGTH_MAX + 1U];

    if (!(forma_lexer_token_is(token, "typedef") || forma_lexer_token_is(token, "struct") || forma_lexer_token_is(token, "union") ||
          forma_lexer_token_is(token, "enum") || forma_lexer_token_is(token, "FORMA_OPAQUE"))) {
      break;
    }

    token = forma_lexer_next(lexer);

    if (forma_lexer_token_is(token, "typedef")) {
      error = f_parser_typedef_read(&parser, out_type);
    } else if (forma_lexer_token_is(token, "FORMA_OPAQUE")) {
      error = f_parser_opaque_read(&parser);
    } else {
      error = f_parser_name_read(&parser, name);

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        break;
      }

      if (forma_lexer_token_is(token, "struct") && f_parser_punctuation_take(&parser, ";")) {
        error = forma_runtime_type_definition_declare_struct(target, name, &type);
        continue;
      }

      error = forma_lexer_token_is(token, "enum")
                  ? f_parser_enum_register(&parser, name, &type)
                  : f_parser_members_register(&parser, name, forma_lexer_token_is(token, "union"), token.line, &type, 0U);

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        if (forma_lexer_token_is(token, "struct") && out_type != NULL) {
          *out_type = type;
        }

        error = f_parser_punctuation_expect(&parser, ";");
      }
    }
  }

  nexus_data_list_destroy(parser.tags);
  nexus_memory_deallocate(parser.scratch);

  return error;
}

NexusError *forma_parser_declarations_register(FormaRuntime *runtime, const char *source, FormaTypeDefinitionID *out_type) {
  FormaTypeDefinitionID last = FBTD_UINT8; /* no source defines a built-in, so this means none */
  NexusDataList        *defines;
  FormaLexer            lexer;
  NexusError           *error;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(source != NULL, "source must not be NULL");

  defines = nexus_data_list_create(NEXUS_SIZEOF(FormaLexerDefine), 8U);
  forma_lexer_initialize(&lexer, source);
  lexer.defines = defines;
  error         = forma_parser_declarations_parse(runtime, NULL, &lexer, &last);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    FormaToken token = forma_lexer_next(&lexer);

    if (token.kind != FTK_END) {
      error = f_parser_syntax_error(token, "a declaration");
    }
  }

  nexus_data_list_destroy(defines);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && out_type != NULL) {
    if (last == FBTD_UINT8) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND, "the source defines no struct");
    }

    *out_type = last;
  }

  return error;
}
