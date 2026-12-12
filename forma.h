#pragma once

/*
Summary: Forma defines data identities and their structural relationships.
Layer: type definitions over Nexus and Echo.
*/

#include <nexus.h>
#include <echo.h>

/* -------------------------------------------------------------------------- */
/* RUNTIME                                                                    */
/* -------------------------------------------------------------------------- */

#ifndef FORMA_ECHO_LABEL
#  define FORMA_ECHO_LABEL "Forma"
#endif

#define FORMA_ERROR_LIBRARY_IDENTIFIER                 NEXUS_PROGRAM_ERROR_LIBRARY_IDENTIFIER_CREATE('F', 'R', 'M', 'A')
#define FORMA_ERROR_TYPE_DEFINITIONS_SYSTEM_IDENTIFIER NEXUS_PROGRAM_ERROR_FACILITY_IDENTIFIER_CREATE('T', 'Y', 'P', 'S')

#define FORMA_TYPE_DEFINITIONS_ERROR_LIST(X, library, facility)                                                                                      \
  X(FORMA_TYPE_DEFINITION_DUPLICATE, 0U, 1U, library, facility)                                                                                      \
  X(FORMA_TYPE_DEFINITION_NOT_FOUND, 0U, 2U, library, facility)                                                                                      \
  X(FORMA_TYPE_DEFINITION_INVALID, 0U, 3U, library, facility)                                                                                        \
  X(FORMA_TYPE_DEFINITION_LIMIT_REACHED, 0U, 4U, library, facility)                                                                                  \
  X(FORMA_TYPE_DEFINITION_FIELD_DUPLICATE, 0U, 5U, library, facility)                                                                                \
  X(FORMA_TYPE_DEFINITION_FIELD_INVALID, 0U, 6U, library, facility)

NEXUS_ERROR_FACILITY_DEFINE(FormaTypeDefinitionsError, FORMA_ERROR_LIBRARY_IDENTIFIER, FORMA_ERROR_TYPE_DEFINITIONS_SYSTEM_IDENTIFIER,
                            FORMA_TYPE_DEFINITIONS_ERROR_LIST)

/*
Summary: FormaRuntime owns immutable registered type definitions.
Ownership: owns all registered names and field descriptions until destruction.
Thread-safety:
  Caller synchronizes registration and destruction with every access to the
  runtime and its borrowed views. Read-only queries may run concurrently.
*/
typedef struct FormaRuntime FormaRuntime;

/*
Summary: creates a Forma runtime with its built-in type definitions registered.
Params:
  echo           borrowed; retained until destruction
  parent_system  nullable; borrowed by Echo during system registration
Returns: owned runtime.
Ownership: caller releases the result with forma_runtime_destroy.
Errors:
  NULL echo or inconsistent built-in IDs assert.
  Required Echo setup or built-in registration failures panic.
Thread-safety: caller keeps echo alive until runtime destruction.
*/
extern FormaRuntime *forma_runtime_create(EchoRuntime *echo, EchoSystem *parent_system);

/*
Summary: destroys a Forma runtime and its registered definitions.
Ownership: consumes runtime and invalidates every borrowed name and field view.
Errors: NULL runtime asserts.
Thread-safety: requires exclusive access and no remaining users of borrowed views.
*/
extern void forma_runtime_destroy(FormaRuntime *runtime);

/*
Summary: identifies a registered type within its owning runtime.
Description:
  IDs are registration indexes, not numeric-category bit fields or portable
  schema identifiers. Built-in identities are listed in
  forma_runtime_builtin_type_definition_id_table.
*/
typedef uint16 FormaTypeDefinitionID;

/*
Summary: maximum registered type definitions per runtime, including built-ins.
Description:
  The uint16 count API limits the registry to 65,535 definitions, with IDs
  0..65,534. All registration functions return
  GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED at capacity, leaving the registry
  and any output definition ID unchanged.
*/
#define FORMA_TYPE_DEFINITIONS_REGISTERED_MAX UINT16_MAX_VAL

/*
Summary: names a struct field and identifies its registered type.
Description: field order is declaration order, independent of physical layout.
Ownership:
  Input names are borrowed during registration and copied by the runtime.
  Queried names are borrowed from the runtime until its destruction.
*/
typedef struct FormaStructFieldDefinition {
  const char           *name;
  FormaTypeDefinitionID type_definition_id;
} FormaStructFieldDefinition;

/*
Summary: names a struct field and its type for name-based registration.
Ownership: both strings are borrowed during registration; neither is retained.
*/
typedef struct FormaStructFieldDefinitionByName {
  const char *name;
  const char *type_definition_name;
} FormaStructFieldDefinitionByName;

/*
Summary: registers a named primitive identity without representation metadata.
Params:
  definition_name    nonempty; copied
  out_definition_id  nullable; written only on success
Ownership: runtime owns the copied name; no input pointer is retained.
Errors:
  NULL runtime or definition_name asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an empty name,
  GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE for a registered name, or
  GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED at capacity. Failure changes no state.
Thread-safety: caller synchronizes access to runtime.
Complexity:
  O(registered definitions plus compared/copied name bytes); allocates a name.
*/
extern NexusError *forma_runtime_type_definition_register_primitive(FormaRuntime *runtime, const char *definition_name,
                                                                    FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers a named alias of an existing type.
Description:
  Stores strict_alias for consumers; this layer performs no value conversions
  or compatibility checks. Aliases retain the original registered type ID.
Params:
  definition_name    nonempty; copied
  out_definition_id  nullable; written only on success
Ownership: runtime owns the copied name; no input pointer is retained.
Errors:
  NULL runtime or definition_name asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an empty name or unknown original,
  GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE for a registered name, or
  GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED at capacity. Failure changes no state.
Thread-safety: caller synchronizes access to runtime.
Complexity:
  O(registered definitions plus compared/copied name bytes); allocates a name.
*/
extern NexusError *forma_runtime_type_definition_register_alias(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinitionID original,
                                                                boolean strict_alias, FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers an alias after resolving its original type by name.
Params:
  definition_name    nonempty; copied
  original_name      nonempty; borrowed for lookup
  out_definition_id  nullable; written only on success
Ownership: runtime owns the copied name; no input pointer is retained.
Errors:
  NULL runtime, definition_name or original_name asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an empty name,
  GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND for an unknown original name,
  GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE for a registered alias name, or
  GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED at capacity. Failure changes no state.
Thread-safety: caller synchronizes access to runtime.
Complexity:
  O(registered definitions plus compared/copied name bytes); allocates a name.
*/
extern NexusError *forma_runtime_type_definition_register_alias_by_name(FormaRuntime *runtime, const char *definition_name, const char *original_name,
                                                                        boolean strict_alias, FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers a struct from ordered field descriptions.
Description:
  Accepts 1..255 fields with unique, nonempty, case-sensitive names and
  previously registered type IDs. Registration copies the entire definition
  and publishes it only after validation. The definition remains immutable.
Params:
  definition_name    nonempty; copied
  ordered_fields     borrowed array of ordered_fields_count descriptions; copied
  out_definition_id  nullable; written only on success
Ownership: runtime owns the copied type name, fields and field names.
Errors:
  NULL runtime, definition_name, ordered_fields or field names asserts.
  Zero ordered_fields_count asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an empty type name or unknown field
  type ID, GLOBAL_FORMA_TYPE_DEFINITION_DUPLICATE for a registered type name,
  GLOBAL_FORMA_TYPE_DEFINITION_FIELD_INVALID for an empty field name or unrepresentable
  description size, GLOBAL_FORMA_TYPE_DEFINITION_FIELD_DUPLICATE for repeated field
  names, or GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED at capacity.
  Failure leaves the registry and output ID unchanged.
Thread-safety: caller synchronizes access to runtime.
Complexity:
  O(registered type definitions + fields squared + compared/copied name bytes).
  Field validation is bounded by 255 fields. Allocates the type name and one
  block containing field descriptions and their names.
*/
extern NexusError *forma_runtime_type_definition_register_struct(FormaRuntime *runtime, const char *definition_name,
                                                                 const FormaStructFieldDefinition *ordered_fields, uint8 ordered_fields_count,
                                                                 FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers a struct after resolving its field types by name.
Params:
  definition_name    nonempty; copied
  ordered_fields     borrowed array of ordered_fields_count descriptions
  out_definition_id  nullable; written only on success
Ownership: runtime copies the definition; no input pointer is retained.
Errors:
  NULL runtime, definition_name, ordered_fields, field names or field type names
  asserts. Zero ordered_fields_count asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND for an unknown field type name,
  GLOBAL_FORMA_TYPE_DEFINITION_FIELD_INVALID for an empty field type name, or the
  validation/capacity errors of forma_runtime_type_definition_register_struct.
  Failure leaves the registry and output ID unchanged.
Thread-safety: caller synchronizes access to runtime.
Complexity:
  O(fields times registered definitions + fields squared + compared/copied
  name bytes). Uses bounded stack scratch; registration owns two allocations.
*/
extern NexusError *forma_runtime_type_definition_register_struct_by_names(FormaRuntime *runtime, const char *definition_name,
                                                                          const FormaStructFieldDefinitionByName *ordered_fields,
                                                                          uint8 ordered_fields_count, FormaTypeDefinitionID *out_definition_id);

typedef enum FormaTypeDefinitionKind {
  FTDK_PRIMITIVE,
  FTDK_ALIAS,
  FTDK_STRUCT,

  FTDK_COUNT
} FormaTypeDefinitionKind;

/*
Summary: describes a registered type definition through a borrowed read-only view.
Description:
  Only the info member selected by definition_kind is meaningful. Primitives
  have no info payload. Editing this copied view does not change the definition.
Ownership:
  Names and ordered_fields remain runtime-owned, read-only and valid until
  runtime destruction, including across later registrations. Do not free them.
Thread-safety: borrowed data must not be used concurrently with destruction.
*/
typedef struct FormaTypeDefinition {
  const char             *definition_name;
  FormaTypeDefinitionKind definition_kind;

  union {
    struct {
      FormaTypeDefinitionID alias_of;
      boolean               strict;
    } alias;

    struct {
      const FormaStructFieldDefinition *ordered_fields;
      uint8                             ordered_fields_count;
    } t_struct;
  } info;
} FormaTypeDefinition;

/*
Summary: retrieves a type definition by ID.
Params: out_definition  out; written only on success
Ownership: output pointers are borrowed read-only views valid until destruction.
Errors:
  NULL runtime or out_definition asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an unknown ID; output is unchanged.
Thread-safety: synchronize with registration and destruction.
Complexity: O(1); does not allocate.
*/
extern NexusError *forma_runtime_type_definition_get(FormaRuntime *runtime, FormaTypeDefinitionID definition_id, FormaTypeDefinition *out_definition);

/*
Summary: retrieves a type definition by its case-sensitive name.
Params: out_definition  out; written only on success
Ownership: output pointers are borrowed read-only views valid until destruction.
Errors:
  NULL runtime, definition_name or out_definition asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND for an unregistered name, including an
  empty name; output is unchanged.
Thread-safety: synchronize with registration and destruction.
Complexity: O(registered type definitions plus compared name bytes); does not allocate.
*/
extern NexusError *forma_runtime_type_definition_get_by_name(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinition *out_definition);

/*
Summary: returns the registered type definition count, including built-ins.
Returns: count in the range FBTD_COUNT..FORMA_TYPE_DEFINITIONS_REGISTERED_MAX.
Errors: NULL runtime asserts.
Thread-safety: synchronize with registration and destruction.
*/
extern uint16 forma_runtime_type_definition_count_get(FormaRuntime *runtime);

/*
Summary: checks whether a case-sensitive type name is registered.
Returns: TRUE for a registered name; FALSE otherwise, including an empty name.
Errors: NULL runtime or definition_name asserts.
Thread-safety: synchronize with registration and destruction.
Complexity: O(registered type definitions plus compared name bytes); does not allocate.
*/
extern boolean forma_runtime_type_definition_exists(FormaRuntime *runtime, const char *definition_name);

/* --- Forma Built-In Types --- */

typedef enum FormaBuiltinTypeDefinition {
  FBTD_UINT8,
  FBTD_UINT16,
  FBTD_UINT32,
  FBTD_UINT64,
  FBTD_UINT128,

  FBTD_INT8,
  FBTD_INT16,
  FBTD_INT32,
  FBTD_INT64,

  FBTD_REAL32,
  FBTD_REAL64,
  FBTD_REAL,

  FBTD_BOOLEAN,
  FBTD_TIMESTAMP,

  FBTD_COUNT
} FormaBuiltinTypeDefinition;

/*
Summary: maps built-in identities to their registered IDs in every runtime.
Description:
  The immutable table is valid before runtime construction. IDs identify the
  built-ins; this layer does not interpret their numeric values or storage.
Ownership: static library-owned table; do not free or modify it.
*/
extern const FormaTypeDefinitionID forma_runtime_builtin_type_definition_id_table[FBTD_COUNT];

/* -------------------------------------------------------------------------- */
/* HANDLE API                                                                 */
/* -------------------------------------------------------------------------- */

typedef struct FormaHandle FormaHandle;

extern FormaHandle *forma_handle_create(FormaRuntime *runtime);
extern void         forma_handle_destroy(FormaHandle *handle);
