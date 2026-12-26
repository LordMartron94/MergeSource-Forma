# Forma

[Architecture decision index](docs/ADR-INDEX.md)

Forma owns the definition, representation and transformation of data across systemic boundaries.

Types are declared as C (or registered by call). Records of them live in a document whose layout in memory is its file:
opening maps it, edits happen in place, and a commit writes the changed pages, all or nothing. A file far larger than
memory costs what is used of it: opening a 1.2 GB document and reading one record takes 0.3 ms and 2 MB.

```c
FormaTypeDefinitionID agent;
FormaHandle          *handle;
FormaRecord           ada;

/* Error checks left out. */
forma_parser_declarations_register(runtime,
                                   "struct Item { char *name; float weight; };"
                                   "struct Agent { char *name; uint64_t id; struct Item items[]; };",
                                   &agent); /* the last struct declared */

handle = forma_handle_create(runtime);
forma_record_append(handle, agent, &ada);
forma_record_text_set(ada, "name", "Ada");
forma_record_uint_set(ada, "id", 7U);
forma_record_text_set(ada, "items[+].name", "sword"); /* appends */
forma_record_real_set(ada, "items[-1].weight", 3.0);  /* the last one */
forma_record_text_find(handle, agent, "name", "Ada", 0U, &ada); /* the first one of that name */
forma_handle_save_as(handle, "agents.forma");

/* save_as writes a copy; open that file for writing to commit further edits. */
forma_handle_destroy(handle);
```

`forma_record_texts_set` writes several texts of a record in one call. `forma_record_text_find` scans a table; Forma
keeps no index.

A path looks its names up on every call. In a loop over many records, resolve a `FormaField` once with
`forma_field_resolve` and use the `forma_field_*` calls on borrowed records, or take a span.

Declarations take the C scalar types, `char *` as text, `T *` to a struct as a link, `T name[]` as a growable list,
structs, unions and enums declared where they are used, `#define` constants, and `FORMA_DEFAULT`, `FORMA_UNIT` and
`FORMA_RANGE`.

- Opening checks that the file is a sound Forma document. Ask for full verification (`FVL_FULL`) when the file comes
  from someone else.
- A table written with older types is converted when first used, matching fields by name.
- The type system alone decides layouts, written out in `forma.h`, so any language can put its types over records.
- Documents open on machines of another word size or byte order.
- `forma_format_write` and `forma_format_read` give a readable text form.
- `forma_codegen <declarations> <prefix> <header>` writes C structs and typed accessors.
- Custom types are registered with their size, alignment and hooks.
- Record numbers are 32 bits; building with `FORMA_INDEX_64` makes them 64. Each build reads the other's files.
- [Python bindings](./python/README.md) expose documents, scalar fields and leased zero-copy NumPy spans.

## Dependencies and build

On Debian 12, run `sudo apt install build-essential cmake git libssl-dev`.
Other Linux systems need C and C++ compilers, CMake 3.20+, Git and OpenSSL 3
development files. Nexus fetches stb, xxHash, BLAKE3 and Argon2 during
configuration.

Start in a new directory containing this checkout named `forma`.
Clone the dependencies beside it.

```sh
git clone --branch public https://github.com/LordMartron94/MergeSource-Nexus.git nexus
git clone --branch public https://github.com/LordMartron94/MergeSource-Echo.git echo
```

Save this as `CMakeLists.txt` in the same parent directory.

```cmake
cmake_minimum_required(VERSION 3.20)
project(BuildForma LANGUAGES C)
include(CTest)
add_subdirectory(nexus)
add_subdirectory(echo)
add_subdirectory(forma)
```

Build from that parent directory.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2 --target forma
```

## Speed

Medians of seven runs on 1,000,000 records of 40 bytes (i7-12650H under Xen, clang -O3, 2026-12-12), in
milliseconds. Plain structs are the floor: an array in memory, written out whole.

| Operation                           | Plain structs  | Forma                              | Marshal |
| ----------------------------------- | -------------- | ---------------------------------- | ------- |
| Build from structs                  | 36             | 11 (bulk), 60 (record by record)   | 95      |
| Read two fields of every record     | 3.3            | 2.8 (spans), 7.2 (record by record) | 2.9    |
| Update three fields of every record | 4.0            | 3.6 (spans)                        | 3.7     |
| Read at random                      | 34             | 18 (view), 36 (record by record)   | 33      |
| To a memory buffer                  | 5.9            | 5.6                                | 6.2     |
| From a memory buffer                | 34             | 36                                 | 36      |
| Save a new file, durable            | 56             | 63                                 | 58      |
| Change one record, durable          | 0.8 (in place) | 3.0 (atomic)                       | 61      |
| Open a file and read it all         | 8.4            | 2.9, or 4.8 fully checked          | 33      |
| Open an older type and read it all  |                | 38                                 | 74      |
| Write as text                       |                | 1190                               | 4000    |

- Saving is disk bound: each of the three varied from 45 to 75 ms between runs.
- A record read or changed on its own costs a lookup and a check that it is live. Spans and views give the array.
- A commit writes changed 4 KiB pages twice (journal, then in place). When nearly every page changed, it costs
  twice a whole-file write.
- Segments of 2 MiB and more ask for large pages. Under the Linux defaults a first touch may then wait for the kernel
  to compact memory.

```sh
cmake --build <release build> --target forma_benchmark
cmake -DFORMA_MARSHAL_DIRECTORY=<Marshal sources> <release build>
cmake --build <release build> --target forma_marshal_benchmark
```

See [`forma.h`](./forma.h) for the interface and [`DESIGN.md`](./DESIGN.md) for what Forma is and is not.
