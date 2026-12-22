# Forma for Python

Python 3.12+ bindings for Forma documents, with an optional NumPy interface.
The CPython extension exports contiguous record spans through the buffer
protocol. NumPy sees the native record stride, padding, nested structs and
fixed arrays directly. NumPy is imported only by numerical helpers.

Forma suits materialized analytical datasets, model inputs and intermediate
results. Operational coordination, queries, indexes and concurrent writers
remain responsibilities of the consuming application or its database.

## Build

In the [parent CMake project](../README.md#dependencies-and-build), enable
`FORMA_BUILD_PYTHON=ON` and select the intended `Python3_EXECUTABLE`. Build the
`forma_python` target. The importable package is written to the `python`
subdirectory of Forma's binary directory; add that directory to `PYTHONPATH`.
The extension inherits the native target's record-index width and checks it
against the loaded library at import time.

A standalone build or wheel consumes existing Forma, Nexus and Echo shared
libraries and their public headers:

```sh
cmake -S python -B build-python \
    -DCMAKE_INCLUDE_PATH='/path/to/forma;/path/to/nexus;/path/to/echo;/path/to/stb' \
    -DCMAKE_LIBRARY_PATH=/path/to/native/lib \
    -DCMAKE_INSTALL_RPATH=/path/to/native/lib \
    -DPython3_EXECUTABLE=/path/to/python
cmake --build build-python
PYTHONPATH=build-python /path/to/python -m unittest discover -s python/tests -v
```

Run those commands from the Forma source directory. To build a wheel instead:

```sh
python -m pip wheel ./python \
    -Ccmake.define.CMAKE_INCLUDE_PATH='/path/to/forma;/path/to/nexus;/path/to/echo;/path/to/stb' \
    -Ccmake.define.CMAKE_LIBRARY_PATH=/path/to/native/lib \
    -Ccmake.define.CMAKE_INSTALL_RPATH=/path/to/native/lib
```

Match a 64-bit-index native build with `-DFORMA_INDEX_64=ON` for CMake, or
`-Ccmake.define.FORMA_INDEX_64=ON` when building a wheel. Shared libraries are
loaded dynamically and must remain available, including their dependencies.
Install the package's `numpy` extra to use the numerical helpers. The native
extension requires a CPython build with the GIL; subinterpreters are unsupported.

## Computation over records

```python
import numpy as np

from forma import Runtime

with Runtime() as runtime:
    runtime.register("""
        struct Features {
            uint64 product;
            real64 last_week[7];
            real64 forecast;
        };
    """)

    with runtime.open("forecast.forma", "a") as document:
        features = document.table("Features")

        if len(features) == 0:
            incoming = np.zeros(1000, dtype=features.dtype)
            incoming["product"] = np.arange(1000)
            incoming["last_week"] = np.arange(7, dtype=np.float64)
            features.extend(incoming)

        for batch in features.arrays(writable=True):
            batch["forecast"] = batch["last_week"].mean(axis=1)

        del batch
        document.commit()
```

`extend` copies an input buffer into Forma. Its byte layout must match
`table.dtype`, including native byte order, offsets and stride. It requires a
nonempty contiguous buffer containing whole records. Ordinary `append()`
creates one record using the schema's defaults. Scalar access supports numeric,
enum and text fields, including dotted paths through nested structs:

```python
record = features[0]
record["forecast"] = 8.5
value = record["forecast"]
```

Perform scalar writes after releasing any spans. Integers must fit Python's
native 64-bit conversion boundary; Forma saturates them to the destination
field's limits. Text is UTF-8 and embedded NUL is rejected. Complex list,
reference and union path operations are not yet exposed by this package.

## Buffer ownership

- `table.span(start, writable=False)` returns the longest contiguous run from
  that slot to a segment boundary. `span.start`, `span.count` and `span.stride`
  describe it. `memoryview(span)` exposes its bytes without NumPy.
- `table.spans()` and `table.arrays()` iterate separate runs. Combining runs
  into one array with `np.concatenate` copies data.
- A span retains its document; the document retains its runtime. Derived
  memoryviews, NumPy arrays and slices retain the span until they are released.
- Read-only buffers cannot be made writable through NumPy. Writable spans use
  `forma_table_span_edit`, which marks the entire run dirty.
- Document mutation, saving, committing and closing raise `BufferError` while
  any span exists. Release arrays and slices, then call `span.close()` or drop
  the span. Acquire fresh writable spans after each commit.
- Iterators can retain the current span while suspended. Exhaust or close an
  iterator and release its yielded objects before committing. A `for` loop also
  retains its last value, which is why the example deletes `batch`.
- Raw buffers support numeric fields, enums, opaque bytes, fixed arrays and
  structs containing these. Text, lists, references and tagged unions use
  managed storage and cannot be exposed as raw record buffers.

Spans count **slots**, including removed records. For append-only data every
slot is live. Otherwise use `table.live_mask()` and slice it with each span's
`start` and `count`; filtering an array with that mask copies the selected
records. `len(table)` counts live records and `table.slot_count` counts slots.
Removed indices can be reused, so a `Record` names its current slot rather than
holding a generation-checked identity.

Native calls retain the GIL and are serialized by it. NumPy and other native
buffer consumers may release the GIL: the application must synchronize their
access to shared spans, including overlapping writable views. Forma's native
file locks and single-writer rules still apply.

## Documents and errors

`runtime.create()` creates an in-memory document. `runtime.open(path, mode)`
accepts `r` (existing, read-only), `r+` (existing, writable) and `a` (open or
create). Full verification is the default; `full_verification=False` selects
Forma's structure check. Existing files register their stored types in the
runtime. Register newer declarations before opening to use native lazy schema
conversion. `allow_data_loss=True` permits commits after a lossy conversion.

`document.save_as(path)` saves a copy and retains the original document's file
association. Open the destination with `r+` to commit subsequent changes there.
Context managers close without committing. `document.root` gets or sets a live
`Record` in the same document, and `document.verify()` checks all values.

Native failures raise `FormaError`, carrying an owned message and numeric
`code`. Invalid Python arguments raise standard Python exceptions before
reaching native assertion-based APIs. Runtime type definitions returned by
`runtime.definition(name_or_id)` are owned snapshots, including field offsets.
`Runtime.native` and `Document.native` expose the same validated low-level
operations used by the convenience classes.
