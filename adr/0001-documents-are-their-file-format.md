# 0001. A document in memory is its file format

## Status
Proposed

## Context and Problem Statement
Forma holds data that programs keep: AI engine memory and program files now,
exchange with others later. Something has to decide what such data looks like
while it is being changed and what it looks like on disk. Marshal keeps native
values in memory and serialises them; a save costs time in proportion to the
document and a load builds everything again.

## Decision Drivers
- Changing one value in a large document should not cost rewriting it.
- Opening should not cost decoding, checking or indexing every value: documents may be far larger than memory.
- A crash must leave the previous commit or the new one, never a mixture.
- A document must be readable and editable on other architectures.

## Considered Options
- Native structures in memory, serialised to a separate format.
- One layout for both: offsets instead of pointers, mapped, journaled commits.
- A memory-mapped image with no commit step, written through as it changes.

## Decision Outcome
One layout for both. Records sit at fixed offsets in per-type tables, text and
lists in a heap addressed by block number, so the bytes mean the same wherever
they are loaded. Opening maps the file privately. A commit journals the changed
pages, then writes them in place; a new document, or one whose types changed,
is written whole beside the old file and renamed over it.

File order is little-endian. A big-endian machine swaps the image after opening
and around each commit; builds with `FORMA_FORCE_BYTE_SWAP` exercise that path
on a little-endian machine.

### What opening checks
Opening verifies by default only what it costs no record to verify: the header,
the types and the segment and table lists. Every later access is bounds-checked
against the segments, so damaged values give wrong results or errors, never a
memory fault. Full verification is asked for, for documents from others.
Verifying everything by default was the alternative; it makes opening a
document proportional to its size.

### Stored types that differ from registered ones
Types are stored with the document and matched to the registered ones by name.
A table whose stored type differs is converted in memory when first used:
fields match by name, numbers convert, new fields take their defaults. The
document may then commit and save holding both definitions. A conversion that
drops data is committed only if the caller allowed it, and is known only once
the table has converted. Versioned migration functions were the alternative;
they put work on every change of a type. Converting all tables on opening was
the other; it makes every open of an older document proportional to its size.

### Widths
A text or list value is twelve bytes: a 64-bit block number and a 32-bit length,
aligned to four. A record number is 32 bits, or 64 when built with
`FORMA_INDEX_64`; a file records the width of its links, and the other build
converts them as it converts any changed type.

### Layout belongs to the type system
The type registry decides size, alignment and offsets from the declarations
alone, and calls nothing of the file or text-format systems. A file records each
type's size only to be refused when it differs. `forma.h` states the rules, so
another language can lay its own types over records from a type's description.
### Pros and Cons of the Options
**Serialise.** Free choice of memory layout, compact files. Every load and save
is proportional to the document.

**One layout.** No decoding, opening independent of the number of records,
commits proportional to what changed. Readers of others' files must ask for
verification, and unused space stays until `save_as`.

**Written through.** Least code. A crash leaves a half-made change.

## Consequences
- Values are read and written where they lie; generated C structs can be laid
  over records.
- A document from elsewhere is untrusted input to the allocator, so the
  allocator checks what it takes from the file, and full verification checks
  the heap and free lists as well as values.
- Memory follows what is touched: maps reserve nothing, the verification and
  dirty-page bitmaps are sparse, and a segment is never built to be read.
- Segments of 2 MiB and more ask for large pages, which halves the cost of
  random reads and can make a first touch wait for memory compaction.
- Layout is part of the file format: it must be the same on every compiler, so
  Forma computes it and generated headers assert it.
- A big-endian machine pays for the whole document on open and commit, so the
  cost rule above holds on little-endian machines only.
- Durability is that of the last commit; there is no log of earlier ones.

## Related Decisions (optional)
[0002-one-type-system-with-opaque-custom-types](./0002-one-type-system-with-opaque-custom-types.md)
