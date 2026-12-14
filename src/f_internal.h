#pragma once

#include <nexus.h>
#include <echo.h>

#include "../forma.h"

/* Documents are little-endian; a host of the other order swaps on the way in and out. The force
   definition lets that path be exercised on a little-endian machine. */
#if NEXUS_ARCH_BIG_ENDIAN || defined(FORMA_FORCE_BYTE_SWAP)
#  define FORMA_BYTE_SWAP 1
#else
#  define FORMA_BYTE_SWAP 0
#endif

/* The unit of change tracking and journaling; a format constant, not the machine's page size. */
#define F_PAGE_SIZE 4096U
#ifdef FORMA_INDEX_64
#  define F_TABLE_SEGMENTS_MAX 48U
#  define F_TABLE_SLOTS_MAX    ((uint64)1U << 48U)
#else
#  define F_TABLE_SEGMENTS_MAX 32U
#  define F_TABLE_SLOTS_MAX    ((uint32)INT32_MAX_VAL)
#endif
/* A heap block opens with its size class and state, each 32 bits. */
#define F_HEAP_BLOCK_HEADER   8U
#define F_HEAP_BLOCK_LIVE     0x4C495645U
#define F_HEAP_BLOCK_FREE     0x46524545U
#define F_HEAP_UNIT           8U
#define F_HEAP_CLASSES        77U /* 8 bytes of data up to 4 TiB */
#define F_HEAP_SEGMENT_FIRST  0x10000U
#define F_HEAP_SEGMENT_GROWTH 0x4000000U
#define F_TABLE_SEGMENT_FIRST 0x1000U
#define F_IMAGE_SIZE_MAX      ((uint64)1U << 52U)   /* far past any file system, so offset sums cannot wrap */
#define F_NAME_LENGTH_MAX     FORMA_NAME_LENGTH_MAX /* bytes of a type, field or value name */
#define F_NAME_SIZE_MAX       256U                  /* room for any name, a private registry's marks included */
#define F_TABLE_SHIFT_MAX     12U
#define F_VALUE_DEPTH_MAX     64U   /* types held within types */
#define F_LIST_DEPTH_MAX      4096U /* lists held within lists that full verification accepts */

/* ---------------------------------------------------------------------------- */
/* TYPE REGISTRY                                                                */
/* ---------------------------------------------------------------------------- */

/* A text default inside a type's initial value, applied after the bytes are copied. */
typedef struct FormaTextDefault {
  uint32      offset;
  const char *text; /* borrowed from the field block of the struct that declared it */
} FormaTextDefault;

/* Mutable ownership stays private; public descriptions borrow const views. */
typedef struct FormaRuntimeTypeDefinition {
  char                   *definition_name;
  FormaTypeDefinitionKind definition_kind;

  FormaRepresentation representation;
  uint32              size;
  uint32              alignment;

  boolean holds_storage; /* text or a list somewhere inside, by value */
  boolean strict;        /* a distinct identity, or an alias of one */
  boolean is_boolean;
  boolean constrained; /* holds a value that full verification can reject */

  FormaTypeDefinitionID base; /* this type with every alias followed */

  /* A new value of the type; NULL means all zero. An alias borrows its original's. */
  byte             *template_bytes;
  FormaTextDefault *text_defaults;
  uint32            text_defaults_count;

  union {
    struct {
      FormaTypeDefinitionID alias_of;
      boolean               strict;
    } alias;

    struct {
      FormaStructFieldDefinition *ordered_fields; /* one block with the metadata and every string */
      uint32                     *offsets;        /* inside that block */
      uint16                      ordered_fields_count;
    } t_struct;

    struct {
      FormaEnumValueDefinition *values; /* one block with the names */
      uint16                    values_count;
      int32                     initial;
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

    FormaOpaqueDescriptor opaque;
  } info;
} FormaRuntimeTypeDefinition;

struct FormaRuntime {
  EchoRuntime *echo; /* NULL for the private registry that describes a document's own types */
  EchoSystem  *log_system;
  EchoContext *log_context;

  uint32 reference_size; /* bytes of a link: this build's, but set per link while reading a document's types */

  NexusDataSlabbedList *type_definitions; /* FormaRuntimeTypeDefinition; addresses are stable */
  NexusDataHashMap     *type_names;       /* const char * -> FormaTypeDefinitionID */

  /* The list's addresses by ID: a lookup happens for every value handled, so it is one load. */
  const FormaRuntimeTypeDefinition **types;
  uint32                             types_count;
  uint32                             types_capacity;
};

/* Summary: an empty-but-for-built-ins registry without logging, for a document's own types. */
extern FormaRuntime *forma_runtime_registry_create(void);

/* Summary: the definition of a registered ID; the ID must be in range. */
static NEXUS_MAYBE_UNUSED const FormaRuntimeTypeDefinition *forma_runtime_type_get(const FormaRuntime *runtime, FormaTypeDefinitionID definition_id) {
  NEXUS_PROGRAM_PRECONDITION(definition_id < runtime->types_count, "the type must be registered");

  return runtime->types[definition_id];
}

/* ---------------------------------------------------------------------------- */
/* HANDLE                                                                       */
/* ---------------------------------------------------------------------------- */

typedef enum FormaSegmentKind {
  FSK_HEADER,
  FSK_RECORDS,
  FSK_HEAP,
  FSK_META,
  FSK_FREE,

  FSK_COUNT
} FormaSegmentKind;

/* A page-aligned run of the file, at a fixed address for the life of the handle. */
typedef struct FormaSegment {
  uint64 offset;
  uint64 size;
  byte  *memory;

  uint32  kind;
  boolean owned; /* memory is its own anonymous mapping rather than part of the file mapping */
} FormaSegment;

typedef struct FormaTable {
  FormaTypeDefinitionID type;        /* the program's */
  FormaTypeDefinitionID stored_type; /* the document's own, while the records are still stored as it says */
  uint32                stride;
  uint32                shift; /* segment k holds (1 << shift) << k records, then their live bits */
  FormaRecordIndex      slot_count;
  FormaRecordIndex      record_count;
  FormaRecordIndex      free_hint; /* no removed slot lies below this one */

  uint32 segments_count;
  uint64 segment_offsets[F_TABLE_SEGMENTS_MAX];
  byte  *segments[F_TABLE_SEGMENTS_MAX];
} FormaTable;

struct FormaHandle {
  FormaRuntime *runtime;
  FormaHandle  *self; /* for the one change a reading caller can cause: converting a table on first use */

  FormaSegment *segments; /* ascending offset, without gaps; never moved while tables wait to be converted */
  uint32        segments_count;
  uint32        segments_capacity;
  uint64        image_size;

  byte  *mapping; /* the committed file, privately mapped, or a copy of an image */
  uint64 mapping_size;

  uint64    *dirty; /* one bit per page, in memory mapped for it */
  uint_large dirty_words;

  FormaTable **tables; /* by type ID; NULL for a type without records */
  uint32       tables_capacity;

  /*
  Tables still stored as an older definition of their type, by type ID and as long as tables.
  One is converted into tables on first use; its entry stays until the handle goes, so that
  a reader never looks at freed memory.
  */
  FormaTable           **stored_tables;
  FormaRuntime          *stored_runtime;  /* the document's own types; NULL when every table matched */
  FormaTypeDefinitionID *stored_adopted;  /* by stored type ID: the program's type of that name */
  NexusMutex            *conversion_lock; /* NULL when every table matched */

  uint64 heap_bump; /* next unused byte of the newest heap segment */
  uint64 heap_end;
  uint64 heap_growth;
  uint64 heap_free[F_HEAP_CLASSES]; /* block indices */

  FormaTypeDefinitionID root_type;
  FormaRecordIndex      root_index;
  boolean               has_root;

  NexusFileHandle *file;          /* holds the lock; NULL without a committed file */
  NexusFileHandle *replaced_file; /* the file a rewrite renamed over, still locked against latecomers */
  NexusPath        path;
  boolean          has_path;
  boolean          writable;
  boolean          rewrite_on_commit; /* no file yet, or its layout differs from the handle's */
  boolean          data_loss;
  boolean          allow_data_loss;

  uint64 identifier; /* ties a journal to its file */
  uint64 generation;
  uint64 committed_size;
  uint32 meta_segment; /* index into segments, or UINT32_MAX_VAL */
};

/* ---------------------------------------------------------------------------- */
/* STORAGE                                                                      */
/* ---------------------------------------------------------------------------- */

/* Summary: an empty handle without segments. */
extern FormaHandle *forma_storage_handle_create(FormaRuntime *runtime);

/* Summary: releases a handle's memory, mapping and file. */
extern void forma_storage_handle_destroy(FormaHandle *handle);

/* Summary: a clear bitmap; large ones take memory only where bits are set. Panics when out of memory. */
extern uint64 *forma_storage_bits_create(uint_large words);

/* Summary: releases a bitmap of the size it was created with. */
extern void forma_storage_bits_destroy(uint64 *bits, uint_large words);

/* Summary: makes room for segments to come, so that the list does not move while readers search it. */
extern void forma_storage_segments_hold(FormaHandle *handle);

/* Summary: records a segment that is already in memory, at the end of the image. */
extern void forma_storage_segment_attach(FormaHandle *handle, const FormaSegment *segment);

/* Summary: adds a zeroed segment of at least size bytes, reusing a free one of that size. */
extern NexusError *forma_storage_segment_add(FormaHandle *handle, uint64 size, FormaSegmentKind kind, uint32 *out_index);

/* Summary: the memory of a file offset, or NULL when size bytes there leave their segment. */
extern byte *forma_storage_pointer_get(const FormaHandle *handle, uint64 offset, uint64 size);

/* Summary: marks the pages under a file range as changed. */
extern void forma_storage_dirty_mark(FormaHandle *handle, uint64 offset, uint64 size);

/* Summary: the table of a defined struct type, created empty on first use. */
extern NexusError *forma_storage_table_ensure(FormaHandle *handle, FormaTypeDefinitionID type, FormaTable **out_table);

/*
Summary: the table of a type that the quick look did not give: through an alias, or after converting
  the records an older document holds. NULL when there is none, or it could not be converted.
*/
extern FormaTable *forma_storage_table_resolve(const FormaHandle *handle, FormaTypeDefinitionID type);

/* Summary: the table of a type, or NULL; its records are in the type's current definition. */
static NEXUS_MAYBE_UNUSED NEXUS_FORCE_INLINE FormaTable *forma_storage_table_find(const FormaHandle *handle, FormaTypeDefinitionID type) {
  /* Only a base type has a table, so the usual case needs no look at the type. */
  if (type < handle->tables_capacity) {
    /* Loaded as published: another reader may be converting this very table. */
    FormaTable *table = (FormaTable *)nexus_threads_atomic_pointer_load((NexusAtomicPointer *)(void *)&handle->tables[type]);

    if (table != NULL) {
      return table;
    }
  }

  return forma_storage_table_resolve(handle, type);
}

/* Summary: the table of a type as it is now, converted or not, or NULL. For counts, which conversion keeps. */
extern const FormaTable *forma_storage_table_peek(const FormaHandle *handle, FormaTypeDefinitionID type);

/* Summary: capacity and layout of one table segment. */
extern uint64 forma_storage_table_segment_size_get(const FormaTable *table, uint32 segment);

/* Summary: makes room for slot count slots. */
extern NexusError *forma_storage_table_reserve(FormaHandle *handle, FormaTable *table, FormaRecordIndex slot_count);

/* Summary: an empty table for a type, not yet placed in the handle; the caller owns it. */
extern FormaTable *forma_storage_table_create(const FormaHandle *handle, FormaTypeDefinitionID type);

/* Summary: places a table made by forma_storage_table_create where readers will find it. */
extern void forma_storage_table_publish(FormaHandle *handle, FormaTable *table);

/* Summary: gives a discarded table's record segments back and frees it. */
extern void forma_storage_table_discard(FormaHandle *handle, FormaTable *table);

/* Summary: the address of a slot below the table's capacity, its segment and its place within it. */
static NEXUS_MAYBE_UNUSED byte *forma_storage_table_slot(const FormaTable *table, FormaRecordIndex slot, uint32 *out_segment,
                                                         FormaRecordIndex *out_local) {
#ifdef FORMA_INDEX_64
  uint32 segment = 63U - nexus_bits_uint64_leading_zeros((slot >> table->shift) + 1U);
#else
  uint32 segment = 31U - nexus_bits_uint32_leading_zeros((slot >> table->shift) + 1U);
#endif
  FormaRecordIndex local = slot - ((((FormaRecordIndex)1U << segment) - 1U) << table->shift);

  *out_segment = segment;
  *out_local   = local;

  return table->segments[segment] + ((uint_large)local * table->stride);
}

/* Summary: the live bits that follow a segment's records. */
static NEXUS_MAYBE_UNUSED uint64 *forma_storage_table_live_bits(const FormaTable *table, uint32 segment) {
  uint64 capacity = (uint64)1U << (table->shift + segment);

  return (uint64 *)(void *)(table->segments[segment] + (uint_large)((capacity * table->stride + 7U) & ~(uint64)7U));
}

/* Summary: the whole size of a block of one size class. */
extern uint64 forma_storage_block_size_get(uint32 size_class);

/* Summary: TRUE when the bytes lie within one heap segment. */
extern boolean forma_storage_heap_range_is(const FormaHandle *handle, uint64 offset, uint64 size);

/* Summary: a heap block of at least size data bytes, zeroed and marked changed. */
extern NexusError *forma_storage_block_allocate(FormaHandle *handle, uint64 size, uint64 *out_block, byte **out_data);

/* Summary: the data of a block and its capacity, or NULL when the index names none. */
extern byte *forma_storage_block_get(const FormaHandle *handle, uint64 block, uint64 *out_capacity);

/* Summary: returns a block to its size class. */
extern void forma_storage_block_release(FormaHandle *handle, uint64 block);

/* Summary: releases the text and lists a value holds and zeroes those members. */
extern void forma_storage_value_release(FormaHandle *handle, FormaTypeDefinitionID type, byte *value);

/* Summary: writes a new value of the type, its defaults included, over bytes that hold nothing. */
extern NexusError *forma_storage_value_initialize(FormaHandle *handle, FormaTypeDefinitionID type, byte *value);

/* ---------------------------------------------------------------------------- */
/* SCHEMA, JOURNAL, TRANSFORM, VERIFY                                           */
/* ---------------------------------------------------------------------------- */

/* A growable byte buffer written in the document's byte order. */
typedef struct FormaBytes {
  byte      *data;
  uint_large size;
  uint_large capacity;
} FormaBytes;

/* What the header page records. */
typedef struct FormaHeader {
  uint64 identifier;
  uint64 generation;
  uint64 image_size;
  uint64 meta_offset;
  uint64 meta_size;
  uint64 meta_checksum;
} FormaHeader;

/*
Summary: reads and checks a header page.
Errors: returns GLOBAL_FORMA_HANDLE_CORRUPT or UNSUPPORTED_VERSION.
*/
extern NexusError *forma_schema_header_read(const byte *page, uint64 available, FormaHeader *out_header);

/* Summary: makes a copy of a header page the header of another document. */
extern void forma_schema_header_identify(byte *page, uint64 identifier);

/* Summary: writes the current types, tables and root into the image, then the header page. */
extern NexusError *forma_schema_seal(FormaHandle *handle);

/*
Summary: rebuilds a handle's segments, tables and types from its metadata.
Params:
  handle    holds the mapping and a private registry to receive the file's types
  metadata  borrowed, untrusted
*/
extern NexusError *forma_schema_read(FormaHandle *handle, const FormaHeader *header, const byte *metadata);

/* Summary: a type's name as its document wrote it, without the marks a private registry adds. */
extern void forma_schema_name_get(const FormaRuntime *runtime, FormaTypeDefinitionID type, char *out_name);

/*
Summary: finds the client's type for a document's type by name, registering what the client lacks.
Errors: returns a registration error, or GLOBAL_FORMA_HANDLE_CORRUPT for impossibly deep types.
*/
extern NexusError *forma_schema_types_adopt(FormaRuntime *client, const FormaRuntime *file, FormaTypeDefinitionID file_type,
                                            FormaTypeDefinitionID *out_type);

/* Summary: a path with a suffix, for the files kept beside a document. */
extern NexusError *forma_journal_path_get(const NexusPath *path, const char *suffix, NexusPath *out_path);

/* Summary: makes a file's directory entry durable. */
extern NexusError *forma_journal_directory_sync(const NexusPath *path);

/* Summary: writes the changed pages of a committed file through a journal. */
extern NexusError *forma_journal_commit(FormaHandle *handle, uint64 new_size);

/*
Summary: applies a whole journal left beside path by an interrupted commit.
Params:
  file         the locked file to repair; NULL repairs only the mapping, for a reader
  mapping      the document, mapped privately
  out_applied  out; TRUE when pages were applied
*/
extern NexusError *forma_journal_recover(const NexusPath *path, NexusFileHandle *file, byte *mapping, uint64 mapping_size, boolean *out_applied);

/* Summary: copies every record of source into destination, converting by name between their types. */
extern NexusError *forma_transform_document_copy(const FormaHandle *source, FormaHandle *destination, boolean *out_data_loss);

/*
Summary: converts one table from the definition the document holds to the program's, in the same
  document. Text and lists whose layout did not change stay where they are.
Params: out_table  out; the new table, not yet published
*/
extern NexusError *forma_transform_table_convert(FormaHandle *handle, const FormaTable *stored, FormaTable **out_table, boolean *out_data_loss);

/* Summary: TRUE when two types, possibly of two registries, store values identically. */
extern boolean forma_transform_types_match(const FormaRuntime *first, FormaTypeDefinitionID first_type, const FormaRuntime *second,
                                           FormaTypeDefinitionID second_type);

/*
Summary: reverses the byte order of every value in the image, between host and document order.
Description: does nothing where the two orders are the same.
Params: to_host  TRUE when the image holds document order on entry
*/
extern void forma_verify_bytes_swap(FormaHandle *handle, boolean to_host);

/* ---------------------------------------------------------------------------- */
/* LEXER                                                                        */
/* ---------------------------------------------------------------------------- */

typedef enum FormaTokenKind {
  FTK_END,
  FTK_IDENTIFIER,
  FTK_NUMBER,
  FTK_STRING, /* with its quotes */
  FTK_PUNCTUATION,
  FTK_INVALID,

  FTK_COUNT
} FormaTokenKind;

typedef struct FormaToken {
  FormaTokenKind kind;
  const char    *start;
  uint_large     length;
  uint32         line;
} FormaToken;

/* A "#define" of one number or name, both borrowed from the source. */
typedef struct FormaLexerDefine {
  const char *name;
  uint_large  name_length;
  const char *value;
  uint_large  value_length;

  FormaTokenKind kind; /* of the value */
} FormaLexerDefine;

typedef struct FormaLexer {
  NexusDataList *defines; /* FormaLexerDefine, in source order; NULL leaves every "#define" unread */

  const char *cursor;
  uint32      line;
  boolean     line_is_blank; /* a '#' here starts a preprocessor line */

  const char *comment; /* the last comment skipped before the latest token, or NULL */
  uint_large  comment_length;
  boolean     comment_leads; /* it starts on a later line than the token before it */
} FormaLexer;

/* Summary: starts reading NUL-terminated source. */
extern void forma_lexer_initialize(FormaLexer *lexer, const char *source);

/* Summary: consumes the next token, giving a defined name's value in its place. */
extern FormaToken forma_lexer_next(FormaLexer *lexer);

/* Summary: the definition of the name the token is, written before it, or NULL. */
extern const FormaLexerDefine *forma_lexer_define_find(const NexusDataList *defines, FormaToken token);

/* Summary: the next token without consuming it. */
extern FormaToken forma_lexer_peek(const FormaLexer *lexer);

/* Summary: TRUE when the token is exactly text. */
extern boolean forma_lexer_token_is(FormaToken token, const char *text);

/* Summary: copies the token as a string. FALSE when it does not fit. */
extern boolean forma_lexer_token_copy(FormaToken token, char *out, uint_large capacity);

/* Summary: unescapes a string token into out, which needs room for the token's length. */
extern boolean forma_lexer_string_decode(FormaToken token, char *out, uint_large *out_length);

/* ---------------------------------------------------------------------------- */
/* FIELD                                                                        */
/* ---------------------------------------------------------------------------- */

/*
Summary: parses one number, boolean or enum value name into a value of the type.
Returns: FALSE when the token does not fit the type.
*/
extern boolean forma_field_token_parse(const FormaRuntime *runtime, FormaTypeDefinitionID type, FormaToken token, byte *out_value);

/* ---------------------------------------------------------------------------- */
/* TABLE                                                                        */
/* ---------------------------------------------------------------------------- */

/* Summary: the address of a live record, not marked changed, or NULL. */
extern byte *forma_table_record_find(const FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex index);

/* Summary: adds count records holding their defaults at consecutive new indices. */
extern NexusError *forma_table_slots_append(FormaHandle *handle, FormaTypeDefinitionID type, FormaRecordIndex count,
                                            FormaRecordIndex *out_first_index);

/* ---------------------------------------------------------------------------- */
/* LIST                                                                         */
/* ---------------------------------------------------------------------------- */

/* Summary: the elements of a list whose count fits its block, or NULL; not marked changed. */
extern byte *forma_list_data_find(const FormaHandle *handle, uint32 element_size, FormaList list, uint64 *out_capacity);

/* ---------------------------------------------------------------------------- */
/* PARSER AND FORMAT                                                            */
/* ---------------------------------------------------------------------------- */

/*
Summary: registers declarations for as long as the next token starts one.
Params:
  fallback  nullable; a runtime whose types a declaration may name without declaring
  out_type  out; nullable; the last struct defined, left as it was when there is none
*/
extern NexusError *forma_parser_declarations_parse(FormaRuntime *target, const FormaRuntime *fallback, FormaLexer *lexer,
                                                   FormaTypeDefinitionID *out_type);

/* Summary: finds a type by the name source text uses, taking it from fallback when runtime lacks it. */
extern NexusError *forma_parser_type_find(FormaRuntime *runtime, const FormaRuntime *fallback, const char *name, uint32 line,
                                          FormaTypeDefinitionID *out_type);

/*
Summary: lists the types and everything they need, each after the types it holds by value.
Params: out_order  room for one entry per registered type
*/
extern void forma_format_types_order(const FormaRuntime *runtime, const FormaTypeDefinitionID *types, uint32 types_count,
                                     FormaTypeDefinitionID *out_order, uint32 *out_count);

/* Summary: appends the declarations of the listed types and everything they need, in order of use. */
extern NexusError *forma_format_declarations_write(const FormaRuntime *runtime, const FormaTypeDefinitionID *types, uint32 types_count,
                                                   NexusStringBuilder *builder);
