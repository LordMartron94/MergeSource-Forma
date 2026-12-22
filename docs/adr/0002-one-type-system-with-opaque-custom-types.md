# One type system, extended by opaque custom types

Clients need to store identifiers, vectors and other types unknown to Forma
without adding a conversion for every pair of types. Register each opaque
type with its size, alignment of 1, 2, 4 or 8 bytes and optional hooks for
numeric and text conversion, validation and byte swapping. These dimensions
let the registry compute the [document layout in 0001](./0001-documents-are-their-file-format.md).

## Considered Options

A fixed type set allows tuned conversions but loses the identity of client
types in the file. The original `register_primitive` draft supplied only a
name, leaving Forma unable to determine how many bytes to store.

## Consequences

- Converting through a number or text can cost time and precision compared
  with direct conversion. Without hooks a document still opens, but Forma
  can only copy opaque bytes and display them as hex. Portability across
  byte orders requires a byte-swap hook.
- Opaque values cannot contain pointers, text or lists. Field counts use
  16 bits, names are limited to 200 bytes and `real` follows Nexus’s
  `f_real` width.
