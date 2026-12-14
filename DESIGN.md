# Forma

## System Design
In here I will explain the blueprint of the system using Luhmann's functionally differentiated systems theory.
Note that this section is not meant to be eternalized in stone, but can be iteratively improved during development.

### 1. System/Environment Distinction
Forma owns what data is called, how it is laid out and how it changes shape: type definitions, the documents
holding records of them, the text form of both, and conversion to and from client structs.

The environment holds everything else:
- Memory, files, maps, locks, errors, hashing and text belong to Nexus. Forma uses them.
- Logging belongs to Echo.
- What a record means belongs to the client.
- Queries, indexes, relations between records beyond a stored reference, and concurrent writers are not Forma's.
- Sending documents over a network is not Forma's; `forma_handle_image_write` gives the bytes.

### 2. Operational Code (Binary Distinction)
`described / undescribed`. A byte belongs to a document only when a registered type says what it is.

### 3. System Programs (Rules and Routines)
- A document holds offsets and block numbers, never pointers, and carries its own types.
- The type system alone decides layout, the same on every machine; file order is little-endian. Files, text, journals
  and generated code follow it, which makes it the one description other languages need to put types over records.
- A record keeps its index until removed, and appending does not move records.
- A commit is all or nothing.
- Stored types are matched to registered ones by name; losing data needs the caller's permission.
- Opening costs what the header, the types and the table list cost, never what the records cost. Verifying every value
  is asked for, and is meant for documents from others.
- Nothing is built per record or per block at opening; what is needed is made when first used.

### 4. Internal Differentiation
One system per file, `src/f_<system>.c`.

| System | Responsibility |
|---|---|
| runtime | type registry, layout, defaults; calls no file or text-format system |
| storage | segments, record tables' memory, the text and list heap |
| table, list, union, string, field, record | reading and changing values |
| schema | types and bookkeeping as stored in a document |
| handle, journal | opening, committing, locking, recovery |
| verify | checking an untrusted document; byte order |
| transform | converting between type versions and to client structs |
| lexer, parser, format | C declarations and the text form of documents |
| codegen | a C header of structs and accessors from registered types |

### 5. Autopoietic Execution (Internal Communication)
A document is a run of page-sized segments: a header, a metadata segment (types, tables, segment list, allocator
state, root), record table segments and heap segments. A commit that grows the file writes the new pages first,
journals the changed old ones, then applies them; the header's generation ties a journal to the state it follows.

### 6. Structural Coupling (API and Interfaces)
`forma.h` is the whole interface. Types come from C declarations or registration calls; values are reached by path
from a record, by resolved fields or through generated structs; custom types are coupled by their hooks.

Three things a client should know:
- Opening a document registers the types it names that the runtime lacks. A program reading files from strangers
  should open them with a runtime it can throw away.
- The default open checks the structure only. Damage inside values then surfaces when they are used, never as a memory
  fault, so ask for full verification of a document from someone else. It accepts lists nested at most 4096 deep.
- A table of an older type converts when first used, so lost data is reported from then on.

## Decisions
- [0001-documents-are-their-file-format](./adr/0001-documents-are-their-file-format.md)
- [0002-one-type-system-with-opaque-custom-types](./adr/0002-one-type-system-with-opaque-custom-types.md)
