# 0002. One type system, extended by opaque custom types

## Status
Proposed

## Context and Problem Statement
Marshal supports a fixed list of types with a hand-written conversion between
pairs of them. Client programs have types of their own (identifiers, vectors,
fixed-point numbers) that Forma cannot know in advance.

## Decision Drivers
- A client must be able to store its own types without changing Forma.
- Stored, converted, printed and byte-swapped values need one description each,
  not one routine per pair of types.

## Considered Options
- A fixed set of types.
- `register_primitive`: a name that stands for a type Forma knows nothing about.
- Opaque types: size, alignment and optional hooks.

## Decision Outcome
Opaque types. A registration gives size, alignment (1, 2, 4 or 8) and hooks for
to/from number, to/from text, validation and byte swapping. Conversion goes
through number or text, so a new type needs its own hooks and nothing per other
type. Without hooks the value is copied as bytes.

This replaces the first draft's `register_primitive`, which stated no size and
so could not be stored. Field counts are 16-bit, `real` is an alias of whichever
width Nexus's `f_real` has, and names are limited to 200 bytes.

### Pros and Cons of the Options
**Fixed set.** Every conversion can be tuned. Client types must be encoded as
something else, losing their meaning in the file.

**Name only.** Simple. Nothing can be stored, converted or printed.

**Opaque with hooks.** Open-ended at a constant cost per type. Conversion
between two custom types passes through a number or text, which can lose
precision and is slower than a direct routine.

## Consequences
- A document with a custom type opens without its hooks, but the value is then
  only bytes: it cannot be converted, printed as anything but hex, or swapped.
- A custom type without a byte-swap hook is not portable across byte orders.
- An opaque value may not hold pointers, text or lists.

## Related Decisions (optional)
[0001-documents-are-their-file-format](./0001-documents-are-their-file-format.md)
