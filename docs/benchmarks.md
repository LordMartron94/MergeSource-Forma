# Forma, Marshal and plain C

In memory the three are close: each ends up as a tightly laid out array, and reading or updating it costs about the
same. Both libraries can also use a file in place. Marshal, mapped, opens a file and saves a change to it at least as
fast as Forma, and keeps a smaller image. What Forma's extra cost buys is an atomic commit: it finds what changed by
itself, and a crash leaves the old document or the new one. Writes into a mapped Marshal file are not atomic.

## What was measured

Particles: a `uint32_t` identifier, two `float[3]`, a `uint8_t` flag and a `double`; one million of them unless a table
says otherwise. Plain C is an array of these structs, written out whole. It is the reference for what the work costs
with no library at all.

Each library is used in two ways where it has two:

- **Copying:** read the whole file into allocated memory, work on it, write it all back.
- **Mapped:** work directly on the file's pages. For Marshal this is `marshal_handle_create_static` on an `mmap` of the
  file. Forma always maps.

| | Record | Saved image, 1M records | Saved image, 10M records |
| ------- | ---------------- | ----------------------- | ------------------------ |
| Plain C | 40 bytes, padded | 40.0 MB | 400 MB |
| Forma | 40 bytes, padded | 42.1 MB | 673 MB |
| Marshal | 37 bytes, packed | 37.0 MB | 370 MB |

A Forma table holds a power-of-two number of slots, plus one bit per slot for which records are live. A million records
fit 1,048,576 slots with little to spare. Ten million need 16,777,216, so about 40% of them are empty.

Measured 2026-12-28 on an i7-12650H (8 cores) in a Xen virtual machine, Linux 7.0.11, ext4, at `-O3` with clang 22.1.7,
and gcc 15.3.1 where noted. Forma is at `8b37184`; Marshal is a source snapshot taken on 2026-12-08. Each program
reports the best of five rounds, and the tables give the median of seven such runs (three at 10M), in milliseconds.

**The machine was busy** (load average 6 to 12 on 8 cores), and some rows varied by a factor of two or more between
runs. Read differences under about 30% as ties. Anything that ends in a disk sync varied far more than that.

## In memory

| Operation | Plain C | Forma | Marshal |
| ----------------------------------- | ------- | ---------------------------------- | ------- |
| Build from an array of structs | 19 | 15 (bulk), 40 (record by record) | 17 |
| Read two fields of every record | 2.8 | 2.6 (spans), 6.2 (record by record) | 2.8 |
| Update three fields of every record | 3.4 | 3.3 (spans) | 3.2 |
| Read one field at random | 9.4 | 10 (view), 23 (record by record) | 9.7 |
| Copy out to an array of structs | | 4.3 | 4.9 |
| Write into a memory buffer | 2.7 | 3.7 | 2.2 |
| Load a memory buffer by copying it | 18 | 20 | 16 |
| Use a memory buffer in place | | | 0.0001 |

**Why they tie.** Once you hold a pointer to the records, neither library is involved. Forma's spans hand out runs of
ordinary structs, and Marshal hands out its packed array. The loops are then the same loops, limited by memory
bandwidth. On this processor, unaligned loads from the packed records did not show up as a cost.

**Where Forma is slower.** `forma_table_record_get` looks up the table and checks that the record is live on every
call. In a loop of a million calls that is most of the time: 23 ms against 10 ms through a view. It buys a `NULL`
instead of a stale record after a removal. Spans and views skip the cost.

**Using a buffer.** Marshal can set up a handle on bytes you already have, with no copy and no allocation. The Forma
call measured here, `forma_handle_open_image`, copies the image.

## On disk

| Operation | Plain C | Forma | Marshal, mapped | Marshal, copying |
| -------------------------------------- | ------------------------------ | ------------------------------- | --------------- | ---------------- |
| Open a file | | 0.014, or 1.1 fully checked | 0.005 | |
| Open a file and read it all | 2.3 (mapped), 18 (copying) | 2.8, or 3.7 fully checked | 2.3 | 19 |
| Change one record, durable | 1.3 (in place), 75 (rewrite) | 2.9 (atomic) | 0.68 | 98 (atomic) |
| Change every hundredth record, durable | | 118 (atomic) | 27 | |
| Save a new file, durable | 77 | 86 | | 91 |
| Open an older type and read it all | | 31 | | 36 |
| Write as text | | 680 | | 4400 |

**Saving a whole file** is bound by the disk. All three write, sync, rename and sync the directory, and single runs
ranged from 65 to 170 ms. These numbers do not separate them.

**Opening.** A mapped file is not copied: pages come from the page cache as they are read. Copying a file into fresh
memory costs eight times as much here, whichever library does it. The file was already cached; from a cold disk,
reading it all would be limited by the disk.

The checks are not equal. Marshal's verification walks the block headers: each block's size and type. It does not look
inside an array of records, so its cost does not grow with them, and turning it off made no measurable difference.
Forma's default open checks the header, types and table layout, then checks bounds as values are used. Its full check
also walks every value and the allocator's bookkeeping.

**Changing a mapped file.** Marshal's handle points at the file, so assigning to a record changes the file, and `msync`
makes it durable. You pick the range to sync (the program syncs the two pages around one record, and the whole file
for the 1% row), and a crash partway through can leave some records changed and others not, or half a record. Plain C
writing in place is the same. The static handle cannot change the size of the data.

Forma tracks which 4 KiB pages changed, writes them to a journal, syncs, then writes them in place. A crash leaves the
old or the new document. It costs about four times a mapped Marshal write here, both for one record and for 1%. The 1%
case is Forma's bad one: every hundredth record is one per 4,000 bytes, so nearly every page is dirty and the table is
written twice. If you need atomicity with Marshal and rewrite the whole file, that costs 98 ms whatever changed, so
Forma wins for a few records and loses when most pages change.

**Older types.** Both read the file and rewrite the records with the new member. Forma notices the difference itself,
by matching the types the file carries against the program's, and converts a table when it is first used. In the
Marshal program the member is added by an explicit `marshal_struct_member_adds` call.

**Text.** The two formats differ (Forma 137 MB, Marshal 152 MB, a C-like listing), so this is not the same work. We
have not profiled why `marshal_print` takes several times longer.

## Other sizes

| Operation | Records | Plain C | Forma | Marshal |
| -------------------------------- | ------- | -------------- | ------------- | ------------- |
| Read two fields of every record | 100k | 0.11 | 0.093 | 0.083 |
| | 10M | 25 | 25 | 23 |
| Open a file and read it all | 1k | 0.006 | 0.015 | 0.006 |
| (mapped) | 100k | 0.13 | 0.15 | 0.12 |
| | 10M | 29 | 32 | 25 |
| Change one record, durable | 1k | 0.66 | 2.3 | 0.60 |
| (in place) | 100k | 0.70 | 2.3 | 0.60 |
| | 10M | 5.7 | 6.0 | 0.61 |
| Change 1% of records, durable | 100k | | 15 | 3.3 |
| | 10M | | 990 | 190 |
| Save a new file, durable | 1k | 3.4 | 3.5 | 3.2 |
| | 10M | 840 | 1700 | 490 |
| Open an older type and read it all | 100k | | 3.2 | 0.77 |
| | 10M | | 580 | 350 |

Forma here uses its default open and spans; Marshal is mapped, except for saving and older types.

- **Small files** cost microseconds to open in all three. A durable change is then all disk sync: Forma's journal needs
  more syncing, so about 2.3 ms against 0.6 ms.
- **Ten million records** is where Forma's slot rounding shows: it saves and rewrites a much larger image. Its
  one-record commit also grows with the table, which we have not profiled.

**gcc** gave much the same picture as clang at 1M. No row moved enough, given the noise, to change a conclusion.

## Choosing

| If you mostly | The trade-off |
| --------------------------------------------- | ------------------------------------------------------------------------- |
| Load, work in memory, save whole | Little between them in speed. Marshal's image is smaller |
| Open large files and touch part of them | Both map the file. Forma also checks bounds as you go |
| Change records and can lose a file on a crash | Mapped Marshal (or plain C): fastest |
| Make small changes that must survive a crash | Forma, unless you write your own journal |
| Rewrite most of the data before each save | A whole-file write does half the writing of Forma's commit |
| Need only a fixed struct, one program | Plain C is as fast. It has no types in the file, checks or upgrades |

This compares one record type. It says nothing about strings, variable-length lists, nested data, unions, adding and
removing records, memory use, a cold page cache, or other processors.

## Earlier mistakes in these numbers

- **Marshal was made to copy.** An earlier version of this page said Marshal had to read the whole file into memory and
  replace it to change one record. Eskil Steenberg pointed out that Marshal reads and writes memory-mapped data with no
  copy or allocation, and has from the start. The mapped rows are new, and they reverse what we said about opening and
  small changes.
- **Marshal read records at the wrong size.** Figures published before 2026-12-28 came from a benchmark that named a
  root pointer in a handle made with `marshal_handle_create_empty`. There the first struct defined, `Particle`, is the
  root, so naming the pointer added a member to every particle: 41 bytes each, read in steps of 37. The benchmark now
  finds the records by allocation ID, and checks every field of every record before timing.
- **Plain C read into memory that was already paged in** in "open a file and read it all".

## Run it yourself

```sh
cmake --build <release build> --target forma_benchmark
cmake -DFORMA_MARSHAL_DIRECTORY=<Marshal sources> <release build>
cmake --build <release build> --target forma_marshal_benchmark
```

Add `-DCMAKE_C_FLAGS=-DF_BENCHMARK_RECORDS=10000000U` to the configure step for another record count.

Run both from a directory on the disk you want to measure; they write their files there. The workload is in
[`f_benchmark.h`](../benchmarks/f_benchmark.h). Marshal is compiled as `gnu99` with plain `-O3`; Forma with the
workspace's C90 flags, including `-fwrapv`, `-fno-strict-aliasing` and `-fno-omit-frame-pointer`.

If you know Marshal better than we do and there is a faster or fairer way to do one of these, we would like to hear it.
