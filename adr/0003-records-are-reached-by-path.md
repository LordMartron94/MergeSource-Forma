# 0003. Records are reached by path, and declarations are the schema

## Status
Proposed

## Context and Problem Statement
Compared with Marshal, using Forma took more setup and lost information.
Declaring types, finding the type by name and resolving each field came before
the first write. Numbers went through `real64`, so large integers lost digits.
A record borrowed for reading had no typed access, text and lists needed casts,
every list call needed the list's type ID, and a union's value had to be located
from its type definition.

## Decision Drivers
- As little code as possible to set up a data structure and use it.
- No value may change on its way through the interface.
- Loops over many records must not pay for the convenience.

## Considered Options
For everyday access:
- A record handle, and calls that take a path from it.
- Resolved fields only, with the typed calls fixed.
- The client's own C struct over the record.

For setup:
- The declaration call returns the type.
- One call that declares and opens or creates a document.
- A document that owns a private runtime.

## Decision Outcome
Paths on a record, and a declaration call that returns the last struct it
defines. A path needs no resolve step and no list type ID. Resolved `FormaField`
calls stay, with the same fixes, for loops. The declaration call gains one
argument and no new concept, and documents keep sharing types through one
runtime.

So that a C string is enough to state a schema, the parser also takes `T name[]`
as a growable list, structs, unions and enums declared where they are used
(named `Owner_member` without a tag) and `#define` constants.

### Pros and Cons of the Options
**Paths.** Shortest to write; appending, the last element and union variants are
spelled in the path. Every call scans field names, and a misspelt path is only
found when the call runs.

**Resolved fields only.** One less layer and nothing to look up in a loop. One
line of setup for every field.

**Client struct.** No calls at all for scalars. The struct is written twice
unless generated, and nothing checks a cast.

**Declare and open in one, or a private runtime.** Fewer lines still. Another
way to open a document, and with a private runtime no types shared between
documents.

## Consequences
- `forma_field_number_get` and `_set` are replaced by `int`, `uint` and `real`
  calls, and `forma_parser_declarations_register` takes an `out_type` argument.
- A wrong path is a programmer error found at run time: it asserts in developer
  builds, and elsewhere a read returns zero and a write an error.
- A schema change that turns an integer into a real too narrow for a stored
  value is now reported as lost data.
- `T name[]` declarations do not compile as C; `list<T>` users who share a header
  with C keep `FORMA_LIST`.

## Related Decisions (optional)
[0001-documents-are-their-file-format](./0001-documents-are-their-file-format.md),
[0002-one-type-system-with-opaque-custom-types](./0002-one-type-system-with-opaque-custom-types.md)
