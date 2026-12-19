#include <nexus.h>

#include <forma_interface.h>

#include "./fi_internal.h"

/* The stable text of each diagnostic code, in the order of the enumeration. */
static const char *const fi_diagnostic_code_names[FORMA_INTERFACE_DIAGNOSTIC_CODE_COUNT] = {
    "syntax",           "lexical",       "module.unresolved", "module.duplicate", "module.mismatch", "module.cycle",       "import.unknown-name",
    "export.wildcard",  "export.module", "name.collision",    "limit.source",     "limit.modules",   "limit.import-depth", "limit.nesting",
    "limit.diagnostics"};

/* The chunk of the entry list holds 1 << this many diagnostics. */
#define FI_DIAGNOSTIC_CHUNK_SHIFT 6U

const char *forma_interface_diagnostic_severity_name_get(FormaInterfaceSeverity severity) {
  switch (severity) {
  case FORMA_INTERFACE_SEVERITY_ERROR:
    return "error";
  case FORMA_INTERFACE_SEVERITY_WARNING:
    return "warning";
  case FORMA_INTERFACE_SEVERITY_NOTE:
    return "note";
  }

  NEXUS_PROGRAM_PRECONDITION(FALSE, "forma_interface_diagnostic_severity_name_get: unknown severity");

  return "";
}

const char *forma_interface_diagnostic_code_name_get(FormaInterfaceDiagnosticCode code) {
  NEXUS_PROGRAM_PRECONDITION((uint32)code < (uint32)FORMA_INTERFACE_DIAGNOSTIC_CODE_COUNT, "forma_interface_diagnostic_code_name_get: unknown code");

  return fi_diagnostic_code_names[code];
}

void forma_interface_diagnostic_list_initialize(FiDiagnosticList *list, NexusDataArena *arena, uint32 limit) {
  NEXUS_PROGRAM_PRECONDITION(list != NULL, "forma_interface_diagnostic_list_initialize: NULL list");
  NEXUS_PROGRAM_PRECONDITION(arena != NULL, "forma_interface_diagnostic_list_initialize: NULL arena");
  NEXUS_PROGRAM_PRECONDITION(limit != 0U, "forma_interface_diagnostic_list_initialize: zero limit");

  list->arena       = arena;
  list->ordered     = NULL;
  list->limit       = limit;
  list->count       = 0U;
  list->error_count = 0U;
  list->sequence    = 0U;
  list->truncated   = FALSE;
  nexus_data_chunked_list_initialize(&list->entries, NEXUS_SIZEOF(FiDiagnosticEntry), FI_DIAGNOSTIC_CHUNK_SHIFT);
}

void forma_interface_diagnostic_list_release(FiDiagnosticList *list) {
  NEXUS_PROGRAM_PRECONDITION(list != NULL, "forma_interface_diagnostic_list_release: NULL list");

  nexus_data_chunked_list_release(&list->entries);
}

/* Appends an entry without looking at the limit. */
static FiDiagnosticEntry *fi_diagnostic_entry_append(FiDiagnosticList *list, const FiModule *module, FormaInterfaceDiagnosticCode code,
                                                     FormaInterfaceSeverity severity, uint_large offset, const char *message) {
  FiDiagnosticEntry *entry;

  entry                      = (FiDiagnosticEntry *)nexus_data_chunked_list_append_uninitialized(&list->entries);
  entry->diagnostic.code     = code;
  entry->diagnostic.severity = severity;
  entry->diagnostic.path     = module != NULL ? module->path : "";
  entry->diagnostic.message  = nexus_data_arena_text_copy(list->arena, message, nexus_strings_string_length_get(message));
  entry->module              = module;
  entry->sequence            = list->sequence;
  list->sequence += 1U;

  if (module != NULL) {
    forma_interface_source_position_find(module->line_starts, module->line_count, offset, &entry->diagnostic.position);
  } else {
    entry->diagnostic.position.byte_offset = 0U;
    entry->diagnostic.position.line        = 0U;
    entry->diagnostic.position.column      = 0U;
  }

  return entry;
}

boolean forma_interface_diagnostic_list_add(FiDiagnosticList *list, const FiModule *module, FormaInterfaceDiagnosticCode code,
                                            FormaInterfaceSeverity severity, uint_large offset, const char *message) {
  NEXUS_PROGRAM_PRECONDITION(list != NULL, "forma_interface_diagnostic_list_add: NULL list");

  NEXUS_PROGRAM_PRECONDITION(message != NULL, "forma_interface_diagnostic_list_add: NULL message");

  if (list->count >= list->limit) {
    list->truncated = TRUE;

    return FALSE;
  }

  (void)fi_diagnostic_entry_append(list, module, code, severity, offset, message);
  list->count += 1U;

  if (severity == FORMA_INTERFACE_SEVERITY_ERROR) {
    list->error_count += 1U;
  }

  return TRUE;
}

/* Orders by the position of the module in the graph (no module last), then the offset, then the order found: a total order. */
static int32 fi_diagnostic_entry_compare(const void *left, const void *right, void *user_data) {
  const FiDiagnosticEntry *a;
  const FiDiagnosticEntry *b;
  uint32                   a_module;
  uint32                   b_module;

  (void)user_data;

  a        = (const FiDiagnosticEntry *)left;
  b        = (const FiDiagnosticEntry *)right;
  a_module = a->module != NULL ? a->module->graph_index : (uint32)0xffffffffU;
  b_module = b->module != NULL ? b->module->graph_index : (uint32)0xffffffffU;

  if (a_module != b_module) {
    return a_module < b_module ? -1 : 1;
  }

  if (a->diagnostic.position.byte_offset != b->diagnostic.position.byte_offset) {
    return a->diagnostic.position.byte_offset < b->diagnostic.position.byte_offset ? -1 : 1;
  }

  if (a->sequence != b->sequence) {
    return a->sequence < b->sequence ? -1 : 1;
  }

  return 0;
}

void forma_interface_diagnostic_list_finalize(FiDiagnosticList *list) {
  NexusDataArray     view;
  FiDiagnosticEntry *ordered;
  uint_large         total;
  uint_large         i;
  char               message[FI_DIAGNOSTIC_MESSAGE_CAPACITY];
  NexusStringBuilder text;

  NEXUS_PROGRAM_PRECONDITION(list != NULL, "forma_interface_diagnostic_list_finalize: NULL list");
  NEXUS_PROGRAM_PRECONDITION(list->ordered == NULL, "forma_interface_diagnostic_list_finalize: finalized twice");

  if (list->truncated) {
    text = nexus_strings_string_builder_create_fixed(message, NEXUS_SIZEOF(message));
    (void)nexus_strings_string_builder_append_formatted(&text, "more than %u diagnostics were found; the others are not reported",
                                                        (unsigned int)list->limit);
    (void)fi_diagnostic_entry_append(list, NULL, FORMA_INTERFACE_DIAGNOSTIC_LIMIT_DIAGNOSTICS, FORMA_INTERFACE_SEVERITY_ERROR, 0U, message);
    list->count += 1U;
    list->error_count += 1U;
  }

  total   = nexus_data_chunked_list_length_get(&list->entries);
  ordered = (FiDiagnosticEntry *)nexus_data_arena_allocate(list->arena, (total != 0U ? total : 1U) * NEXUS_SIZEOF(FiDiagnosticEntry));

  for (i = 0U; i < total; i++) {
    ordered[i] = *(const FiDiagnosticEntry *)nexus_data_chunked_list_at(&list->entries, i);
  }

  view = nexus_data_array_view_create(ordered, NEXUS_SIZEOF(FiDiagnosticEntry), total);
  nexus_data_array_sort(&view, fi_diagnostic_entry_compare, NULL);
  list->ordered = ordered;
  nexus_data_chunked_list_clear(&list->entries);
}
