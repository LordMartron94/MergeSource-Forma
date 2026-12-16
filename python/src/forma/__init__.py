"""Forma documents, scalar fields and leased buffers for numerical computation."""

from __future__ import annotations

import os
from collections.abc import Buffer, Iterator
from types import TracebackType
from typing import TYPE_CHECKING, cast, final

from . import _native
from ._native import INDEX_SIZE, FormaError, Span

if TYPE_CHECKING:
    import numpy as np
    import numpy.typing as npt

__all__ = [
    "INDEX_SIZE",
    "Document",
    "FormaError",
    "Record",
    "Runtime",
    "Span",
    "Table",
]


@final
class Runtime:
    """Own registered types. Close documents before closing their runtime."""

    def __init__(self) -> None:
        self.native: _native.Runtime = _native.Runtime()

    def register(self, declarations: str) -> None:
        """Register Forma's C-like schema declarations, including defaults."""
        self.native.register(declarations)

    def definition(self, name_or_id: str | int) -> _native.Layout:
        """Return an owned snapshot of the native type layout."""
        return self.native.definition(name_or_id)

    def create(self) -> Document:
        """Create a writable in-memory document with no file yet."""
        return Document(self, _native.Document(self.native))

    def open(
        self,
        path: str | os.PathLike[str],
        mode: str = "r",
        *,
        full_verification: bool = True,
        allow_data_loss: bool = False,
    ) -> Document:
        """Open with r, r+ or a (create if absent). Verification is full by default."""
        native = _native.Document(
            self.native,
            os.fspath(path),
            mode,
            full_verification,
            allow_data_loss,
        )

        return Document(self, native)

    def dtype(self, name_or_id: str | int) -> np.dtype[np.generic]:
        """Build a NumPy layout from Forma's offsets and stride, without guessing."""
        import numpy as np

        definition = self.definition(name_or_id)
        size = definition["size"]
        kind = definition["kind"]
        representation = definition["representation"]

        if kind == 1:
            return self.dtype(definition["element"])

        if kind == 2:
            fields = definition["fields"]
            return np.dtype(
                {
                    "names": [field[0] for field in fields],
                    "formats": [self.dtype(field[1]) for field in fields],
                    "offsets": [field[2] for field in fields],
                    "itemsize": size,
                }
            )

        if kind == 5:
            element = self.dtype(definition["element"])

            return np.dtype((element, (definition["count"],)))

        numeric = (
            "u1",
            "u2",
            "u4",
            "u8",
            "i1",
            "i2",
            "i4",
            "i8",
            "f4",
            "f8",
        )

        if 0 <= representation < len(numeric):
            return np.dtype("=" + numeric[representation])

        if representation == 11:
            return np.dtype("=i4")

        if representation == 17:
            return np.dtype(f"V{size}")

        raise TypeError(
            f"{definition['name']} has no raw NumPy layout; use scalar access for text and structured storage"
        )

    def close(self) -> None:
        self.native.close()

    def __enter__(self) -> Runtime:
        return self

    def __exit__(
        self,
        exc_type: type[BaseException] | None,
        exc_value: BaseException | None,
        traceback: TracebackType | None,
    ) -> None:
        self.close()


@final
class Document:
    """A document that keeps its runtime alive and never commits implicitly."""

    def __init__(self, runtime: Runtime, native: _native.Document) -> None:
        self.runtime: Runtime = runtime
        self.native: _native.Document = native

    def table(self, name_or_id: str | int) -> Table:
        definition = self.runtime.definition(name_or_id)

        if definition["kind"] != 2 or definition["size"] == 0:
            raise TypeError("a table needs a defined struct type")

        return Table(self, definition["id"])

    @property
    def root(self) -> Record | None:
        root = self.native.root()

        if root is None:
            return None

        type_id, index = root

        return Record(self.table(type_id), index)

    @root.setter
    def root(self, record: Record) -> None:
        if record.table.document is not self:
            raise ValueError("root must belong to this document")

        self.native.set_root(record.table.type_id, record.index)

    def commit(self) -> None:
        """Commit atomically. All spans and derived arrays must be released first."""
        self.native.commit()

    def save_as(self, path: str | os.PathLike[str]) -> None:
        self.native.save_as(os.fspath(path))

    def verify(self) -> None:
        self.native.verify()

    def close(self) -> None:
        """Close without committing; raises BufferError while any span lives."""
        self.native.close()

    def __enter__(self) -> Document:
        return self

    def __exit__(
        self,
        exc_type: type[BaseException] | None,
        exc_value: BaseException | None,
        traceback: TracebackType | None,
    ) -> None:
        self.close()


@final
class Table:
    """Records identified by slot index. Removed slots may be reused."""

    def __init__(self, document: Document, type_id: int) -> None:
        self.document: Document = document
        self.type_id: int = type_id

    def __len__(self) -> int:
        live, _ = self.document.native.counts(self.type_id)

        return live

    @property
    def slot_count(self) -> int:
        _, slots = self.document.native.counts(self.type_id)

        return slots

    @property
    def dtype(self) -> np.dtype[np.void]:
        return cast("np.dtype[np.void]", self.document.runtime.dtype(self.type_id))

    def append(self) -> Record:
        index = self.document.native.append(self.type_id)

        return Record(self, index)

    def extend(self, records: Buffer) -> int:
        """Copy raw native-layout records; caller guarantees matching byte layout."""
        return self.document.native.extend(self.type_id, records)

    def __getitem__(self, index: int) -> Record:
        if not self.is_live(index):
            raise IndexError("record is missing or removed")

        return Record(self, index)

    def is_live(self, index: int) -> bool:
        return self.document.native.is_live(self.type_id, index)

    def remove(self, index: int) -> None:
        self.document.native.remove(self.type_id, index)

    def span(self, start: int = 0, *, writable: bool = False) -> Span:
        """Borrow one segment's remaining slots, including any removed slots."""
        return self.document.native.span(self.type_id, start, writable)

    def spans(self, *, writable: bool = False) -> Iterator[Span]:
        """Yield each contiguous run. Every run owns a lease until released."""
        end = self.slot_count
        start = 0

        while start < end:
            span = self.span(start, writable=writable)
            start += span.count

            yield span

            # Do not keep the previous lease while the iterator is suspended later.
            del span

    def arrays(self, *, writable: bool = False) -> Iterator[npt.NDArray[np.void]]:
        """Yield zero-copy structured arrays, one per span (including removed slots)."""
        import numpy as np

        dtype = self.dtype

        for span in self.spans(writable=writable):
            yield np.frombuffer(span, dtype=dtype, count=span.count)

    def live_mask(self) -> npt.NDArray[np.bool_]:
        """Copy slot liveness for filtering spans when records have been removed."""
        import numpy as np

        count = self.slot_count

        return np.fromiter(
            (self.is_live(index) for index in range(count)),
            dtype=np.bool_,
            count=count,
        )


@final
class Record:
    """A named record, revalidated on each access; supports dotted scalar fields."""

    def __init__(self, table: Table, index: int) -> None:
        self.table: Table = table
        self.index: int = index

    def __getitem__(self, path: str) -> int | float | str:
        return self.table.document.native.get(self.table.type_id, self.index, path)

    def __setitem__(self, path: str, value: float | str) -> None:
        self.table.document.native.set(self.table.type_id, self.index, path, value)
