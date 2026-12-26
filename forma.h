#pragma once

/*
Summary: Forma defines data identities, their structural relationships, and the documents that hold them.
Description:
  A FormaRuntime owns type definitions. A FormaHandle holds records of those
  types in one self-describing buffer that is its own file format: records are
  edited where they lie, can be memory-mapped, and are committed atomically.
Layer: above Nexus and Echo.
See: DESIGN.md, adr/0001-documents-are-their-file-format, adr/0002-type-system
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
#define FORMA_ERROR_HANDLE_SYSTEM_IDENTIFIER           NEXUS_PROGRAM_ERROR_FACILITY_IDENTIFIER_CREATE('H', 'N', 'D', 'L')
#define FORMA_ERROR_SOURCE_SYSTEM_IDENTIFIER           NEXUS_PROGRAM_ERROR_FACILITY_IDENTIFIER_CREATE('S', 'R', 'C', 'E')

#define FORMA_TYPE_DEFINITIONS_ERROR_LIST(X, library, facility)                                                                                      \
  X(FORMA_TYPE_DEFINITION_DUPLICATE, 0U, 1U, library, facility)                                                                                      \
  X(FORMA_TYPE_DEFINITION_NOT_FOUND, 0U, 2U, library, facility)                                                                                      \
  X(FORMA_TYPE_DEFINITION_INVALID, 0U, 3U, library, facility)                                                                                        \
  X(FORMA_TYPE_DEFINITION_LIMIT_REACHED, 0U, 4U, library, facility)                                                                                  \
  X(FORMA_TYPE_DEFINITION_FIELD_DUPLICATE, 0U, 5U, library, facility)                                                                                \
  X(FORMA_TYPE_DEFINITION_FIELD_INVALID, 0U, 6U, library, facility)                                                                                  \
  X(FORMA_TYPE_DEFINITION_INCOMPLETE, 0U, 7U, library, facility)

NEXUS_ERROR_FACILITY_DEFINE(FormaTypeDefinitionsError, FORMA_ERROR_LIBRARY_IDENTIFIER, FORMA_ERROR_TYPE_DEFINITIONS_SYSTEM_IDENTIFIER,
                            FORMA_TYPE_DEFINITIONS_ERROR_LIST)

#define FORMA_HANDLE_ERROR_LIST(X, library, facility)                                                                                                \
  X(FORMA_HANDLE_READ_ONLY, 0U, 1U, library, facility)                                                                                               \
  X(FORMA_HANDLE_CORRUPT, 0U, 2U, library, facility)                                                                                                 \
  X(FORMA_HANDLE_UNSUPPORTED_VERSION, 0U, 3U, library, facility)                                                                                     \
  X(FORMA_HANDLE_LOCKED, 0U, 4U, library, facility)                                                                                                  \
  X(FORMA_HANDLE_DATA_LOSS, 0U, 5U, library, facility)                                                                                               \
  X(FORMA_HANDLE_NO_PATH, 0U, 6U, library, facility)                                                                                                 \
  X(FORMA_HANDLE_CAPACITY, 0U, 7U, library, facility)                                                                                                \
  X(FORMA_HANDLE_RECORD_NOT_FOUND, 0U, 8U, library, facility)

NEXUS_ERROR_FACILITY_DEFINE(FormaHandleError, FORMA_ERROR_LIBRARY_IDENTIFIER, FORMA_ERROR_HANDLE_SYSTEM_IDENTIFIER, FORMA_HANDLE_ERROR_LIST)

#define FORMA_SOURCE_ERROR_LIST(X, library, facility)                                                                                                \
  X(FORMA_SOURCE_SYNTAX, 0U, 1U, library, facility)                                                                                                  \
  X(FORMA_SOURCE_UNKNOWN_NAME, 0U, 2U, library, facility)                                                                                            \
  X(FORMA_SOURCE_VALUE_OUT_OF_RANGE, 0U, 3U, library, facility)                                                                                      \
  X(FORMA_SOURCE_UNSUPPORTED, 0U, 4U, library, facility)

NEXUS_ERROR_FACILITY_DEFINE(FormaSourceError, FORMA_ERROR_LIBRARY_IDENTIFIER, FORMA_ERROR_SOURCE_SYSTEM_IDENTIFIER, FORMA_SOURCE_ERROR_LIST)

/*
Summary: FormaRuntime owns immutable registered type definitions.
Ownership: owns all registered names and descriptions until destruction.
Thread-safety:
  Caller synchronizes registration and destruction with every access to the
  runtime, its borrowed views and the handles using it. Read-only queries may
  run concurrently.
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

/* Summary: record-index width in bytes, for bindings to check their compiled ABI before use. */
extern uint32 forma_record_index_size_get(void);

/*
Summary: destroys a Forma runtime and its registered definitions.
Ownership: consumes runtime and invalidates every borrowed name and view.
Errors: NULL runtime asserts.
Thread-safety: requires exclusive access; destroy its handles first.
*/
extern void forma_runtime_destroy(FormaRuntime *runtime);

/*
Summary: identifies a registered type within its owning runtime.
Description:
  IDs are registration indexes, not portable identifiers: documents refer to
  types by name. Built-in identities are listed in
  forma_runtime_builtin_type_definition_id_table.
*/
typedef uint16 FormaTypeDefinitionID;

/*
Summary: maximum registered type definitions per runtime, including built-ins.
Description:
  All registration functions return GLOBAL_FORMA_TYPE_DEFINITION_LIMIT_REACHED
  at capacity, leaving the registry and any output definition ID unchanged.
*/
#define FORMA_TYPE_DEFINITIONS_REGISTERED_MAX UINT16_MAX_VAL

/* Summary: largest size in bytes of one value of any type. */
#define FORMA_TYPE_DEFINITION_SIZE_MAX 0x100000U

/* Summary: longest name, in bytes, of a type, field or enum value. */
#define FORMA_NAME_LENGTH_MAX 200U

typedef enum FormaTypeDefinitionKind {
  FTDK_PRIMITIVE,
  FTDK_ALIAS,
  FTDK_STRUCT,
  FTDK_ENUM,
  FTDK_UNION,
  FTDK_ARRAY,
  FTDK_LIST,
  FTDK_REFERENCE,
  FTDK_OPAQUE,

  FTDK_COUNT
} FormaTypeDefinitionKind;

/*
Summary: how a value of a type is physically stored, after aliases are followed.
*/
typedef enum FormaRepresentation {
  FFR_UINT8,
  FFR_UINT16,
  FFR_UINT32,
  FFR_UINT64,
  FFR_INT8,
  FFR_INT16,
  FFR_INT32,
  FFR_INT64,
  FFR_REAL32,
  FFR_REAL64,
  FFR_TEXT,
  FFR_ENUM,
  FFR_STRUCT,
  FFR_UNION,
  FFR_ARRAY,
  FFR_LIST,
  FFR_REFERENCE,
  FFR_OPAQUE,

  FFR_COUNT
} FormaRepresentation;

/*
Summary: a record's number, and counts of records.
Description:
  32 bits unless built with FORMA_INDEX_64, which the library and everything
  that includes this header must agree on. A file records which width wrote it;
  either build opens the other's and converts its links on first use.
*/
#ifdef FORMA_INDEX_64
typedef uint64 FormaRecordIndex;
#else
typedef uint32 FormaRecordIndex;
#endif

/*
Summary: a stored text value; zero-initialized means empty.
Description:
  read with forma_string_get and write with forma_string_set. Twelve bytes,
  aligned to four.
*/
#pragma pack(push, 4)
typedef struct FormaText {
  uint64 _block;
  uint32 length; /* bytes, without the terminating NUL */
} FormaText;

/*
Summary: a stored growable array; zero-initialized means empty.
Description: read and change it through forma_list_*. Twelve bytes, aligned to four.
*/
typedef struct FormaList {
  uint64 _block;
  uint32 count;
} FormaList;
#pragma pack(pop)

/* Summary: a stored link to a record of one struct type; zero is the null link. */
typedef FormaRecordIndex FormaReference;

#define FORMA_REFERENCE_NULL 0U

/* Summary: the link to the record at index. */
static NEXUS_MAYBE_UNUSED FormaReference forma_reference_make(FormaRecordIndex index) {
  return index + 1U;
}

/* Summary: the record index a non-null link refers to. */
static NEXUS_MAYBE_UNUSED FormaRecordIndex forma_reference_index_get(FormaReference reference) {
  return reference - 1U;
}

/*
Summary: optional facts about a struct field.
Description:
  default_value is written in Forma's text syntax ("1.5", "true", "GREEN",
  "\"name\"", "(1, 2, 3)") and applies to new records and to records read from
  a document that predates the field. It is supported for numbers, booleans,
  enums, text and fixed arrays of numbers, whose list may also be written
  "[1, 2, 3]" where no C preprocessor has to accept it. minimum and maximum are enforced
  when reading the text format; direct writes are not checked.
Ownership: strings are borrowed during registration and copied.
*/
typedef struct FormaFieldMetadata {
  const char *default_value; /* nullable */
  const char *unit;          /* nullable */
  const char *comment;       /* nullable */

  real64  minimum;
  real64  maximum;
  boolean has_minimum;
  boolean has_maximum;
} FormaFieldMetadata;

/*
Summary: names a struct field or union variant and identifies its type.
Description: order is declaration order, which is also storage order.
Ownership:
  Input names and metadata are borrowed during registration and copied.
  Queried ones are borrowed from the runtime until its destruction.
*/
typedef struct FormaStructFieldDefinition {
  const char               *name;
  FormaTypeDefinitionID     type_definition_id;
  const FormaFieldMetadata *metadata; /* nullable */
} FormaStructFieldDefinition;

/*
Summary: names a struct field and its type for name-based registration.
Ownership: strings and metadata are borrowed during registration.
*/
typedef struct FormaStructFieldDefinitionByName {
  const char               *name;
  const char               *type_definition_name;
  const FormaFieldMetadata *metadata; /* nullable */
} FormaStructFieldDefinitionByName;

/* Summary: one named value of an enum. */
typedef struct FormaEnumValueDefinition {
  const char *name;
  int32       value;
} FormaEnumValueDefinition;

/*
Summary: converts an opaque value to a number, for schema changes.
Params: value  borrowed bytes of the type's size
*/
typedef real64 FormaOpaqueToNumberFunction(const void *value, void *user_data);

/* Summary: stores a number into an opaque value. */
typedef void FormaOpaqueFromNumberFunction(void *out_value, real64 number, void *user_data);

/*
Summary: writes an opaque value in Forma's text format, as one quoted-string body.
Returns: an error from the builder, or success.
*/
typedef NexusError *FormaOpaqueToTextFunction(const void *value, NexusStringBuilder *out, void *user_data);

/* Summary: reads back what the matching FormaOpaqueToTextFunction wrote. FALSE rejects the text. */
typedef boolean FormaOpaqueFromTextFunction(const char *text, void *out_value, void *user_data);

/* Summary: checks a value loaded from an untrusted document. FALSE rejects the document. */
typedef boolean FormaOpaqueValidateFunction(const void *value, void *user_data);

/* Summary: reverses the byte order of a value's parts, in place. */
typedef void FormaOpaqueByteSwapFunction(void *value, void *user_data);

/*
Summary: describes a client type whose contents Forma stores but does not understand.
Description:
  An opaque value is plain bytes: it must hold no pointers, references, text
  or lists. byte_swap may be NULL only when the bytes mean the same on every
  byte order (an identifier or a byte string); otherwise it keeps documents
  portable. The other functions are optional: without them the value is stored
  and copied, shown as hexadecimal in the text format, and never converted.
Ownership: name is copied; functions and user_data are retained.
*/
typedef struct FormaOpaqueDescriptor {
  const char *name;
  uint32      size;      /* 1..FORMA_TYPE_DEFINITION_SIZE_MAX, a multiple of alignment */
  uint32      alignment; /* 1, 2, 4 or 8 */

  FormaOpaqueToNumberFunction   *to_number;
  FormaOpaqueFromNumberFunction *from_number;
  FormaOpaqueToTextFunction     *to_text;
  FormaOpaqueFromTextFunction   *from_text;
  FormaOpaqueValidateFunction   *validate;
  FormaOpaqueByteSwapFunction   *byte_swap;

  void *user_data;
} FormaOpaqueDescriptor;

/*
Summary: registers a client type stored as opaque bytes.
Params: out_definition_id  nullable; written only on success
Errors:
  NULL runtime, descriptor or name asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an empty name or a size or
  alignment outside the descriptor's limits, DUPLICATE for a registered name,
  or LIMIT_REACHED. Failure changes no state.
*/
extern NexusError *forma_runtime_type_definition_register_opaque(FormaRuntime *runtime, const FormaOpaqueDescriptor *descriptor,
                                                                 FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers a named alias of an existing type.
Description:
  An alias is stored like its original. strict_alias marks a distinct identity:
  a schema change never converts silently between a strict alias and another
  type.
Params:
  definition_name    nonempty; copied
  out_definition_id  nullable; written only on success
Errors:
  NULL runtime or definition_name asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an empty name or unknown
  original, DUPLICATE for a registered name, INCOMPLETE for a declared but
  undefined original, or LIMIT_REACHED. Failure changes no state.
Thread-safety: caller synchronizes access to runtime.
Complexity: O(1) expected plus name bytes; allocates a name.
*/
extern NexusError *forma_runtime_type_definition_register_alias(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinitionID original,
                                                                boolean strict_alias, FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers an alias after resolving its original type by name.
Errors: as forma_runtime_type_definition_register_alias, and
  GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND for an unknown original name.
*/
extern NexusError *forma_runtime_type_definition_register_alias_by_name(FormaRuntime *runtime, const char *definition_name, const char *original_name,
                                                                        boolean strict_alias, FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers a struct name before its fields are known.
Description:
  A declared struct may be the target of a reference or list type, which is how
  recursive structures are written. It gains its fields from a later
  forma_runtime_type_definition_register_struct of the same name. Declaring a
  registered struct again returns its ID.
Errors:
  NULL runtime or definition_name asserts. Returns INVALID for an empty name,
  DUPLICATE when the name belongs to a type that is not a struct, or
  LIMIT_REACHED.
*/
extern NexusError *forma_runtime_type_definition_declare_struct(FormaRuntime *runtime, const char *definition_name,
                                                                FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers a struct from ordered field descriptions.
Description:
  Accepts 1..65535 fields with unique, nonempty, case-sensitive names. Each
  field is aligned to its type's alignment in declaration order and the size is
  rounded up to the largest alignment, as a C compiler lays out the same
  members on common 64-bit ABIs. The definition is immutable once published.
Params:
  definition_name    nonempty; copied
  ordered_fields     borrowed array of ordered_fields_count descriptions; copied
  out_definition_id  nullable; written only on success
Ownership: runtime owns copies of the name, fields, field names and metadata.
Errors:
  NULL runtime, definition_name, ordered_fields or field names asserts.
  Zero ordered_fields_count asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an empty type name, an
  unknown field type or a size above FORMA_TYPE_DEFINITION_SIZE_MAX,
  INCOMPLETE for a field holding a declared but undefined struct by value,
  DUPLICATE for a defined type name, FIELD_INVALID for an empty field name or
  a default value the field's type cannot take, FIELD_DUPLICATE for repeated
  field names, or LIMIT_REACHED. Failure leaves the registry unchanged.
Thread-safety: caller synchronizes access to runtime.
Complexity: O(fields squared plus name bytes); allocates.
*/
extern NexusError *forma_runtime_type_definition_register_struct(FormaRuntime *runtime, const char *definition_name,
                                                                 const FormaStructFieldDefinition *ordered_fields, uint16 ordered_fields_count,
                                                                 FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers a struct after resolving its field types by name.
Errors: as forma_runtime_type_definition_register_struct; an unknown field
  type name returns GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND.
Complexity: O(fields squared plus name bytes); allocates.
*/
extern NexusError *forma_runtime_type_definition_register_struct_by_names(FormaRuntime *runtime, const char *definition_name,
                                                                          const FormaStructFieldDefinitionByName *ordered_fields,
                                                                          uint16 ordered_fields_count, FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers an enum stored as a 32-bit integer.
Description: a new value is zero when zero is declared, else the first value.
Errors:
  NULL runtime, definition_name, values or value names, or a zero count,
  asserts. Returns INVALID for an empty name or a repeated value,
  FIELD_INVALID for an empty value name, FIELD_DUPLICATE for a repeated value
  name, DUPLICATE for a registered type name, or LIMIT_REACHED.
*/
extern NexusError *forma_runtime_type_definition_register_enum(FormaRuntime *runtime, const char *definition_name,
                                                               const FormaEnumValueDefinition *values, uint16 values_count,
                                                               FormaTypeDefinitionID *out_definition_id);

/*
Summary: registers a tagged union: a 32-bit variant index followed by the variants' shared storage.
Params: variants  borrowed; each a name and type, metadata ignored
Errors: as forma_runtime_type_definition_register_struct.
*/
extern NexusError *forma_runtime_type_definition_register_union(FormaRuntime *runtime, const char *definition_name,
                                                                const FormaStructFieldDefinition *variants, uint16 variants_count,
                                                                FormaTypeDefinitionID *out_definition_id);

/*
Summary: returns the fixed array type of count elements, registering it once.
Description: its name is the element's followed by the count, as in "real32[3]".
Errors:
  NULL runtime or out_definition_id, or a zero count, asserts. Returns INVALID
  for an unknown element or an oversized array, INCOMPLETE for an undefined
  element, or LIMIT_REACHED.
*/
extern NexusError *forma_runtime_type_definition_register_array(FormaRuntime *runtime, FormaTypeDefinitionID element, uint32 count,
                                                                FormaTypeDefinitionID *out_definition_id);

/*
Summary: returns the growable array type of an element type, registering it once.
Description: its name is "list<Element>". The element may be a declared struct.
Errors:
  NULL runtime or out_definition_id asserts. Returns INVALID for an unknown
  element or LIMIT_REACHED.
*/
extern NexusError *forma_runtime_type_definition_register_list(FormaRuntime *runtime, FormaTypeDefinitionID element,
                                                               FormaTypeDefinitionID *out_definition_id);

/*
Summary: returns the link type to records of a struct type, registering it once.
Description: its name is "ref<Target>". The target may be a declared struct.
Errors:
  NULL runtime or out_definition_id asserts. Returns INVALID for an unknown
  target or one that is not a struct, or LIMIT_REACHED.
*/
extern NexusError *forma_runtime_type_definition_register_reference(FormaRuntime *runtime, FormaTypeDefinitionID target,
                                                                    FormaTypeDefinitionID *out_definition_id);

/*
Summary: the layout of every type in memory, by which any language puts its own types over records.
Description:
  The type system alone decides layouts. Files, source text, journals and generated code follow it and
  add nothing to it: a file stating another size for a type is refused. A program in another language reads
  a type's definition and reaches each value at the stated offsets.

  Values are in the machine's byte order; a file written in the other order is turned on opening.

    type                          size                        alignment
    uint8 ... int64               as named                    its size
    real32, real64                4, 8                        its size
    real                          real64 or real32, as built  its size
    boolean                       1, zero or one              1
    timestamp                     8, unsigned                 8
    uint128                       16: lo then hi, as uint64   8
    enum                          4, signed                   4
    text                          12: FormaText               4
    list<T>                       12: FormaList               4
    ref<T>                        4 or 8: FormaReference      its size
    T[count]                      count values of T, adjoined that of T
    opaque                        as declared                 as declared
    alias                         as the original             as the original

  struct  Fields in declared order, each at the next multiple of its alignment. The alignment is the largest
          among them (1 with none) and the size is rounded up to it. info.t_struct.offsets holds the offsets.
  union   A uint32 at offset 0 numbers the variant, from zero in declared order. Every variant starts at 4
          rounded up to the union's alignment, which is the largest among them and at least 4. The size is
          that start plus the largest variant, rounded up to the alignment.
  record  The records of a type lie one after another, its size apart.
  link    A record's index plus one; zero is the null link.

  The bytes of a text and the elements of a list lie elsewhere in the document: forma_string_get and
  forma_list_get reach them, and _block means nothing to anyone else.
*/

/*
Summary: describes a registered type definition through a borrowed read-only view.
Description:
  Only the info member selected by definition_kind is meaningful; primitives
  and opaque types have none. size is zero for a declared, undefined struct.
Ownership:
  Names and arrays remain runtime-owned, read-only and valid until runtime
  destruction, including across later registrations. Do not free them.
Thread-safety: borrowed data must not be used concurrently with destruction.
*/
typedef struct FormaTypeDefinition {
  const char             *definition_name;
  FormaTypeDefinitionKind definition_kind;

  FormaRepresentation representation;
  uint32              size;
  uint32              alignment;

  union {
    struct {
      FormaTypeDefinitionID alias_of;
      boolean               strict;
    } alias;

    struct {
      const FormaStructFieldDefinition *ordered_fields;
      const uint32                     *offsets;
      uint16                            ordered_fields_count;
    } t_struct; /* structs and unions; a union's offsets are all the payload offset */

    struct {
      const FormaEnumValueDefinition *values;
      uint16                          values_count;
    } t_enum;

    struct {
      FormaTypeDefinitionID element;
      uint32                count;
    } array;

    struct {
      FormaTypeDefinitionID element;
    } list;

    struct {
      FormaTypeDefinitionID target;
    } reference;
  } info;
} FormaTypeDefinition;

/*
Summary: retrieves a type definition by ID.
Params: out_definition  out; written only on success
Errors:
  NULL runtime or out_definition asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an unknown ID.
Complexity: O(1); does not allocate.
*/
extern NexusError *forma_runtime_type_definition_get(FormaRuntime *runtime, FormaTypeDefinitionID definition_id, FormaTypeDefinition *out_definition);

/*
Summary: retrieves a type definition by its case-sensitive name.
Params: out_definition  out; written only on success
Errors:
  NULL runtime, definition_name or out_definition asserts.
  Returns GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND for an unregistered name.
Complexity: O(1) expected plus name bytes; does not allocate.
*/
extern NexusError *forma_runtime_type_definition_get_by_name(FormaRuntime *runtime, const char *definition_name, FormaTypeDefinition *out_definition);

/*
Summary: finds a type's ID by name.
Returns: TRUE and writes out_definition_id when the name is registered.
Errors: NULL arguments assert.
Complexity: O(1) expected plus name bytes.
*/
extern boolean forma_runtime_type_definition_id_find(const FormaRuntime *runtime, const char *definition_name,
                                                     FormaTypeDefinitionID *out_definition_id);

/*
Summary: returns the registered type definition count, including built-ins.
Errors: NULL runtime asserts.
*/
extern uint16 forma_runtime_type_definition_count_get(FormaRuntime *runtime);

/*
Summary: checks whether a case-sensitive type name is registered.
Errors: NULL runtime or definition_name asserts.
Complexity: O(1) expected plus name bytes.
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
  FBTD_TEXT,

  FBTD_COUNT
} FormaBuiltinTypeDefinition;

/*
Summary: maps built-in identities to their registered IDs in every runtime.
Description:
  uint128 is a struct of lo and hi; boolean and timestamp are strict aliases of
  uint8 and uint64; real is an alias of real32 or real64, whichever Nexus's
  f_real is, so a document written with one converts when read with the other.
Ownership: static library-owned table; do not free or modify it.
*/
extern const FormaTypeDefinitionID forma_runtime_builtin_type_definition_id_table[FBTD_COUNT];

/* -------------------------------------------------------------------------- */
/* HANDLE                                                                     */
/* -------------------------------------------------------------------------- */

/*
Summary: a document: records of registered struct types, their text and lists, and one root.
Description:
  There is one table per struct type. Record addresses stay fixed for the life
  of the handle: adding records never moves existing ones.
Thread-safety:
  Concurrent readers are safe, the first use of an older table included. A
  writer needs exclusive access.
*/
typedef struct FormaHandle FormaHandle;

typedef enum FormaOpenMode {
  FOM_READ,   /* the file must exist; changes cannot be committed */
  FOM_WRITE,  /* the file must exist */
  FOM_CREATE, /* open for writing, starting empty when there is no file */

  FOM_COUNT
} FormaOpenMode;

typedef enum FormaVerificationLevel {
  FVL_STRUCTURE, /* the header, types and table layout; values are bounds-checked as they are used */
  FVL_FULL,      /* every value and the allocator's bookkeeping; for documents from others */

  FVL_COUNT
} FormaVerificationLevel;

/*
Summary: how to open a document. Zero-initialized means read with the structure check.
*/
typedef struct FormaOpenDescriptor {
  FormaOpenMode          mode;
  FormaVerificationLevel verification;
  boolean                allow_data_loss; /* commit even when the registered types hold less than the file does */
} FormaOpenDescriptor;

/*
Summary: creates an empty in-memory document.
Returns: the owned handle. It has no file; forma_handle_save_as writes a copy.
Ownership: borrows runtime, which must outlive the handle.
Errors: NULL runtime asserts.
*/
extern FormaHandle *forma_handle_create(FormaRuntime *runtime);

/*
Summary: releases a handle without committing.
Ownership: consumes handle and invalidates every pointer obtained from it.
Errors: NULL handle asserts.
*/
extern void forma_handle_destroy(FormaHandle *handle);

/*
Summary: opens a document file.
Description:
  The file is mapped, not read, so opening costs the same for any size. A
  writer takes an exclusive lock and readers a shared one until the handle is
  destroyed. An interrupted commit is finished or discarded first. Stored types
  are matched to registered ones by name: unregistered names are registered
  from the document. A table whose definition changed is converted in memory
  the first time it is used, matching fields by name, converting numbers and
  filling new fields with their defaults; other tables are not touched. A
  commit writes converted tables in their new types and leaves the rest.
Params:
  descriptor  nullable; NULL means read with the structure check
  out_handle  out; NULL on failure
Ownership: borrows runtime, which must outlive the handle.
Errors:
  NULL runtime, path or out_handle asserts. Returns OS errors, or
  GLOBAL_FORMA_HANDLE_LOCKED, CORRUPT or UNSUPPORTED_VERSION.
Complexity:
  O(types and segments), or O(document) with full verification. Converting a
  table costs O(its records) when it is first used.
*/
extern NexusError *forma_handle_open(FormaRuntime *runtime, const char *path, const FormaOpenDescriptor *descriptor, FormaHandle **out_handle);

/*
Summary: opens a document held in memory, such as one received from elsewhere.
Description:
  The bytes are copied. descriptor->mode is ignored; the handle has no file.
  Pass FVL_FULL for bytes from someone else.
Errors: as forma_handle_open.
*/
extern NexusError *forma_handle_open_image(FormaRuntime *runtime, const byte *image, uint_large image_size, const FormaOpenDescriptor *descriptor,
                                           FormaHandle **out_handle);

/*
Summary: makes every change since the last commit durable, all or nothing.
Description:
  Changed pages are journaled, then written in place, so a crash at any point
  leaves either the previous commit or this one. A new file, or one whose types
  changed, is written whole beside the old and renamed over it. Pointers stay
  valid, but one obtained for editing before the commit must be obtained again
  before writing through it.
Errors:
  NULL handle asserts. Returns OS errors, or GLOBAL_FORMA_HANDLE_READ_ONLY,
  NO_PATH, LOCKED, or DATA_LOSS when conversion dropped data and the handle was
  not opened with allow_data_loss. After an OS error the file holds the previous
  commit or this one.
*/
extern NexusError *forma_handle_commit(FormaHandle *handle);

/*
Summary: writes a copy of the document to another file, replacing it atomically.
Description:
  Unused space left by removed records and replaced text is dropped. A document
  that holds none is written as it is, without first building a second copy;
  tables of older types that are written that way keep their types.
Errors: NULL arguments assert. Returns OS errors or GLOBAL_FORMA_HANDLE_LOCKED.
*/
extern NexusError *forma_handle_save_as(FormaHandle *handle, const char *path);

/*
Summary: returns how many bytes forma_handle_image_write needs.
Errors: NULL handle asserts.
*/
extern uint_large forma_handle_image_size_get(FormaHandle *handle);

/*
Summary: writes the document in its file format into a caller buffer.
Params: buffer  out; at least forma_handle_image_size_get bytes
Errors: NULL arguments assert.
*/
extern void forma_handle_image_write(FormaHandle *handle, byte *buffer);

/* Summary: TRUE when a conversion so far dropped data; tables not yet used have not been converted. */
extern boolean forma_handle_data_loss_get(const FormaHandle *handle);

/*
Summary: names the record a reader starts from.
Errors:
  NULL handle asserts. Returns GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND when there
  is no such live record, or READ_ONLY.
*/
extern NexusError *forma_handle_root_set(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index);

/*
Summary: reads the root record's type and index.
Returns: FALSE when no live root is set.
*/
extern boolean forma_handle_root_get(const FormaHandle *handle, FormaTypeDefinitionID *out_type, FormaRecordIndex *out_index);

/* -------------------------------------------------------------------------- */
/* TABLE                                                                      */
/* -------------------------------------------------------------------------- */

/*
Summary: adds one record holding its fields' defaults.
Params: out_index  out; the new record's index
Errors:
  NULL handle or out_index asserts. Returns GLOBAL_FORMA_HANDLE_READ_ONLY,
  CAPACITY, or GLOBAL_FORMA_TYPE_DEFINITION_INVALID or INCOMPLETE when type is
  not a defined struct.
Complexity: O(record size) amortized.
*/
extern NexusError *forma_table_record_append(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex *out_index);

/*
Summary: adds records copied from an array of structs laid out like the type.
Description:
  The records take consecutive new indices. Text and list members must be zero:
  fill them afterwards through the records.
Params: records  borrowed array of count values of the type's size
Errors:
  As forma_table_record_append, and asserts on NULL records or a non-zero text
  or list member.
Complexity: O(count times record size).
*/
extern NexusError *forma_table_records_append(FormaHandle *handle, FormaTypeDefinitionID type, const void *records, FormaRecordIndex count,
                                              FormaRecordIndex *out_first_index);

/*
Summary: copies consecutive records out into an array of structs.
Params: out_records  out; room for count values of the type's size
Errors:
  NULL handle or out_records asserts. Returns
  GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND when the range passes the table's end.
  Removed slots are copied as they are; check them with forma_table_record_is_live.
*/
extern NexusError *forma_table_records_copy(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex first_index,
                                            FormaRecordIndex count, void *out_records);

/*
Summary: removes a record and releases its text and lists.
Description:
  Its index may be reused by a later append, so clear references to it.
Errors:
  NULL handle asserts. Returns GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND or READ_ONLY.
*/
extern NexusError *forma_table_record_remove(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index);

/*
Summary: borrows a record for reading.
Returns: the record, or NULL when there is no such live record.
Ownership: borrowed until the record is removed or the handle destroyed.
*/
extern const void *forma_table_record_get(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index);

/*
Summary: borrows a record for writing and marks it changed.
Returns: the record, or NULL when there is no such live record or the handle
  cannot be written.
Ownership:
  Write through it only until the next commit; obtain it again afterwards.
*/
extern void *forma_table_record_edit(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index);

/* Summary: TRUE when index names a live record of the type. */
extern boolean forma_table_record_is_live(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index);

/* Summary: one past the highest index ever used in the type's table. */
extern FormaRecordIndex forma_table_slot_count_get(const FormaHandle *handle, FormaTypeDefinitionID type);

/* Summary: the number of live records of the type. */
extern FormaRecordIndex forma_table_record_count_get(const FormaHandle *handle, FormaTypeDefinitionID type);

/*
Summary: borrows the longest contiguous run of slots starting at first_index.
Description:
  Iterating runs reads a table as plain arrays. A run may include removed
  slots; a table that never removes has none.
Params: out_records  out; NULL with a zero count past the end
Returns: the number of slots in the run.
*/
extern FormaRecordIndex forma_table_span_get(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex first_index,
                                             const void **out_records);

/*
Summary: borrows a contiguous run for writing and marks all of it changed.
Returns: as forma_table_span_get; zero when the handle cannot be written.
*/
extern FormaRecordIndex forma_table_span_edit(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex first_index, void **out_records);

/*
Summary: a value snapshot of a table for constant-time access without calls.
Description:
  Stays usable while records are added; records added after the snapshot are
  past its count.
*/
typedef struct FormaTableView {
  byte *const *_segments;

  uint32           _shift;
  uint32           stride;
  FormaRecordIndex count; /* slots */
} FormaTableView;

/*
Summary: snapshots a table. An unused table has a zero count.
Errors: NULL handle asserts.
*/
extern FormaTableView forma_table_view_get(const FormaHandle *handle, FormaTypeDefinitionID type);

/* Summary: the address of slot index in a view; index must be below its count. */
static NEXUS_MAYBE_UNUSED const void *forma_table_view_record_get(FormaTableView view, FormaRecordIndex index) {
#ifdef FORMA_INDEX_64
  uint32 segment = 63U - nexus_bits_uint64_leading_zeros((index >> view._shift) + 1U);
#else
  uint32 segment = 31U - nexus_bits_uint32_leading_zeros((index >> view._shift) + 1U);
#endif

  return view._segments[segment] + ((uint_large)(index - ((((FormaRecordIndex)1U << segment) - 1U) << view._shift)) * view.stride);
}

/* -------------------------------------------------------------------------- */
/* STRING, LIST AND UNION VALUES                                              */
/* -------------------------------------------------------------------------- */

/*
Summary: reads a text value.
Returns:
  A NUL-terminated string; "" when empty; NULL when the value does not name a
  valid block, which full verification rules out.
Ownership: borrowed until the value is set again or its record removed.
Errors: NULL handle asserts.
*/
extern const char *forma_string_get(const FormaHandle *handle, FormaText value);

/*
Summary: stores a copy of text in a value that lives in this document.
Params:
  value  in/out; a member of a record or list element borrowed for writing
  text   borrowed, NUL-terminated; may point into the document
Errors:
  NULL arguments assert. Returns GLOBAL_FORMA_HANDLE_READ_ONLY or CAPACITY;
  the value is then unchanged.
Complexity: O(length).
*/
extern NexusError *forma_string_set(FormaHandle *handle, FormaText *value, const char *text);

/*
Summary: borrows a list's elements for reading.
Returns: the first element, or NULL when the list is empty or invalid.
Ownership: borrowed until the list changes length or its record is removed.
Errors: NULL handle asserts; type must be a list type.
*/
extern const void *forma_list_get(const FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList list);

/*
Summary: borrows a list's elements for writing and marks them changed.
Returns: as forma_list_get, and NULL when the handle cannot be written.
*/
extern void *forma_list_edit(FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList list);

/*
Summary: changes a list's length, keeping the elements that remain.
Description:
  New elements hold their type's defaults: zero (empty text and lists, null
  links) unless the type states otherwise. Elements cut off release their text
  and lists. Growth is geometric, so repeated appends are amortized constant
  time, and may move the elements.
Params: list  in/out; a member of a record borrowed for writing
Errors:
  NULL arguments assert; list_type must be a list type. Returns
  GLOBAL_FORMA_HANDLE_READ_ONLY or CAPACITY, or
  GLOBAL_FORMA_TYPE_DEFINITION_INCOMPLETE for elements of a struct with no
  fields yet; the list is then unchanged.
*/
extern NexusError *forma_list_resize(FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList *list, uint32 count);

/*
Summary: replaces a list's elements with copies of count elements.
Description:
  forma_list_resize to count, then the bytes of the elements are copied over,
  so elements is laid out as the list's element type. Only elements that hold
  no text or list by value can be copied so; fill the others one by one after
  forma_list_resize.
Params:
  list      in/out; a member of a record borrowed for writing
  elements  borrowed; may be NULL for a count of 0; must not overlap the list's
            own elements
Ownership: the list holds copies; elements is not retained.
Errors:
  A NULL handle or list, NULL elements with a count above 0, elements that
  overlap the list's own, a list_type that is not a list type and an element
  type that holds text or a list assert. Returns as forma_list_resize; the list
  is then unchanged.
Complexity: O(count).
*/
extern NexusError *forma_list_set(FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList *list, const void *elements, uint32 count);

/*
Summary: adds an element holding its type's defaults and borrows it for writing.
Params: out_element  out
Errors: as forma_list_resize.
*/
extern NexusError *forma_list_append(FormaHandle *handle, FormaTypeDefinitionID list_type, FormaList *list, void **out_element);

/*
Summary: switches a tagged union to another variant, releasing the old one and zeroing its storage.
Params: value  in/out; a union member of a record borrowed for writing
Errors:
  NULL arguments, a non-union type or a variant out of range assert. Returns
  GLOBAL_FORMA_HANDLE_READ_ONLY.
*/
extern NexusError *forma_union_select(FormaHandle *handle, FormaTypeDefinitionID union_type, void *value, uint32 variant);

/* -------------------------------------------------------------------------- */
/* FIELD                                                                      */
/* -------------------------------------------------------------------------- */

/*
Summary: a resolved location inside a struct: find it once, then read and write by offset.
*/
typedef struct FormaField {
  uint32                offset;
  FormaTypeDefinitionID type_definition_id;
  uint16                representation; /* a FormaRepresentation */
} FormaField;

/*
Summary: resolves a field, or a dotted path through nested structs, to its location.
Params:
  path       for example "position.x"
  out_field  out; written only on success
Errors:
  NULL arguments assert. Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID when
  type is not a struct and NOT_FOUND for an unknown field.
Complexity: O(path length plus fields).
*/
extern NexusError *forma_field_resolve(FormaRuntime *runtime, FormaTypeDefinitionID type, const char *path, FormaField *out_field);

/* Summary: the address of a field inside a record borrowed for reading. */
static NEXUS_MAYBE_UNUSED const void *forma_field_pointer_get(const void *record, FormaField field) {
  return (const byte *)record + field.offset;
}

/* Summary: the address of a field inside a record borrowed for writing. */
static NEXUS_MAYBE_UNUSED void *forma_field_pointer_edit(void *record, FormaField field) {
  return (byte *)record + field.offset;
}

/*
Summary: reads any numeric field, enum, boolean or link as a signed integer.
Returns: the value, saturated to int64; zero for a field that is not a number.
*/
extern int64 forma_field_int_get(const void *record, FormaField field);

/*
Summary: reads any numeric field, enum, boolean or link as an unsigned integer.
Returns: the value, zero when negative or for a field that is not a number.
*/
extern uint64 forma_field_uint_get(const void *record, FormaField field);

/*
Summary: reads any numeric field, enum, boolean or link as a real64.
Returns: the value, rounded past 2^53; zero for a field that is not a number.
*/
extern real64 forma_field_real_get(const void *record, FormaField field);

/*
Summary: writes a signed integer into a numeric field, enum, boolean or link, saturating at its limits.
Errors: a field that is not a number asserts.
*/
extern void forma_field_int_set(void *record, FormaField field, int64 value);

/*
Summary: writes an unsigned integer into a numeric field, enum, boolean or link, saturating at its limits.
Errors: a field that is not a number asserts.
*/
extern void forma_field_uint_set(void *record, FormaField field, uint64 value);

/*
Summary: writes a real into a numeric field, enum, boolean or link, saturating at its limits.
Errors: a field that is not a number asserts.
*/
extern void forma_field_real_set(void *record, FormaField field, real64 value);

/*
Summary: reads a text field.
Returns: as forma_string_get.
Errors: NULL arguments or a field that is not text assert.
*/
extern const char *forma_field_text_get(const FormaHandle *handle, const void *record, FormaField field);

/*
Summary: stores a copy of text in a text field of a record borrowed for writing.
Errors: as forma_string_set; a field that is not text asserts.
*/
extern NexusError *forma_field_text_set(FormaHandle *handle, void *record, FormaField field, const char *text);

/*
Summary: borrows a list field's elements for reading.
Params: out_count  out; nullable; zero when the result is NULL
Returns: as forma_list_get.
Errors: a field that is not a list asserts.
*/
extern const void *forma_field_list_get(const FormaHandle *handle, const void *record, FormaField field, uint32 *out_count);

/*
Summary: borrows a list field's elements for writing and marks all of them changed.
Params: out_count  out; nullable; zero when the result is NULL
Returns: as forma_list_edit.
Errors: a field that is not a list asserts.
*/
extern void *forma_field_list_edit(FormaHandle *handle, void *record, FormaField field, uint32 *out_count);

/*
Summary: changes the length of a list field.
Errors: as forma_list_resize; a field that is not a list asserts.
*/
extern NexusError *forma_field_list_resize(FormaHandle *handle, void *record, FormaField field, uint32 count);

/*
Summary: adds an element to a list field and borrows it for writing.
Errors: as forma_list_append; a field that is not a list asserts.
*/
extern NexusError *forma_field_list_append(FormaHandle *handle, void *record, FormaField field, void **out_element);

/*
Summary: reads which variant a union field holds and borrows that variant's value.
Params: out_variant  out; the variant's number in declared order, as stored
Returns: the value, or NULL when the stored number names no variant.
Errors: NULL arguments or a field that is not a union assert.
*/
extern const void *forma_field_union_get(const FormaHandle *handle, const void *record, FormaField field, uint32 *out_variant);

/*
Summary: switches a union field to a variant and borrows its storage for writing.
Description: the value starts over, also when the field already holds this variant.
Params: out_value  out; NULL on failure
Errors: as forma_union_select; a NULL out_value or a field that is not a union asserts.
*/
extern NexusError *forma_field_union_select(FormaHandle *handle, void *record, FormaField field, uint32 variant, void **out_value);

/* -------------------------------------------------------------------------- */
/* RECORD                                                                     */
/* -------------------------------------------------------------------------- */

/*
Summary: one record of a document, named rather than borrowed, so it stays usable across commits.
Description:
  The forma_record_* calls reach a value in it by path: field names joined by
  dots, with subscripts for arrays and lists.

    name               a field
    position.x         a field of a nested struct
    position[1]        an element of an array or list
    items[-1].weight   the last element; [-2] is the one before it
    items[+].name      an element appended to the list, in a write
    payload.words      a union variant; writing it selects that variant

  A link is not followed by a dot: take its record with forma_record_link_get.
  Every call looks the names up again, so loops over many records are faster
  with a FormaField resolved once, or with spans.
Errors:
  An unknown name, a subscript past the end, a value of another kind, reading a
  union variant that is not selected, [+] in a read and a record that is not
  live are programmer errors: they assert in developer builds, and in others
  reads return zero, FALSE or NULL and writes return an error.
  A damaged text or list, which full verification rules out, also reads as
  zero, FALSE or NULL; writing into one returns GLOBAL_FORMA_HANDLE_CORRUPT.
  Writes return GLOBAL_FORMA_HANDLE_READ_ONLY, CAPACITY or CORRUPT. A write that
  fails may leave elements appended by [+] and union variants selected.
*/
typedef struct FormaRecord {
  FormaHandle          *handle;
  FormaRecordIndex      index;
  FormaTypeDefinitionID type;
} FormaRecord;

/* Summary: names the record at index, such as a root or one found in a table. */
static NEXUS_MAYBE_UNUSED FormaRecord forma_record_make(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index) {
  FormaRecord record;

  record.handle = handle;
  record.index  = index;
  record.type   = type;

  return record;
}

/*
Summary: adds one record holding its fields' defaults and names it.
Params: out_record  out; written only on success
Errors: as forma_table_record_append.
*/
extern NexusError *forma_record_append(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecord *out_record);

/*
Summary: names the first live record at or after first_index whose text field holds exactly text.
Description:
  A scan of the table: Forma keeps no index. Pass zero to search all of it, and
  a found record's index plus one for the next match.
Params:
  path        a text field, or one in nested structs, as forma_field_resolve takes it
  text        borrowed, NUL-terminated
  out_record  out; written only on a match
Returns: TRUE on a match. A damaged text matches nothing.
Errors:
  NULL arguments assert. A type that is not a struct, an unknown field and a
  field that is not text assert in developer builds and give FALSE in others.
Complexity: O(records) from first_index, each compare O(length).
*/
extern boolean forma_record_text_find(FormaHandle *handle, FormaTypeDefinitionID type, const char *path, const char *text,
                                      FormaRecordIndex first_index, FormaRecord *out_record);

/*
Summary: reads a number, boolean or enum as a signed integer, saturating.
*/
extern int64 forma_record_int_get(FormaRecord record, const char *path);

/*
Summary: reads a number, boolean or enum as an unsigned integer; negative values read as zero.
*/
extern uint64 forma_record_uint_get(FormaRecord record, const char *path);

/*
Summary: reads a number, boolean or enum as a real64.
*/
extern real64 forma_record_real_get(FormaRecord record, const char *path);

/*
Summary: reads a text, or the name of an enum's value.
Returns:
  A NUL-terminated string; NULL for a damaged text or a number the enum does not declare.
Ownership:
  A text is borrowed until it is set again or its record removed; an enum name
  is borrowed from the runtime.
*/
extern const char *forma_record_text_get(FormaRecord record, const char *path);

/*
Summary: writes a signed integer into a number, boolean or enum, saturating.
*/
extern NexusError *forma_record_int_set(FormaRecord record, const char *path, int64 value);

/*
Summary: writes an unsigned integer into a number, boolean or enum, saturating.
*/
extern NexusError *forma_record_uint_set(FormaRecord record, const char *path, uint64 value);

/*
Summary: writes a real into a number, boolean or enum, saturating.
*/
extern NexusError *forma_record_real_set(FormaRecord record, const char *path, real64 value);

/*
Summary: stores a copy of text in a text, or sets an enum by the name of a value.
Params:
  text  borrowed, NUL-terminated; may point into the document, but not into the
    union variant that this write replaces
Errors:
  As the other writes, and GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND for a name the
  enum does not declare.
*/
extern NexusError *forma_record_text_set(FormaRecord record, const char *path, const char *text);

/*
Summary: writes several texts of one record, as forma_record_text_set for each pair in turn.
Params:
  paths  borrowed array of count paths
  texts  borrowed array of count values, the one at i for paths[i]; NULL leaves
    that field as it is. None may point at a text that this call replaces.
Errors:
  NULL paths or texts asserts. Returns the first failing write's error: the
  fields before it are written and those after it are not.
*/
extern NexusError *forma_record_texts_set(FormaRecord record, const char *const *paths, const char *const *texts, uint32 count);

/*
Summary: returns how many elements a list or array holds.
*/
extern uint32 forma_record_list_count_get(FormaRecord record, const char *path);

/*
Summary: changes a list's length, as forma_list_resize does.
*/
extern NexusError *forma_record_list_resize(FormaRecord record, const char *path, uint32 count);
/*
Summary: borrows all elements of a record's list for writing, marking the full range changed.
Ownership: borrowed until the list is resized or its record is removed.
Errors: NULL/invalid path asserts; empty, corrupt or read-only lists return NULL.
  Use value_edit for one element; this function is required for bulk writes.
*/
extern void *forma_record_list_edit(FormaRecord record, const char *path);

/*
Summary: returns the name of the variant a union holds.
Returns: the name, or NULL for a damaged union.
Ownership: borrowed from the runtime.
*/
extern const char *forma_record_variant_get(FormaRecord record, const char *path);

/*
Summary: names the record a link refers to.
Params: out_target  out; written only when TRUE is returned
Returns: FALSE for a null link or one to a record that is not live.
*/
extern boolean forma_record_link_get(FormaRecord record, const char *path, FormaRecord *out_target);

/*
Summary: points a link at a record, or clears it.
Params: target  borrowed; nullable, which clears the link
Errors:
  As the other writes. A target in another document, of another type than the
  link's or not live asserts.
*/
extern NexusError *forma_record_link_set(FormaRecord record, const char *path, const FormaRecord *target);

/*
Summary: borrows any value for reading, such as an opaque value, a nested struct or an array.
Returns: its address, laid out as its type says; NULL for a damaged document.
Ownership: borrowed as the record, or the list holding it, is.
*/
extern const void *forma_record_value_get(FormaRecord record, const char *path);

/*
Summary: borrows any value for writing and marks it changed.
Returns: its address, or NULL when the document cannot be written.
Ownership: write through it only until the next commit.
*/
extern void *forma_record_value_edit(FormaRecord record, const char *path);

/* -------------------------------------------------------------------------- */
/* TRANSFORM                                                                  */
/* -------------------------------------------------------------------------- */

/*
Summary: where one field lives in a client struct that is laid out differently from the type.
Description:
  representation is the client member's. FFR_TEXT means a `const char *`
  member; FFR_STRUCT and FFR_ARRAY members must be laid out like the field.
*/
typedef struct FormaBinding {
  const char         *field_name;
  uint32              offset;
  FormaRepresentation representation;
} FormaBinding;

/* Summary: a compiled copy plan between a struct type and a client struct. */
typedef struct FormaTransform FormaTransform;

/*
Summary: compiles a plan that moves records between a client struct and a type.
Params: struct_size  the client struct's size, its array stride
Errors:
  NULL arguments or a zero count asserts. Returns
  GLOBAL_FORMA_TYPE_DEFINITION_INVALID for a type that is not a struct or a
  binding incompatible with its field, and NOT_FOUND for an unknown field.
Ownership: caller releases with forma_transform_destroy; borrows runtime.
*/
extern NexusError *forma_transform_create(FormaRuntime *runtime, FormaTypeDefinitionID type, const FormaBinding *bindings, uint16 bindings_count,
                                          uint32 struct_size, FormaTransform **out_transform);

/* Summary: releases a plan. NULL is a no-op. */
extern void forma_transform_destroy(FormaTransform *transform);

/*
Summary: appends a record for each client struct.
Description: unbound fields take their defaults; bound text is copied in.
Errors: as forma_table_record_append and forma_string_set.
Complexity: O(count times record size).
*/
extern NexusError *forma_transform_records_import(const FormaTransform *transform, FormaHandle *handle, const void *structs, FormaRecordIndex count,
                                                  FormaRecordIndex *out_first_index);

/*
Summary: copies consecutive live records out into client structs.
Description:
  Bound text members borrow from the document, as forma_string_get does.
  Unbound bytes of each struct are left as they were.
Errors: returns GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND for a removed or missing record.
*/
extern NexusError *forma_transform_records_export(const FormaTransform *transform, const FormaHandle *handle, FormaRecordIndex first_index,
                                                  FormaRecordIndex count, void *out_structs);

/* -------------------------------------------------------------------------- */
/* VERIFY                                                                     */
/* -------------------------------------------------------------------------- */

/*
Summary: checks every value in the document, and that the allocator's bookkeeping agrees with them.
Errors: NULL handle asserts. Returns GLOBAL_FORMA_HANDLE_CORRUPT naming the first fault. Lists held
  within lists more than 4096 deep are a fault, so a document built deeper than that opens only with
  FVL_STRUCTURE.
Complexity: O(document).
*/
extern NexusError *forma_verify_handle(const FormaHandle *handle);

/* -------------------------------------------------------------------------- */
/* SOURCE TEXT                                                                */
/* -------------------------------------------------------------------------- */

/*
Annotations for declarations that are both compiled as C and read by
forma_parser_declarations_register; the compiler ignores the facts they state.
*/
#define FORMA_DEFAULT(value)
#define FORMA_UNIT(text)
#define FORMA_RANGE(minimum, maximum)
#define FORMA_STRICT
#define FORMA_ALIGNMENT_1 uint8
#define FORMA_ALIGNMENT_2 uint16
#define FORMA_ALIGNMENT_4 uint32
#define FORMA_ALIGNMENT_8 uint64
/* A union, so that C gives the type the alignment declared; size is a multiple of it. */
#define FORMA_OPAQUE(name, size, alignment)                                                                                                          \
  typedef union name {                                                                                                                               \
    byte                        bytes[(size)];                                                                                                       \
    FORMA_ALIGNMENT_##alignment forma_alignment;                                                                                                     \
  } name
#define FORMA_LIST(type) FormaList
#define FORMA_REF(type)  FormaReference

/*
Summary: registers the types declared in C-like source.
Description:
  Accepts struct, enum, union (tagged) and typedef declarations of them, the C
  scalar types with fixed widths, Nexus and stdint names, fixed arrays,
  `T *name` as a link and `char *name` as text, `T name[]` as a growable list,
  the extensions text, list<T> and ref<T> (also FORMA_LIST(T), FORMA_REF(T),
  FormaText), and the annotations FORMA_DEFAULT(v), FORMA_UNIT("u") and
  FORMA_RANGE(a, b). `T name[]` may stand anywhere in a struct, but only the
  other spellings also compile as C.
  A struct, union or enum may be declared where it is used; without a tag it is
  named after the struct holding it and its first declarator, as "Agent_at".
  "typedef T Name FORMA_STRICT;" declares a strict alias and
  "FORMA_OPAQUE(Name, size, alignment);" an opaque type without hooks.
  A "#define" of one number or one name is substituted where it is used; other
  preprocessor lines are skipped, their conditions included.
  Comments before a field become its comment. `long`, `size_t` and bit fields
  are rejected because their size differs between machines.
Params:
  source    borrowed, NUL-terminated
  out_type  out; nullable; the last struct the source defines, not counting one
    declared within another
Errors:
  NULL runtime or source asserts. Returns a FORMA_SOURCE code naming the line, or
  a type registration error, and GLOBAL_FORMA_TYPE_DEFINITION_NOT_FOUND when
  out_type is given and the source defines no struct. out_type is written only
  on success. Types declared before the fault stay registered.
*/
extern NexusError *forma_parser_declarations_register(FormaRuntime *runtime, const char *source, FormaTypeDefinitionID *out_type);

/*
Summary: appends a document as readable text: its types, records and root.
Errors: NULL arguments assert. Returns the builder's error.
Complexity: O(document).
*/
extern NexusError *forma_format_write(const FormaHandle *handle, NexusStringBuilder *builder);

/*
Summary: builds an in-memory document from forma_format_write's text.
Description: types named in the text are registered unless they already are.
Params: out_handle  out; NULL on failure
Errors:
  NULL arguments assert. Returns a FORMA_SOURCE code naming the line, or a
  registration or handle error.
*/
extern NexusError *forma_format_read(FormaRuntime *runtime, const char *text, FormaHandle **out_handle);

/*
Summary: appends a C header declaring the types as structs with explicit padding, typed accessors and layout checks.
Description:
  Includes every type the listed ones need. The structs match the document
  layout on every architecture with 8-bit bytes and IEEE floating point; the
  header also registers the types at run time.
Params: prefix  identifier prefix of the generated functions
Errors:
  NULL arguments asserts. Returns GLOBAL_FORMA_TYPE_DEFINITION_INVALID for an
  unknown ID, GLOBAL_FORMA_SOURCE_UNSUPPORTED for a type name that is not a C
  identifier, or the builder's error.
*/
extern NexusError *forma_codegen_header_write(FormaRuntime *runtime, const FormaTypeDefinitionID *types, uint16 types_count, const char *prefix,
                                              NexusStringBuilder *builder);
