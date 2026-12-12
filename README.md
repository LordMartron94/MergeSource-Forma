# Forma

Forma owns the definition, representation and transformation of data across systemic boundaries.

Types are declared as C (or registered by call). Records of them live in a document whose layout in memory is its file:
opening maps it, edits happen in place, and a commit writes the changed pages, all or nothing.

```c
FormaTypeDefinitionID agent;
FormaField            energy;
FormaHandle          *handle;
uint32                index;

/* Error checks left out. */
forma_parser_declarations_register(runtime, "struct Agent { char *name; double energy FORMA_DEFAULT(1); };");
forma_runtime_type_definition_id_find(runtime, "Agent", &agent);
forma_field_resolve(runtime, agent, "energy", &energy);

handle = forma_handle_create(runtime);
forma_table_record_append(handle, agent, &index);
forma_field_number_set(forma_table_record_edit(handle, agent, index), energy, 0.5);
forma_handle_save_as(handle, "agents.forma");

/* From here on, forma_handle_commit makes the changes durable. */
forma_handle_destroy(handle);
```

- Documents open on machines of another word size or byte order.
- A document written with older types is converted on opening, matching fields by name.
- `forma_format_write` and `forma_format_read` give a readable text form.
- `forma_codegen <declarations> <prefix> <header>` writes C structs and typed accessors.
- Custom types are registered with their size, alignment and hooks.

## Speed

Medians of five runs on 1,000,000 records of 40 bytes (i7-12650H under Xen, clang -O3, 2026-12-12), in
milliseconds. Plain structs are the floor: an array in memory, written out whole.

| Operation                           | Plain structs     | Forma          | Marshal |
| ----------------------------------- | ----------------- | -------------- | ------- |
| Build from structs                  | 32                | 32 (bulk)      | 88      |
| Read two fields of every record     | 2.7               | 3.2 (spans)    | 2.6     |
| Update three fields of every record | 3.6               | 4.0 (spans)    | 3.4     |
| Read at random                      | 28                | 37 (view)      | 28      |
| To a memory buffer                  | 5.4               | 5.7            | 6.0     |
| From a memory buffer, checked       | 32                | 36             | 33      |
| Save a new file, durable            | 45                | 87             | 49      |
| Change one record, durable          | 0.7 (in place)    | 2.8 (atomic)   | 49      |
| Open a file and read it all         | 8.0               | 5.8            | 30      |
| Open a file of an older type        |                   | 71             | 68      |
| Write as text                       |                   | 1070           | 3500    |

- A table is a few segments that never move, so records keep their addresses as it grows. A random read pays
  for finding the segment.
- Saving a new file compacts the document into fresh memory first.
- A commit writes changed 4 KiB pages twice (journal, then in place). When nearly every page changed, it costs
  twice a whole-file write.
- Appending one record at a time costs about 50 ns more than appending in bulk.

```sh
cmake --build <release build> --target forma_benchmark
cmake -DFORMA_MARSHAL_DIRECTORY=<Marshal sources> <release build>
cmake --build <release build> --target forma_marshal_benchmark
```

See [`forma.h`](./forma.h) for the interface and [`DESIGN.md`](./DESIGN.md) for what Forma is and is not.
