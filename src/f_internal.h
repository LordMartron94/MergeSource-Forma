#pragma once

#include <nexus.h>
#include <echo.h>

#include "../forma.h"

/* Mutable ownership stays private; public descriptions borrow const views. */
typedef struct FormaRuntimeTypeDefinition {
  char                   *definition_name;
  FormaTypeDefinitionKind definition_kind;

  union {
    struct {
      FormaTypeDefinitionID alias_of;
      boolean               strict;
    } alias;

    struct {
      FormaStructFieldDefinition *ordered_fields;
      uint8                       ordered_fields_count;
    } t_struct;
  } info;
} FormaRuntimeTypeDefinition;

struct FormaRuntime {
  EchoRuntime *echo;
  EchoSystem  *log_system;
  EchoContext *log_context;

  NexusDataSlabbedList *type_definitions; /* FormaRuntimeTypeDefinition */
};
