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
- Opening should not cost decoding every value.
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

### Stored types that differ from registered ones
Types are stored with the document and matched to the registered ones by name.
Where they differ, records are converted in memory on opening: fields match by
name, numbers convert, new fields take their defaults. A conversion that drops
data is committed only if the caller allowed it. Versioned migration functions
were the alternative; they put work on every change of a type.

### Pros and Cons of the Options
**Serialise.** Free choice of memory layout, compact files. Every load and save
is proportional to the document.

**One layout.** No decoding, commits proportional to what changed. Readers of
others' files must verify them, and unused space stays until `save_as`.

**Written through.** Least code. A crash leaves a half-made change.

## Consequences
- Values are read and written where they lie; generated C structs can be laid
  over records.
- A document from elsewhere is untrusted input to the allocator, so full
  verification (the default) checks the heap and free lists as well as values.
- Layout is part of the file format: it must be the same on every compiler, so
  Forma computes it and generated headers assert it.
- A big-endian machine pays for the whole document on open and commit.
- Durability is that of the last commit; there is no log of earlier ones.

## Related Decisions (optional)
[0002-one-type-system-with-opaque-custom-types](./0002-one-type-system-with-opaque-custom-types.md)
