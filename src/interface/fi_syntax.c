#include <nexus.h>
#include <logos.h>

#include <forma_interface.h>

#include "./fi_internal.h"

/* The frames of a walk live in a chunked list of 1 << this many frames per chunk. */
#define FI_SYNTAX_FRAME_CHUNK_SHIFT 8U

/*
A walk over the children of a node, in source order, that sees through the nodes of a sequence.
Description: the syntax tree of `item*` is as deep as the file is long, so a walk keeps its position in frames on a heap
  stack and never recurses. Trivia (whitespace and comments) is skipped, and its width is still counted, so offsets are exact.
  Several walks share one stack: a walk runs above the frames of the walks that began before it, and ends when its frames are gone.
*/
typedef struct FiWalkFrame {
  const LParserGreenAlternative *alternative;
  uint_large                     offset;
  uint32                         next;
  uint32                         count;
} FiWalkFrame;

typedef struct FiWalker {
  const LParserTree    *tree;
  NexusDataChunkedList *stack;
  uint_large            base;
  boolean               deep;
} FiWalker;

/*
One thing a walk found.
Fields: node  a token, or a rule with a label; offset  where it starts, which for a rule counts the trivia before its first
  token (use the offset of the first token inside for the true start); width  its bytes; token  TRUE for a token.
*/
typedef struct FiNode {
  const LParserGreenNode *node;
  uint_large              offset;
  uint_large              width;
  boolean                 token;
  const char             *label;
} FiNode;

/* Pushes the first alternative of a node, so that the walk sees its children next. */
static void fi_walker_push(FiWalker *walker, const LParserGreenNode *node, uint_large offset) {
  const LParserGreenAlternative *alternative;
  FiWalkFrame                   *frame;

  alternative = logos_language_tooling_parsing_syntax_green_node_alternative_first_get(walker->tree, node);

  if (alternative == NULL) {
    return;
  }

  frame              = (FiWalkFrame *)nexus_data_chunked_list_append_uninitialized(walker->stack);
  frame->alternative = alternative;
  frame->offset      = offset;
  frame->next        = 0U;
  frame->count       = logos_language_tooling_parsing_syntax_alternative_child_count_get(alternative);
}

/* Starts a walk over the children of a node. A deep walk also goes into labelled rules, except trivia and documentation. */
static void fi_walker_start(FiWalker *walker, const LParserTree *tree, NexusDataChunkedList *stack, const LParserGreenNode *node, uint_large offset,
                            boolean deep) {
  walker->tree  = tree;
  walker->stack = stack;
  walker->base  = nexus_data_chunked_list_length_get(stack);
  walker->deep  = deep;
  fi_walker_push(walker, node, offset);
}

/* Ends a walk early; a walk that was read to its end has nothing left to drop. */
static void fi_walker_stop(FiWalker *walker) {
  nexus_data_chunked_list_truncate(walker->stack, walker->base);
}

static boolean fi_label_is(const char *label, const char *expected) {
  return label != NULL && nexus_strings_string_equals(label, expected);
}

/* Finds the next token or labelled rule; returns FALSE at the end of the walk. */
static boolean fi_walker_next(FiWalker *walker, FiNode *out_node) {
  FiWalkFrame            *frame;
  const LParserGreenNode *child;
  const char             *label;
  uint_large              length;
  uint_large              offset;
  uint_large              width;

  for (length = nexus_data_chunked_list_length_get(walker->stack); length > walker->base;
       length = nexus_data_chunked_list_length_get(walker->stack)) {
    frame = (FiWalkFrame *)nexus_data_chunked_list_at(walker->stack, length - 1U);

    if (frame->next >= frame->count) {
      nexus_data_chunked_list_truncate(walker->stack, length - 1U);
      continue;
    }

    child         = logos_language_tooling_parsing_syntax_alternative_child_get(walker->tree, frame->alternative, frame->next);
    offset        = frame->offset;
    width         = logos_language_tooling_parsing_syntax_green_node_width_get(child);
    frame->offset = offset + width;
    frame->next += 1U;

    if (logos_language_tooling_parsing_syntax_green_node_kind_get(child) == LPGK_TOKEN) {
      out_node->node   = child;
      out_node->offset = offset;
      out_node->width  = width;
      out_node->token  = TRUE;
      out_node->label  = NULL;

      return TRUE;
    }

    label = logos_language_tooling_parsing_syntax_green_node_label_get(walker->tree, child);

    if (label != NULL) {
      if (fi_label_is(label, "trivia") || (walker->deep && fi_label_is(label, "doc"))) {
        continue;
      }

      if (!walker->deep) {
        out_node->node   = child;
        out_node->offset = offset;
        out_node->width  = width;
        out_node->token  = FALSE;
        out_node->label  = label;

        return TRUE;
      }
    }

    fi_walker_push(walker, child, offset);
  }

  return FALSE;
}

/* The bytes of a token, borrowed from the tree. */
static const byte *fi_token_text(const LParserTree *tree, const FiNode *node, uint_large *out_size) {
  return logos_language_tooling_parsing_syntax_green_node_text_get(tree, node->node, out_size);
}

static boolean fi_token_is(const LParserTree *tree, const FiNode *node, const char *literal) {
  const byte *text;
  uint_large  size;
  uint_large  length;

  length = nexus_strings_string_length_get(literal);
  text   = fi_token_text(tree, node, &size);

  return text != NULL && size == length && nexus_memory_bytes_equal(text, literal, size);
}

/* ---------------------------------------------------------------------------- */
/* DIAGNOSTICS                                                                  */
/* ---------------------------------------------------------------------------- */

uint32 forma_interface_syntax_tree_diagnostics_add(FiDiagnosticList *diagnostics, const FiModule *module, const LParserTree *tree) {
  char                         message[FI_DIAGNOSTIC_MESSAGE_CAPACITY];
  const LParserDiagnostic     *diagnostic;
  FormaInterfaceDiagnosticCode code;
  uint_large                   count;
  uint_large                   i;

  NEXUS_PROGRAM_PRECONDITION(diagnostics != NULL, "forma_interface_syntax_tree_diagnostics_add: NULL diagnostics");
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_syntax_tree_diagnostics_add: NULL module");
  NEXUS_PROGRAM_PRECONDITION(tree != NULL, "forma_interface_syntax_tree_diagnostics_add: NULL tree");

  count = logos_language_tooling_parsing_syntax_tree_diagnostic_count_get(tree);

  if (count == 0U) {
    if (logos_language_tooling_parsing_syntax_tree_status_get(tree) == LPS_ACCEPTED) {
      return 0U;
    }

    /* A tree that was not accepted and has no diagnostic still must not pass. */
    (void)forma_interface_diagnostic_list_add(diagnostics, module, FORMA_INTERFACE_DIAGNOSTIC_SYNTAX, FORMA_INTERFACE_SEVERITY_ERROR, 0U,
                                              "the source could not be parsed");

    return 1U;
  }

  for (i = 0U; i < count; i++) {
    diagnostic = logos_language_tooling_parsing_syntax_tree_diagnostic_at(tree, i);
    code       = logos_language_tooling_parsing_syntax_diagnostic_kind_get(diagnostic) == LPDK_LEXICAL ? FORMA_INTERFACE_DIAGNOSTIC_LEXICAL
                                                                                                       : FORMA_INTERFACE_DIAGNOSTIC_SYNTAX;
    (void)logos_language_tooling_parsing_syntax_tree_diagnostic_message_write(tree, i, message, NEXUS_SIZEOF(message));

    if (!forma_interface_diagnostic_list_add(diagnostics, module, code, FORMA_INTERFACE_SEVERITY_ERROR,
                                             logos_language_tooling_parsing_syntax_diagnostic_byte_offset_get(diagnostic), message)) {
      break;
    }
  }

  return (uint32)count;
}

/* ---------------------------------------------------------------------------- */
/* NESTING                                                                      */
/* ---------------------------------------------------------------------------- */

boolean forma_interface_syntax_tree_nesting_check(const LParserTree *tree, uint32 limit, uint_large *out_offset) {
  NexusDataChunkedList stack;
  FiWalker             walker;
  FiNode               node;
  const byte          *text;
  uint_large           size;
  uint_large           depth;
  boolean              within;

  NEXUS_PROGRAM_PRECONDITION(tree != NULL, "forma_interface_syntax_tree_nesting_check: NULL tree");
  NEXUS_PROGRAM_PRECONDITION(out_offset != NULL, "forma_interface_syntax_tree_nesting_check: NULL out_offset");

  nexus_data_chunked_list_initialize(&stack, NEXUS_SIZEOF(FiWalkFrame), FI_SYNTAX_FRAME_CHUNK_SHIFT);
  fi_walker_start(&walker, tree, &stack, logos_language_tooling_parsing_syntax_tree_root_get(tree), 0U, TRUE);

  depth       = 0U;
  within      = TRUE;
  *out_offset = 0U;

  while (within && fi_walker_next(&walker, &node)) {
    text = fi_token_text(tree, &node, &size);

    if (text == NULL || size != 1U) {
      continue;
    }

    if (text[0] == (byte)'{' || text[0] == (byte)'[' || text[0] == (byte)'(') {
      depth += 1U;

      if (depth > (uint_large)limit) {
        *out_offset = node.offset;
        within      = FALSE;
      }
    } else if ((text[0] == (byte)'}' || text[0] == (byte)']' || text[0] == (byte)')') && depth != 0U) {
      depth -= 1U;
    }
  }

  nexus_data_chunked_list_release(&stack);

  return within;
}

/* ---------------------------------------------------------------------------- */
/* MODULE HEADER                                                                */
/* ---------------------------------------------------------------------------- */

typedef struct FiExtract {
  const LParserTree   *tree;
  const byte          *source;
  uint_large           source_size;
  NexusDataArena      *arena;
  NexusDataChunkedList stack;
  NexusDataChunkedList imports;
  NexusDataChunkedList declarations;
  NexusStringBuilder   scratch;
} FiExtract;

/* Copies bytes of the tree's source into the arena. */
static const char *fi_extract_text_copy(FiExtract *extract, const byte *text, uint_large size) {
  return nexus_data_arena_text_copy(extract->arena, (const char *)text, size);
}

/*
Reads the true start of a rule: the offset of its first token, which comes after the trivia that the rule's width counts.
*/
static uint_large fi_extract_start_find(FiExtract *extract, const FiNode *rule) {
  FiWalker   walker;
  FiNode     node;
  FiNode     current;
  uint_large start;

  current = *rule;
  start   = rule->offset;

  for (;;) {
    fi_walker_start(&walker, extract->tree, &extract->stack, current.node, current.offset, FALSE);

    if (!fi_walker_next(&walker, &node)) {
      fi_walker_stop(&walker);

      return start;
    }

    fi_walker_stop(&walker);

    if (node.token) {
      return node.offset;
    }

    current = node;
    start   = node.offset;
  }
}

/* Reads a qualified name into the arena as one dotted text, without the trivia between its parts. */
static const char *fi_extract_qualified_read(FiExtract *extract, const FiNode *rule, uint_large *out_offset) {
  FiWalker    walker;
  FiNode      node;
  const byte *text;
  uint_large  size;
  boolean     first;

  nexus_strings_string_builder_reset(&extract->scratch);
  fi_walker_start(&walker, extract->tree, &extract->stack, rule->node, rule->offset, FALSE);
  first       = TRUE;
  *out_offset = rule->offset;

  while (fi_walker_next(&walker, &node)) {
    if (!node.token) {
      continue;
    }

    if (first) {
      *out_offset = node.offset;
      first       = FALSE;
    }

    text = fi_token_text(extract->tree, &node, &size);
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_bytes(&extract->scratch, text, size)->code == GLOBAL_NEXUS_ERROR_SUCCESS,
                                "forma_interface_syntax_module_extract: a growable builder cannot fail");
  }

  return nexus_data_arena_text_copy(extract->arena, nexus_strings_string_builder_string_get(&extract->scratch),
                                    nexus_strings_string_builder_length_get(&extract->scratch));
}

static FormaInterfaceImport *fi_extract_import_append(FiExtract *extract, FormaInterfaceImportKind kind, const char *module, uint_large module_offset,
                                                      boolean exported) {
  FormaInterfaceImport *import;

  import                = (FormaInterfaceImport *)nexus_data_chunked_list_append_uninitialized(&extract->imports);
  import->kind          = kind;
  import->module        = module;
  import->name          = NULL;
  import->alias         = NULL;
  import->exported      = exported;
  import->offset        = module_offset;
  import->module_offset = module_offset;
  import->target        = NULL;

  return import;
}

/* Reads one imported name: an identifier and an optional as with another. */
static void fi_extract_imported_read(FiExtract *extract, const FiNode *rule, const char *module, uint_large module_offset, boolean exported) {
  FormaInterfaceImport *import;
  FiWalker              walker;
  FiNode                node;
  const byte           *text;
  uint_large            size;
  boolean               after_as;

  import = fi_extract_import_append(extract, FORMA_INTERFACE_IMPORT_NAMED, module, module_offset, exported);
  fi_walker_start(&walker, extract->tree, &extract->stack, rule->node, rule->offset, FALSE);
  after_as = FALSE;

  while (fi_walker_next(&walker, &node)) {
    if (!node.token) {
      continue;
    }

    if (fi_token_is(extract->tree, &node, "as")) {
      after_as = TRUE;
      continue;
    }

    text = fi_token_text(extract->tree, &node, &size);

    if (after_as) {
      import->alias = fi_extract_text_copy(extract, text, size);
    } else {
      import->name   = fi_extract_text_copy(extract, text, size);
      import->offset = node.offset;
    }
  }
}

static void fi_extract_import_read(FiExtract *extract, const FiNode *rule, boolean exported) {
  FormaInterfaceImport *import;
  FiWalker              walker;
  FiNode                node;
  const char           *module;
  const byte           *text;
  uint_large            size;
  uint_large            module_offset;
  boolean               from;
  boolean               after_as;

  fi_walker_start(&walker, extract->tree, &extract->stack, rule->node, rule->offset, FALSE);
  module        = NULL;
  module_offset = 0U;
  import        = NULL;
  from          = FALSE;
  after_as      = FALSE;

  while (fi_walker_next(&walker, &node)) {
    if (!node.token) {
      if (fi_label_is(node.label, "qualified")) {
        module = fi_extract_qualified_read(extract, &node, &module_offset);

        if (!from) {
          import = fi_extract_import_append(extract, FORMA_INTERFACE_IMPORT_MODULE, module, module_offset, exported);
        }
      } else if (fi_label_is(node.label, "imported")) {
        fi_extract_imported_read(extract, &node, module, module_offset, exported);
      }

      continue;
    }

    if (fi_token_is(extract->tree, &node, "from")) {
      from = TRUE;
    } else if (fi_token_is(extract->tree, &node, "as")) {
      after_as = TRUE;
    } else if (fi_token_is(extract->tree, &node, "*")) {
      import         = fi_extract_import_append(extract, FORMA_INTERFACE_IMPORT_WILDCARD, module, module_offset, exported);
      import->offset = node.offset;
    } else if (after_as && !from && import != NULL) {
      text          = fi_token_text(extract->tree, &node, &size);
      import->alias = fi_extract_text_copy(extract, text, size);
      after_as      = FALSE;
    }
  }
}

/* The declaration kind that a rule label stands for; the two records are told apart by their keyword. */
static FormaInterfaceDeclarationKind fi_extract_kind_get(const char *label, boolean is_union) {
  if (fi_label_is(label, "primitive")) {
    return FORMA_INTERFACE_DECLARATION_PRIMITIVE;
  }

  if (fi_label_is(label, "alias")) {
    return FORMA_INTERFACE_DECLARATION_ALIAS;
  }

  if (fi_label_is(label, "record")) {
    return is_union ? FORMA_INTERFACE_DECLARATION_UNION : FORMA_INTERFACE_DECLARATION_STRUCT;
  }

  if (fi_label_is(label, "opaque")) {
    return FORMA_INTERFACE_DECLARATION_OPAQUE;
  }

  if (fi_label_is(label, "enumeration")) {
    return FORMA_INTERFACE_DECLARATION_ENUMERATION;
  }

  if (fi_label_is(label, "constant")) {
    return FORMA_INTERFACE_DECLARATION_CONSTANT;
  }

  if (fi_label_is(label, "configuration")) {
    return FORMA_INTERFACE_DECLARATION_CONFIGURATION;
  }

  if (fi_label_is(label, "function")) {
    return FORMA_INTERFACE_DECLARATION_FUNCTION;
  }

  if (fi_label_is(label, "callback")) {
    return FORMA_INTERFACE_DECLARATION_CALLBACK;
  }

  if (fi_label_is(label, "resource")) {
    return FORMA_INTERFACE_DECLARATION_RESOURCE;
  }

  if (fi_label_is(label, "variant")) {
    return FORMA_INTERFACE_DECLARATION_VARIANT;
  }

  return FORMA_INTERFACE_DECLARATION_CONDITIONAL;
}

/*
Reads a declaration: its kind, its name and where the name starts.
Description: the name is the first identifier among the direct tokens of the kind's rule after its keyword (two keywords
  for opaque struct), and a type written before it, as in a constant, is a rule and not a direct token.
*/
static void fi_extract_declaration_read(FiExtract *extract, const FiNode *rule, const char *documentation, boolean exported) {
  FormaInterfaceDeclaration *declaration;
  FiWalker                   outer;
  FiWalker                   inner;
  FiNode                     kind_rule;
  FiNode                     node;
  const byte                *text;
  uint_large                 size;
  uint32                     tokens;
  uint32                     name_index;
  boolean                    is_union;
  boolean                    found;

  declaration = (FormaInterfaceDeclaration *)nexus_data_chunked_list_append_uninitialized(&extract->declarations);
  fi_walker_start(&outer, extract->tree, &extract->stack, rule->node, rule->offset, FALSE);
  found = fi_walker_next(&outer, &kind_rule);
  fi_walker_stop(&outer);
  NEXUS_PROGRAM_ASSERT_ALWAYS(found && !kind_rule.token, "forma_interface_syntax_module_extract: a declaration without a kind");

  declaration->name          = NULL;
  declaration->documentation = documentation;
  declaration->exported      = exported;
  declaration->offset        = fi_extract_start_find(extract, &kind_rule);
  is_union                   = FALSE;
  name_index                 = fi_label_is(kind_rule.label, "opaque") ? 2U : 1U;
  tokens                     = 0U;

  if (fi_label_is(kind_rule.label, "conditional")) {
    declaration->kind = FORMA_INTERFACE_DECLARATION_CONDITIONAL;

    return;
  }

  fi_walker_start(&inner, extract->tree, &extract->stack, kind_rule.node, kind_rule.offset, FALSE);

  while (fi_walker_next(&inner, &node)) {
    if (!node.token) {
      continue;
    }

    if (tokens == 0U) {
      is_union = fi_token_is(extract->tree, &node, "union");
    }

    if (tokens == name_index) {
      text                = fi_token_text(extract->tree, &node, &size);
      declaration->name   = fi_extract_text_copy(extract, text, size);
      declaration->offset = node.offset;
      break;
    }

    tokens += 1U;
  }

  fi_walker_stop(&inner);
  declaration->kind = fi_extract_kind_get(kind_rule.label, is_union);
}

/* Reads the documentation of an item: the bytes between the triple quotes. */
static const char *fi_extract_documentation_read(FiExtract *extract, const FiNode *doc) {
  uint_large start;
  uint_large end;

  start = fi_extract_start_find(extract, doc) + 3U;
  end   = doc->offset + doc->width;

  if (end < start + 3U || end > extract->source_size) {
    return NULL;
  }

  return fi_extract_text_copy(extract, extract->source + start, (end - 3U) - start);
}

static void fi_extract_item_read(FiExtract *extract, const FiNode *item) {
  FiWalker    walker;
  FiNode      node;
  const char *documentation;
  boolean     exported;

  documentation = NULL;
  exported      = FALSE;
  fi_walker_start(&walker, extract->tree, &extract->stack, item->node, item->offset, FALSE);

  while (fi_walker_next(&walker, &node)) {
    if (node.token) {
      exported = TRUE;
    } else if (fi_label_is(node.label, "doc")) {
      documentation = fi_extract_documentation_read(extract, &node);
    } else if (fi_label_is(node.label, "import")) {
      fi_extract_import_read(extract, &node, exported);
    } else if (fi_label_is(node.label, "declaration")) {
      fi_extract_declaration_read(extract, &node, documentation, exported);
    }
  }
}

/* Copies a chunked list into one contiguous array of the arena, which the module's accessors index. */
static void *fi_extract_array_copy(NexusDataArena *arena, NexusDataChunkedList *list, uint_large element_size, uint32 *out_count) {
  byte      *array;
  uint_large count;
  uint_large i;

  count = nexus_data_chunked_list_length_get(list);
  array = (byte *)nexus_data_arena_allocate(arena, (count != 0U ? count : 1U) * element_size);

  for (i = 0U; i < count; i++) {
    nexus_memory_bytes_copy(nexus_data_chunked_list_at(list, i), array + (i * element_size), element_size);
  }

  *out_count = (uint32)count;

  return array;
}

void forma_interface_syntax_module_extract(NexusDataArena *arena, FiModule *module, const char **out_declared, uint_large *out_declared_offset) {
  FiExtract extract;
  FiWalker  walker;
  FiWalker  inner;
  FiNode    file;
  FiNode    node;
  boolean   named;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL, "forma_interface_syntax_module_extract: NULL arena");
  NEXUS_PROGRAM_PRECONDITION(module != NULL && module->tree != NULL, "forma_interface_syntax_module_extract: NULL module or tree");
  NEXUS_PROGRAM_PRECONDITION(out_declared != NULL && out_declared_offset != NULL, "forma_interface_syntax_module_extract: NULL out parameter");

  extract.tree    = module->tree;
  extract.source  = logos_language_tooling_parsing_syntax_tree_source_get(module->tree, &extract.source_size);
  extract.arena   = arena;
  extract.scratch = nexus_strings_string_builder_create_growable(64U);
  nexus_data_chunked_list_initialize(&extract.stack, NEXUS_SIZEOF(FiWalkFrame), FI_SYNTAX_FRAME_CHUNK_SHIFT);
  nexus_data_chunked_list_initialize(&extract.imports, NEXUS_SIZEOF(FormaInterfaceImport), 6U);
  nexus_data_chunked_list_initialize(&extract.declarations, NEXUS_SIZEOF(FormaInterfaceDeclaration), 6U);

  *out_declared        = NULL;
  *out_declared_offset = 0U;
  named                = FALSE;

  fi_walker_start(&walker, extract.tree, &extract.stack, logos_language_tooling_parsing_syntax_tree_root_get(extract.tree), 0U, FALSE);

  while (fi_walker_next(&walker, &file)) {
    if (file.token || !fi_label_is(file.label, "file")) {
      continue;
    }

    fi_walker_start(&inner, extract.tree, &extract.stack, file.node, file.offset, FALSE);

    while (fi_walker_next(&inner, &node)) {
      if (node.token) {
        continue;
      }

      if (fi_label_is(node.label, "qualified") && !named) {
        *out_declared = fi_extract_qualified_read(&extract, &node, out_declared_offset);
        named         = TRUE;
      } else if (fi_label_is(node.label, "item")) {
        fi_extract_item_read(&extract, &node);
      }
    }

    break;
  }

  fi_walker_stop(&walker);

  module->imports = (FormaInterfaceImport *)fi_extract_array_copy(arena, &extract.imports, NEXUS_SIZEOF(FormaInterfaceImport), &module->import_count);
  module->declarations = (FormaInterfaceDeclaration *)fi_extract_array_copy(arena, &extract.declarations, NEXUS_SIZEOF(FormaInterfaceDeclaration),
                                                                            &module->declaration_count);

  nexus_data_chunked_list_release(&extract.declarations);
  nexus_data_chunked_list_release(&extract.imports);
  nexus_data_chunked_list_release(&extract.stack);
  nexus_strings_string_builder_destroy(&extract.scratch);
}
