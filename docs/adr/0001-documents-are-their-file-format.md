# A document in memory is its file format

Forma should open documents larger than memory and commit small changes
without rewriting every record. Map the file privately, address records by
fixed offsets in per-type tables and address text and lists by heap block
number. Journal changed pages before writing them in place so recovery
preserves either the previous commit or the new one.

## Considered Options

Separate serialization permits compact files but rebuilds every record
on load and rewrites the document on save. Writing changes straight through
the mapping could leave a partial update after a crash. Verifying every
value or converting every old table on open would also require a full scan.

## Consequences

- Write new documents and changes to type definitions to a separate file,
  then rename it into place. Only the last commit is durable. Unused space
  remains until `save_as`.
- Check the header, types, segments and table lists on open. Bounds-check
  later accesses and validate allocator inputs. Corrupt values can produce
  errors or incorrect results, so request full verification of values,
  heap and free lists for documents from other sources.
- Match stored and registered types by name. Convert a table on first use,
  matching fields by name, converting numbers and defaulting new fields.
  This avoids a migration routine for every type change. Both definitions
  can coexist. Data loss becomes apparent at conversion and requires caller
  permission before commit.
- The [type system in 0002](./0002-one-type-system-with-opaque-custom-types.md)
  computes layout from declarations. Reject inconsistent stored sizes and
  assert layout in generated C headers so structs can overlay records.
  Text and list references occupy 12 bytes aligned to four, with a 64-bit
  block number and 32-bit length. Files record the link width so 32-bit and
  `FORMA_INDEX_64` builds can convert between widths.
- Files use little-endian order. Big-endian hosts swap the whole image on
  open and around each commit. `FORMA_FORCE_BYTE_SWAP` exercises this path
  on little-endian hosts.
- Sparse verification and dirty-page bitmaps keep memory use tied to pages
  touched. Requesting large pages for segments of at least 2 MiB can speed
  random reads but delay first access during memory compaction.
