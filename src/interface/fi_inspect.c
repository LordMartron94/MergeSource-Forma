#include <nexus.h>

#include <forma_interface.h>

/* A builder call that failed ends the writer with that error: the builder is the caller's and may be too small. */
#define FI_INSPECT_TRY(expression)                                                                                                                   \
  do {                                                                                                                                               \
    NexusError *fi_error = (expression);                                                                                                             \
    if (fi_error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {                                                                                              \
      return fi_error;                                                                                                                               \
    }                                                                                                                                                \
  } while (0)

static NexusError *fi_inspect_indent(NexusStringBuilder *out, uint32 level) {
  uint32 i;

  for (i = 0U; i < level; i++) {
    FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "  "));
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Writes one member name and its colon, on a line of its own at a level. */
static NexusError *fi_inspect_key(NexusStringBuilder *out, uint32 level, const char *key, boolean first) {
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, first ? "\n" : ",\n"));
  FI_INSPECT_TRY(fi_inspect_indent(out, level));
  FI_INSPECT_TRY(nexus_json_quote_append(out, key));

  return nexus_strings_string_builder_append(out, ": ");
}

/* Writes a text member, or null when the text is absent. */
static NexusError *fi_inspect_text_member(NexusStringBuilder *out, uint32 level, const char *key, const char *text, boolean first) {
  FI_INSPECT_TRY(fi_inspect_key(out, level, key, first));

  if (text == NULL) {
    return nexus_strings_string_builder_append(out, "null");
  }

  return nexus_json_quote_append(out, text);
}

static NexusError *fi_inspect_boolean_member(NexusStringBuilder *out, uint32 level, const char *key, boolean value, boolean first) {
  FI_INSPECT_TRY(fi_inspect_key(out, level, key, first));

  return nexus_strings_string_builder_append(out, value ? "true" : "false");
}

static NexusError *fi_inspect_position_members(NexusStringBuilder *out, uint32 level, const FormaInterfacePosition *position) {
  FI_INSPECT_TRY(fi_inspect_key(out, level, "line", FALSE));
  FI_INSPECT_TRY(nexus_strings_string_builder_append_formatted(out, "%u", (unsigned int)position->line));
  FI_INSPECT_TRY(fi_inspect_key(out, level, "column", FALSE));

  return nexus_strings_string_builder_append_formatted(out, "%u", (unsigned int)position->column);
}

static const char *fi_inspect_import_kind_name_get(FormaInterfaceImportKind kind) {
  switch (kind) {
  case FORMA_INTERFACE_IMPORT_MODULE:
    return "module";
  case FORMA_INTERFACE_IMPORT_NAMED:
    return "named";
  case FORMA_INTERFACE_IMPORT_WILDCARD:
    return "wildcard";
  }

  NEXUS_PROGRAM_PRECONDITION(FALSE, "forma_interface_inspect_write: unknown import kind");

  return "";
}

static NexusError *fi_inspect_import_write(NexusStringBuilder *out, const FormaInterfaceModule *module, const FormaInterfaceImport *import) {
  FormaInterfacePosition position;

  forma_interface_module_position_get(module, forma_interface_module_import_offset_get(import), &position);
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "{"));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 5U, "kind", fi_inspect_import_kind_name_get(forma_interface_module_import_kind_get(import)), TRUE));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 5U, "module", forma_interface_module_import_module_get(import), FALSE));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 5U, "name", forma_interface_module_import_name_get(import), FALSE));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 5U, "alias", forma_interface_module_import_alias_get(import), FALSE));
  FI_INSPECT_TRY(fi_inspect_boolean_member(out, 5U, "exported", forma_interface_module_import_exported_get(import), FALSE));
  FI_INSPECT_TRY(fi_inspect_position_members(out, 5U, &position));
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "\n"));
  FI_INSPECT_TRY(fi_inspect_indent(out, 4U));

  return nexus_strings_string_builder_append(out, "}");
}

static NexusError *fi_inspect_declaration_write(NexusStringBuilder *out, const FormaInterfaceModule *module,
                                                const FormaInterfaceDeclaration *declaration) {
  FormaInterfacePosition position;

  forma_interface_module_position_get(module, forma_interface_module_declaration_offset_get(declaration), &position);
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "{"));
  FI_INSPECT_TRY(fi_inspect_text_member(
      out, 5U, "kind", forma_interface_module_declaration_kind_name_get(forma_interface_module_declaration_kind_get(declaration)), TRUE));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 5U, "name", forma_interface_module_declaration_name_get(declaration), FALSE));
  FI_INSPECT_TRY(fi_inspect_boolean_member(out, 5U, "exported", forma_interface_module_declaration_exported_get(declaration), FALSE));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 5U, "documentation", forma_interface_module_declaration_documentation_get(declaration), FALSE));
  FI_INSPECT_TRY(fi_inspect_position_members(out, 5U, &position));
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "\n"));
  FI_INSPECT_TRY(fi_inspect_indent(out, 4U));

  return nexus_strings_string_builder_append(out, "}");
}

/* Writes the elements of an array member, one per line at a level, and closes the array on its own line. */
typedef NexusError *FiInspectElementWriter(NexusStringBuilder *out, const FormaInterfaceModule *module, uint32 index);

static NexusError *fi_inspect_import_element_write(NexusStringBuilder *out, const FormaInterfaceModule *module, uint32 index) {
  return fi_inspect_import_write(out, module, forma_interface_module_import_at(module, index));
}

static NexusError *fi_inspect_declaration_element_write(NexusStringBuilder *out, const FormaInterfaceModule *module, uint32 index) {
  return fi_inspect_declaration_write(out, module, forma_interface_module_declaration_at(module, index));
}

static NexusError *fi_inspect_array_write(NexusStringBuilder *out, const FormaInterfaceModule *module, const char *key, uint32 count,
                                          FiInspectElementWriter *write_element) {
  uint32 i;

  FI_INSPECT_TRY(fi_inspect_key(out, 3U, key, FALSE));

  if (count == 0U) {
    return nexus_strings_string_builder_append(out, "[]");
  }

  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "["));

  for (i = 0U; i < count; i++) {
    FI_INSPECT_TRY(nexus_strings_string_builder_append(out, i == 0U ? "\n" : ",\n"));
    FI_INSPECT_TRY(fi_inspect_indent(out, 4U));
    FI_INSPECT_TRY(write_element(out, module, i));
  }

  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "\n"));
  FI_INSPECT_TRY(fi_inspect_indent(out, 3U));

  return nexus_strings_string_builder_append(out, "]");
}

static NexusError *fi_inspect_module_write(NexusStringBuilder *out, const FormaInterfaceModule *module) {
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "{"));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 3U, "name", forma_interface_module_name_get(module), TRUE));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 3U, "path", forma_interface_module_path_get(module), FALSE));
  FI_INSPECT_TRY(fi_inspect_boolean_member(out, 3U, "usable", forma_interface_module_usable_get(module), FALSE));
  FI_INSPECT_TRY(fi_inspect_array_write(out, module, "imports", forma_interface_module_import_count_get(module), fi_inspect_import_element_write));
  FI_INSPECT_TRY(fi_inspect_array_write(out, module, "declarations", forma_interface_module_declaration_count_get(module),
                                        fi_inspect_declaration_element_write));
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "\n"));
  FI_INSPECT_TRY(fi_inspect_indent(out, 2U));

  return nexus_strings_string_builder_append(out, "}");
}

static NexusError *fi_inspect_diagnostic_write(NexusStringBuilder *out, const FormaInterfaceDiagnostic *diagnostic) {
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "{"));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 3U, "severity", forma_interface_diagnostic_severity_name_get(diagnostic->severity), TRUE));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 3U, "code", forma_interface_diagnostic_code_name_get(diagnostic->code), FALSE));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 3U, "path", diagnostic->path, FALSE));
  FI_INSPECT_TRY(fi_inspect_position_members(out, 3U, &diagnostic->position));
  FI_INSPECT_TRY(fi_inspect_text_member(out, 3U, "message", diagnostic->message, FALSE));
  FI_INSPECT_TRY(nexus_strings_string_builder_append(out, "\n"));
  FI_INSPECT_TRY(fi_inspect_indent(out, 2U));

  return nexus_strings_string_builder_append(out, "}");
}

NexusError *forma_interface_inspect_write(const FormaInterfaceCompilation *compilation, NexusStringBuilder *out_text) {
  uint32 count;
  uint32 i;

  NEXUS_PROGRAM_PRECONDITION(compilation != NULL, "forma_interface_inspect_write: NULL compilation");
  NEXUS_PROGRAM_PRECONDITION(out_text != NULL, "forma_interface_inspect_write: NULL out_text");

  FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, "{"));
  FI_INSPECT_TRY(fi_inspect_boolean_member(out_text, 1U, "accepted", forma_interface_compilation_accepted_get(compilation), TRUE));
  FI_INSPECT_TRY(fi_inspect_key(out_text, 1U, "modules", FALSE));
  count = forma_interface_compilation_module_count_get(compilation);

  if (count == 0U) {
    FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, "[]"));
  } else {
    FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, "["));

    for (i = 0U; i < count; i++) {
      FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, i == 0U ? "\n" : ",\n"));
      FI_INSPECT_TRY(fi_inspect_indent(out_text, 2U));
      FI_INSPECT_TRY(fi_inspect_module_write(out_text, forma_interface_compilation_module_at(compilation, i)));
    }

    FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, "\n  ]"));
  }

  FI_INSPECT_TRY(fi_inspect_key(out_text, 1U, "diagnostics", FALSE));
  count = forma_interface_compilation_diagnostic_count_get(compilation);

  if (count == 0U) {
    FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, "[]"));
  } else {
    FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, "["));

    for (i = 0U; i < count; i++) {
      FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, i == 0U ? "\n" : ",\n"));
      FI_INSPECT_TRY(fi_inspect_indent(out_text, 2U));
      FI_INSPECT_TRY(fi_inspect_diagnostic_write(out_text, forma_interface_compilation_diagnostic_at(compilation, i)));
    }

    FI_INSPECT_TRY(nexus_strings_string_builder_append(out_text, "\n  ]"));
  }

  return nexus_strings_string_builder_append(out_text, "\n}\n");
}
