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

See [`forma.h`](./forma.h) for the interface and [`DESIGN.md`](./DESIGN.md) for what Forma is and is not.
