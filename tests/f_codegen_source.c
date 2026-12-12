#include <nexus.h>

/* Compiles the annotated declarations as C, which forma_parser_declarations_register promises works. */
#include "./f_codegen_sample.h"

extern uint_large forma_codegen_source_size_get(void);

uint_large forma_codegen_source_size_get(void) {
  return NEXUS_SIZEOF(Agent);
}
