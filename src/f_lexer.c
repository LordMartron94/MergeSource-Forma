#include <nexus.h>

#include "./f_internal.h"

static boolean f_lexer_is_digit(char character) {
  return (boolean)(character >= '0' && character <= '9');
}

static boolean f_lexer_is_word(char character) {
  return (boolean)((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || character == '_' ||
                   f_lexer_is_digit(character));
}

void forma_lexer_initialize(FormaLexer *lexer, const char *source) {
  NEXUS_PROGRAM_PRECONDITION(lexer != NULL && source != NULL, "lexer and source must not be NULL");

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
      while (*cursor != '\0' && *cursor != '\n') {
        if (cursor[0] == '\\' && cursor[1] == '\n') {
          lexer->line++;
          cursor++;
        }

        cursor++;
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
