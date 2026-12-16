"""Exercise the native ownership boundary without requiring NumPy."""

from __future__ import annotations

import gc
import struct
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from forma import INDEX_SIZE, FormaError, Runtime

SCHEMA = """
struct Position { real64 x; real64 y; };
struct Observation {
    uint64 product;
    int32 units FORMA_DEFAULT(4);
    real64 price;
    struct Position position;
    real32 features[3];
};
struct Named { char *name; uint64 id; };
struct Linked { struct Named *target; };
struct Dynamic { real64 values[]; };
union Payload { real64 number; uint64 code; };
struct Tagged { union Payload payload; };
"""


class BindingTests(unittest.TestCase):
    def test_scalars_defaults_root_and_round_trip(self) -> None:
        with TemporaryDirectory() as directory, Runtime() as runtime:
            runtime.register(SCHEMA)

            with runtime.create() as document:
                table = document.table("Observation")
                record = table.append()

                self.assertEqual(record["units"], 4)
                record["product"] = (1 << 64) - 1
                record["price"] = 8.5
                record["position.x"] = -2.0
                document.root = record

                self.assertEqual(record["product"], (1 << 64) - 1)
                self.assertEqual(record["position.x"], -2.0)

                root = document.root
                self.assertIsNotNone(root)

                if root is not None:
                    self.assertEqual(root["price"], 8.5)

                names = document.table("Named")
                named = names.append()
                named["name"] = "café"
                named["id"] = 42

                path = Path(directory) / "history.forma"
                document.save_as(path)
                document.verify()

            with runtime.open(path, "r+") as writer:
                writer.table("Observation")[0]["price"] = 10.25
                writer.commit()

            # A fresh runtime gets the persisted schema from the document.
            with Runtime() as reader, reader.open(path) as restored:
                self.assertEqual(restored.table("Observation")[0]["price"], 10.25)
                self.assertEqual(restored.table("Named")[0]["name"], "café")

                with self.assertRaises(PermissionError):
                    _ = restored.table("Observation").span(writable=True)

                with self.assertRaises(PermissionError):
                    restored.table("Observation")[0]["units"] = 1

                restored.save_as(Path(directory) / "copy.forma")

    def test_segment_spans_and_bulk_import(self) -> None:
        with Runtime() as runtime:
            runtime.register("struct Sample { uint64 id; real64 value; };")

            with runtime.create() as document:
                table = document.table("Sample")
                source = b"".join(struct.pack("=Qd", i, i / 2) for i in range(10000))
                self.assertEqual(table.extend(source), 0)
                self.assertEqual(len(table), 10000)

                total = 0
                runs = 0

                for span in table.spans():
                    self.assertEqual(span.start, total)
                    self.assertEqual(span.stride, 16)

                    view = memoryview(span)
                    self.assertTrue(view.readonly)
                    self.assertEqual(view.nbytes, span.count * 16)
                    self.assertEqual(struct.unpack_from("=Q", view)[0], total)
                    total += span.count
                    runs += 1
                    view.release()
                    span.close()

                self.assertEqual(total, 10000)
                self.assertGreater(runs, 1)
                self.assertEqual(table[9999]["value"], 4999.5)

    def test_exported_views_pin_span_document_and_runtime(self) -> None:
        runtime = Runtime()
        runtime.register("struct Sample { uint64 id; };")
        document = runtime.create()
        table = document.table("Sample")
        _ = table.append()
        span = table.span(writable=True)
        view = memoryview(span)
        derived = view[:]
        view.release()

        with self.assertRaises(BufferError):
            span.close()

        with self.assertRaises(BufferError):
            document.close()

        with self.assertRaises(BufferError):
            runtime.close()

        with self.assertRaises(BufferError):
            document.commit()

        with self.assertRaises(BufferError):
            _ = table.append()

        with self.assertRaises(BufferError):
            table.remove(0)

        with self.assertRaises(BufferError):
            table[0]["id"] = 5

        derived.release()
        span.close()
        span.close()

        with self.assertRaises(ValueError):
            _ = memoryview(span)

        document.close()
        document.close()
        runtime.close()
        runtime.close()

    def test_view_survives_owners_being_garbage_collected(self) -> None:
        runtime = Runtime()
        runtime.register("struct Sample { uint64 id; };")
        document = runtime.create()
        table = document.table("Sample")
        record = table.append()
        record["id"] = 83
        span = table.span()
        view = memoryview(span)

        del record, table, document, runtime, span
        _ = gc.collect()

        self.assertEqual(struct.unpack_from("=Q", view)[0], 83)
        view.release()

    def test_writable_spans_reacquire_dirty_tracking_after_commit(self) -> None:
        with TemporaryDirectory() as directory, Runtime() as runtime:
            runtime.register("struct Sample { uint64 id; };")
            path = Path(directory) / "dirty.forma"

            with runtime.open(path, "a") as document:
                table = document.table("Sample")
                _ = table.append()
                document.commit()

                for value in (123, 456):
                    span = table.span(writable=True)
                    view = memoryview(span)
                    struct.pack_into("=Q", view, 0, value)
                    view.release()
                    span.close()
                    document.commit()

            with runtime.open(path) as reader:
                self.assertEqual(reader.table("Sample")[0]["id"], 456)

    def test_removal_bounds_and_invalid_arguments_are_exceptions(self) -> None:
        with Runtime() as runtime:
            runtime.register(SCHEMA)

            with runtime.create() as document:
                table = document.table("Observation")
                record = table.append()

                with self.assertRaises(FormaError):
                    _ = record["missing"]

                with self.assertRaises(TypeError):
                    record["features"] = 1

                with self.assertRaises(OverflowError):
                    record["product"] = -1

                with self.assertRaises(OverflowError):
                    _ = table[-1]

                with self.assertRaises(OverflowError):
                    _ = table[1 << (INDEX_SIZE * 8)]

                with self.assertRaises(ValueError):
                    _ = table.extend(b"short")

                with self.assertRaises(ValueError):
                    _ = table.extend(b"")

                table.remove(record.index)
                self.assertEqual(len(table), 0)
                self.assertEqual(table.slot_count, 1)
                self.assertFalse(table.is_live(record.index))

                with self.assertRaises(IndexError):
                    _ = record["product"]

                with self.assertRaises(IndexError):
                    _ = table.span(1)

                replacement = table.append()
                self.assertEqual(replacement.index, record.index)

            with self.assertRaises(ValueError):
                _ = table.append()

    def test_managed_storage_cannot_be_forged_through_buffers(self) -> None:
        with Runtime() as runtime:
            runtime.register(SCHEMA)

            with runtime.create() as document:
                for name in ("Named", "Linked", "Dynamic", "Tagged"):
                    table = document.table(name)
                    _ = table.append()

                    with self.assertRaises(TypeError):
                        _ = table.span(writable=True)

                    with self.assertRaises(TypeError):
                        _ = table.extend(bytes(runtime.definition(name)["size"]))

                named = document.table("Named")[0]

                with self.assertRaises(ValueError):
                    named["name"] = "bad\0text"

    def test_native_error_snapshot_and_invalid_file(self) -> None:
        with TemporaryDirectory() as directory, Runtime() as runtime:
            with self.assertRaises(FormaError) as first:
                runtime.register("struct Broken { missing field; };")

            message = str(first.exception)
            code = first.exception.code
            path = Path(directory) / "invalid.forma"
            _ = path.write_bytes(b"not a Forma document")

            with self.assertRaises(FormaError):
                _ = runtime.open(path)

            self.assertEqual(str(first.exception), message)
            self.assertEqual(first.exception.code, code)

    def test_cross_document_root_rejected(self) -> None:
        with Runtime() as runtime:
            runtime.register("struct Sample { uint64 id; };")

            with runtime.create() as first, runtime.create() as second:
                record = first.table("Sample").append()

                with self.assertRaises(ValueError):
                    second.root = record

    def test_python_buffer_callback_cannot_invalidate_native_call(self) -> None:
        with Runtime() as runtime:
            runtime.register("struct Sample { uint64 id; };")
            document = runtime.create()
            table = document.table("Sample")

            class ClosingBuffer:
                def __buffer__(self, _flags: int) -> memoryview:
                    document.close()

                    return memoryview(bytes(8))

            with self.assertRaises(ValueError):
                _ = table.extend(ClosingBuffer())

    def test_text_and_schema_inputs_reject_embedded_nul(self) -> None:
        with Runtime() as runtime:
            with self.assertRaises(ValueError):
                runtime.register("struct Sample { uint64 id; };\0ignored")

            with self.assertRaises(ValueError):
                _ = runtime.definition("é\0")


if __name__ == "__main__":
    _ = unittest.main()
