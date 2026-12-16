"""NumPy uses native offsets, pins owners, and writes through dirty spans."""

from __future__ import annotations

import gc
import unittest
from collections.abc import Mapping
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import TYPE_CHECKING, cast

if TYPE_CHECKING:
    import numpy.typing as npt

try:
    import numpy as np
except ImportError as error:
    raise unittest.SkipTest("NumPy is optional") from error

from forma import Runtime


class NumPyTests(unittest.TestCase):
    def test_native_padding_nested_arrays_and_aliases(self) -> None:
        with Runtime() as runtime:
            runtime.register(
                """
                typedef real64 Price;
                struct Point { real32 x; real32 y; };
                struct Sample {
                    uint8 flag;
                    Price price;
                    struct Point point;
                    real32 features[3];
                    uint64 product;
                };
                """
            )

            with runtime.create() as document:
                table = document.table("Sample")
                dtype = table.dtype
                definition = runtime.definition("Sample")

                self.assertEqual(dtype.itemsize, definition["size"])
                self.assertIsNotNone(dtype.fields)

                if dtype.fields is None:
                    self.fail("structured dtype fields are absent")

                fields = cast(
                    "Mapping[str, tuple[np.dtype[np.generic], int]]", dtype.fields
                )

                for name, _, offset in definition["fields"]:
                    self.assertEqual(fields[name][1], offset)

                source = np.zeros(10000, dtype=dtype)
                source["product"] = np.arange(10000)
                source["price"] = 3.25
                source["features"][:, 1] = 2.5
                source["point"]["x"] = 1.75
                self.assertEqual(table.extend(source), 0)

                count = 0
                array: npt.NDArray[np.void] | None = None

                for array in table.arrays():
                    prices = cast("npt.NDArray[np.float64]", array["price"])
                    features = cast("npt.NDArray[np.float32]", array["features"])
                    coordinates = cast("npt.NDArray[np.float32]", array["point"]["x"])
                    products = cast("npt.NDArray[np.uint64]", array["product"])

                    self.assertFalse(array.flags.owndata)
                    self.assertFalse(array.flags.writeable)
                    np.testing.assert_array_equal(prices, np.full(len(array), 3.25))
                    np.testing.assert_array_equal(
                        features[:, 1], np.full(len(array), 2.5)
                    )
                    np.testing.assert_array_equal(
                        coordinates, np.full(len(array), 1.75)
                    )
                    np.testing.assert_array_equal(
                        products[:1], np.array([count], dtype=np.uint64)
                    )
                    count += len(array)

                    with self.assertRaises(ValueError):
                        array.setflags(write=True)

                    del prices, features, coordinates, products

                del array
                self.assertEqual(count, 10000)

    def test_numpy_slices_hold_lease_and_committed_edits_survive_reopen(self) -> None:
        with TemporaryDirectory() as directory, Runtime() as runtime:
            runtime.register("struct Sale { uint64 product; real64 demand; };")
            path = Path(directory) / "forecast.forma"

            with runtime.open(path, "a") as document:
                table = document.table("Sale")
                _ = table.extend(np.zeros(5000, dtype=table.dtype))
                document.commit()
                array: npt.NDArray[np.void] | None = None

                for array in table.arrays(writable=True):
                    array["demand"] = 12.5

                del array
                document.commit()

                span = table.span(writable=True)
                array = np.frombuffer(span, dtype=table.dtype)
                alias = array["demand"][::2]
                del array

                with self.assertRaises(BufferError):
                    span.close()

                with self.assertRaises(BufferError):
                    document.commit()

                alias[:] = 99.0
                count = len(alias)
                del alias
                _ = gc.collect()
                span.close()
                document.commit()

            with runtime.open(path) as reader:
                table = reader.table("Sale")
                self.assertEqual(table[0]["demand"], 99.0)
                self.assertEqual(table[1]["demand"], 12.5)
                self.assertEqual(table[2 * (count - 1)]["demand"], 99.0)

    def test_removed_slots_have_an_explicit_mask(self) -> None:
        with Runtime() as runtime:
            runtime.register("struct Sample { uint64 id; };")

            with runtime.create() as document:
                table = document.table("Sample")
                source = np.zeros(5, dtype=table.dtype)
                source["id"] = np.arange(5)
                _ = table.extend(source)
                table.remove(1)
                table.remove(3)
                mask = table.live_mask()
                np.testing.assert_array_equal(mask, [True, False, True, False, True])

                span = table.span()
                array = np.frombuffer(span, dtype=table.dtype)
                live = array[mask[span.start : span.start + span.count]]
                np.testing.assert_array_equal(live["id"], [0, 2, 4])
                del array
                span.close()

    def test_dtype_rejects_managed_storage(self) -> None:
        with Runtime() as runtime:
            runtime.register("struct Named { char *name; };")

            with self.assertRaises(TypeError):
                _ = runtime.dtype("Named")

    def test_old_schema_is_converted_before_exposing_numpy_memory(self) -> None:
        with TemporaryDirectory() as directory:
            path = Path(directory) / "old.forma"

            with Runtime() as old:
                old.register("struct Sale { uint32 product; real32 demand; };")

                with old.open(path, "a") as document:
                    table = document.table("Sale")
                    source = np.zeros(3, dtype=table.dtype)
                    source["product"] = [1, 2, 3]
                    source["demand"] = [2.5, 3.5, 4.5]
                    _ = table.extend(source)
                    document.commit()

            with Runtime() as current:
                current.register(
                    """
                    struct Sale {
                        uint64 product;
                        real64 demand;
                        real64 trend FORMA_DEFAULT(1.5);
                    };
                    """
                )

                with current.open(path) as document:
                    table = document.table("Sale")
                    array: npt.NDArray[np.void] | None = None

                    for array in table.arrays():
                        products = cast("npt.NDArray[np.uint64]", array["product"])
                        demand = cast("npt.NDArray[np.float64]", array["demand"])
                        trend = cast("npt.NDArray[np.float64]", array["trend"])
                        np.testing.assert_array_equal(products, [1, 2, 3])
                        np.testing.assert_array_equal(demand, [2.5, 3.5, 4.5])
                        np.testing.assert_array_equal(trend, [1.5, 1.5, 1.5])
                        del products, demand, trend

                    del array


if __name__ == "__main__":
    _ = unittest.main()
