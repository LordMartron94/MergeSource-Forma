#include <nexus.h>
#include <logos.h>

#include <forma_interface.h>

#include "./fi_internal.h"

/* The chunk of a list that the loader keeps holds 1 << this many entries. */
#define FI_MODULE_CHUNK_SHIFT 6U

/* ---------------------------------------------------------------------------- */
/* NAMES                                                                        */
/* ---------------------------------------------------------------------------- */

boolean forma_interface_module_name_valid(const char *name) {
  const char *cursor;
  boolean     segment_start;
  char        c;

  if (name == NULL || name[0] == '\0') {
    return FALSE;
  }

  segment_start = TRUE;

  for (cursor = name; *cursor != '\0'; cursor++) {
    c = *cursor;

    if (c == '.') {
      if (segment_start) {
        return FALSE;
      }

      segment_start = TRUE;
      continue;
    }

    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
      segment_start = FALSE;
    } else if (c >= '0' && c <= '9' && !segment_start) {
      continue;
    } else {
      return FALSE;
    }
  }

  return !segment_start;
}

/* A text and its length, the key of the name tables: a table compares what the text says, not where it is. */
typedef struct FiNameKey {
  const char *text;
  uint32      length;
} FiNameKey;

/* Hashing and equality of a name key go to Nexus, which owns the hash functions. */
static uint64 fi_name_key_hash(const void *key, uint_large key_size, uint64 seed, void *user_data) {
  const FiNameKey *name;

  (void)key_size;
  (void)user_data;
  name = (const FiNameKey *)key;

  return nexus_hash_xxh3_64_seeded(name->text, name->length, seed);
}

static boolean fi_name_key_equals(const void *left, const void *right, uint_large key_size, void *user_data) {
  const FiNameKey *a;
  const FiNameKey *b;

  (void)key_size;
  (void)user_data;
  a = (const FiNameKey *)left;
  b = (const FiNameKey *)right;

  return a->length == b->length && nexus_memory_bytes_equal(a->text, b->text, a->length);
}

/* Creates a table from names to values of a size; the seed comes from the system, and nothing depends on the order of a table. */
static NexusDataHashMap *fi_name_table_create(uint_large value_size) {
  NexusDataHashMapConfig config;
  NexusDataHashMap      *table;
  NexusError            *error;

  nexus_data_hashmap_config_initialize(&config, NEXUS_SIZEOF(FiNameKey), value_size);
  config.hash   = fi_name_key_hash;
  config.equals = fi_name_key_equals;
  error         = nexus_data_hashmap_create(&config, &table);

  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "forma_interface_module: a name table could not be created");

  return table;
}

static FiNameKey fi_name_key_make(const char *text) {
  FiNameKey key;

  key.text   = text;
  key.length = (uint32)nexus_strings_string_length_get(text);

  return key;
}

/* ---------------------------------------------------------------------------- */
/* ACCESSORS                                                                    */
/* ---------------------------------------------------------------------------- */

const char *forma_interface_module_name_get(const FormaInterfaceModule *module) {
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_module_name_get: NULL module");

  return module->name;
}

const char *forma_interface_module_path_get(const FormaInterfaceModule *module) {
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_module_path_get: NULL module");

  return module->path;
}

boolean forma_interface_module_usable_get(const FormaInterfaceModule *module) {
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_module_usable_get: NULL module");

  return module->usable;
}

uint32 forma_interface_module_import_count_get(const FormaInterfaceModule *module) {
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_module_import_count_get: NULL module");

  return module->import_count;
}

const FormaInterfaceImport *forma_interface_module_import_at(const FormaInterfaceModule *module, uint32 index) {
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_module_import_at: NULL module");
  NEXUS_PROGRAM_PRECONDITION(index < module->import_count, "forma_interface_module_import_at: index past the count");

  return &module->imports[index];
}

uint32 forma_interface_module_declaration_count_get(const FormaInterfaceModule *module) {
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_module_declaration_count_get: NULL module");

  return module->declaration_count;
}

const FormaInterfaceDeclaration *forma_interface_module_declaration_at(const FormaInterfaceModule *module, uint32 index) {
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_module_declaration_at: NULL module");
  NEXUS_PROGRAM_PRECONDITION(index < module->declaration_count, "forma_interface_module_declaration_at: index past the count");

  return &module->declarations[index];
}

void forma_interface_module_position_get(const FormaInterfaceModule *module, uint_large byte_offset, FormaInterfacePosition *out_position) {
  NEXUS_PROGRAM_PRECONDITION(module != NULL, "forma_interface_module_position_get: NULL module");
  NEXUS_PROGRAM_PRECONDITION(out_position != NULL, "forma_interface_module_position_get: NULL out_position");
  NEXUS_PROGRAM_PRECONDITION(byte_offset <= module->source_size, "forma_interface_module_position_get: offset past the end of the source");

  forma_interface_source_position_find(module->line_starts, module->line_count, byte_offset, out_position);
}

FormaInterfaceImportKind forma_interface_module_import_kind_get(const FormaInterfaceImport *import) {
  NEXUS_PROGRAM_PRECONDITION(import != NULL, "forma_interface_module_import_kind_get: NULL import");

  return import->kind;
}

const char *forma_interface_module_import_module_get(const FormaInterfaceImport *import) {
  NEXUS_PROGRAM_PRECONDITION(import != NULL, "forma_interface_module_import_module_get: NULL import");

  return import->module;
}

const char *forma_interface_module_import_name_get(const FormaInterfaceImport *import) {
  NEXUS_PROGRAM_PRECONDITION(import != NULL, "forma_interface_module_import_name_get: NULL import");

  return import->name;
}

const char *forma_interface_module_import_alias_get(const FormaInterfaceImport *import) {
  NEXUS_PROGRAM_PRECONDITION(import != NULL, "forma_interface_module_import_alias_get: NULL import");

  return import->alias;
}

boolean forma_interface_module_import_exported_get(const FormaInterfaceImport *import) {
  NEXUS_PROGRAM_PRECONDITION(import != NULL, "forma_interface_module_import_exported_get: NULL import");

  return import->exported;
}

uint_large forma_interface_module_import_offset_get(const FormaInterfaceImport *import) {
  NEXUS_PROGRAM_PRECONDITION(import != NULL, "forma_interface_module_import_offset_get: NULL import");

  return import->offset;
}

FormaInterfaceDeclarationKind forma_interface_module_declaration_kind_get(const FormaInterfaceDeclaration *declaration) {
  NEXUS_PROGRAM_PRECONDITION(declaration != NULL, "forma_interface_module_declaration_kind_get: NULL declaration");

  return declaration->kind;
}

const char *forma_interface_module_declaration_kind_name_get(FormaInterfaceDeclarationKind kind) {
  switch (kind) {
  case FORMA_INTERFACE_DECLARATION_PRIMITIVE:
    return "type";
  case FORMA_INTERFACE_DECLARATION_ALIAS:
    return "alias";
  case FORMA_INTERFACE_DECLARATION_STRUCT:
    return "struct";
  case FORMA_INTERFACE_DECLARATION_UNION:
    return "union";
  case FORMA_INTERFACE_DECLARATION_OPAQUE:
    return "opaque";
  case FORMA_INTERFACE_DECLARATION_ENUMERATION:
    return "enum";
  case FORMA_INTERFACE_DECLARATION_CONSTANT:
    return "const";
  case FORMA_INTERFACE_DECLARATION_CONFIGURATION:
    return "config";
  case FORMA_INTERFACE_DECLARATION_FUNCTION:
    return "fn";
  case FORMA_INTERFACE_DECLARATION_CALLBACK:
    return "callback";
  case FORMA_INTERFACE_DECLARATION_RESOURCE:
    return "resource";
  case FORMA_INTERFACE_DECLARATION_VARIANT:
    return "variant";
  case FORMA_INTERFACE_DECLARATION_CONDITIONAL:
    return "when";
  case FORMA_INTERFACE_DECLARATION_KIND_COUNT:
    break;
  }

  NEXUS_PROGRAM_PRECONDITION(FALSE, "forma_interface_module_declaration_kind_name_get: unknown kind");

  return "";
}

const char *forma_interface_module_declaration_name_get(const FormaInterfaceDeclaration *declaration) {
  NEXUS_PROGRAM_PRECONDITION(declaration != NULL, "forma_interface_module_declaration_name_get: NULL declaration");

  return declaration->name;
}

boolean forma_interface_module_declaration_exported_get(const FormaInterfaceDeclaration *declaration) {
  NEXUS_PROGRAM_PRECONDITION(declaration != NULL, "forma_interface_module_declaration_exported_get: NULL declaration");

  return declaration->exported;
}

const char *forma_interface_module_declaration_documentation_get(const FormaInterfaceDeclaration *declaration) {
  NEXUS_PROGRAM_PRECONDITION(declaration != NULL, "forma_interface_module_declaration_documentation_get: NULL declaration");

  return declaration->documentation;
}

uint_large forma_interface_module_declaration_offset_get(const FormaInterfaceDeclaration *declaration) {
  NEXUS_PROGRAM_PRECONDITION(declaration != NULL, "forma_interface_module_declaration_offset_get: NULL declaration");

  return declaration->offset;
}

/* ---------------------------------------------------------------------------- */
/* LOADER                                                                       */
/* ---------------------------------------------------------------------------- */

/* One step of the walk over the import graph: a module and the next of its imports to follow. */
typedef struct FiFrame {
  FiModule *module;
  uint32    next_import;
} FiFrame;

typedef struct FiLoader {
  const FormaInterfaceGrammar     *grammar;
  const FormaInterfaceDescription *description;
  NexusDataArena                  *arena;
  FiDiagnosticList                *diagnostics;
  FormaInterfaceLimits             limits;
  NexusDataHashMap                *loaded;
  NexusDataHashMap                *mappings;
  NexusDataChunkedList             all;
  NexusDataChunkedList             graph;
  NexusDataChunkedList             stack;
} FiLoader;

/* A diagnostic with a formatted message; the message is cut at the capacity of one diagnostic. */
#define FI_MODULE_DIAGNOSE(loader, module, code, offset, ...)                                                                                        \
  do {                                                                                                                                               \
    char               fi_message[FI_DIAGNOSTIC_MESSAGE_CAPACITY];                                                                                   \
    NexusStringBuilder fi_text = nexus_strings_string_builder_create_fixed(fi_message, NEXUS_SIZEOF(fi_message));                                    \
    (void)nexus_strings_string_builder_append_formatted(&fi_text, __VA_ARGS__);                                                                      \
    (void)forma_interface_diagnostic_list_add((loader)->diagnostics, (module), (code), FORMA_INTERFACE_SEVERITY_ERROR, (offset), fi_message);        \
  } while (0)

/* Validates the names that the description gives and fills the table of mappings. */
static NexusError *fi_loader_mappings_prepare(FiLoader *loader) {
  const FormaInterfaceModuleMapping *mapping;
  FiNameKey                          key;
  const char                        *path;
  uint32                             i;

  for (i = 0U; i < loader->description->mapping_count; i++) {
    mapping = &loader->description->mappings[i];

    NEXUS_PROGRAM_PRECONDITION(mapping->module != NULL && mapping->path != NULL, "forma_interface_compilation_create: NULL mapping");

    if (!forma_interface_module_name_valid(mapping->module)) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_COMPILATION_INVALID_NAME,
                                         "'%.64s' cannot be mapped: a module name is identifiers separated by single dots", mapping->module);
    }

    key = fi_name_key_make(mapping->module);

    if (nexus_data_hashmap_contains(loader->mappings, &key)) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_COMPILATION_INVALID_NAME, "module '%.64s' is mapped more than once", mapping->module);
    }

    path = nexus_data_arena_text_copy(loader->arena, mapping->path, nexus_strings_string_length_get(mapping->path));
    key  = fi_name_key_make(nexus_data_arena_text_copy(loader->arena, mapping->module, nexus_strings_string_length_get(mapping->module)));
    nexus_data_hashmap_put_pointer(loader->mappings, &key, path);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Builds root, separator and the module name with dots as separators and the extension of FIDL sources. */
static const char *fi_loader_path_build(FiLoader *loader, const char *root, const char *name) {
  NexusStringBuilder text;
  const char        *path;
  uint_large         length;
  uint_large         i;

  text   = nexus_strings_string_builder_create_growable(128U);
  length = nexus_strings_string_length_get(root);
  NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append(&text, root)->code == GLOBAL_NEXUS_ERROR_SUCCESS, "a growable builder cannot fail");

  if (length != 0U && root[length - 1U] != '/') {
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append(&text, "/")->code == GLOBAL_NEXUS_ERROR_SUCCESS,
                                "a growable builder cannot fail");
  }

  for (i = 0U; name[i] != '\0'; i++) {
    NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append_bytes(&text, (const byte *)(name[i] == '.' ? "/" : &name[i]), 1U)->code ==
                                    GLOBAL_NEXUS_ERROR_SUCCESS,
                                "a growable builder cannot fail");
  }

  NEXUS_PROGRAM_ASSERT_ALWAYS(nexus_strings_string_builder_append(&text, ".fidl")->code == GLOBAL_NEXUS_ERROR_SUCCESS,
                              "a growable builder cannot fail");
  path = nexus_data_arena_text_copy(loader->arena, nexus_strings_string_builder_string_get(&text), nexus_strings_string_builder_length_get(&text));
  nexus_strings_string_builder_destroy(&text);

  return path;
}

/* An error for a path that is there but cannot be a module file. */
static NexusError *fi_loader_not_regular(const char *path, const char *name) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE,
                                     "'%.512s' cannot be the file of module '%.64s': it is not a regular file (a symbolic link is not followed)",
                                     path, name);
}

/*
Resolves a module name to the path of its file: the mapping when there is one, else the one root that holds it.
Returns: an environment error, or success with *out_path NULL when no root holds the module.
*/
static NexusError *fi_loader_path_resolve(FiLoader *loader, FiModule *importer, uint_large import_offset, const char *name, const char **out_path) {
  FiNameKey    key;
  const char  *mapped;
  const char  *path;
  FiSourceKind kind;
  NexusError  *error;
  uint32       i;

  *out_path = NULL;
  key       = fi_name_key_make(name);
  mapped    = (const char *)nexus_data_hashmap_get_pointer(loader->mappings, &key);

  if (mapped != NULL) {
    error = forma_interface_source_path_probe(mapped, &kind);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    if (kind == FI_SOURCE_MISSING) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_COMPILATION_SOURCE_UNREADABLE,
                                         "the file mapped to module '%.64s' does not exist: %.512s", name, mapped);
    }

    if (kind != FI_SOURCE_REGULAR) {
      return fi_loader_not_regular(mapped, name);
    }

    *out_path = mapped;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  for (i = 0U; i < loader->description->root_count; i++) {
    path  = fi_loader_path_build(loader, loader->description->roots[i], name);
    error = forma_interface_source_path_probe(path, &kind);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    if (kind == FI_SOURCE_MISSING) {
      continue;
    }

    if (kind != FI_SOURCE_REGULAR) {
      return fi_loader_not_regular(path, name);
    }

    if (*out_path == NULL) {
      *out_path = path;
    } else {
      FI_MODULE_DIAGNOSE(loader, importer, FORMA_INTERFACE_DIAGNOSTIC_MODULE_DUPLICATE, import_offset,
                         "module '%s' is in more than one root: '%s' and '%s'", name, *out_path, path);
    }
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Records a source that cannot be parsed: no tree, no declarations. */
static void fi_loader_module_unusable(FiModule *module) {
  module->usable            = FALSE;
  module->import_count      = 0U;
  module->declaration_count = 0U;
}

/*
Loads one module: finds its file, reads it within the limit, parses it, checks its nesting and reads its header.
Returns: an environment error, or success with *out_module the module (possibly unusable), or NULL when nothing was loaded.
*/
static NexusError *fi_loader_module_load(FiLoader *loader, FiModule *importer, uint_large import_offset, const char *name, FiModule **out_module) {
  FiModule    *module;
  FiNameKey    key;
  NexusError  *error;
  LParserTree *tree;
  const char  *path;
  const char  *declared;
  uint_large   declared_offset;
  uint_large   size;
  uint_large   offset;
  byte        *text;

  *out_module = NULL;

  if (nexus_data_chunked_list_length_get(&loader->all) >= (uint_large)loader->limits.module_count) {
    FI_MODULE_DIAGNOSE(loader, importer, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_MODULES, import_offset,
                       "importing module '%s' would load more than %u modules", name, (unsigned int)loader->limits.module_count);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = fi_loader_path_resolve(loader, importer, import_offset, name, &path);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (path == NULL) {
    FI_MODULE_DIAGNOSE(loader, importer, FORMA_INTERFACE_DIAGNOSTIC_MODULE_UNRESOLVED, import_offset, "module '%s' was not found under any root",
                       name);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  module               = (FiModule *)nexus_data_arena_allocate(loader->arena, NEXUS_SIZEOF(*module));
  module->name         = nexus_data_arena_text_copy(loader->arena, name, nexus_strings_string_length_get(name));
  module->path         = path;
  module->state        = FI_MODULE_VISITING;
  module->graph_index  = 0xffffffffU;
  module->line_starts  = forma_interface_source_line_index_build(loader->arena, NULL, 0U, &module->line_count);
  module->imports      = NULL;
  module->declarations = NULL;
  key                  = fi_name_key_make(module->name);
  (void)nexus_data_chunked_list_append(&loader->all, (const void *)&module);
  nexus_data_hashmap_put_pointer(loader->loaded, &key, module);
  fi_loader_module_unusable(module);
  *out_module = module;

  error = forma_interface_source_file_read(path, loader->limits.source_size, &text, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (text == NULL) {
    FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_SOURCE, 0U, "the source is %llu bytes, over the limit of %llu",
                       (unsigned long long)size, (unsigned long long)loader->limits.source_size);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  module->source_size = size;
  module->line_starts = forma_interface_source_line_index_build(loader->arena, text, size, &module->line_count);
  error               = forma_interface_grammar_source_parse(loader->grammar, text, size, &tree);
  nexus_memory_deallocate(text);

  if (error->code == GLOBAL_LOGOS_PARSER_SOURCE_LIMIT) {
    FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_SOURCE, 0U, "the source of %llu bytes is over the limit of the parser",
                       (unsigned long long)size);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  module->tree = tree;

  if (forma_interface_syntax_tree_diagnostics_add(loader->diagnostics, module, tree) != 0U) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (!forma_interface_syntax_tree_nesting_check(tree, loader->limits.nesting_depth, &offset)) {
    FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_NESTING, offset, "brackets are nested deeper than %u levels",
                       (unsigned int)loader->limits.nesting_depth);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  forma_interface_syntax_module_extract(loader->arena, module, &declared, &declared_offset);
  module->usable = TRUE;

  if (declared == NULL || !nexus_strings_string_equals(declared, name)) {
    FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_MODULE_MISMATCH, declared_offset,
                       "the file declares module '%s' but module '%s' was asked for", declared != NULL ? declared : "", name);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* ---------------------------------------------------------------------------- */
/* NAMES OF A MODULE                                                            */
/* ---------------------------------------------------------------------------- */

/* Binds a name in the module; a name that is already bound is a collision and the first binding stays. */
static boolean fi_loader_name_bind(FiLoader *loader, FiModule *module, NexusDataHashMap *names, const char *text, uint_large offset) {
  FiNameKey key;

  key = fi_name_key_make(text);

  if (nexus_data_hashmap_contains(names, &key)) {
    FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_NAME_COLLISION, offset, "the name '%s' is already bound in module '%s'", text,
                       module->name);

    return FALSE;
  }

  nexus_data_hashmap_put(names, &key, &offset);

  return TRUE;
}

/* Makes a name of the module available to the modules that import it. */
static void fi_loader_export_add(FiLoader *loader, FiModule *module, const char *name, const FiModule *origin) {
  FiExport *entry;
  FiNameKey key;

  entry         = (FiExport *)nexus_data_arena_allocate(loader->arena, NEXUS_SIZEOF(*entry));
  entry->name   = name;
  entry->origin = origin;
  key           = fi_name_key_make(name);
  nexus_data_hashmap_put_pointer(module->exports, &key, entry);
  module->export_list[module->export_count] = entry;
  module->export_count += 1U;
}

static void fi_loader_import_check(FiLoader *loader, FiModule *module, NexusDataHashMap *names, const FormaInterfaceImport *import) {
  const FiModule *target;
  const FiExport *found;
  FiNameKey       key;
  const char     *local;
  uint32          i;

  target = import->target != NULL && import->target->usable ? import->target : NULL;

  if (import->kind == FORMA_INTERFACE_IMPORT_MODULE) {
    if (import->exported) {
      FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_EXPORT_MODULE, import->offset,
                         "only a named import can be exported, not module '%s'", import->module);
    }

    (void)fi_loader_name_bind(loader, module, names, import->alias != NULL ? import->alias : import->module, import->offset);

    return;
  }

  if (import->kind == FORMA_INTERFACE_IMPORT_WILDCARD) {
    if (import->exported) {
      FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_EXPORT_WILDCARD, import->offset,
                         "a wildcard import of module '%s' cannot be exported", import->module);
    }

    if (target != NULL) {
      for (i = 0U; i < target->export_count; i++) {
        (void)fi_loader_name_bind(loader, module, names, target->export_list[i]->name, import->offset);
      }
    }

    return;
  }

  found = NULL;

  if (target != NULL) {
    key   = fi_name_key_make(import->name);
    found = (const FiExport *)nexus_data_hashmap_get_pointer(target->exports, &key);

    if (found == NULL) {
      FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_IMPORT_UNKNOWN_NAME, import->offset, "module '%s' does not export '%s'",
                         import->module, import->name);
    }
  }

  local = import->alias != NULL ? import->alias : import->name;

  if (fi_loader_name_bind(loader, module, names, local, import->offset) && import->exported) {
    fi_loader_export_add(loader, module, local, found != NULL ? found->origin : target);
  }
}

/*
Binds the names of a module in source order, imports and declarations together, so that a collision is reported at the later one.
Description: a module that was not understood exports nothing and is skipped by the modules that import it, so one broken
  declaration does not cause a second error somewhere else.
*/
static void fi_loader_module_check(FiLoader *loader, FiModule *module) {
  NexusDataHashMap                *names;
  const FormaInterfaceDeclaration *declaration;
  uint32                           next_import;
  uint32                           next_declaration;
  boolean                          take_import;

  module->exports     = fi_name_table_create(NEXUS_SIZEOF(FiExport *));
  module->export_list = (FiExport **)nexus_data_arena_allocate(
      loader->arena, ((uint_large)module->import_count + (uint_large)module->declaration_count + 1U) * NEXUS_SIZEOF(FiExport *));
  module->export_count = 0U;

  if (!module->usable) {
    return;
  }

  names            = fi_name_table_create(NEXUS_SIZEOF(uint_large));
  next_import      = 0U;
  next_declaration = 0U;

  while (next_import < module->import_count || next_declaration < module->declaration_count) {
    take_import = next_import < module->import_count && (next_declaration >= module->declaration_count ||
                                                         module->imports[next_import].offset < module->declarations[next_declaration].offset);

    if (take_import) {
      fi_loader_import_check(loader, module, names, &module->imports[next_import]);
      next_import += 1U;
      continue;
    }

    declaration = &module->declarations[next_declaration];

    if (declaration->name != NULL && fi_loader_name_bind(loader, module, names, declaration->name, declaration->offset) && declaration->exported) {
      fi_loader_export_add(loader, module, declaration->name, module);
    }

    next_declaration += 1U;
  }

  nexus_data_hashmap_destroy(names);
}

/* ---------------------------------------------------------------------------- */
/* GRAPH                                                                        */
/* ---------------------------------------------------------------------------- */

/* Names the chain of modules from the one that an import returns to, up to the importing module, for the message of a cycle. */
static void fi_loader_cycle_describe(FiLoader *loader, const FiModule *target, NexusStringBuilder *text) {
  const FiFrame *frame;
  uint_large     length;
  uint_large     i;
  boolean        inside;

  inside = FALSE;
  length = nexus_data_chunked_list_length_get(&loader->stack);

  for (i = 0U; i < length; i++) {
    frame = (const FiFrame *)nexus_data_chunked_list_at(&loader->stack, i);

    if (frame->module == target) {
      inside = TRUE;
    }

    if (inside) {
      (void)nexus_strings_string_builder_append_formatted(text, "%s -> ", frame->module->name);
    }
  }

  (void)nexus_strings_string_builder_append(text, target->name);
}

static void fi_loader_frame_push(FiLoader *loader, FiModule *module) {
  FiFrame *frame;

  frame              = (FiFrame *)nexus_data_chunked_list_append_uninitialized(&loader->stack);
  frame->module      = module;
  frame->next_import = 0U;
}

/* Follows one import of the module on top of the stack: loads the module it names, or notes a cycle or a limit. */
static NexusError *fi_loader_import_follow(FiLoader *loader, FiModule *module, FormaInterfaceImport *import) {
  FiModule   *target;
  NexusError *error;
  FiNameKey   key;
  uint_large  depth;

  key    = fi_name_key_make(import->module);
  target = (FiModule *)nexus_data_hashmap_get_pointer(loader->loaded, &key);

  if (target != NULL) {
    if (target->state == FI_MODULE_VISITING) {
      char               message[FI_DIAGNOSTIC_MESSAGE_CAPACITY];
      NexusStringBuilder text;

      text = nexus_strings_string_builder_create_fixed(message, NEXUS_SIZEOF(message));
      (void)nexus_strings_string_builder_append(&text, "import cycle: ");
      fi_loader_cycle_describe(loader, target, &text);
      (void)forma_interface_diagnostic_list_add(loader->diagnostics, module, FORMA_INTERFACE_DIAGNOSTIC_MODULE_CYCLE, FORMA_INTERFACE_SEVERITY_ERROR,
                                                import->module_offset, message);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    import->target = target;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  /* The entry module is at depth zero, so the module that an import would load is as deep as the stack. */
  depth = nexus_data_chunked_list_length_get(&loader->stack);

  if (depth > (uint_large)loader->limits.import_depth) {
    FI_MODULE_DIAGNOSE(loader, module, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_IMPORT_DEPTH, import->module_offset,
                       "importing module '%s' makes a chain of more than %u imports", import->module, (unsigned int)loader->limits.import_depth);

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = fi_loader_module_load(loader, module, import->module_offset, import->module, &target);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (target != NULL) {
    import->target = target;
    fi_loader_frame_push(loader, target);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Walks the import graph from the entry module with an explicit stack, completing each module after the modules it imports. */
static NexusError *fi_loader_graph_walk(FiLoader *loader, FiModule *entry) {
  FiFrame    *frame;
  FiModule   *module;
  NexusError *error;
  uint_large  length;

  fi_loader_frame_push(loader, entry);

  for (length = nexus_data_chunked_list_length_get(&loader->stack); length != 0U; length = nexus_data_chunked_list_length_get(&loader->stack)) {
    frame  = (FiFrame *)nexus_data_chunked_list_at(&loader->stack, length - 1U);
    module = frame->module;

    if (frame->next_import < module->import_count) {
      error = fi_loader_import_follow(loader, module, &module->imports[frame->next_import]);
      frame = (FiFrame *)nexus_data_chunked_list_at(&loader->stack, length - 1U);
      frame->next_import += 1U;

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }

      continue;
    }

    fi_loader_module_check(loader, module);
    module->state       = FI_MODULE_DONE;
    module->graph_index = (uint32)nexus_data_chunked_list_length_get(&loader->graph);
    (void)nexus_data_chunked_list_append(&loader->graph, (const void *)&module);
    nexus_data_chunked_list_truncate(&loader->stack, length - 1U);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_interface_module_graph_build(const FormaInterfaceGrammar *grammar, const FormaInterfaceDescription *description,
                                               NexusDataArena *arena, FiDiagnosticList *diagnostics, FormaInterfaceModule ***out_modules,
                                               uint32 *out_count) {
  FiLoader    loader;
  FiModule   *entry;
  FiModule  **modules;
  NexusError *error;
  uint_large  count;
  uint_large  i;

  NEXUS_PROGRAM_PRECONDITION(grammar != NULL && description != NULL && arena != NULL && diagnostics != NULL,
                             "forma_interface_module_graph_build: NULL argument");
  NEXUS_PROGRAM_PRECONDITION(out_modules != NULL && out_count != NULL, "forma_interface_module_graph_build: NULL out parameter");

  *out_modules = NULL;
  *out_count   = 0U;

  if (!forma_interface_module_name_valid(description->module)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_COMPILATION_INVALID_NAME,
                                       "'%.64s' cannot be the entry module: a module name is identifiers separated by single dots",
                                       description->module);
  }

  loader.grammar     = grammar;
  loader.description = description;
  loader.arena       = arena;
  loader.diagnostics = diagnostics;
  loader.limits      = description->limits;
  loader.loaded      = fi_name_table_create(NEXUS_SIZEOF(FiModule *));
  loader.mappings    = fi_name_table_create(NEXUS_SIZEOF(const char *));
  nexus_data_chunked_list_initialize(&loader.all, NEXUS_SIZEOF(FiModule *), FI_MODULE_CHUNK_SHIFT);
  nexus_data_chunked_list_initialize(&loader.graph, NEXUS_SIZEOF(FiModule *), FI_MODULE_CHUNK_SHIFT);
  nexus_data_chunked_list_initialize(&loader.stack, NEXUS_SIZEOF(FiFrame), FI_MODULE_CHUNK_SHIFT);

  error = fi_loader_mappings_prepare(&loader);
  entry = NULL;

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = fi_loader_module_load(&loader, NULL, 0U, description->module, &entry);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && entry != NULL) {
    error = fi_loader_graph_walk(&loader, entry);
  }

  count   = nexus_data_chunked_list_length_get(&loader.graph);
  modules = (FiModule **)nexus_data_arena_allocate(arena, (count != 0U ? count : 1U) * NEXUS_SIZEOF(FiModule *));

  for (i = 0U; i < count; i++) {
    modules[i] = *(FiModule **)nexus_data_chunked_list_at(&loader.graph, i);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    /* Every module that was loaded is released, including those that never reached the graph. */
    count = nexus_data_chunked_list_length_get(&loader.all);

    for (i = 0U; i < count; i++) {
      FiModule *module;

      module = *(FiModule **)nexus_data_chunked_list_at(&loader.all, i);

      if (module->tree != NULL) {
        logos_language_tooling_parsing_syntax_tree_destroy(module->tree);
      }

      if (module->exports != NULL) {
        nexus_data_hashmap_destroy(module->exports);
      }
    }

    modules = NULL;
    count   = 0U;
  }

  nexus_data_chunked_list_release(&loader.stack);
  nexus_data_chunked_list_release(&loader.graph);
  nexus_data_chunked_list_release(&loader.all);
  nexus_data_hashmap_destroy(loader.mappings);
  nexus_data_hashmap_destroy(loader.loaded);

  *out_modules = modules;
  *out_count   = (uint32)count;

  return error;
}

void forma_interface_module_graph_release(FormaInterfaceModule **modules, uint32 count) {
  uint32 i;

  NEXUS_PROGRAM_PRECONDITION(modules != NULL || count == 0U, "forma_interface_module_graph_release: NULL modules");

  for (i = 0U; i < count; i++) {
    if (modules[i]->tree != NULL) {
      logos_language_tooling_parsing_syntax_tree_destroy(modules[i]->tree);
    }

    if (modules[i]->exports != NULL) {
      nexus_data_hashmap_destroy(modules[i]->exports);
    }
  }
}
