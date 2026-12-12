#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

#define F_SCHEMA_VERSION        2U
#define F_SCHEMA_HEADER_CHECKED 64U /* bytes the header checksum covers */
#define F_SCHEMA_MARK           '\x01'
#define F_SCHEMA_NO_TYPE        UINT32_MAX_VAL

#define F_SCHEMA_FIELD_METADATA 1U
#define F_SCHEMA_FIELD_MINIMUM  2U
#define F_SCHEMA_FIELD_MAXIMUM  4U
#define F_SCHEMA_FIELD_DEFAULT  8U
#define F_SCHEMA_FIELD_UNIT     16U
#define F_SCHEMA_FIELD_COMMENT  32U

static const byte f_schema_magic[8] = {'F', 'O', 'R', 'M', 'A', '\r', '\n', 0x1AU};

/* ---------------------------------------------------------------------------- */
/* WRITING                                                                      */
/* ---------------------------------------------------------------------------- */

static byte *f_schema_extend(FormaBytes *out, uint_large size) {
  byte *at;

  if (out->size + size > out->capacity) {
    uint_large capacity = out->capacity * 2U > out->size + size ? out->capacity * 2U : out->size + size + 1024U;
    byte      *data     = (byte *)nexus_memory_allocate(capacity);

    if (out->data != NULL) {
      nexus_memory_bytes_copy(out->data, data, out->size);
      nexus_memory_deallocate(out->data);
    }

    out->data     = data;
    out->capacity = capacity;
  }

  at = out->data + out->size;
  out->size += size;

  return at;
}

static void f_schema_u8_write(FormaBytes *out, uint32 value) {
  *f_schema_extend(out, 1U) = (byte)value;
}

static void f_schema_u16_write(FormaBytes *out, uint32 value) {
  nexus_bits_uint16_to_bytes_lsb(f_schema_extend(out, 2U), (uint16)value);
}

static void f_schema_u32_write(FormaBytes *out, uint32 value) {
  nexus_bits_uint32_to_bytes_lsb(f_schema_extend(out, 4U), value);
}

static void f_schema_u64_write(FormaBytes *out, uint64 value) {
  nexus_bits_uint64_to_bytes_lsb(f_schema_extend(out, 8U), value);
}

static void f_schema_string_write(FormaBytes *out, const char *string) {
  uint_large length = nexus_strings_string_length_get(string);

  f_schema_u16_write(out, (uint32)length);
  nexus_memory_bytes_copy(string, f_schema_extend(out, length), length);
}

/*
Types to be written, from one registry. A document with tables still in an older definition has two
such sets: the program's, and the document's own, whose file indices follow the program's.
*/
typedef struct FormaSchemaTypes {
  const FormaRuntime *runtime;

  uint32                *indices; /* file index by type ID */
  FormaTypeDefinitionID *ids;     /* the types this set writes, in order */
  uint32                 count;
} FormaSchemaTypes;

static void f_schema_types_create(FormaSchemaTypes *types, const FormaRuntime *runtime) {
  uint32 total = runtime->types_count;
  uint32 i;

  types->runtime = runtime;
  types->indices = (uint32 *)nexus_memory_allocate(total * NEXUS_SIZEOF(*types->indices));
  types->ids     = (FormaTypeDefinitionID *)nexus_memory_allocate(total * NEXUS_SIZEOF(*types->ids));
  types->count   = 0U;

  for (i = 0U; i < total; i++) {
    types->indices[i] = F_SCHEMA_NO_TYPE;
  }
}

static void f_schema_types_destroy(FormaSchemaTypes *types) {
  nexus_memory_deallocate(types->indices);
  nexus_memory_deallocate(types->ids);
}

/*
Adds a type unless the set has it. In the document's own set (program not NULL) a type that is one of
the program's built-ins is written as that, once.
*/
static void f_schema_type_visit(FormaSchemaTypes *types, FormaSchemaTypes *program, FormaTypeDefinitionID type) {
  if (types->indices[type] != F_SCHEMA_NO_TYPE) {
    return;
  }

  if (program != NULL) {
    const FormaRuntimeTypeDefinition *stored = forma_runtime_type_get(types->runtime, type);
    FormaTypeDefinitionID             builtin;
    char                              name[F_NAME_SIZE_MAX + 32U];

    forma_schema_name_get(types->runtime, type, name);

    if (forma_runtime_type_definition_id_find(program->runtime, name, &builtin) && builtin < FBTD_COUNT &&
        forma_runtime_type_get(program->runtime, builtin)->definition_kind == stored->definition_kind &&
        forma_runtime_type_get(program->runtime, builtin)->size == stored->size) {
      f_schema_type_visit(program, NULL, builtin);
      types->indices[type] = program->indices[builtin];

      return;
    }
  }

  types->indices[type]     = types->count;
  types->ids[types->count] = type;
  types->count++;
}

/* Adds everything the set's types are made of. */
static void f_schema_types_close(FormaSchemaTypes *types, FormaSchemaTypes *program) {
  uint32 i;
  uint32 j;

  /* Breadth first: the list grows while it is walked, so no recursion is needed. */
  for (i = 0U; i < types->count; i++) {
    const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(types->runtime, types->ids[i]);

    switch (definition->definition_kind) {
    case FTDK_ALIAS:
      f_schema_type_visit(types, program, definition->info.alias.alias_of);
      break;
    case FTDK_STRUCT:
    case FTDK_UNION:
      for (j = 0U; j < definition->info.t_struct.ordered_fields_count; j++) {
        f_schema_type_visit(types, program, definition->info.t_struct.ordered_fields[j].type_definition_id);
      }
      break;
    case FTDK_ARRAY:
      f_schema_type_visit(types, program, definition->info.array.element);
      break;
    case FTDK_LIST:
      f_schema_type_visit(types, program, definition->info.list.element);
      break;
    case FTDK_REFERENCE:
      f_schema_type_visit(types, program, definition->info.reference.target);
      break;
    default:
      break;
    }
  }
}

/* How many marks tell this type of the document's apart from others of its name. */
static uint32 f_schema_marks_count(const FormaSchemaTypes *program, const FormaSchemaTypes *stored, uint32 position) {
  char                  name[F_NAME_SIZE_MAX + 32U];
  char                  other[F_NAME_SIZE_MAX + 32U];
  FormaTypeDefinitionID found;
  uint32                marks = 0U;
  uint32                i;

  forma_schema_name_get(stored->runtime, stored->ids[position], name);

  if (forma_runtime_type_definition_id_find(program->runtime, name, &found) && program->indices[found] != F_SCHEMA_NO_TYPE) {
    marks = 1U;
  }

  for (i = 0U; i < position; i++) {
    forma_schema_name_get(stored->runtime, stored->ids[i], other);
    marks += nexus_strings_string_equals(name, other) ? 1U : 0U;
  }

  return marks;
}

static void f_schema_field_write(FormaBytes *out, const FormaStructFieldDefinition *field, uint32 type_index) {
  const FormaFieldMetadata *metadata = field->metadata;
  uint32                    flags    = 0U;
  uint64                    bits;

  if (metadata != NULL) {
    flags = F_SCHEMA_FIELD_METADATA;
    flags |= metadata->has_minimum ? F_SCHEMA_FIELD_MINIMUM : 0U;
    flags |= metadata->has_maximum ? F_SCHEMA_FIELD_MAXIMUM : 0U;
    flags |= metadata->default_value != NULL ? F_SCHEMA_FIELD_DEFAULT : 0U;
    flags |= metadata->unit != NULL ? F_SCHEMA_FIELD_UNIT : 0U;
    flags |= metadata->comment != NULL ? F_SCHEMA_FIELD_COMMENT : 0U;
  }

  f_schema_string_write(out, field->name);
  f_schema_u32_write(out, type_index);
  f_schema_u8_write(out, flags);

  if ((flags & F_SCHEMA_FIELD_MINIMUM) != 0U) {
    nexus_memory_bytes_copy(&metadata->minimum, &bits, 8U);
    f_schema_u64_write(out, bits);
  }

  if ((flags & F_SCHEMA_FIELD_MAXIMUM) != 0U) {
    nexus_memory_bytes_copy(&metadata->maximum, &bits, 8U);
    f_schema_u64_write(out, bits);
  }

  if ((flags & F_SCHEMA_FIELD_DEFAULT) != 0U) {
    f_schema_string_write(out, metadata->default_value);
  }

  if ((flags & F_SCHEMA_FIELD_UNIT) != 0U) {
    f_schema_string_write(out, metadata->unit);
  }

  if ((flags & F_SCHEMA_FIELD_COMMENT) != 0U) {
    f_schema_string_write(out, metadata->comment);
  }
}

static void f_schema_type_write(FormaBytes *out, const FormaSchemaTypes *types, FormaTypeDefinitionID type, uint32 marks) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(types->runtime, type);
  char                              name[F_NAME_SIZE_MAX + 32U];
  uint32                            i;

  for (i = 0U; i < marks && i < F_NAME_SIZE_MAX - F_NAME_LENGTH_MAX - 2U; i++) {
    name[i] = F_SCHEMA_MARK;
  }

  forma_schema_name_get(types->runtime, type, name + i);

  f_schema_u8_write(out, (uint32)definition->definition_kind);
  f_schema_string_write(out, name);
  f_schema_u32_write(out, definition->size);

  switch (definition->definition_kind) {
  case FTDK_ALIAS:
    f_schema_u32_write(out, types->indices[definition->info.alias.alias_of]);
    f_schema_u8_write(out, definition->info.alias.strict);
    break;
  case FTDK_STRUCT:
  case FTDK_UNION:
    f_schema_u16_write(out, definition->info.t_struct.ordered_fields_count);
    for (i = 0U; i < definition->info.t_struct.ordered_fields_count; i++) {
      f_schema_field_write(out, definition->info.t_struct.ordered_fields + i,
                           types->indices[definition->info.t_struct.ordered_fields[i].type_definition_id]);
    }
    break;
  case FTDK_ENUM:
    f_schema_u16_write(out, definition->info.t_enum.values_count);
    for (i = 0U; i < definition->info.t_enum.values_count; i++) {
      f_schema_string_write(out, definition->info.t_enum.values[i].name);
      f_schema_u32_write(out, (uint32)definition->info.t_enum.values[i].value);
    }
    break;
  case FTDK_ARRAY:
    f_schema_u32_write(out, types->indices[definition->info.array.element]);
    f_schema_u32_write(out, definition->info.array.count);
    break;
  case FTDK_LIST:
    f_schema_u32_write(out, types->indices[definition->info.list.element]);
    break;
  case FTDK_REFERENCE:
    /* The width goes with the link, as one document can hold links of both. */
    f_schema_u32_write(out, types->indices[definition->info.reference.target]);
    f_schema_u8_write(out, definition->size);
    break;
  case FTDK_OPAQUE:
    f_schema_u32_write(out, definition->alignment);
    break;
  default:
    break;
  }
}

static uint32 f_schema_segment_find(const FormaHandle *handle, uint64 offset) {
  uint32 i;

  for (i = 0U; i < handle->segments_count && handle->segments[i].offset != offset; i++) {
  }

  return i;
}

/* The table a type's records are in, with the set that describes them, or NULL. */
static const FormaTable *f_schema_table_get(const FormaHandle *handle, uint32 type, const FormaSchemaTypes *program, const FormaSchemaTypes *stored,
                                            uint32 *out_type_index) {
  const FormaTable *table = handle->tables[type];

  if (table != NULL) {
    *out_type_index = program->indices[table->type];
  } else if (handle->stored_tables != NULL && handle->stored_tables[type] != NULL) {
    table           = handle->stored_tables[type];
    *out_type_index = stored->indices[table->stored_type];
  }

  return table;
}

static void f_schema_write(const FormaHandle *handle, FormaBytes *out) {
  FormaSchemaTypes program;
  FormaSchemaTypes stored;
  uint32           tables_count = 0U;
  uint32           type_index   = 0U;
  uint32           i;
  uint32           j;

  f_schema_types_create(&program, handle->runtime);
  f_schema_types_create(&stored, handle->stored_runtime != NULL ? handle->stored_runtime : handle->runtime);

  for (i = 0U; i < handle->tables_capacity; i++) {
    if (handle->tables[i] != NULL) {
      f_schema_type_visit(&program, NULL, (FormaTypeDefinitionID)i);
    } else if (handle->stored_tables != NULL && handle->stored_tables[i] != NULL) {
      f_schema_type_visit(&stored, &program, handle->stored_tables[i]->stored_type);
    }
  }

  f_schema_types_close(&stored, &program);
  f_schema_types_close(&program, NULL);

  for (i = 0U; i < stored.count; i++) {
    stored.indices[stored.ids[i]] = program.count + i;
  }

  f_schema_u32_write(out, program.count + stored.count);
  for (i = 0U; i < program.count; i++) {
    f_schema_type_write(out, &program, program.ids[i], 0U);
  }

  /* A stored type refers to its own set, whose indices are by now the file's. */
  for (i = 0U; i < stored.count; i++) {
    f_schema_type_write(out, &stored, stored.ids[i], f_schema_marks_count(&program, &stored, i));
  }

  for (i = 0U; i < handle->tables_capacity; i++) {
    tables_count += f_schema_table_get(handle, i, &program, &stored, &type_index) != NULL ? 1U : 0U;
  }

  f_schema_u32_write(out, tables_count);
  for (i = 0U; i < handle->tables_capacity; i++) {
    const FormaTable *table = f_schema_table_get(handle, i, &program, &stored, &type_index);

    if (table == NULL) {
      continue;
    }

    f_schema_u32_write(out, type_index);
    f_schema_u32_write(out, table->shift);
    f_schema_u64_write(out, table->slot_count);
    f_schema_u64_write(out, table->record_count);
    f_schema_u32_write(out, table->segments_count);

    for (j = 0U; j < table->segments_count; j++) {
      f_schema_u32_write(out, f_schema_segment_find(handle, table->segment_offsets[j]));
    }
  }

  f_schema_u32_write(out, handle->segments_count);
  for (i = 0U; i < handle->segments_count; i++) {
    f_schema_u64_write(out, handle->segments[i].size);
    f_schema_u8_write(out, handle->segments[i].kind);
  }

  f_schema_u64_write(out, handle->heap_bump);
  f_schema_u64_write(out, handle->heap_end);
  f_schema_u64_write(out, handle->heap_growth);
  for (i = 0U; i < F_HEAP_CLASSES; i++) {
    f_schema_u64_write(out, handle->heap_free[i]);
  }

  type_index = 0U;
  if (handle->has_root) {
    (void)f_schema_table_get(handle, handle->root_type, &program, &stored, &type_index);
  }

  f_schema_u8_write(out, handle->has_root);
  f_schema_u32_write(out, type_index);
  f_schema_u64_write(out, handle->has_root ? handle->root_index : 0U);

  f_schema_types_destroy(&program);
  f_schema_types_destroy(&stored);
}

NexusError *forma_schema_seal(FormaHandle *handle) {
  FormaBytes blob = {NULL, 0U, 0U};
  byte      *header;
  uint64     offset;

  /* Moving the metadata changes the segment list it describes, so it is written again. */
  for (;;) {
    NexusError *error;
    uint32      index;

    blob.size = 0U;
    f_schema_write(handle, &blob);

    if (handle->meta_segment != UINT32_MAX_VAL && blob.size <= handle->segments[handle->meta_segment].size) {
      break;
    }

    if (handle->meta_segment != UINT32_MAX_VAL) {
      handle->segments[handle->meta_segment].kind = FSK_FREE;
      handle->meta_segment                        = UINT32_MAX_VAL;
    }

    error = forma_storage_segment_add(handle, ((uint64)blob.size * 2U) + F_PAGE_SIZE, FSK_META, &index);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      nexus_memory_deallocate(blob.data);

      return error;
    }

    handle->meta_segment = index;
  }

  offset = handle->segments[handle->meta_segment].offset;
  nexus_memory_bytes_copy(blob.data, handle->segments[handle->meta_segment].memory, blob.size);
  forma_storage_dirty_mark(handle, offset, blob.size);

  header = handle->segments[0].memory;
  nexus_memory_bytes_copy(f_schema_magic, header, 8U);
  nexus_bits_uint32_to_bytes_lsb(header + 8, F_SCHEMA_VERSION);
  nexus_bits_uint32_to_bytes_lsb(header + 12, F_PAGE_SIZE);
  nexus_bits_uint64_to_bytes_lsb(header + 16, handle->identifier);
  nexus_bits_uint64_to_bytes_lsb(header + 24, handle->generation);
  nexus_bits_uint64_to_bytes_lsb(header + 32, handle->image_size);
  nexus_bits_uint64_to_bytes_lsb(header + 40, offset);
  nexus_bits_uint64_to_bytes_lsb(header + 48, blob.size);
  nexus_bits_uint64_to_bytes_lsb(header + 56, nexus_hash_xxh3_64(blob.data, blob.size));
  nexus_bits_uint64_to_bytes_lsb(header + F_SCHEMA_HEADER_CHECKED, nexus_hash_xxh3_64(header, F_SCHEMA_HEADER_CHECKED));
  forma_storage_dirty_mark(handle, 0U, F_PAGE_SIZE);

  nexus_memory_deallocate(blob.data);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* ---------------------------------------------------------------------------- */
/* READING                                                                      */
/* ---------------------------------------------------------------------------- */

void forma_schema_header_identify(byte *page, uint64 identifier) {
  nexus_bits_uint64_to_bytes_lsb(page + 16, identifier);
  nexus_bits_uint64_to_bytes_lsb(page + F_SCHEMA_HEADER_CHECKED, nexus_hash_xxh3_64(page, F_SCHEMA_HEADER_CHECKED));
}

NexusError *forma_schema_header_read(const byte *page, uint64 available, FormaHeader *out_header) {
  if (available < F_PAGE_SIZE || !nexus_memory_bytes_equal(page, f_schema_magic, 8U)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "not a Forma document");
  }

  if (nexus_bits_uint32_from_bytes_lsb(page + 8) != F_SCHEMA_VERSION || nexus_bits_uint32_from_bytes_lsb(page + 12) != F_PAGE_SIZE) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_UNSUPPORTED_VERSION, "the document was written by another version of Forma");
  }

  if (nexus_bits_uint64_from_bytes_lsb(page + F_SCHEMA_HEADER_CHECKED) != nexus_hash_xxh3_64(page, F_SCHEMA_HEADER_CHECKED)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "the header does not match its checksum");
  }

  out_header->identifier    = nexus_bits_uint64_from_bytes_lsb(page + 16);
  out_header->generation    = nexus_bits_uint64_from_bytes_lsb(page + 24);
  out_header->image_size    = nexus_bits_uint64_from_bytes_lsb(page + 32);
  out_header->meta_offset   = nexus_bits_uint64_from_bytes_lsb(page + 40);
  out_header->meta_size     = nexus_bits_uint64_from_bytes_lsb(page + 48);
  out_header->meta_checksum = nexus_bits_uint64_from_bytes_lsb(page + 56);

  if (out_header->image_size > available || out_header->image_size > F_IMAGE_SIZE_MAX || out_header->image_size % F_PAGE_SIZE != 0U ||
      out_header->meta_offset < F_PAGE_SIZE || out_header->meta_offset > out_header->image_size ||
      out_header->meta_size > out_header->image_size - out_header->meta_offset) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "the header describes more than the document holds");
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* A cursor over untrusted bytes; any read past the end sets failed and yields zero. */
typedef struct FormaSchemaReader {
  const byte *cursor;
  const byte *end;

  char   *strings; /* NUL-terminated copies */
  boolean failed;
} FormaSchemaReader;

static const byte *f_schema_take(FormaSchemaReader *reader, uint_large size) {
  static const byte nothing[8] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
  const byte       *at         = reader->cursor;

  if (reader->failed || size > (uint_large)(reader->end - reader->cursor)) {
    reader->failed = TRUE;

    return nothing;
  }

  reader->cursor += size;

  return at;
}

static uint32 f_schema_u8_read(FormaSchemaReader *reader) {
  return *f_schema_take(reader, 1U);
}

static uint32 f_schema_u16_read(FormaSchemaReader *reader) {
  return nexus_bits_uint16_from_bytes_lsb(f_schema_take(reader, 2U));
}

static uint32 f_schema_u32_read(FormaSchemaReader *reader) {
  return nexus_bits_uint32_from_bytes_lsb(f_schema_take(reader, 4U));
}

static uint64 f_schema_u64_read(FormaSchemaReader *reader) {
  return nexus_bits_uint64_from_bytes_lsb(f_schema_take(reader, 8U));
}

static void f_schema_string_skip(FormaSchemaReader *reader) {
  uint32 length = f_schema_u16_read(reader);

  if (length > (uint_large)(reader->end - reader->cursor)) {
    reader->failed = TRUE;

    return;
  }

  (void)f_schema_take(reader, length);
}

static const char *f_schema_string_read(FormaSchemaReader *reader) {
  uint32      length = f_schema_u16_read(reader);
  const byte *bytes;
  char       *string;

  if (reader->failed || length > (uint_large)(reader->end - reader->cursor)) {
    reader->failed = TRUE;

    return "";
  }

  bytes  = f_schema_take(reader, length);
  string = reader->strings;
  nexus_memory_bytes_copy(bytes, string, length);
  string[length] = '\0';
  reader->strings += length + 1U;

  return string;
}

typedef struct FormaSchemaEntry {
  FormaTypeDefinitionKind kind;
  const char             *name;
  uint32                  size;
  uint32                  argument; /* the original, element or target index, or an opaque's alignment */
  uint32                  count;    /* fields, values or array length; an alias's strictness */

  const byte *members; /* where the fields or values start */
  const byte *resume;  /* the first member whose type may still need defining */
  uint32      resumed; /* members before it */

  FormaTypeDefinitionID id;
  byte                  state; /* 0 untouched, 1 being defined, 2 defined */
} FormaSchemaEntry;

/* Steps over one field or enum value, returning its type index when it has one. */
static uint32 f_schema_member_skip(FormaSchemaReader *reader, FormaTypeDefinitionKind kind) {
  uint32 type_index = F_SCHEMA_NO_TYPE;
  uint32 flags;

  f_schema_string_skip(reader);

  if (kind == FTDK_ENUM) {
    (void)f_schema_u32_read(reader);

    return type_index;
  }

  type_index = f_schema_u32_read(reader);
  flags      = f_schema_u8_read(reader);

  if ((flags & F_SCHEMA_FIELD_MINIMUM) != 0U) {
    (void)f_schema_u64_read(reader);
  }

  if ((flags & F_SCHEMA_FIELD_MAXIMUM) != 0U) {
    (void)f_schema_u64_read(reader);
  }

  if ((flags & F_SCHEMA_FIELD_DEFAULT) != 0U) {
    f_schema_string_skip(reader);
  }

  if ((flags & F_SCHEMA_FIELD_UNIT) != 0U) {
    f_schema_string_skip(reader);
  }

  if ((flags & F_SCHEMA_FIELD_COMMENT) != 0U) {
    f_schema_string_skip(reader);
  }

  return type_index;
}

static boolean f_schema_entry_read(FormaSchemaReader *reader, FormaSchemaEntry *entry) {
  uint32 kind = f_schema_u8_read(reader);
  uint32 i;

  if (kind >= (uint32)FTDK_COUNT) {
    return FALSE;
  }

  entry->kind = (FormaTypeDefinitionKind)kind;
  entry->name = f_schema_string_read(reader);
  entry->size = f_schema_u32_read(reader);

  switch (entry->kind) {
  case FTDK_ALIAS:
  case FTDK_REFERENCE:
    /* The second is an alias's strictness, or a link's width. */
    entry->argument = f_schema_u32_read(reader);
    entry->count    = f_schema_u8_read(reader);
    break;
  case FTDK_STRUCT:
  case FTDK_UNION:
  case FTDK_ENUM:
    entry->count   = f_schema_u16_read(reader);
    entry->members = reader->cursor;
    entry->resume  = reader->cursor;
    for (i = 0U; i < entry->count && !reader->failed; i++) {
      (void)f_schema_member_skip(reader, entry->kind);
    }
    break;
  case FTDK_ARRAY:
    entry->argument = f_schema_u32_read(reader);
    entry->count    = f_schema_u32_read(reader);
    break;
  case FTDK_LIST:
  case FTDK_OPAQUE:
    entry->argument = f_schema_u32_read(reader);
    break;
  default:
    break;
  }

  if (reader->failed || nexus_strings_string_length_get(entry->name) > F_NAME_SIZE_MAX - 2U ||
      (entry->kind == FTDK_REFERENCE && entry->count != 4U && entry->count != 8U)) {
    return FALSE;
  }

  /* The marks that tell two types of one name apart do not count against its length. */
  for (i = 0U; entry->name[i] == F_SCHEMA_MARK; i++) {
  }

  return (boolean)(entry->name[i] != '\0' && nexus_strings_string_length_get(entry->name + i) <= F_NAME_LENGTH_MAX);
}

static NexusError *f_schema_corrupt(const char *what) {
  return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CORRUPT, "the document's %s is damaged", what);
}

/* The first index this entry needs defined before it can be, or F_SCHEMA_NO_TYPE. */
static uint32 f_schema_dependency_find(const FormaSchemaEntry *entries, uint32 count, FormaSchemaEntry *entry, FormaSchemaReader *reader) {
  if (entry->kind == FTDK_ALIAS || entry->kind == FTDK_ARRAY) {
    return entry->argument < count && entries[entry->argument].state != 2U ? entry->argument : F_SCHEMA_NO_TYPE;
  }

  if (entry->kind == FTDK_LIST || entry->kind == FTDK_REFERENCE) {
    /* Structs are declared up front, so a link to one never waits. */
    return entry->argument < count && entries[entry->argument].kind != FTDK_STRUCT && entries[entry->argument].state != 2U ? entry->argument
                                                                                                                           : F_SCHEMA_NO_TYPE;
  }

  if (entry->kind == FTDK_STRUCT || entry->kind == FTDK_UNION) {
    reader->cursor = entry->resume;

    while (entry->resumed < entry->count) {
      uint32 index = f_schema_member_skip(reader, entry->kind);

      if (index < count && entries[index].state != 2U) {
        return index;
      }

      entry->resume = reader->cursor;
      entry->resumed++;
    }
  }

  return F_SCHEMA_NO_TYPE;
}

/* A file name in the private registry is marked, so it never meets a built-in of another meaning. */
static void f_schema_name_mark(const char *name, char *out_marked) {
  out_marked[0] = F_SCHEMA_MARK;
  nexus_memory_bytes_copy(name, out_marked + 1, nexus_strings_string_length_get(name) + 1U);
}

static NexusError *f_schema_members_define(FormaRuntime *file, FormaSchemaEntry *entries, uint32 count, FormaSchemaEntry *entry,
                                           FormaSchemaReader *reader) {
  FormaStructFieldDefinition *fields;
  FormaFieldMetadata         *metadata;
  FormaEnumValueDefinition   *values;
  NexusError                 *error;
  char                        name[F_NAME_SIZE_MAX + 2U];
  uint32                      i;

  if (entry->count == 0U) {
    return entry->kind == FTDK_STRUCT ? NEXUS_PROGRAM_ERROR_SUCCESS() : f_schema_corrupt("type list");
  }

  reader->cursor = entry->members;
  f_schema_name_mark(entry->name, name);

  if (entry->kind == FTDK_ENUM) {
    values = (FormaEnumValueDefinition *)nexus_memory_allocate(entry->count * NEXUS_SIZEOF(*values));

    for (i = 0U; i < entry->count; i++) {
      values[i].name  = f_schema_string_read(reader);
      values[i].value = (int32)f_schema_u32_read(reader);
    }

    error = forma_runtime_type_definition_register_enum(file, name, values, (uint16)entry->count, &entry->id);
    nexus_memory_deallocate(values);

    return error;
  }

  fields   = (FormaStructFieldDefinition *)nexus_memory_allocate(entry->count * NEXUS_SIZEOF(*fields));
  metadata = (FormaFieldMetadata *)nexus_memory_allocate(entry->count * NEXUS_SIZEOF(*metadata));
  nexus_memory_bytes_clear(metadata, entry->count * NEXUS_SIZEOF(*metadata));
  error = NEXUS_PROGRAM_ERROR_SUCCESS();

  for (i = 0U; i < entry->count; i++) {
    uint32 index;
    uint32 flags;
    uint64 bits;

    fields[i].name     = f_schema_string_read(reader);
    index              = f_schema_u32_read(reader);
    flags              = f_schema_u8_read(reader);
    fields[i].metadata = (flags & F_SCHEMA_FIELD_METADATA) != 0U ? metadata + i : NULL;

    if (index >= count) {
      error = f_schema_corrupt("field list");
      break;
    }

    fields[i].type_definition_id = entries[index].id;

    if ((flags & F_SCHEMA_FIELD_MINIMUM) != 0U) {
      bits = f_schema_u64_read(reader);
      nexus_memory_bytes_copy(&bits, &metadata[i].minimum, 8U);
      metadata[i].has_minimum = TRUE;
    }

    if ((flags & F_SCHEMA_FIELD_MAXIMUM) != 0U) {
      bits = f_schema_u64_read(reader);
      nexus_memory_bytes_copy(&bits, &metadata[i].maximum, 8U);
      metadata[i].has_maximum = TRUE;
    }

    if ((flags & F_SCHEMA_FIELD_DEFAULT) != 0U) {
      metadata[i].default_value = f_schema_string_read(reader);
    }

    if ((flags & F_SCHEMA_FIELD_UNIT) != 0U) {
      metadata[i].unit = f_schema_string_read(reader);
    }

    if ((flags & F_SCHEMA_FIELD_COMMENT) != 0U) {
      metadata[i].comment = f_schema_string_read(reader);
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = entry->kind == FTDK_UNION ? forma_runtime_type_definition_register_union(file, name, fields, (uint16)entry->count, &entry->id)
                                      : forma_runtime_type_definition_register_struct(file, name, fields, (uint16)entry->count, &entry->id);
  }

  nexus_memory_deallocate(fields);
  nexus_memory_deallocate(metadata);

  return error;
}

static NexusError *f_schema_entry_define(FormaRuntime *file, FormaSchemaEntry *entries, uint32 count, FormaSchemaEntry *entry,
                                         FormaSchemaReader *reader) {
  NexusError *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  char        name[F_NAME_SIZE_MAX + 2U];

  if ((entry->kind == FTDK_ALIAS || entry->kind == FTDK_ARRAY || entry->kind == FTDK_LIST || entry->kind == FTDK_REFERENCE) &&
      entry->argument >= count) {
    return f_schema_corrupt("type list");
  }

  f_schema_name_mark(entry->name, name);

  switch (entry->kind) {
  case FTDK_PRIMITIVE:
    if (!forma_runtime_type_definition_id_find(file, entry->name, &entry->id) ||
        forma_runtime_type_get(file, entry->id)->definition_kind != FTDK_PRIMITIVE) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_UNSUPPORTED_VERSION, "the document uses the unknown type '%s'", entry->name);
    }
    break;
  case FTDK_ALIAS:
    error = forma_runtime_type_definition_register_alias(file, name, entries[entry->argument].id, (boolean)(entry->count != 0U), &entry->id);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && entry->count != 0U && nexus_strings_string_equals(entry->name, "boolean") &&
        entries[entry->argument].id == FBTD_UINT8) {
      FormaRuntimeTypeDefinition *definition = (FormaRuntimeTypeDefinition *)nexus_data_slabbed_list_at(file->type_definitions, entry->id);

      definition->is_boolean  = TRUE;
      definition->constrained = TRUE;
    }
    break;
  case FTDK_STRUCT:
  case FTDK_UNION:
  case FTDK_ENUM:
    error = f_schema_members_define(file, entries, count, entry, reader);
    break;
  case FTDK_ARRAY:
    if (entry->count == 0U) {
      return f_schema_corrupt("type list");
    }

    error = forma_runtime_type_definition_register_array(file, entries[entry->argument].id, entry->count, &entry->id);
    break;
  case FTDK_LIST:
    error = forma_runtime_type_definition_register_list(file, entries[entry->argument].id, &entry->id);
    break;
  case FTDK_REFERENCE:
    file->reference_size = entry->count;
    error                = forma_runtime_type_definition_register_reference(file, entries[entry->argument].id, &entry->id);
    break;
  case FTDK_OPAQUE: {
    FormaOpaqueDescriptor descriptor;

    nexus_memory_bytes_clear(&descriptor, NEXUS_SIZEOF(descriptor));
    descriptor.name      = name;
    descriptor.size      = entry->size;
    descriptor.alignment = entry->argument;
    error                = forma_runtime_type_definition_register_opaque(file, &descriptor, &entry->id);
    break;
  }
  default:
    break;
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && forma_runtime_type_get(file, entry->id)->size != entry->size) {
    return f_schema_corrupt("type layout");
  }

  return error;
}

/* Registers the document's types, each after what it holds. */
static NexusError *f_schema_types_read(FormaRuntime *file, FormaSchemaReader *reader, FormaSchemaEntry *entries, uint32 count) {
  uint32     *stack;
  NexusError *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint32      depth;
  uint32      i;

  for (i = 0U; i < count; i++) {
    if (!f_schema_entry_read(reader, entries + i)) {
      return f_schema_corrupt("type list");
    }
  }

  for (i = 0U; i < count; i++) {
    if (entries[i].kind == FTDK_STRUCT) {
      char name[F_NAME_SIZE_MAX + 2U];

      f_schema_name_mark(entries[i].name, name);
      error = forma_runtime_type_definition_declare_struct(file, name, &entries[i].id);
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }
    }
  }

  stack = (uint32 *)nexus_memory_allocate((count + 1U) * NEXUS_SIZEOF(*stack));

  for (i = 0U; i < count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    if (entries[i].state == 2U) {
      continue;
    }

    depth            = 0U;
    stack[depth++]   = i;
    entries[i].state = 1U;

    while (depth > 0U) {
      const byte       *after      = reader->cursor;
      FormaSchemaEntry *entry      = entries + stack[depth - 1U];
      uint32            dependency = f_schema_dependency_find(entries, count, entry, reader);

      if (dependency != F_SCHEMA_NO_TYPE) {
        if (entries[dependency].state == 1U) {
          error = f_schema_corrupt("type list");
          break;
        }

        entries[dependency].state = 1U;
        stack[depth++]            = dependency;
      } else {
        error = f_schema_entry_define(file, entries, count, entry, reader);
        if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
          break;
        }

        entry->state = 2U;
        depth--;
      }

      reader->cursor = after;
    }
  }

  nexus_memory_deallocate(stack);

  return error;
}

static NexusError *f_schema_table_read(FormaHandle *handle, FormaSchemaReader *reader, const FormaSchemaEntry *entries, uint32 count,
                                       uint32 *segment_indices, uint32 *out_segments_count) {
  FormaTable *table;
  NexusError *error;
  uint32      type_index = f_schema_u32_read(reader);
  uint32      shift      = f_schema_u32_read(reader);
  uint64      slot_count = f_schema_u64_read(reader);
  uint64      record_count;
  uint32      segments_count;
  uint32      i;

  record_count   = f_schema_u64_read(reader);
  segments_count = f_schema_u32_read(reader);

  if (!reader->failed && slot_count > F_TABLE_SLOTS_MAX) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_CAPACITY, "a table of %llu records needs a build with 64-bit record numbers",
                                       (unsigned long long)slot_count);
  }

  if (reader->failed || type_index >= count || entries[type_index].kind != FTDK_STRUCT || shift > F_TABLE_SHIFT_MAX || record_count > slot_count ||
      segments_count > F_TABLE_SEGMENTS_MAX || ((((uint64)1U << segments_count) - 1U) << shift) < slot_count ||
      forma_storage_table_find(handle, entries[type_index].id) != NULL) {
    return f_schema_corrupt("table list");
  }

  error = forma_storage_table_ensure(handle, entries[type_index].id, &table);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  /* A segment's size must not wrap, or a short one could pass for it. */
  if (segments_count > 0U && ((uint64)1U << (shift + segments_count - 1U)) > F_IMAGE_SIZE_MAX / table->stride) {
    return f_schema_corrupt("table list");
  }

  table->stored_type    = entries[type_index].id;
  table->shift          = shift;
  table->slot_count     = (FormaRecordIndex)slot_count;
  table->record_count   = (FormaRecordIndex)record_count;
  table->segments_count = segments_count;

  for (i = 0U; i < segments_count; i++) {
    segment_indices[(*out_segments_count)++] = f_schema_u32_read(reader);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_schema_read(FormaHandle *handle, const FormaHeader *header, const byte *metadata) {
  FormaSchemaReader reader;
  FormaSchemaEntry *entries         = NULL;
  uint32           *segment_indices = NULL;
  FormaTable      **tables          = NULL;
  NexusError       *error;
  char             *strings;
  uint64            offset;
  uint64            root_index;
  uint32            count;
  uint32            tables_count;
  uint32            table_segments_count = 0U;
  uint32            segments_count;
  uint32            root_index_type;
  uint32            i;
  uint32            j;
  uint32            next;

  /* Every string takes two length bytes and needs one for its terminator. */
  strings       = (char *)nexus_memory_allocate((uint_large)header->meta_size + 1U);
  reader.cursor = metadata;
  reader.end    = metadata + header->meta_size;
  reader.failed = FALSE;

  /* Each string is copied once: names with their entry, member strings when the type is defined. */
  reader.strings = strings;

  count = f_schema_u32_read(&reader);

  if (reader.failed || count > FORMA_TYPE_DEFINITIONS_REGISTERED_MAX || count > header->meta_size / 8U) {
    nexus_memory_deallocate(strings);

    return f_schema_corrupt("type list");
  }

  entries = (FormaSchemaEntry *)nexus_memory_allocate((count + 1U) * NEXUS_SIZEOF(*entries));
  nexus_memory_bytes_clear(entries, (count + 1U) * NEXUS_SIZEOF(*entries));

  error = f_schema_types_read(handle->runtime, &reader, entries, count);

  tables_count = f_schema_u32_read(&reader);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && (reader.failed || tables_count > count)) {
    error = f_schema_corrupt("table list");
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    segment_indices = (uint32 *)nexus_memory_allocate(((uint_large)tables_count * F_TABLE_SEGMENTS_MAX + 1U) * NEXUS_SIZEOF(*segment_indices));
    tables          = (FormaTable **)nexus_memory_allocate(((uint_large)tables_count + 1U) * NEXUS_SIZEOF(*tables));

    for (i = 0U; i < tables_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
      FormaSchemaReader peek = reader;
      uint32            type_index;

      type_index = f_schema_u32_read(&peek);
      error      = f_schema_table_read(handle, &reader, entries, count, segment_indices, &table_segments_count);

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        tables[i] = forma_storage_table_find(handle, entries[type_index].id);
      }
    }
  }

  segments_count = f_schema_u32_read(&reader);
  offset         = 0U;

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && (reader.failed || segments_count > header->image_size / F_PAGE_SIZE)) {
    error = f_schema_corrupt("segment list");
  }

  for (i = 0U; i < segments_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    FormaSegment segment;

    segment.offset = offset;
    segment.size   = f_schema_u64_read(&reader);
    segment.kind   = f_schema_u8_read(&reader);
    segment.memory = handle->mapping + offset;
    segment.owned  = FALSE;

    if (reader.failed || segment.size == 0U || segment.size % F_PAGE_SIZE != 0U || segment.size > header->image_size - offset ||
        segment.kind >= (uint32)FSK_COUNT || (segment.kind == FSK_HEADER) != (i == 0U)) {
      error = f_schema_corrupt("segment list");
      break;
    }

    forma_storage_segment_attach(handle, &segment);

    if (segment.offset == header->meta_offset && segment.kind == FSK_META && header->meta_size <= segment.size) {
      handle->meta_segment = i;
    }

    offset += segment.size;
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && (offset != header->image_size || handle->meta_segment == UINT32_MAX_VAL)) {
    error = f_schema_corrupt("segment list");
  }

  /* Each table segment must be a distinct record segment of exactly its size. */
  next = 0U;

  for (i = 0U; i < tables_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    FormaTable *table = tables[i];

    for (j = 0U; j < table->segments_count; j++) {
      uint32 index = segment_indices[next++];
      if (index >= handle->segments_count || handle->segments[index].kind != FSK_RECORDS ||
          handle->segments[index].size != forma_storage_table_segment_size_get(table, j)) {
        error = f_schema_corrupt("table list");
        break;
      }

      handle->segments[index].kind = FSK_COUNT; /* taken, until all tables are placed */
      table->segment_offsets[j]    = handle->segments[index].offset;
      table->segments[j]           = handle->segments[index].memory;
    }
  }

  for (i = 0U; i < handle->segments_count; i++) {
    if (handle->segments[i].kind == FSK_COUNT) {
      handle->segments[i].kind = FSK_RECORDS;
    }
  }

  handle->heap_bump   = f_schema_u64_read(&reader);
  handle->heap_end    = f_schema_u64_read(&reader);
  handle->heap_growth = f_schema_u64_read(&reader);

  for (i = 0U; i < F_HEAP_CLASSES; i++) {
    handle->heap_free[i] = f_schema_u64_read(&reader);
  }

  handle->has_root   = (boolean)(f_schema_u8_read(&reader) != 0U);
  root_index_type    = f_schema_u32_read(&reader);
  root_index         = f_schema_u64_read(&reader);
  handle->root_index = (FormaRecordIndex)root_index;

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    if (reader.failed || handle->heap_bump > handle->heap_end || handle->heap_bump % F_HEAP_UNIT != 0U ||
        (handle->heap_bump < handle->heap_end && !forma_storage_heap_range_is(handle, handle->heap_bump, handle->heap_end - handle->heap_bump)) ||
        handle->heap_growth < F_HEAP_SEGMENT_FIRST || handle->heap_growth > F_HEAP_SEGMENT_GROWTH) {
      error = f_schema_corrupt("heap state");
    } else if (handle->has_root) {
      if (root_index_type >= count || root_index > F_TABLE_SLOTS_MAX) {
        error = f_schema_corrupt("root");
      } else {
        handle->root_type = entries[root_index_type].id;
      }
    }
  }

  if (tables != NULL) {
    nexus_memory_deallocate((void *)tables);
    nexus_memory_deallocate(segment_indices);
  }

  nexus_memory_deallocate(entries);
  nexus_memory_deallocate(strings);

  return error;
}

/* ---------------------------------------------------------------------------- */
/* ADOPTING                                                                     */
/* ---------------------------------------------------------------------------- */

void forma_schema_name_get(const FormaRuntime *runtime, FormaTypeDefinitionID type, char *out_name) {
  const char *name    = forma_runtime_type_get(runtime, type)->definition_name;
  uint32      written = 0U;

  for (; *name != '\0' && written < F_NAME_SIZE_MAX + 31U; name++) {
    if (*name != F_SCHEMA_MARK) {
      out_name[written++] = *name;
    }
  }

  out_name[written] = '\0';
}

static NexusError *f_schema_adopt(FormaRuntime *client, const FormaRuntime *file, FormaTypeDefinitionID file_type, uint32 depth,
                                  FormaTypeDefinitionID *out_type) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(file, file_type);
  NexusError                       *error      = NEXUS_PROGRAM_ERROR_SUCCESS();
  FormaTypeDefinitionID             argument;
  char                              name[F_NAME_SIZE_MAX + 32U];
  uint32                            i;

  if (depth >= F_VALUE_DEPTH_MAX) {
    return f_schema_corrupt("type list");
  }

  forma_schema_name_get(file, file_type, name);

  if (forma_runtime_type_definition_id_find(client, name, out_type)) {
    return error;
  }

  switch (definition->definition_kind) {
  case FTDK_ALIAS:
    error = f_schema_adopt(client, file, definition->info.alias.alias_of, depth + 1U, &argument);
    return error->code != GLOBAL_NEXUS_ERROR_SUCCESS
               ? error
               : forma_runtime_type_definition_register_alias(client, name, argument, definition->info.alias.strict, out_type);
  case FTDK_ARRAY:
    error = f_schema_adopt(client, file, definition->info.array.element, depth + 1U, &argument);
    return error->code != GLOBAL_NEXUS_ERROR_SUCCESS
               ? error
               : forma_runtime_type_definition_register_array(client, argument, definition->info.array.count, out_type);
  case FTDK_LIST:
    error = f_schema_adopt(client, file, definition->info.list.element, depth + 1U, &argument);
    return error->code != GLOBAL_NEXUS_ERROR_SUCCESS ? error : forma_runtime_type_definition_register_list(client, argument, out_type);
  case FTDK_REFERENCE:
    error = f_schema_adopt(client, file, definition->info.reference.target, depth + 1U, &argument);
    return error->code != GLOBAL_NEXUS_ERROR_SUCCESS ? error : forma_runtime_type_definition_register_reference(client, argument, out_type);
  case FTDK_ENUM:
    return forma_runtime_type_definition_register_enum(client, name, definition->info.t_enum.values, definition->info.t_enum.values_count, out_type);
  case FTDK_OPAQUE: {
    FormaOpaqueDescriptor descriptor = definition->info.opaque;

    descriptor.name = name;

    return forma_runtime_type_definition_register_opaque(client, &descriptor, out_type);
  }
  case FTDK_STRUCT:
  case FTDK_UNION: {
    FormaStructFieldDefinition *fields;
    uint16                      fields_count = definition->info.t_struct.ordered_fields_count;

    /* Declared first, so a list or link inside it can lead back. */
    if (definition->definition_kind == FTDK_STRUCT) {
      error = forma_runtime_type_definition_declare_struct(client, name, out_type);
      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || fields_count == 0U) {
        return error;
      }
    }

    fields = (FormaStructFieldDefinition *)nexus_memory_allocate(fields_count * NEXUS_SIZEOF(*fields));

    for (i = 0U; i < fields_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
      fields[i] = definition->info.t_struct.ordered_fields[i];
      error     = f_schema_adopt(client, file, fields[i].type_definition_id, depth + 1U, &fields[i].type_definition_id);
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = definition->definition_kind == FTDK_UNION ? forma_runtime_type_definition_register_union(client, name, fields, fields_count, out_type)
                                                        : forma_runtime_type_definition_register_struct(client, name, fields, fields_count, out_type);
    }

    nexus_memory_deallocate(fields);

    return error;
  }
  default:
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_UNSUPPORTED_VERSION, "the document uses the unknown type '%s'", name);
  }
}

NexusError *forma_schema_types_adopt(FormaRuntime *client, const FormaRuntime *file, FormaTypeDefinitionID file_type,
                                     FormaTypeDefinitionID *out_type) {
  return f_schema_adopt(client, file, file_type, 0U, out_type);
}
