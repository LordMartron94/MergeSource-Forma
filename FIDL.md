# Forma Interface Definition Language (FIDL)

**Language and compiler specification — proposed version 1.0, expanded (Logos frontend, Proteus emitter plugins and provider-side bootstrap)**

## 1. Ownership and scope

Forma owns the definition, representation and transformation of interfaces across systemic boundaries. `Forma::Interface` describes native interfaces and generates their declarations and foreign-language bindings. The native library owns the implementation and execution of its operations.

FIDL is a declaration language, not an implementation language or a design-by-contract system. Its purpose is to supply the minimum information required to generate correct native declarations and safe, efficient bindings.

### Goals

- One authoritative, language-independent source of public interface declarations.
- Bidirectional interoperability: consumer bindings and provider/export scaffolding share the same logical interface. Initial implementation support is C providers and C/CPython consumers; non-C providers are a required subsequent implementation milestone.
- Simple syntax, namespacing, import/export, reusable types and finite declaration specialization.
- Native layout by default, with explicit layout constraints where required.
- Ahead-of-time generation, direct native calls and zero-copy buffer interoperability.
- Explicit memory representation, ownership and lifetime information where the signature alone is insufficient.
- Support for externally linked functions, header-defined static functions, constants and typed macro-backed operations.
- A Logos grammar shared by compilation and editor tooling, including Genesis LSP integration and Sublime Text syntax generation.
- Dynamically loaded code-generation backends through Proteus, without changes to FIDL or the compiler core when adding a backend.
- No mandatory dependency on Forma, Logos, Genesis or Proteus at runtime in generated bindings.

### Non-goals

FIDL does not describe algorithms, function preconditions, postconditions, domain restrictions, numerical validity, business rules, synchronization implementations or exception policies. It does not duplicate native input validation, translate assertions into exceptions, establish a universal ABI, infer ownership from C, or guarantee that arbitrary native implementations are memory-safe.

For example, whether interpolation accepts non-finite numbers, whether a matrix is positive definite, or whether a divisor is zero is the implementation's concern. These requirements may appear in prose documentation but do not generate checks. A binding can still fail before native entry if a value cannot be represented in the native type, a handle has been released, or a buffer cannot safely supply the memory described by its arguments. These checks protect the *translation boundary*, not the algorithm. A native assertion may terminate the entire host process; generated bindings do not promise otherwise.

### Architecture

```text
FIDL grammar (Logos) --> Genesis LSP / Sublime syntax
         |
FIDL modules --> Logos lexer/parser --> semantic interface IR
                                             |
                           build configuration + native manifest
                                             |
                                     resolved interface
                                             |
                               Forma backend host (Proteus)
                              /              |             \
                       C backend       Python backend    docs backend
                           |                 |
                       C header       CPython extension source
                           +-----------------+
                                  native compiler / linker
```

FIDL describes the logical interface. The native build profile selects configuration and ABI. The native manifest associates declarations with implementations and specifies any native or backend-specific adaptation. The actual native compiler determines calling conventions and ordinary record layouts. No FIDL declaration mentions Python, C, a GIL, native compiler attributes or implementation file paths.

`Forma::Interface` is an optional build target, with `forma_interface.h` and a `forma_interface` CLI. Its direct dependencies are Nexus, Logos for grammar-driven parsing, and Proteus for dynamic backend loading. It may reuse representation-neutral Forma facilities, but not the document runtime or its persistence layout rules. The dependency on Logos is confined to the frontend, and Proteus to the backend host. The resolved interface IR is independent of both libraries. Genesis is an editor-tooling consumer, not a required dependency of the compiler or of generated bindings.

Forma owns FIDL semantics, module resolution, representation and binding generation contracts. Logos owns generic grammar processing. Genesis owns language-server integration. Proteus owns dynamic module loading and module lifecycle facilities; Forma owns the backend interface and the meaning of its operations. None of these responsibilities is duplicated in FIDL. C, CPython and documentation generators are separately loadable backend modules, not built-in branches of the compiler. All initial emitter plugins are implemented in C and loaded through Proteus. The language emitted by a plugin is independent of its implementation language.

## 2. Source language

### Lexical and module rules

Source is UTF-8. Identifiers are case-sensitive ASCII `[A-Za-z_][A-Za-z0-9_]*`. Whitespace is insignificant; `//` and non-nesting `/* ... */` are comments. Statements and fields end in `;`; lists allow trailing commas. Triple-quoted documentation precedes the declaration or field it describes. It is emitted as documentation, never interpreted as an executable specification. Ordinary strings support `\\`, `\"`, `\n`, `\r` and `\t` escapes.

Every file declares exactly one logical module. Dotted module names map to paths relative to explicitly supplied import roots (`Blaze.Statistics` to `Blaze/Statistics.fidl`), unless a build mapping overrides the path. Duplicate modules and import cycles are errors. No implicit network lookup or working-directory search occurs.

```fidl
module Blaze;
import Nexus as N;
from Nexus import {real32, real64, size};
from Nexus import uint8 as n_uint8;
// Alternative to the individual imports: from Nexus import *;
```

Declarations and imports are private unless exported. A named import may be re-exported; wildcard re-exports are forbidden. Name collisions are errors. A declaration has one identity, `module.name`, independent of its native symbol. Public declarations may refer only to public type identities; private constants may be folded into public declarations. References to later declarations are legal. Recursive records require pointer indirection.

### Grammar

The grammar below is normative; the semantic restrictions on property names and values are specified in subsequent sections. Its executable representation is a single version-controlled Logos grammar distributed with `Forma::Interface`. The compiler uses Logos for lexing and parsing, not a separate handwritten parser. `doc`, `identifier`, `number`, and `string` are lexical tokens. `EOF` is the end of input. The Logos grammar must implement the lexical rules, productions and expression precedence specified here; the EBNF is the human-readable language specification, not a second executable grammar.

```ebnf
file           = "module" qualified ";" { item } EOF ;
item           = [ doc ] [ "export" ] ( import | declaration ) ;
import         = "import" qualified [ "as" identifier ] ";"
               | "from" qualified "import" ( "*" | imported |
                   "{" imported { "," imported } [ "," ] "}" ) ";" ;
imported       = identifier [ "as" identifier ] ;
qualified      = identifier { "." identifier } ;
declaration    = primitive | alias | record | opaque | enumeration | constant
               | resource | variant
               | configuration | function | callback | conditional ;
primitive      = "type" identifier properties ";" ;
alias          = "alias" identifier ( type_ref | selection ) [ properties ] ";" ;
selection      = "select" qualified "{" choice { "," choice } [ "," ] "}" ;
choice         = expression ":" type_ref ;
record         = ( "struct" | "union" ) identifier [ template ]
                 "{" { field } "}" [ properties ] ";" ;
field          = [ doc ] type_ref identifier [ properties ] ";" ;
opaque         = "opaque" "struct" identifier ";" ;
enumeration    = "enum" identifier ":" type_ref "{"
                 enum_member { "," enum_member } [ "," ] "}" ";" ;
enum_member    = [ doc ] identifier "=" expression ;
constant       = "const" type_ref identifier "=" expression ";" ;
configuration  = "config" identifier ":" type_ref properties ";" ;
function       = "fn" identifier [ template ] parameters "->" results [ properties ] ";" ;
callback       = "callback" identifier parameters "->" results [ properties ] ";" ;
resource       = "resource" identifier properties ";" ;
variant        = "variant" identifier ":" type_ref "{"
                 variant_case { "," variant_case } [ "," ] "}" ";" ;
variant_case   = identifier "=" expression [ "(" type_ref ")" ] ;
parameters     = "(" [ parameter { "," parameter } [ "," ] ] ")" ;
parameter      = type_ref identifier [ properties ] ;
results        = "(" [ result { "," result } [ "," ] ] ")" ;
result         = type_ref [ identifier ] [ properties ] ;
template       = "[" template_arg { "," template_arg } "]" ;
template_arg   = identifier ":" "{" specialization { "," specialization } [ "," ] "}" ;
specialization = identifier ":" type_ref ;
conditional    = "when" "(" expression ")" "{" { item } "}"
                 [ "else" "{" { item } "}" ] ;
type_ref       = [ "const" ] qualified { "*" [ "const" ] | "[" expression "]" } ;
properties     = "{" [ property { "," property } [ "," ] ] "}" ;
property       = identifier ":" value ;
value          = expression | string | "[" [ value { "," value } [ "," ] ] "]" | properties ;
```

Keywords are reserved; property names are contextual. Unknown or inapplicable properties, duplicate keys and incompatible combinations are errors. `const` qualifies the base type or the pointer immediately preceding it. Suffixes apply left to right: `T*[4]` is an array of pointers; `T[4]*` is a pointer to an array. Top-level const on a by-value parameter/result has no effect and is rejected. Array-by-value function arguments/results, anonymous types, bitfields, variadics, overloading and flexible arrays are not supported in 1.0. Use a named record, explicit pointer with extent, or native adapter instead.

### Expressions

Expressions exist only to declare constants, array extents, configuration conditions, layout values and buffer extent relations. There are no general predicates over function inputs or outputs.

Atoms are integer (decimal or hexadecimal) and decimal floating literals, `true`, `false`, `infinity`, `nan`, `null` where a nullable value is applicable, qualified names and parenthesized expressions. Precedence from highest to lowest: unary `+ - ! ~`; `* / %`; `+ -`; `<< >>`; `< <= > >=`; `== !=`; `&`; `^`; `|`; `&&`; `||`. Binary operators associate left; logical operators short-circuit. Integer arithmetic is exact until checked conversion to the declared type; integer division truncates toward zero. Bitwise operations require nonnegative integers of known width; complement is masked to that width. Division by zero, invalid shifts and unrepresentable constants are compilation errors. Floating expressions use IEEE round-to-nearest ties-to-even in the declared precision: literals and referenced floating constants are converted to that precision before evaluation, and every arithmetic operation rounds to that precision without implicit contraction or extended precision. Explicit non-finite literals are supported. Each referenced floating constant is first evaluated in its own declared precision, then converted to the enclosing expression precision; literals and each intermediate operation are rounded in that enclosing precision, without implicit fused operations. Floating expressions without a uniquely determined precision are rejected. Mixed integer/float arithmetic is not supported. No arbitrary calls, assignments, pointer dereferences or indexing occur in expressions.

Ordinary expressions resolve at generation time. Buffer extent expressions (§5) may additionally reference integer parameters or integer fields of the containing record, and use only nonnegative integer values, `+`, `-`, `*`, and division by a positive constant (exact division required). The binding computes them with checked arithmetic; they describe storage, not algorithmic validity.

## 3. Types and representation

### Primitive types and aliases

```fidl
module Nexus;

export type uint8  {kind: unsigned, bits: 8};
export type uint16 {kind: unsigned, bits: 16};
export type uint32 {kind: unsigned, bits: 32};
export type uint64 {kind: unsigned, bits: 64};
export type int8   {kind: signed, bits: 8};
export type int16  {kind: signed, bits: 16};
export type int32  {kind: signed, bits: 32};
export type int64  {kind: signed, bits: 64};
export type real32 {kind: float, bits: 32};
export type real64 {kind: float, bits: 64};
export type char    {kind: character, bits: 8};
export type boolean {kind: boolean, bits: 8};
export type size    {kind: native_size};
export alias byte uint8;
export alias NexusErrorCode uint64 {strict: true};
```

| Kind | Representation |
|---|---|
| `signed`, `unsigned` | 8/16/32/64 bits; signed is two's complement. |
| `float` | 32/64 bits, IEEE binary32/binary64. |
| `character` | 8-bit code unit; C maps to plain `char`, not `unsigned char`. |
| `boolean` | 8-bit unsigned representation, semantic values false/true (0/1). |
| `native_size` | Native unsigned object-size type (`size_t` in C). |
| `native_address` | Native unsigned address integer if available; not a dereferenceable pointer. |
| `void` | Built-in incomplete type, permitted only as pointee. |

`kind` and, for fixed-width types, `bits` are required. Optional `alignment` is an exact positive power-of-two alignment in bytes. Native alignment is the default: 64 bits do not necessarily imply 8-byte alignment. Native byte order applies to ordinary primitives. Unsupported representations fail generation/build rather than being approximated.

Aliases share their target's representation. `strict: true` declares a distinct semantic identity; default is transparent. A strict alias does not require allocation or a wrapper object at runtime. Backends may use nominal types or static type annotations where available; C typedefs and Python integer values cannot enforce nominal identity at runtime. No automatic boxing is introduced for a strict scalar alias. Alias cycles are errors.

### Records, unions, enums and opaque types

```fidl
export struct BVector3f32 {
    real32 x;
    real32 y;
    real32 z;
};
export enum BAxis : uint32 { X = 0, Y = 1, Z = 2 };
export opaque struct BMarkovModel;
```

Records have nonempty, ordered fields with distinct names. Arrays have positive compile-time extents and contiguous storage. `opaque struct` has identity but no public size or layout and is usable only through pointers. Unions share storage; raw unions may be generated for native consumers but automatic high-level exposure requires a variant (§10) or an adapter to identify the active member. FIDL does not introduce a tagged-union validation language.

Enums declare their signed or unsigned storage type and named constants. Duplicate numeric values are allowed. The C backend uses an integer typedef and constants for new interfaces; an existing native C enum can be preserved through manifest mapping and ABI checks. Enum membership is not validated by wrappers: unnamed representable values are passed through as integers unless a language-specific adapter chooses otherwise.

### Layout

Native layout is default: declaration order and field types are specified; padding, offsets and natural alignment are determined by the native compiler. Optional `size` and `alignment` on a record and `offset` on a field assert layout constraints. The C compiler verifies them. A mismatch fails the build.

For exact binary storage, use `layout: fixed` with explicit size, alignment, endianness and offsets:

```fidl
export struct PacketHeader {
    uint32 kind {offset: 0};
    uint16 version {offset: 4};
    uint16 length {offset: 6};
} {layout: fixed, size: 8, alignment: 4, endianness: little};
```

Fixed records are pointer-free and use fixed-width primitive or nested fixed types. All extents must fit the declared size without overlap except union alternatives; size must be divisible by alignment. Padding has no semantic value. If native field layout and endianness match, the backend may use native fields; otherwise it emits aligned byte storage and accessors or rejects the target if that representation cannot be realized. Fixed storage does not define a universal by-value call ABI: pass it by pointer unless a native manifest establishes the corresponding by-value ABI. This feature is for binary interface data; persistence and schema evolution remain Forma Core's domain.

## 4. Configuration and specialization

### Configuration-dependent types

```fidl
export config word_bits : uint32 {values: [32, 64]};
export config real_bits : uint32 {values: [32, 64], default: 64};
export alias uint_large select word_bits {32: uint32, 64: uint64};
export alias int_large select word_bits {32: int32, 64: int64};
export alias f_real select real_bits {32: real32, 64: real64};
```

A configuration declares a finite nonempty set of distinct scalar values and optional default. A build profile supplies or selects the value. Selections must be exhaustive and non-overlapping. Every build resolves each alias to exactly one type, preserving the function names. A configured word width is not necessarily the actual pointer or `size_t` width.

`when (N.real_bits == 64) { ... } else { ... }` selects declarations at build time. Both branches parse; only the selected branch is resolved. Conditional blocks cannot import modules or declare configuration keys; export applies to individual declarations inside the block. Each supported profile must be checked before release.

The generator normally produces one concrete header per profile. To preserve C preprocessor configurability, a distribution can generate a dispatcher header that selects the appropriate concrete declarations based on native macros mapped in the build profile. The dispatcher may amalgamate the alternatives into one public header. Bindings are compiled for the selected profile, never for a guessed runtime type.

### Finite specialization

```fidl
export fn blaze_numerics_lerp[T: {i8: int8, i16: int16, i32: int32, i64: int64}]
    (T left, T right, real64 weight) -> (real64);
```

Templates expand into concrete declarations before native generation. Each dimension provides ordered label/type pairs. Multiple dimensions expand as a Cartesian product; names append the labels, separated by `_` between dimensions (`blaze_numerics_lerpi8`). A function or record template may specify `name_pattern` in the declaration’s trailing property block; the property is rejected on non-template declarations. A templated function or record may specify `name_pattern` in its declaration-level property block; the property is invalid on non-templated declarations. A template may specify `name_pattern` with `{name}` and type-variable label placeholders such as `{T}`. This is the only name substitution mechanism. Record templates are referenced through their expanded names. The compiler rejects duplicate generated identities and bounds expansion size. Documentation may use the same label substitutions.

This is not executable generics. Native implementation bodies are supplied independently; C may instantiate them with its own macros. All concrete functions remain directly callable; language backends may optionally add a generic facade, but no mandatory runtime dispatch is introduced.

## 5. Callable interfaces and memory descriptions

### Functions and results

```fidl
export fn divide(int64 dividend, int64 divisor)
    -> (int64 quotient, int64 remainder);
```

All arguments are required. A single unnamed result has the internal name `result`; multiple results must be named. Names must be unique across parameters/results. Empty result list means no return. A function may mark one result as `primary` (by name in its property block). This describes the native return slot, not a validation or error condition.

| Signature | Default C lowering |
|---|---|
| No results | `void f(inputs)` |
| One result | `T f(inputs)` |
| Multiple results | `void f(inputs, T1 *out_a, T2 *out_b, ...)` |
| Multiple, `primary: name` | Primary type returned; other results appended as output pointers |

Results describe produced values; caller-provided writable storage remains an explicit pointer parameter. Output slots are initialized by native code before they may be read. If some results are initialized only on success, declare structural status metadata (§10) or supply a native adapter; the generator cannot guess it. Native status values are ordinary return values in FIDL. A backend adapter may turn them into exceptions, interpret sentinels, copy error diagnostics or perform failure cleanup. Structural status metadata is defined in §10; no general `error`, `requires` or `ensures` expression language is provided. Legacy result placement and argument ordering are external native mappings.

### Pointer descriptions

A pointer type describes native representation, not necessarily a safe high-level value. Only add properties needed to expose it safely. Unannotated pointers are legal native declarations; they are not automatically exposed as raw addresses in safe bindings.

| Property | Meaning |
|---|---|
| `ownership: borrowed` | No ownership transfer. |
| `ownership: owned` | Result is caller-owned; `release` is mandatory. |
| `ownership: transferred` | Input is consumed unconditionally when native entry occurs. Conditional consumption requires an adapter or explicit status-dependent transfer (§10). |
| `release: function` | Allocator-matched consuming release function for an owned result. |
| `lifetime: call` | Borrowed storage is used only during the call. Default for borrowed input buffers and strings. |
| `lifetime: owner`, `owner: name` | Borrow is tied to a named parameter/result or `self` for a field. |
| `lifetime: static` | Borrow remains valid for the loaded native provider's lifetime. |
| `nullable: true` | Null pointer is representable as absence; default false. |
| `length`, `shape`, `strides`, `capacity` | Accessible buffer layout, described below. |
| `encoding`, `termination` | String representation (`utf8`, `ascii`, `bytes`; `nul` or `none`). |
| `alignment` | Required pointee alignment in bytes, at least natural alignment. |

`const T*` prohibits writes through that pointer; `T* const` prohibits reassignment of a stored pointer. Neither specifies ownership or lifetime. Writable pointer arguments are passed to writable storage; a separate `in/out/inout` taxonomy is unnecessary for ordinary arrays. Logical results already cover generated output slots.

Returned owned handles must name a compatible destructor. A borrowed result must have a stable owner or static lifetime. An ephemeral return that needs copying, a pool-owned error, arbitrary borrowed fields, retained callbacks, conditional transfers, refcounted shared ownership not expressible by §10 or selective invalidation may require an adapter. The binding does not guess allocator conventions, ownership graphs or arbitrary invalidation rules.

Managed handles retain dependencies and track consumption. A parent cannot be explicitly closed while dependent handles or exported memory views remain live, unless a trusted adapter defines safe invalidation. An operation that invalidates all borrows of a parameter may declare `invalidates: [parameter]`; the binding refuses that operation while outstanding raw buffer exports exist and invalidates managed dependent views after successful argument conversion and immediately before native entry, under the same lifetime reservation used for the call. This is an unconditional conservative rule; conditional or selective invalidation requires an adapter. Native code must not invalidate live exported memory through untracked paths. Keeping an owner alive does not prevent external native mutation or races.

### Buffers

```fidl
export fn blaze_kernel_dotf64(
    const real64* left {ownership: borrowed, length: count, nullable: true},
    const real64* right {ownership: borrowed, length: count, nullable: true},
    size count
) -> (real64);
```

`length` is a one-dimensional element count; `shape` is a list of extents. They are mutually exclusive. `strides` are nonnegative element strides, one per dimension; absent strides mean dense row-major storage. `capacity`, when specified, denotes the accessible span in elements, including padding. Otherwise it equals the minimum span required by the shape and strides. For nonempty shape the required span is `1 + sum((extent_i - 1) * stride_i)`; any zero extent gives zero span. A `void*` buffer counts bytes. Zero-length buffers may use null only if nullable; otherwise require an aligned non-null exporter address. A null buffer has zero capacity, so it cannot accompany a positive required span. Negative strides, indirect buffers, and layouts with unsafe writable overlap are adapter cases.

The binding acquires memory from the caller, keeps it alive and ensures the requested native access fits the exported storage. It checks element representation, byte order, address alignment, writability, extents and overflow in span calculations. It does not scan elements for finite values, validate matrix properties, or impose algorithmic size constraints. It need not require equal logical lengths if the native declaration requests only an accessible prefix. If the interface requires disjoint storage for safe native access, a function can declare `disjoint: [[left, right]]`, an optional list of pairs of buffer names. This represents a memory-access restriction, not a general predicate system. Native algorithms' other aliasing restrictions remain documented implementation requirements.

Python uses the buffer protocol and pins exports until the call or retained borrow ends. Dense native-format buffers can be passed directly. For padded/strided arrays, a verified exporter or adapter must establish the actual accessible span; the logical byte count alone is insufficient. Unsupported layouts are rejected, not silently copied. A separate convenience API may copy when explicitly requested. Backends may omit a count from their high-level signature and derive it from a buffer only when the mapping is unambiguous and configured externally; native signatures retain their arguments.

Character pointers with encoding and termination describe strings. Length excludes the terminator. Conversion may allocate encoded storage; a NUL-terminated input must have a terminator in readable storage, and embedded NUL must not silently truncate the represented value. A bounded native string may be copied safely; unbounded returned strings require a trusted adapter. Raw byte buffers do not imply text. `nullable` and lengths are marshalling requirements, not general native function preconditions.

### Callbacks

```fidl
export callback Progress(real64 fraction, void* context) -> (boolean);
export fn work(Progress progress, void* context) -> ();
```

A callback denotes a function-pointer signature. Its logical parameters/results lower using the same rules as functions; a native context argument is declared explicitly where present, never implicitly added to the ABI. Callback declarations do not specify invocation code, exception policy or threading policy. Native C generation supports typed callbacks directly. For unannotated callbacks, automatic high-level invocation requires a reviewed adapter identifying the context transport, retention, calling thread, error result and release/quiescence mechanism. The adapter may be shared across compatible signatures. Annotated callbacks may use the automatic trampoline rules in §10. The same applies to raw `void*` user data.

## 6. Constants and worked Blaze example

```fidl
module Blaze;
from Nexus import {real64, int8, int16, int32, int64, size};

export const real64 BLAZE_NUMERICS_PI_F64 = 3.14159265358979323846264338327950288;
export const real64 BLAZE_NUMERICS_INFINITY_F64 = infinity;
export const real64 BLAZE_NUMERICS_NAN_F64 = nan;

"""
Summary: linearly interpolates finite real endpoints.
Description: weights outside [0, 1] extrapolate without clamping.
"""
export fn blaze_numerics_lerpf64(real64 left, real64 right, real64 weight)
    -> (real64);

export fn blaze_numerics_lerp[T: {i8: int8, i16: int16, i32: int32, i64: int64}]
    (T left, T right, real64 weight) -> (real64);

export fn blaze_kernel_dotf64(
    const real64* left {ownership: borrowed, length: count, nullable: true},
    const real64* right {ownership: borrowed, length: count, nullable: true},
    size count
) -> (real64);
```

The scalar wrappers perform native type conversion and call the implementation directly, including for NaN and infinity. No `finite` predicates are generated. The dot wrapper performs only the storage/representation work required to pass the requested native buffers. Both functions preserve their original C signatures. In particular, Blaze's kernel count is `size_t`, not the configured Nexus `uint_large`.

Constants have value semantics, not address identity. The C backend emits typed constant macros or equivalent compiler constants; Python exports converted values. Native expression overrides in the manifest preserve existing spellings where necessary, subject to value/representation verification. A constant object with observable native address is exposed by a borrowed-reference function rather than as an ordinary FIDL constant.

## 7. Native implementation integration

### Manifest

The native manifest is separate JSON build metadata, not FIDL. It contains language-specific delivery and mapping information. Required keys are `version` (1), `module`, `header` and `mode` (`generate` or `existing`). Optional keys default to empty collections.

| Key | Purpose |
|---|---|
| `imports` | Map imported module identities to native header filenames. |
| `includes` | Ordered additional includes (`kind: system/local`, `name`). |
| `sources` | Ordered native translation units for the build system. |
| `fragments` | Ordered `{id, path, phase}` header fragments. |
| `functions` | Concrete declaration name to native delivery descriptor. |
| `types`, `constants` | Exceptional native spellings and legacy mappings. |
| `adapters` | Named native or backend-specific adapter descriptors. |
| `backend` | Backend-specific exposure, scheduling and conversion policy, keyed by registered backend identifier. |

A function defaults to linked delivery, with native symbol equal to its concrete name. Overrides support `delivery` (`link`, `header`, `macro`, `adapter`), `symbol`, `fragment`, `native_arguments`, `native_result`, `attributes` and `adapter`. `native_arguments` is an ordered list of logical input names or `out.<result>` slots, each used exactly once. `native_result` is `void` or the returned logical result name. Defaults follow §5.1. A mapping requiring expressions, conditional outputs or nontrivial transformations requires an adapter, not arbitrary strings evaluated by the generator. `attributes` names native decoration macros defined in the build profile. Adapter descriptors provide `symbol`, `header`, and `purpose`; an adapter implements the normalized logical signature and is compiled/linked as ordinary native code. Backend-specific adapter entry points follow the backend's documented C interface. No unchecked function pointer casts.

The `types` map associates a declaration with a native spelling when the standard mapping would change a legacy source interface; `constants` maps exceptional constants to native expressions. Native mappings must be verified by compilation. Paths are relative to the manifest and bounded by declared source roots. Duplicate/unknown keys and unresolved identities are errors. The manifest does not duplicate ownership metadata or encode application-level checks. Forma validates the common manifest schema; each selected backend validates its own configuration under `backend.<identifier>`. The compiler does not need to understand backend-specific options. Unselected backend options may remain in a shared manifest.

### Static functions and header-embedded implementations

A header-defined function is a public logical operation even when it has internal linkage in C. FIDL declares it like any other function. The native manifest selects header delivery.

```json
{
  "version": 1,
  "module": "Blaze",
  "header": "blaze.h",
  "mode": "generate",
  "imports": {"Nexus": "nexus.h"},
  "includes": [{"kind": "system", "name": "math.h"}],
  "fragments": [
    {"id": "numerics", "path": "native/header/numerics.inc", "phase": "body"}
  ],
  "functions": {
    "blaze_numerics_lerpf64": {"delivery": "header", "fragment": "numerics"},
    "blaze_numerics_lerpi8":  {"delivery": "header", "fragment": "numerics"},
    "blaze_numerics_lerpi16": {"delivery": "header", "fragment": "numerics"},
    "blaze_numerics_lerpi32": {"delivery": "header", "fragment": "numerics"},
    "blaze_numerics_lerpi64": {"delivery": "header", "fragment": "numerics"}
  }
}
```

The fragment path is illustrative. Native fragments contain complete ordinary C definitions, including existing static functions, intrinsic calls, helper functions and conditional preprocessing. They are opaque to the FIDL parser. No second expression language or C parser is needed. Complete definitions repeat signatures, but the C compiler checks them against generated declarations. This is preferable to a separate body-only templating system in 1.0.

A generated public header has one include guard and the following order:

1. Preamble fragments, includes and native configuration support.
2. Primitive aliases, type forward declarations, constants and complete types in dependency order.
3. Native linked prototypes and **static prototypes** for header-delivered functions.
4. Body fragments, each included verbatim once in manifest order.
5. Epilogue fragments and native compatibility macros.

Preambles provide configuration and native decoration definitions; they do not redeclare public FIDL entities. Body fragments supply definitions and private helpers. Epilogues hold compatibility facilities. The generator does not emit an `extern` prototype for a static or macro-backed function. Header delivery requires a body fragment in generate mode. A verification translation unit assigns each function address to the precisely typed expected function pointer without a cast and forces a reference to every required definition; compiler/link errors expose missing or incompatible definitions. The same native decorations apply to prototypes and definitions. Native C89-compatible `static` and compiler-specific unused annotations remain supported. Inlining is an optimizer decision, not a guarantee of `static` or FIDL.

The CPython extension includes the same generated public header. Static functions can be inlined into the compiled wrapper, just as in an ordinary C caller. They do not need a dynamic-library symbol. A backend that cannot compile C headers can link generated external forwarding functions in a small C bridge that includes the header. Bridge symbols are reserved, module-qualified and collision-checked; the bridge is not needed for CPython's direct compiled wrappers.

Header delivery duplicates translation-unit-local state and function identity. If the operation requires unique shared state, a stable function address or an address-identifiable object, it must be linked or adapted accordingly. The compiler cannot infer these requirements from opaque native fragments. Immutable private lookup tables are acceptable when their identity is unobservable.

### Other native constructs

| Construct | Treatment |
|---|---|
| Public static function | FIDL function, native `header` delivery. |
| Private static functions, local/static variables, helpers | Native implementation only. |
| Object-like value macro | FIDL constant when its value is part of the interface. |
| Typed function-like macro | FIDL function, native `macro` delivery. |
| Statement macro, token pasting, X-macro, variadic macro | Native-only; concrete typed operations may be described. |
| Public mutable globals and thread-local state | Native-only in 1.0; use accessor functions for bindings. |
| Platform/compiler detection | Native preamble/build profile; semantic choices use FIDL configuration. |

For a typed macro, the generated wrapper converts each argument into a correctly typed temporary and passes those temporaries to the macro; expression and statement forms must be implemented through a native adapter if they do not match the declared typed call. This avoids repeated evaluation of foreign expressions, but does not certify macro behaviour. Native-specific constructs not needed by foreign consumers can remain in fragments without FIDL declarations.

### Existing headers and migration

`existing` mode includes the supplied native public header and generates bindings/verification code without redefining its declarations. Header delivery does not require fragments in this mode. This permits gradual adoption of FIDL without rewriting Blaze or Nexus immediately. Compile typed function-pointer assignments, type/field/layout checks and representative native consumers; link required external symbols. Never cast away incompatibilities. Move declaration authority to FIDL and retain native implementation fragments when the generated interface is equivalent. Native source and macro compatibility must be tested separately from binary compatibility.

## 8. ABI and generation

A native build profile identifies the target architecture, ABI/toolchain family, configuration values, native decorations and ABI-affecting flags. It also resolves the calling convention for every function and callback, with explicit manifest overrides for exceptional native conventions. Unsupported conventions fail generation; adapters must not cast between incompatible function pointer types. The build system supplies target information rather than using the generator host's properties. C is the initial native ABI realization; a consumer language never independently chooses a native struct layout or calling convention.

The C backend uses supported native spellings for exact-width types and compiler checks for sizes, alignment and offsets. Respect Dependable C: use compatible typedef assertions and supported extensions rather than requiring C11 features in native public headers. CPython wrapper translation units may use a newer dialect without changing the library ABI.

Build bindings against the same headers, configuration and compatible binary as the native provider. For controlled static builds or packages, establish this through the build and distribution pipeline. Independently replaceable dynamic providers require a compatible ABI revision or a provider descriptor verified at load time; a header match alone cannot verify a separately built binary. An optional generated provider descriptor includes public layouts, signatures, configuration and ABI revision; it is not required in every legacy library. The manifest/build system owns provider identity and compatibility policy. Native ABI verification is a build/load concern, not per-call overhead.

### Dynamically loaded backends (Proteus)

Backends are build-time plugins, not part of the generated application's runtime. The compiler core exposes a versioned backend contract through its public interface and uses Proteus to discover, load and release implementations of that contract. It does not call platform-specific dynamic loading APIs directly or implement a second plugin loader. Proteus may be used independently by a generated application, but FIDL generation never requires it there.

The initial modules have stable identifiers `c`, `python` and `docs`. Additional backend identifiers do not require changes to the compiler or grammar. The following requirements define the Forma-side contract; they do not prescribe Proteus function names, descriptor formats or discovery APIs, since Proteus is under development.

| Contract element | Responsibility |
|---|---|
| Identity | Stable backend identifier, implementation version and supported backend contract version. |
| Compatibility | Verify contract compatibility before calling backend operations; reject incompatible or duplicate modules. |
| Initialization | Receive a host context for diagnostics, configuration, allocation and output services. |
| Input | Read-only resolved interface, native build profile, manifest and backend-specific options. |
| Dependencies | Declare required backend artifacts before generation; the host resolves and orders them. |
| Validation | Determine whether the selected target and declarations can be generated without unsupported or unsafe lowering. |
| Generation | Emit artifacts and coverage information through host-owned output services; do not mutate the resolved interface. |
| Finalization | Release backend-owned state before Proteus unloads the module. |

The public plugin boundary uses a versioned C interface with opaque host/IR handles and documented accessors, rather than exposing internal compiler structs, Logos parse trees or Proteus internals. Borrowed IR and configuration remain valid for the generation session only. Memory is released by its originating allocator or through the host's documented allocation interface. No pointers to backend-owned storage, callbacks or code may remain reachable after unload. Plugins are trusted native build-time code, not sandboxed extensions; select them from explicitly configured, trusted module locations. Never load a plugin because an untrusted FIDL file names one.

The host loads only explicitly selected backends and their declared dependencies through Proteus. Missing modules, incompatible contracts, dependency cycles, conflicting artifact paths or unsupported targets fail generation with diagnostics. Backend dependencies are resolved by the host rather than backends loading one another. For example, the Python backend can require the generated native header from the C backend in `generate` mode; in `existing` mode it uses the supplied header. A required header is generated once and made available to dependent backends. All selected outputs are staged and published only after successful generation. For an atomic multi-file publication guarantee, publish an immutable generation directory through a single atomic pointer or directory switch on a supported filesystem; otherwise document the weaker publication guarantee. Generation failure before publication leaves the previous generation untouched. The host releases backends after their work and dependent work have completed. Generation is serial by default; parallel backend execution is not required in 1.0.

This mechanism concerns extensibility of the compiler itself. The emitted C and Python code still uses ordinary native compilation, linking and direct calls; there is no Proteus dispatch or plugin lookup on each bound function invocation.

### Bootstrap and language-independent emitter implementations

Initially the compiler host and emitter plugins are implemented in C. The Forma-owned backend contract is a versioned native C ABI loaded and managed by Proteus. This bootstrap contract is maintained manually until FIDL can express and generate it. No emitter is compiled into the compiler core merely because it is needed during bootstrap.

Once provider-side generation is available, describe the backend contract in FIDL and generate both the host-facing declarations and provider-side scaffolding. Preserve the existing Proteus-facing entry points and lifecycle requirements through native mappings or a small adapter where necessary. The generated contract must be checked against the bootstrap ABI before replacing handwritten declarations. Retain a known-good C bootstrap emitter so a clean build does not depend on artifacts that it has yet to generate.

A subsequent emitter may be implemented in any supported language capable of satisfying that native boundary, directly or through generated scaffolding. Managed or interpreted implementations may require a native bridge, runtime initialization, thread attachment, exception containment and explicit shutdown. Proteus continues to load the native module; it need not understand the implementation language. Unloading is permitted only after calls, callbacks, worker threads and runtime-owned references are quiescent; providers that cannot safely unload must remain resident under an explicit host policy. The exact policy must be reconciled with Proteus's actual lifecycle API.

Provider-side generation is distinct from consumer-side generation. A provider backend emits native entry points, argument/result conversion, resource lifecycle operations and runtime integration as required by the implementation language. It must not allow exceptions or unwinding to cross an incompatible ABI. The native profile and manifest select the provider realization; FIDL remains independent of the implementation language. No universal runtime or transport is required.

The first self-hosting milestone is a non-C emitter loaded through Proteus using generated provider scaffolding, producing a deterministic artifact through the same host contract as the C emitters. This is a required subsequent implementation milestone, not a prerequisite for the initial C/CPython bootstrap.

### CPython backend

Generate a compiled extension, type stubs and documentation. Direct native C API calls use concrete signatures and specialized wrappers, with no runtime FFI signature interpreter or required NumPy dependency. Plain scalars use Python native values with checked representability; fixed records use native-backed value types; opaque pointers use typed managed handles. Enums and strict scalar aliases do not require extra heap allocations merely to enforce semantic distinctions. Pointer-bearing records are exposed only when their field lifetimes are supported or an adapter supplies safe access. Unknown or unsupported pointer roles are not converted to integer addresses.

The normal call sequence is:

1. Convert arguments into native representations; acquire buffer exports and owner references.
2. Check only representability, storage extent/layout, ownership state and any declared memory-access relations; reserve handle lifetime against close or invalidation.
3. Invoke the native function directly, without generated application-level checks.
4. Apply ownership transfers, construct results, release temporaries and clean up owned outputs if Python result creation fails. Status-dependent outputs and error translation follow an adapter where needed.

Use the native library's deallocator for owned native resources, never an assumed `free`. Explicit close and finalization share an exactly-once transition. A failed conversion before native entry does not consume arguments. Native callbacks, concurrency, reentrant destruction, external mutation and thread-affine cleanup require appropriate native or backend adaptation. A small support runtime may be statically compiled into generated extensions; no Forma runtime is necessary. Share managed type identities across generated modules through a versioned backend API, not by guessing object layouts.

Keep the GIL by default. A backend manifest can opt individual operations into GIL release only where the native implementation is known to support the resulting concurrency and the wrapper can retain its inputs safely. This is a backend implementation policy, not a FIDL annotation. Keeping the GIL does not synchronize independent native threads; native callers remain responsible for their library's synchronization requirements. Initial automatic generation targets ordinary GIL-enabled CPython in the main interpreter; free-threaded or subinterpreter support requires a reviewed backend implementation.

The binding compiler must refuse unsupported automatic bindings or list them in an explicitly selected native-only/excluded surface. Native C generation remains available for declarations that do not have sufficient safe marshalling metadata. No silent omissions or unsafe fallback. This makes partial migration possible without forcing every native interface to be redesigned.

## 9. Compiler tooling and acceptance

The compiler is divided into a Logos grammar frontend, module/type resolution, configuration/template expansion, native lowering and a Proteus-backed generation host. Semantic analysis checks declarations for consistency and representability; it does not analyze algorithms. Diagnostics include source locations and reasons for rejection. Bound import depth, recursion and expansion size. Generation is deterministic and does not overwrite valid artifacts on failure. Build dependencies include all imported FIDL modules, the Logos grammar, profiles, manifests, native fragments and selected backend modules (including their versions).

### Logos and editor tooling

The FIDL grammar is the single executable syntax definition. It defines lexical tokens, documentation comments, declaration forms, expression precedence and syntax classifications. Logos parses each source file; the Forma frontend translates the resulting syntax representation into its own AST and retains source spans. Module/import resolution, semantic diagnostics, configuration selection and specialization remain in Forma, not in the grammar. Neither the AST nor the resolved IR depends on a particular editor or target language.

Genesis uses the same Logos grammar for LSP integration. Generic syntax services are supplied through the existing Logos/Genesis tooling. FIDL-specific semantic diagnostics, symbol resolution, completion candidates, hover information and definition/reference locations are supplied by Forma's analysis facilities where supported by Genesis's integration interface. The editor analysis path tolerates incomplete source, retaining recoverable diagnostics and partial symbols; ordinary build generation still rejects invalid or unresolved declarations. Editor analysis uses an explicitly selected project profile (or reports unresolved configuration); it does not load generation backends merely to provide language services.

Generate the Sublime Text syntax definition (`.sublime-syntax`) from the same Logos grammar using the existing syntax-generation facility. Do not maintain a separate handwritten editor grammar. Syntax generation and LSP integration are development tooling; neither changes FIDL semantics nor adds runtime overhead to bindings. Actual Logos grammar syntax and Genesis registration calls follow their public interfaces; the EBNF in §2 defines what must be implemented, not an asserted working Logos grammar.

### Command-line interface

CLI (repeat `--root`, `--manifest` and `--backend` as needed):

```text
forma_interface check    --root <dir> --module <name> --profile <json> --manifest <json>
forma_interface generate --root <dir> --module <name> --profile <json> --manifest <json> --backend <id> --role <consumer|provider|both> --out <dir>
forma_interface inspect  --root <dir> --module <name> --profile <json> --manifest <json>
```

`check` resolves without publishing or loading generation backends; `generate` loads the requested backend identifiers through Proteus, resolves dependencies and emits files and an explicit coverage report; `inspect` emits deterministic resolved-interface JSON without loading generation backends. Backend locations are supplied by the trusted tool/build configuration, independently of FIDL import roots. Exit codes: 0 success, 1 invalid interface or unsupported target, 2 command/I/O/environment error (including missing or incompatible backend modules). Native compilation remains the consuming build system's responsibility; generated ABI verification must be compiled before packaging.

Acceptance criteria:

| Area | Verification |
|---|---|
| Language | Logos grammar conformance to the specified syntax, modules, collisions, recursive types, configurations, expansions, deterministic output. |
| Editor tooling | Shared grammar in compiler and Genesis, generated Sublime syntax, source-span accuracy, incomplete-source recovery and semantic symbol resolution. |
| Backend loading | Proteus-based discovery and lifecycle, version rejection, explicit selection, dependency ordering, artifact collision handling, failed generation without publication, and adding a backend without recompiling the core. |
| Provider bootstrap (subsequent milestone) | Generated host/provider contract matches bootstrap ABI; a non-C emitter loads through Proteus, emits an artifact, and shuts down safely without handwritten per-operation FFI glue. |
| Native compatibility | Existing consumer compilation, exported symbols, native widths/layouts, fixed constraints, configured variants. |
| Header functions | Multiple translation units, typed signatures, missing definitions, static/macro delivery and optimizer visibility. |
| Boundary safety | Representability, buffer extent/format/alignment, overflow, nullable pointers, handle consumption, lifetime retention, cleanup on failure. |
| Native adapters | Status-dependent results, error ownership, retained memory/callbacks, invalidation and synchronization specific to the adapter. |
| Performance | Compare direct C, handwritten extension and generated extension; then matched NumPy/SciPy workloads. |

Do not test for generated rejection of domain-invalid inputs: those tests belong to native implementation suites. Include a regression fixture proving ordinary representable scalar inputs are forwarded unchanged, with no extra finiteness/range predicates beyond conversion. Use ASan/UBSan and suitable thread checks for generated native wrappers. For supported dense arrays, require zero payload copies, no per-element wrapper operations, no allocation proportional to buffer size and no generic runtime dispatch. Measure fixed call cost separately from buffer acquisition and native computation. Compare matched precision, compiler flags, thread counts and allocation policy; FIDL does not guarantee that Blaze's kernels outperform NumPy or SciPy.

## 10. Extended interoperability contract (normative)

These features are part of the proposed 1.0 language and resolved IR. Implementation may be staged; a backend must reject unsupported features explicitly. Properties below extend the contextual property registry in §2. No feature introduces general executable contracts.

### 10.1 Resources and shared ownership

```fidl
export resource Model {representation: pointer, release: destroy_model};
export fn destroy_model(Model model {ownership: transferred}) -> ();
export fn create_model() -> (Model {ownership: owned});
export fn evaluate(Model model {ownership: borrowed}, real64 x) -> (real64);
```

A resource is a nominal identity, not a dereferenceable FIDL pointer. Its representation is `pointer` (C lowers to a pointer to a distinct incomplete struct) or `integer` (requires `storage`, an unsigned fixed-width type). Integer resources reserve an explicit `invalid` value; pointer resources reserve null. Resource values cannot be array extents, arithmetic operands or cast implicitly. The native manifest may map the representation to an existing handle type with ABI verification. Resources may be parameters/results or record fields with explicit ownership; automatic field exposure requires a supported lifetime model.

`release` names a function taking exactly one transferred resource and returning no values. Optional `retain` names a function taking one borrowed resource and returning no values; it must acquire one additional reference unconditionally. `ownership: shared` on a result denotes one acquired reference, released exactly once; on an input it denotes a call-duration retained reference, released after the call. A provider wishing to retain beyond the call acquires its own reference. Fallible retain/release requires an adapter. `owned` denotes a unique ownership token, not proof that the underlying address has no aliases. Borrowed handles follow §5 owner/static/call rules. Nullable resources represent absence, never a valid invalid-sentinel handle. Resource identity is scoped to the provider instance; identical integer values or addresses from different providers are not interchangeable. The wrapper must keep the provider resident while resources remain live.

### 10.2 Structural status and conditional outputs

```fidl
export enum Status : uint32 { OK = 0, FAILED = 1 };
export fn open_model(const char* path {encoding: utf8, termination: nul})
    -> (Status status, Model model {ownership: owned})
    {primary: status, status: {result: status, success: [Status.OK], outputs: [model]}};
```

`status` is a function property identifying a scalar integer, boolean or enum result and a nonempty list of distinct representable success values. `outputs` lists results initialized only on success; the status itself cannot appear in that list. Unlisted results must be initialized on every normal return. A failed call must not leave ownership obligations in conditional outputs; native code cleans them up. The wrapper reads status first and never reads inactive slots. An input with `ownership: transferred, transfer_on: success` is consumed only on declared success; the provider must leave it valid on failure. Default transfer remains unconditional at native entry. Status-dependent invalidation uses `invalidates_on_success: [parameter]`; reserve the owner and reject outstanding raw exports before entry, then invalidate managed views on success before releasing the reservation. The provider must not invalidate on failure. These rules describe marshalling, not exception policy: consumers may return a status/result object or translate errors through backend policy. Unknown status values are failures. Diagnostics with more complex ownership require explicit outputs or adapters.

### 10.3 Discriminated variants

```fidl
export variant Value : uint32 { Empty = 0, Integer = 1 (int64), Real = 2 (real64) };
```

A variant has an unsigned fixed-width discriminant and unique names and tag values. Each case has zero or one payload; use a named record for multiple fields. Initial automatic variants support only pointer-free, resource-free, non-owning value payloads. C lowering is a native-layout record containing the tag followed by a union of nonempty payloads (omit the union if all cases are empty). Only the selected payload may be read. Unknown tags fail boundary conversion; padding and inactive payload bytes have no semantic meaning. Providers initialize the tag and active payload before return. Legacy representations require verified mappings or adapters. Variants are not fixed wire layouts by default.

### 10.4 Callback association and lifetime

A callback parameter may specify `context: parameter`, `retention: call` or `retention: retained`, and `thread: caller` or `thread: any`. The named function parameter must be a `void*` context; the callback declaration marks exactly one `void*` parameter with `context: true`. The generated trampoline receives that context, not a global lookup. Call retention ends at native return; the provider must not invoke or store the callback thereafter. Retained callbacks require `registration: result` naming an owned resource returned by the registration operation; its release function must unregister and establish quiescence before returning. Failed registration must not retain the callback. A retained callback cannot synchronously release its own registration unless an adapter implements deferred destruction. Trampolines retain the foreign callable and runtime until quiescence. `thread: any` requires runtime thread attachment and concurrency support; unsupported backends reject it. Callback exceptions must be contained: a backend policy must supply a representable failure return and diagnostic handling, or reject generation. No unwinding crosses the ABI. Context parameters are hidden in managed facades only when exclusively used for this association. Native signatures remain unchanged.

### 10.5 Execution restrictions

Functions may declare `thread: any`, `thread: main`, or `thread: owner` with `thread_owner: parameter`. Absence means unspecified, not thread-safe. Main means the provider-designated main execution thread; owner means the thread recorded at resource acquisition. Backends must enforce known affinity or reject automatic exposure; scheduling onto another thread is an explicit backend policy, never implicit. Destruction obeys the release function's affinity, including finalization; if safe deferred cleanup is unavailable, the backend must require explicit close or reject the binding. These restrictions do not implement locking or certify concurrent safety. GIL release remains a separate backend decision.

### 10.6 ABI identity and versioning

A provider descriptor carries a descriptor format version, module identity, ABI revision and SHA-256 fingerprint. The canonical fingerprint input is UTF-8 JSON with sorted object keys, no insignificant whitespace, decimal integers, and arrays in semantic order; strings use JSON escaping with non-ASCII encoded directly. The versioned schema includes target ABI identity, resolved configuration, exported concrete symbols, calling conventions, native argument/result lowering, primitive widths and alignments, record sizes/alignments/offsets, enum storage, resource representation and callback signatures. Include transitive referenced type definitions once by qualified identity, sorted by identity. Layout facts come from target compiler probes or verified target ABI metadata, never host guesses. A separate semantic fingerprint uses the same canonicalization over resolved ownership, lifetime, status, buffer, variant and execution metadata, including referenced operations. Exclude documentation, source paths and emitter implementation versions. Fingerprint schema changes increment the format version. Exact equality is the default compatibility policy for independently replaceable providers; an explicit reviewed compatibility adapter may support other revisions. Check descriptors before exposing calls; no per-call hashing. Legacy static builds may use build-time verification instead. Fingerprints establish declared contract identity, not trust or implementation correctness.

### 10.7 Provider generation and bootstrap

Generation accepts `--role consumer|provider|both` (default consumer). A provider manifest maps concrete operations to implementation entry points and declares runtime initialization/shutdown and error containment policy. Provider emitters generate ABI exports, reverse conversion, ownership handling and runtime attachment. Unsupported lowering is an error. The initial C emitter and Proteus-facing bootstrap remain buildable without generated non-C artifacts. The backend contract itself must be expressed in FIDL and verified against the bootstrap ABI before a non-C emitter replaces or supplements a C emitter. A generated provider must pass the same descriptor, lifecycle and artifact tests as a native C plugin. The emitter implementation language is independent of its output language.

### 10.8 Asynchronous invocation

An asynchronous operation is represented by ordinary start, poll, cancel and release operations over an owned resource. An optional start-function property `async: {poll: function, cancel: function, release: function}` identifies these operations; the start returns exactly one owned resource (optionally with structural status). Poll takes a borrowed resource and returns a variant whose cases are `Pending`, `Ready` and `Failed` (payloads optional subject to variant rules). Cancel takes a borrowed resource and returns a boolean indicating acceptance, not completion. Release consumes the resource and must establish quiescence; cancellation is cooperative. Poll is nonblocking; terminal outcomes remain stable until release. Backends may expose futures using their own scheduler, but must not block an event loop or assume cancellation has stopped work. Retained inputs require explicit owner lifetimes or adapters. Complex owned completion payloads use separate accessor operations. No universal scheduler is required.

### 10.9 Alternative invocation mechanisms

Invocation is independent of emitter loading. The native profile selects `direct`, `shared_memory` or `rpc` through an invocation configuration; direct remains the default. Transport implementations are optional separately selected Proteus generation plugins, not mandatory application dependencies. Remote-capable interfaces must use pointer-free values, variants, explicitly sized buffers and opaque provider-scoped resource identifiers; native addresses, raw pointers and callbacks cannot cross a process boundary without an explicit adapter. The transport must define framing, schema identity, request correlation, bounds, authentication where applicable, resource cleanup and failure reporting. A transport failure is distinct from a native status; no automatic retry of potentially executed operations. Shared-memory buffers require negotiated layout, bounds, synchronization and a lease preventing reuse while accessible. RPC may use Forma representations or another explicitly selected codec; no native struct padding or process pointers are serialized. The transport protocol and codec are separate versioned specifications; 1.0 defines the invocation contract and eligibility rules, not a universal wire protocol. Unsupported transport generation fails explicitly.

### 10.10 Acceptance and implementation order

Implement and test the core IR and C emitter first, then consumer bindings, resource/status/variant lowering, callbacks and affinity, provider generation and Proteus self-hosting. Async and transport implementations follow the native self-hosting milestone. Required fixtures include exactly-once retain/release, failure without reading inactive outputs, conditional consumption, unknown variant tags, callback quiescence and foreign-thread invocation, affinity violations, deterministic fingerprints and mismatch rejection, non-C provider round trips, cancellation races, and transport failure without duplicate execution. Optional transport backends must pass their own protocol and interoperability suites before claiming support.

## 11. Design boundaries

FIDL 1.0 intentionally provides no general contract expressions, validation adapters for ordinary function input, executable bodies, automatic interpretation of unannotated unions, unrestricted callback machinery, or mandatory exception mapping. Native adapters cover genuine representation/lifecycle mismatches, not routine mathematical or domain validation. The generator owns declarations and the translation boundary; implementation authors own all operational semantics.

The proposed syntax and rules, including §10, are specified here; no FIDL compiler has yet been implemented or benchmarked. The Logos grammar, Genesis integration and Proteus-backed host are implementation requirements, not verified existing integrations. Exact integration calls must follow the actual public APIs of those libraries; the backend contract above defines Forma's requirements without assuming an unpublished Proteus ABI. Complex native interfaces may require adapters or remain native-only. This is an explicit limitation of automatic binding generation, rather than a reason to expand FIDL into a second implementation language.

### Source basis

Design informed by the requested Logos, Genesis and Proteus architecture and the project's `Style-Guide.txt`, `nexus.h`, `blaze.h`, `ALGORITHMS.md`, `forma.h`, `DESIGN.md` and `README.md`. The examples preserve relevant existing Blaze naming and native kernel size conventions; native fragment paths and the illustrative `divide`, `work`, and `PacketHeader` interfaces are proposed examples, not claims about existing functions.
