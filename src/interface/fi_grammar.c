#include <nexus.h>
#include <logos.h>

#include "./fi_internal.h"
#include "fi_grammar_text.h"

struct FormaInterfaceGrammar {
  LGenesisCompiler *compiler;
  LGenesisEngine   *engine;
};

const byte *forma_interface_grammar_text_get(uint_large *out_size) {
  NEXUS_PROGRAM_PRECONDITION(out_size != NULL, "forma_interface_grammar_text_get: NULL out_size");

  *out_size = NEXUS_SIZEOF(forma_interface_grammar_text);

  return forma_interface_grammar_text;
}

NexusError *forma_interface_grammar_create(LogosRuntime *logos, const char *override_path, FormaInterfaceGrammar **out_grammar) {
  FormaInterfaceGrammar *grammar;
  NexusError            *error;
  char                  *diagnostics;

  NEXUS_PROGRAM_PRECONDITION(logos != NULL, "forma_interface_grammar_create: NULL logos");
  NEXUS_PROGRAM_PRECONDITION(out_grammar != NULL, "forma_interface_grammar_create: NULL out_grammar");

  *out_grammar      = NULL;
  grammar           = (FormaInterfaceGrammar *)nexus_memory_allocate(NEXUS_SIZEOF(*grammar));
  grammar->compiler = logos_languages_genesis_compiler_create(logos);

  if (override_path != NULL) {
    grammar->engine = logos_languages_genesis_compiler_compile_file(grammar->compiler, override_path);
  } else {
    grammar->engine = logos_languages_genesis_compiler_compile_string(grammar->compiler, "fidl.gen", forma_interface_grammar_text,
                                                                      NEXUS_SIZEOF(forma_interface_grammar_text));
  }

  if (grammar->engine == NULL || logos_languages_genesis_engine_parser_get(grammar->engine) == NULL ||
      !nexus_strings_string_equals(logos_languages_genesis_engine_name_get(grammar->engine), "Fidl")) {
    diagnostics = logos_languages_genesis_compiler_diagnostics_render(grammar->compiler, FALSE);
    error       = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_INTERFACE_GRAMMAR_REJECTED, "expected the FIDL Genesis grammar: %s", diagnostics);
    nexus_memory_deallocate(diagnostics);
    forma_interface_grammar_destroy(grammar);

    return error;
  }

  *out_grammar = grammar;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

void forma_interface_grammar_destroy(FormaInterfaceGrammar *grammar) {
  NEXUS_PROGRAM_PRECONDITION(grammar != NULL, "forma_interface_grammar_destroy: NULL grammar");

  if (grammar->engine != NULL) {
    logos_languages_genesis_engine_release(grammar->engine);
  }

  logos_languages_genesis_compiler_destroy(grammar->compiler);
  nexus_memory_deallocate(grammar);
}

NexusError *forma_interface_grammar_source_parse(const FormaInterfaceGrammar *grammar, const byte *source, uint_large source_size,
                                                 LParserTree **out_tree) {
  LParserProcess *process;
  LParserStatus   status;
  NexusError     *error;

  NEXUS_PROGRAM_PRECONDITION(grammar != NULL, "forma_interface_grammar_source_parse: NULL grammar");
  NEXUS_PROGRAM_PRECONDITION(out_tree != NULL, "forma_interface_grammar_source_parse: NULL out_tree");
  NEXUS_PROGRAM_PRECONDITION(source != NULL || source_size == 0U, "forma_interface_grammar_source_parse: NULL source");

  *out_tree = NULL;
  process   = logos_language_tooling_parsing_parser_process_create(logos_languages_genesis_engine_parser_get(grammar->engine));
  error     = logos_language_tooling_parsing_parser_process_chunk_add(process, source, source_size, TRUE);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    logos_language_tooling_parsing_parser_process_destroy(process);

    return error;
  }

  do {
    status = logos_language_tooling_parsing_parser_process_parse(process, LPARSER_TOKEN_BUDGET_UNBOUNDED);
  } while (status == LPS_PROGRESS);

  *out_tree = logos_language_tooling_parsing_parser_process_tree_take(process);
  logos_language_tooling_parsing_parser_process_destroy(process);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
