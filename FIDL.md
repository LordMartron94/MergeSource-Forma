# Forma Interface Definition Language (FIDL)

**Language and compiler specification — proposed version 1.0, revised**

## 1. Ownership and scope

Forma owns the definition, representation and transformation of interfaces across systemic boundaries. `Forma::Interface` describes native interfaces and generates their declarations and foreign-language bindings. The native library owns the implementation and execution of its operations.

FIDL is a declaration language, not an implementation language or a design-by-contract system. Its purpose is to supply the minimum information required to generate correct native declarations and safe, efficient bindings.

### Goals

- One authoritative, language-independent source of public interface declarations.
- Simple syntax, namespacing, import/export, reusable types and finite declaration specialization.
- Native layout by default, with explicit layout constraints where required.
- Ahead-of-time generation, direct native calls and zero-copy buffer interoperability.
- Explicit memory representation, ownership and lifetime information where the signature alone is insufficient.
- Support for externally linked functions, header-defined static functions, constants and typed macro-backed operations.
- No dependency on Forma at runtime in generated bindings.

### Non-goals

FIDL does not describe algorithms, function preconditions, postconditions, domain restrictions, numerical validity, business rules, synchronization implementations or exception policies. It does not duplicate native input validation, translate assertions into exceptions, establish a universal ABI, infer ownership from C, or guarantee that arbitrary native implementations are memory-safe.

For example, whether interpolation accepts non-finite numbers, whether a matrix is positive definite, or whether a divisor is zero is the implementation's concern. These requirements may appear in prose documentation but do not generate checks. A binding can still fail before native entry if a value cannot be represented in the native type, a handle has been released, or a buffer cannot safely supply the memory described by its arguments. These checks protect the *translation boundary*, not the algorithm. A native assertion may terminate the entire host process; generated bindings do not promise otherwise.

### Architecture

```text
FIDL modules --> lexer/parser --> semantic interface IR
                                       |
                     build configuration + native manifest
                                       |
                               resolved interface
                              /         |         \
                        C header    CPython      docs
                            |       extension
                            +-----------+
                                 native compiler / linker
```

FIDL describes the logical interface. The native build profile selects configuration and ABI. The native manifest associates declarations with implementations and specifies any native or backend-specific adaptation. The actual native compiler determines calling conventions and ordinary record layouts. No FIDL declaration mentions Python, C, a GIL, native compiler attributes or implementation file paths.

`Forma::Interface` is an optional build target, with `forma_interface.h` and a `forma_interface` CLI. It depends on Nexus and may reuse representation-neutral Forma facilities, but not the document runtime or its persistence layout rules. The handwritten recursive-descent frontend emits an AST independently of semantic resolution; a future Logos frontend can replace it without changing the IR or generators.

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

The grammar below is normative; the semantic restrictions on property names and values are specified in subsequent sections. `doc`, `identifier`, `number`, and `string` are lexical tokens. `EOF` is the end of input.

```ebnf
file           = "module" qualified ";" { item } EOF ;
item           = [ doc ] [ "export" ] ( import | declaration ) ;
import         = "import" qualified [ "as" identifier ] ";"
               | "from" qualified "import" ( "*" | imported |
                   "{" imported { "," imported } [ "," ] "}" ) ";" ;
imported       = identifier [ "as" identifier ] ;
qualified      = identifier { "." identifier } ;
declaration    = primitive | alias | record | opaque | enumeration | constant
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
callback       = "callback" identifier parameters "->" results ";" ;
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

Atoms are integer (decimal or hexadecimal) and decimal floating literals, `true`, `false`, `infinity`, `nan`, `null` where a nullable value is applicable, qualified names and parenthesized expressions. Precedence from highest to lowest: unary `+ - ! ~`; `* / %`; `+ -`; `<< >>`; `< <= > >=`; `== !=`; `&`; `^`; `|`; `&&`; `||`. Binary operators associate left; logical operators short-circuit. Integer arithmetic is exact until checked conversion to the declared type; integer division truncates toward zero. Bitwise operations require nonnegative integers of known width; complement is masked to that width. Division by zero, invalid shifts and unrepresentable constants are compilation errors. Floating expressions use IEEE round-to-nearest ties-to-even in the declared precision, with explicit non-finite literals supported. Mixed integer/float arithmetic is not supported. No arbitrary calls, assignments, pointer dereferences or indexing occur in expressions.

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

Records have nonempty, ordered fields with distinct names. Arrays have positive compile-time extents and contiguous storage. `opaque struct` has identity but no public size or layout and is usable only through pointers. Unions share storage; raw unions may be generated for native consumers but automatic high-level exposure requires an adapter to identify the active member. FIDL does not introduce a tagged-union validation language.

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

Templates expand into concrete declarations before native generation. Each dimension provides ordered label/type pairs. Multiple dimensions expand as a Cartesian product; names append the labels, separated by `_` between dimensions (`blaze_numerics_lerpi8`). A template may specify `name_pattern` with `{name}` and type-variable label placeholders such as `{T}`. This is the only name substitution mechanism. Record templates are referenced through their expanded names. The compiler rejects duplicate generated identities and bounds expansion size. Documentation may use the same label substitutions.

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

Results describe produced values; caller-provided writable storage remains an explicit pointer parameter. Output slots are initialized by native code before they may be read. If some results are initialized only on success, the native adapter must implement that success-dependent marshalling; the generator cannot guess it. Native status values are ordinary return values in FIDL. A backend adapter may turn them into exceptions, interpret sentinels, copy error diagnostics or perform failure cleanup. No general `error`, `requires` or `ensures` expression language is provided. Legacy result placement and argument ordering are external native mappings.

### Pointer descriptions

A pointer type describes native representation, not necessarily a safe high-level value. Only add properties needed to expose it safely. Unannotated pointers are legal native declarations; they are not automatically exposed as raw addresses in safe bindings.

| Property | Meaning |
|---|---|
| `ownership: borrowed` | No ownership transfer. |
| `ownership: owned` | Result is caller-owned; `release` is mandatory. |
| `ownership: transferred` | Input is consumed unconditionally when native entry occurs. Conditional consumption requires an adapter. |
| `release: function` | Allocator-matched consuming release function for an owned result. |
| `lifetime: call` | Borrowed storage is used only during the call. Default for borrowed input buffers and strings. |
| `lifetime: owner`, `owner: name` | Borrow is tied to a named parameter/result or `self` for a field. |
| `lifetime: static` | Borrow remains valid for the loaded native provider's lifetime. |
| `nullable: true` | Null pointer is representable as absence; default false. |
| `length`, `shape`, `strides`, `capacity` | Accessible buffer layout, described below. |
| `encoding`, `termination` | String representation (`utf8`, `ascii`, `bytes`; `nul` or `none`). |
| `alignment` | Required pointee alignment in bytes, at least natural alignment. |

`const T*` prohibits writes through that pointer; `T* const` prohibits reassignment of a stored pointer. Neither specifies ownership or lifetime. Writable pointer arguments are passed to writable storage; a separate `in/out/inout` taxonomy is unnecessary for ordinary arrays. Logical results already cover generated output slots.

Returned owned handles must name a compatible destructor. A borrowed result must have a stable owner or static lifetime. An ephemeral return that needs copying, a pool-owned error, arbitrary borrowed fields, retained callbacks, conditional transfers, refcounted shared ownership or selective invalidation may require an adapter. The binding does not guess allocator conventions, ownership graphs or arbitrary invalidation rules.

Managed handles retain dependencies and track consumption. A parent cannot be explicitly closed while dependent handles or exported memory views remain live, unless a trusted adapter defines safe invalidation. An operation that invalidates all borrows of a parameter may declare `invalidates: [parameter]`; the binding refuses that operation while outstanding raw buffer exports exist and invalidates managed dependent views before native entry. This is an unconditional conservative rule; conditional or selective invalidation requires an adapter. Native code must not invalidate live exported memory through untracked paths. Keeping an owner alive does not prevent external native mutation or races.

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
export callback Progress(real64 fraction) -> (boolean);
export fn work(Progress progress, void* context) -> ();
```

A callback denotes a function-pointer signature. Its logical parameters/results lower using the same rules as functions; a native context argument is declared explicitly where present, never implicitly added to the ABI. Callback declarations do not specify invocation code, exception policy or threading policy. Native C generation supports typed callbacks directly. Automatic high-level invocation requires a reviewed adapter identifying the context transport, retention, calling thread, error result and release/quiescence mechanism. The adapter may be shared across compatible signatures. This deliberately excludes generic callback trampolines from the first version's automatic safe surface. The same applies to raw `void*` user data.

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
| `backend` | Backend-specific exposure, scheduling and conversion policy. |

A function defaults to linked delivery, with native symbol equal to its concrete name. Overrides support `delivery` (`link`, `header`, `macro`, `adapter`), `symbol`, `fragment`, `native_arguments`, `native_result`, `attributes` and `adapter`. `native_arguments` is an ordered list of logical input names or `out.<result>` slots, each used exactly once. `native_result` is `void` or the returned logical result name. Defaults follow §5.1. A mapping requiring expressions, conditional outputs or nontrivial transformations requires an adapter, not arbitrary strings evaluated by the generator. `attributes` names native decoration macros defined in the build profile. Adapter descriptors provide `symbol`, `header`, and `purpose`; an adapter implements the normalized logical signature and is compiled/linked as ordinary native code. Backend-specific adapter entry points follow the backend's documented C interface. No unchecked function pointer casts.

The `types` map associates a declaration with a native spelling when the standard mapping would change a legacy source interface; `constants` maps exceptional constants to native expressions. Native mappings must be verified by compilation. Paths are relative to the manifest and bounded by declared source roots. Duplicate/unknown keys and unresolved identities are errors. The manifest does not duplicate ownership metadata or encode application-level checks.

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

A native build profile identifies the target architecture, ABI/toolchain family, configuration values, native decorations and ABI-affecting flags. The build system supplies target information rather than using the generator host's properties. C is the initial native ABI realization; a consumer language never independently chooses a native struct layout or calling convention.

The C backend uses supported native spellings for exact-width types and compiler checks for sizes, alignment and offsets. Respect Dependable C: use compatible typedef assertions and supported extensions rather than requiring C11 features in native public headers. CPython wrapper translation units may use a newer dialect without changing the library ABI.

Build bindings against the same headers, configuration and compatible binary as the native provider. For controlled static builds or packages, establish this through the build and distribution pipeline. Independently replaceable dynamic providers require a compatible ABI revision or a provider descriptor verified at load time; a header match alone cannot verify a separately built binary. An optional generated provider descriptor includes public layouts, signatures, configuration and ABI revision; it is not required in every legacy library. The manifest/build system owns provider identity and compatibility policy. Native ABI verification is a build/load concern, not per-call overhead.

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

The compiler is divided into lexer/parser, module/type resolution, configuration/template expansion, native lowering and backend emitters. Semantic analysis checks declarations for consistency and representability; it does not analyze algorithms. Diagnostics include source locations and reasons for rejection. Bound import depth, recursion and expansion size. Generation is deterministic and does not overwrite valid artifacts on failure. Build dependencies include all imported FIDL modules, profiles, manifests and native fragments.

CLI (repeat `--root` and `--manifest` as needed):

```text
forma_interface check    --root <dir> --module <name> --profile <json> --manifest <json>
forma_interface generate --root <dir> --module <name> --profile <json> --manifest <json> --backend c|python|docs --out <dir>
forma_interface inspect  --root <dir> --module <name> --profile <json> --manifest <json>
```

`check` resolves without publishing; `generate` emits files and an explicit coverage report; `inspect` emits deterministic resolved-interface JSON. Exit codes: 0 success, 1 invalid interface or unsupported target, 2 command/I/O/environment error. Native compilation remains the consuming build system's responsibility; generated ABI verification must be compiled before packaging.

Acceptance criteria:

| Area | Verification |
|---|---|
| Language | Grammar, modules, collisions, recursive types, configurations, expansions, deterministic output. |
| Native compatibility | Existing consumer compilation, exported symbols, native widths/layouts, fixed constraints, configured variants. |
| Header functions | Multiple translation units, typed signatures, missing definitions, static/macro delivery and optimizer visibility. |
| Boundary safety | Representability, buffer extent/format/alignment, overflow, nullable pointers, handle consumption, lifetime retention, cleanup on failure. |
| Native adapters | Status-dependent results, error ownership, retained memory/callbacks, invalidation and synchronization specific to the adapter. |
| Performance | Compare direct C, handwritten extension and generated extension; then matched NumPy/SciPy workloads. |

Do not test for generated rejection of domain-invalid inputs: those tests belong to native implementation suites. Include a regression fixture proving ordinary representable scalar inputs are forwarded unchanged, with no extra finiteness/range predicates beyond conversion. Use ASan/UBSan and suitable thread checks for generated native wrappers. For supported dense arrays, require zero payload copies, no per-element wrapper operations, no allocation proportional to buffer size and no generic runtime dispatch. Measure fixed call cost separately from buffer acquisition and native computation. Compare matched precision, compiler flags, thread counts and allocation policy; FIDL does not guarantee that Blaze's kernels outperform NumPy or SciPy.

## 10. Design boundaries

FIDL 1.0 intentionally provides no general contract expressions, validation adapters for ordinary function input, executable bodies, automatic tagged-union interpretation, universal callback machinery, or automatic exception mapping. Native adapters cover genuine representation/lifecycle mismatches, not routine mathematical or domain validation. The generator owns declarations and the translation boundary; implementation authors own all operational semantics.

The proposed syntax and rules are specified here; no FIDL compiler has yet been implemented or benchmarked. Complex native interfaces may require adapters or remain native-only. This is an explicit limitation of automatic binding generation, rather than a reason to expand FIDL into a second implementation language.

### Source basis

Design informed by the project's `Style-Guide.txt`, `nexus.h`, `blaze.h`, `ALGORITHMS.md`, `forma.h`, `DESIGN.md` and `README.md`. The examples preserve relevant existing Blaze naming and native kernel size conventions; native fragment paths and the illustrative `divide`, `work`, and `PacketHeader` interfaces are proposed examples, not claims about existing functions.
