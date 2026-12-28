# Forma, Marshal and plain C

In memory, the three are close: each ends up as a tightly laid out array, and reading or updating it costs about the
same. They differ in how data gets to and from disk. Forma maps a file instead of copying it and can commit a small
change without rewriting the file. It pays for that with a larger image, a lookup when records are touched one at a
time, a journal, and a much worse case when a commit touches nearly every page. Marshal keeps the smallest image and
writes it in one piece, and here it loads and converts no slower than plain C would lead you to expect.

## What was measured

One million particles: a `uint32_t` identifier, two `float[3]`, a `uint8_t` flag and a `double`. Plain C is an array
of these structs, written out whole. It is the reference for what the work costs with no library at all.

| | Record | Saved image |
| ----------- | ------------------ | ------------- |
| Plain C | 40 bytes, padded | 40.0 MB |
| Forma | 40 bytes, padded | 42.1 MB |
| Marshal | 37 bytes, packed | 37.0 MB |

Forma's extra 2 MB is mostly room: the table holds a power-of-two number of slots (1,048,576), and it keeps one bit per
slot for which records are live.

Measured 2026-12-28 on an i7-12650H (8 cores) in a Xen virtual machine, Linux 7.0.11, ext4, clang 22.1.7 at `-O3`.
Forma is at `8b37184`; Marshal is a source snapshot taken on 2026-12-08. Each program reports the best of five rounds,
and the tables give the median of seven such runs, in milliseconds.

**The machine was busy** (load average 8 to 12 on 8 cores), and some rows varied by a factor of two or more between
runs. Read differences under about 30% as ties. Anything that ends in a disk sync varied far more than that.

## In memory

| Operation | Plain C | Forma | Marshal |
| ----------------------------------- | ------- | ---------------------------------- | ------- |
| Build from an array of structs | 24 | 23 (bulk), 56 (record by record) | 19 |
| Read two fields of every record | 3.3 | 3.0 (spans), 5.5 (record by record) | 3.4 |
| Update three fields of every record | 4.3 | 3.5 (spans) | 4.3 |
| Read one field at random | 10 | 11 (view), 28 (record by record) | 11 |
| Copy out to an array of structs | 3.4 | 4.4 | 6.2 |
| Write into a memory buffer | 3.4 | 3.8 | 2.9 |
| Load from a memory buffer | 22 | 23 | 19 |

**Why they tie.** Once you hold a pointer to the records, neither library is involved. Forma's spans hand out runs of
ordinary structs, and Marshal hands out its packed array. The loops are then the same loops, limited by memory
bandwidth. On this processor, unaligned loads from the packed records did not show up as a cost.

**Where Forma is slower.** `forma_table_record_get` looks up the table and checks that the record is live on every
call. In a loop of a million calls that is most of the time: 28 ms against 11 ms through a view. It buys a `NULL`
instead of a stale record after a removal. Spans and views skip the cost.

**Copying out.** Marshal's records are packed, so turning them into C structs means moving five fields per record.
Plain C and Forma copy one block. This is the price of the 3 bytes per record saved, and it only applies if your code
wants the padded struct. Code that works on the packed data directly, or a Marshal layout that matches the struct,
would not pay it.

## On disk

| Operation | Plain C | Forma | Marshal |
| --------------------------------------- | ------------- | ------------------------------------- | ------- |
| Save a new file, durable | 155 | 105 | 107 |
| Change one record, durable | 1.0 (in place), 128 (rewrite) | 2.8 (atomic) | 112 |
| Change every hundredth record, durable | | 130 (atomic) | |
| Open a file and read it all | 23 | 3.4, or 4.7 fully checked | 25 |
| Open an older type and read it all | | 54 | 40 |
| Write as text | | 800 | 5400 |

**Saving a whole file** is bound by the disk. The three do the same thing (write, sync, rename, sync the directory),
and single runs ranged from 85 to 316 ms. These numbers do not separate them.

**Opening.** Plain C and Marshal both allocate memory and read the whole file into it, and most of the time is that
copy into fresh pages. Forma maps the file, so nothing is copied and pages come from the cache as they are read. The
advantage is largest here because the file was already cached. From a cold disk, reading it all would be limited by
the disk for all three. Forma's default open checks the header, types and table layout only (0.02 ms); it then
checks bounds as values are used.

The checks are not equal. Marshal's verification walks the block headers: each block's size and type. It does not look
inside an array of records, so its cost does not grow with them. Forma's full check also walks every value and the
allocator's bookkeeping.

**Changing one record.** Forma tracks which 4 KiB pages changed, writes them to a journal, syncs, then writes them in
place. A crash leaves the old or the new document. Marshal has no partial write in the API used here, so the whole
file is replaced: also atomic, at the cost of the whole file. The raw C in-place write shows how cheap it can be
without atomicity: a crash in the middle can leave half a record.

**Changing many records** is Forma's bad case. Every hundredth record is one per 4,000 bytes, so nearly every page is
dirty. The commit writes the table twice, to the journal and in place, and costs about as much as saving a whole file
or more. If most of the data changes between saves, a journal is the wrong tool.

**Older types.** Both read the file and rewrite the records with the new member. Forma notices the difference itself,
by matching the types the file carries against the program's, and converts a table when it is first used. In the
Marshal program the member is added by an explicit `marshal_struct_member_adds` call. Forma was slower here, though
this row varied widely (Forma 33 to 92 ms, Marshal 35 to 56 ms). We have not profiled it.

**Text.** The two formats differ (Forma 137 MB, Marshal 152 MB, a C-like listing), so this is not the same work. We
have not profiled why `marshal_print` takes several times longer.

## Choosing

| If you mostly | The trade-off |
| ----------------------------------------- | ------------------------------------------------------------------ |
| Load, work in memory, save whole | Little between them in speed. Marshal's image is 12% smaller |
| Open large files and touch part of them | Forma's mapping avoids reading what you do not use |
| Make small durable changes | Forma, unless you write your own journal |
| Rewrite most of the data before each save | A whole-file write (Marshal, plain C) does half the writing |
| Need only a fixed struct, one program | Plain C is as fast. It has no types in the file, checks or upgrades |

This compares one record type and one workload. It says nothing about strings, nested allocations, unions, many small
documents, memory use, or other compilers and processors.

## An earlier mistake in these numbers

Figures published before 2026-12-28 had Marshal reading records at the wrong size. The benchmark named a root pointer
in a handle made with `marshal_handle_create_empty`. There the first struct defined, `Particle`, is the root, so
naming the pointer added a member to every particle: 41 bytes each, read in steps of 37. The benchmark now finds the
records by allocation ID, and checks every field of every record before timing. Plain C's "open a file and read it
all" also changed: it used to read into memory that was already paged in.

## Run it yourself

```sh
cmake --build <release build> --target forma_benchmark
cmake -DFORMA_MARSHAL_DIRECTORY=<Marshal sources> <release build>
cmake --build <release build> --target forma_marshal_benchmark
```

Run both from a directory on the disk you want to measure; they write their files there. The workload is in
[`f_benchmark.h`](../benchmarks/f_benchmark.h). Marshal is compiled as `gnu99` with plain `-O3`; Forma with the
workspace's C90 flags, including `-fwrapv`, `-fno-strict-aliasing` and `-fno-omit-frame-pointer`.

If you know Marshal better than we do and there is a faster or fairer way to do one of these, we would like to hear it.
