#include <nexus.h>

#include "./f_internal.h"

static boolean f_lexer_is_digit(char character) {
  return (boolean)(character >= '0' && character <= '9');
}

static boolean f_lexer_is_word(char character) {
  return (boolean)((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || character == '_' ||
                   f_lexer_is_digit(character));
}

const FormaLexerDefine *forma_lexer_define_find(const NexusDataList *defines, FormaToken token) {
  const FormaLexerDefine *entries = (const FormaLexerDefine *)nexus_data_list_data_get_const(defines);
  uint_large              i;

  /* From the latest, so a second definition of a name wins; only those written before the token count. */
  for (i = nexus_data_list_length_get(defines); i > 0U; i--) {
    const FormaLexerDefine *define = entries + (i - 1U);

    if (define->name < token.start && define->name_length == token.length && nexus_memory_bytes_equal(define->name, token.start, token.length)) {
      return define;
    }
  }

  return NULL;
}

/* Nothing but space or a comment is left of a preprocessor line. */
static boolean f_lexer_rest_is_blank(const char *cursor, const char *end) {
  while (cursor < end && (*cursor == ' ' || *cursor == '\t' || *cursor == '\r')) {
    cursor++;
  }

  return (boolean)(cursor >= end || (cursor[0] == '/' && (cursor[1] == '/' || cursor[1] == '*')));
}

/*
Keeps "#define NAME value" when the value is one number or name, perhaps in parentheses. The rest of
the line is looked at rather than lexed: lexing past it would run through every line that follows.
*/
static void f_lexer_define_keep(NexusDataList *defines, const char *line, const char *end) {
  const FormaLexerDefine *earlier;
  FormaLexerDefine        define;
  FormaLexer              inner;
  FormaToken              token;
  FormaToken              name;
  FormaToken              value;
  uint_large              count  = nexus_data_list_length_get(defines);
  uint32                  opened = 0U;

  /* A lookahead passes a line before the reader itself does. */
  if (count > 0U && ((const FormaLexerDefine *)nexus_data_list_data_get_const(defines))[count - 1U].name > line) {
    return;
  }

  if (f_lexer_rest_is_blank(line + 1, end)) {
    return;
  }

  forma_lexer_initialize(&inner, line + 1);

  token = forma_lexer_next(&inner);

  if (!forma_lexer_token_is(token, "define") || f_lexer_rest_is_blank(inner.cursor, end)) {
    return;
  }

  /* A '(' right after the name makes it a macro with parameters; no value makes it a flag. */
  name = forma_lexer_next(&inner);

  if (name.start >= end || name.kind != FTK_IDENTIFIER || *inner.cursor == '(' || f_lexer_rest_is_blank(inner.cursor, end)) {
    return;
  }

  for (value = forma_lexer_next(&inner); forma_lexer_token_is(value, "(") && !f_lexer_rest_is_blank(inner.cursor, end);
       value = forma_lexer_next(&inner)) {
    opened++;
  }

  if (value.start >= end || (value.kind != FTK_NUMBER && value.kind != FTK_IDENTIFIER)) {
    return;
  }

  for (; opened > 0U; opened--) {
    if (f_lexer_rest_is_blank(inner.cursor, end)) {
      return;
    }

    token = forma_lexer_next(&inner);

    if (!forma_lexer_token_is(token, ")")) {
      return;
    }
  }

  if (!f_lexer_rest_is_blank(inner.cursor, end)) {
    return;
  }

  earlier = value.kind == FTK_IDENTIFIER ? forma_lexer_define_find(defines, value) : NULL;

  define.name         = name.start;
  define.name_length  = name.length;
  define.value        = earlier == NULL ? value.start : earlier->value;
  define.value_length = earlier == NULL ? value.length : earlier->value_length;
  define.kind         = earlier == NULL ? value.kind : earlier->kind;
  (void)nexus_data_list_append(defines, &define);
}

void forma_lexer_initialize(FormaLexer *lexer, const char *source) {
  NEXUS_PROGRAM_PRECONDITION(lexer != NULL && source != NULL, "lexer and source must not be NULL");

  lexer->defines        = NULL;
  lexer->cursor         = source;
  lexer->line           = 1U;
  lexer->line_is_blank  = TRUE;
  lexer->comment        = NULL;
  lexer->comment_length = 0U;
  lexer->comment_leads  = FALSE;
}

FormaToken forma_lexer_next(FormaLexer *lexer) {
  FormaToken  token;
  const char *cursor;

  cursor                = lexer->cursor;
  lexer->comment        = NULL;
  lexer->comment_length = 0U;

  for (;;) {
    if (*cursor == ' ' || *cursor == '\t' || *cursor == '\r') {
      cursor++;
    } else if (*cursor == '\n') {
      cursor++;
      lexer->line++;
      lexer->line_is_blank = TRUE;
    } else if (cursor[0] == '/' && cursor[1] == '*') {
      const char *start = cursor + 2;

      /* Set from the comment's first line, before its own newlines are counted. */
      lexer->comment_leads = lexer->line_is_blank;

      for (cursor = start; *cursor != '\0' && !(cursor[0] == '*' && cursor[1] == '/'); cursor++) {
        if (*cursor == '\n') {
          lexer->line++;
        }
      }

      lexer->comment        = start;
      lexer->comment_length = (uint_large)(cursor - start);
      cursor += *cursor == '\0' ? 0 : 2;
    } else if (cursor[0] == '/' && cursor[1] == '/') {
      const char *start = cursor + 2;

      /* Set from the comment's first line, before its own newlines are counted. */
      lexer->comment_leads = lexer->line_is_blank;

      for (cursor = start; *cursor != '\0' && *cursor != '\n'; cursor++) {
      }

      lexer->comment        = start;
      lexer->comment_length = (uint_large)(cursor - start);
    } else if (*cursor == '#' && lexer->line_is_blank) {
      /* A preprocessor line, with its backslash continuations. */
      const char *line = cursor;

      while (*cursor != '\0' && *cursor != '\n') {
        if (cursor[0] == '\\' && cursor[1] == '\n') {
          lexer->line++;
          cursor++;
        }

        cursor++;
      }

      if (lexer->defines != NULL) {
        f_lexer_define_keep(lexer->defines, line, cursor);
      }
    } else {
      break;
    }
  }

  token.start          = cursor;
  token.line           = lexer->line;
  lexer->line_is_blank = FALSE;

  if (*cursor == '\0') {
    token.kind = FTK_END;
  } else if (*cursor == '"') {
    token.kind = FTK_STRING;

    for (cursor++; *cursor != '"'; cursor++) {
      if (cursor[0] == '\\' && cursor[1] != '\0') {
        cursor++;
      } else if (*cursor == '\0' || *cursor == '\n') {
        token.kind = FTK_INVALID;

        break;
      }
    }

    cursor += token.kind == FTK_STRING ? 1 : 0;
  } else if (f_lexer_is_digit(*cursor) || ((*cursor == '-' || *cursor == '+') && (f_lexer_is_word(cursor[1]) || cursor[1] == '.')) ||
             (*cursor == '.' && f_lexer_is_digit(cursor[1]))) {
    token.kind = FTK_NUMBER;

    for (cursor++; f_lexer_is_word(*cursor) || *cursor == '.' || ((*cursor == '-' || *cursor == '+') && (cursor[-1] == 'e' || cursor[-1] == 'E'));
         cursor++) {
    }
  } else if (f_lexer_is_word(*cursor)) {
    token.kind = FTK_IDENTIFIER;

    for (cursor++; f_lexer_is_word(*cursor); cursor++) {
    }
  } else {
    token.kind = FTK_PUNCTUATION;
    cursor++;
  }

  token.length  = (uint_large)(cursor - token.start);
  lexer->cursor = cursor;

  if (token.kind == FTK_IDENTIFIER && lexer->defines != NULL) {
    const FormaLexerDefine *define = forma_lexer_define_find(lexer->defines, token);

    if (define != NULL) {
      token.kind   = define->kind;
      token.start  = define->value;
      token.length = define->value_length;
    }
  }

  return token;
}

FormaToken forma_lexer_peek(const FormaLexer *lexer) {
  FormaLexer ahead = *lexer;

  return forma_lexer_next(&ahead);
}

boolean forma_lexer_token_is(FormaToken token, const char *text) {
  uint_large i;

  for (i = 0U; i < token.length; i++) {
    if (text[i] == '\0' || text[i] != token.start[i]) {
      return FALSE;
    }
  }

  return (boolean)(text[token.length] == '\0');
}

boolean forma_lexer_token_copy(FormaToken token, char *out, uint_large capacity) {
  if (token.length >= capacity) {
    return FALSE;
  }

  nexus_memory_bytes_copy(token.start, out, token.length);
  out[token.length] = '\0';

  return TRUE;
}

boolean forma_lexer_string_decode(FormaToken token, char *out, uint_large *out_length) {
  static const char hex_digits[] = "0123456789abcdef";
  uint_large        i;
  uint_large        written;

  if (token.kind != FTK_STRING) {
    return FALSE;
  }

  written = 0U;

  /* The token keeps its quotes; decoded text is never longer than the token. */
  for (i = 1U; i + 1U < token.length; i++) {
    char character = token.start[i];

    if (character == '\\') {
      i++;
      character = token.start[i];

      if (character == 'n') {
        character = '\n';
      } else if (character == 't') {
        character = '\t';
      } else if (character == 'r') {
        character = '\r';
      } else if (character == 'x') {
        uint32 value = 0U;
        uint32 digit;
        uint32 count;

        for (count = 0U; count < 2U; count++) {
          char next = token.start[++i];

          next = (char)(next >= 'A' && next <= 'F' ? next - 'A' + 'a' : next);

          for (digit = 0U; digit < 16U && hex_digits[digit] != next; digit++) {
          }

          if (digit == 16U || i + 1U >= token.length) {
            return FALSE;
          }

          value = (value * 16U) + digit;
        }

        if (value == 0U) {
          return FALSE;
        }

        character = (char)value;
      } else if (character != '"' && character != '\\') {
        return FALSE;
      }
    }

    out[written++] = character;
  }

  out[written] = '\0';
  *out_length  = written;

  return TRUE;
}
