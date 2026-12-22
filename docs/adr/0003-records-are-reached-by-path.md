# Records are reached by path, and declarations are the schema

Use paths from a record for everyday access and keep resolved `FormaField`
calls for loops that should avoid repeated name lookups. Give integers,
unsigned integers and reals separate accessors so large integers survive
without rounding through `real64`. Return the last declared struct’s type
through `forma_parser_declarations_register`’s `out_type` argument so callers
can use a schema immediately and share a runtime across documents.

## Considered Options

Resolved fields alone require setup for each field. Overlaying a client
struct on the [record layout in 0001](./0001-documents-are-their-file-format.md)
requires duplicate declarations or generation and leaves casts unchecked.
Combining registration and opening adds another way to open a document.
A private runtime per document prevents type sharing.

## Consequences

- Paths express appends, last elements and union variants without a list
  type ID. A wrong path asserts in developer builds. Elsewhere a read
  returns zero and a write returns an error.
- The `int`, `uint` and `real` calls replace `forma_field_number_get` and
  `forma_field_number_set`. The [type conversions in 0002](./0002-one-type-system-with-opaque-custom-types.md)
  must report data loss when a schema change converts an integer to a real
  too narrow to represent its value.
- Schema strings accept `#define` constants, inline structs, unions and
  enums, and growable lists written as `T name[]`. Untagged inline types
  take the name `Owner_member`. Use `FORMA_LIST` for growable lists in
  headers shared with C.
