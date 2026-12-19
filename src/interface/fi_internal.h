#pragma once

#include <nexus.h>
#include <logos.h>

/* ---------------------------------------------------------------------------- */
/* GRAMMAR                                                                      */
/* ---------------------------------------------------------------------------- */

#define FORMA_INTERFACE_ERROR_LIBRARY_IDENTIFIER                 NEXUS_PROGRAM_ERROR_LIBRARY_IDENTIFIER_CREATE('F', 'I', 'D', 'L')
#define FORMA_INTERFACE_ERROR_GRAMMAR_FACILITY                   NEXUS_PROGRAM_ERROR_FACILITY_IDENTIFIER_CREATE('G', 'R', 'M', 'R')
#define FORMA_INTERFACE_GRAMMAR_ERROR_LIST(X, library, facility) X(FORMA_INTERFACE_GRAMMAR_REJECTED, 0U, 1U, library, facility)
NEXUS_ERROR_FACILITY_DEFINE(FormaInterfaceGrammarError, FORMA_INTERFACE_ERROR_LIBRARY_IDENTIFIER, FORMA_INTERFACE_ERROR_GRAMMAR_FACILITY,
                            FORMA_INTERFACE_GRAMMAR_ERROR_LIST)

/*
Summary: the compiled FIDL grammar of one Logos runtime.
Description: the grammar is the Genesis text of spec/fidl.gen, built into the library, or a file given for tests.
Ownership: owns its Genesis compiler and engine; borrows the Logos runtime until destruction.
Thread-safety: parsing is shared read access; creation and destruction need exclusive access.
*/
typedef struct FormaInterfaceGrammar FormaInterfaceGrammar;

/*
Summary: returns the grammar text built into the library, byte for byte the content of spec/fidl.gen.
Params: out_size  required out; receives the number of bytes
Returns: library-owned bytes, valid for the life of the library.
Errors: NULL out_size asserts.
Thread-safety: safe from any thread.
*/
extern const byte *forma_interface_grammar_text_get(uint_large *out_size);

/*
Summary: compiles the FIDL grammar.
Params:
  logos  borrowed; must outlive the grammar
  override_path  nullable; a Genesis file to compile instead of the built-in text, for tests and tooling
  out_grammar  receives an owned grammar on success, NULL on failure
Ownership: release with forma_interface_grammar_destroy before destroying the Logos runtime.
Errors: NULL logos or out_grammar asserts. Grammar problems, and a grammar that is not the language Fidl, return
  FORMA_INTERFACE_GRAMMAR_REJECTED with the rendered diagnostics in the message.
Thread-safety: exclusive access to the Logos runtime.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_grammar_create(LogosRuntime *logos, const char *override_path,
                                                                  FormaInterfaceGrammar **out_grammar);

/*
Summary: releases a grammar.
Ownership: every tree parsed with it must be destroyed first.
Errors: NULL grammar asserts.
*/
extern void forma_interface_grammar_destroy(FormaInterfaceGrammar *grammar);

/*
Summary: parses FIDL source into a Logos syntax tree.
Description: the whole source is one chunk and parsing runs to its end. Syntax and lexical problems are diagnostics
  of the tree, never errors: read them with the Logos tree accessors, and treat a tree as accepted only when its
  status is LPS_ACCEPTED and it has no diagnostic. Memory and work are bounded by Logos: a source that exceeds its
  internal limit is an error, and deep nesting ends in LPS_LIMIT with a diagnostic.
Params:
  grammar  borrowed
  source  the bytes; copied, so the caller may reuse them after the call; may be NULL when source_size is 0
  source_size  number of bytes
  out_tree  receives an owned tree on success, NULL on failure
Ownership: destroy the tree with logos_language_tooling_parsing_syntax_tree_destroy before the grammar.
Errors: NULL grammar or out_tree asserts. A source over the Logos limit returns LOGOS_PARSER_SOURCE_LIMIT.
Complexity: linear in the source for the grammar's productions; Logos bounds the worst case.
Thread-safety: shared read access to the grammar; trees are independent.
*/
extern NEXUS_NODISCARD NexusError *forma_interface_grammar_source_parse(const FormaInterfaceGrammar *grammar, const byte *source,
                                                                        uint_large source_size, LParserTree **out_tree);
