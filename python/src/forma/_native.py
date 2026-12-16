"""Explain an unbuilt source checkout; CPython loads the extension first when built."""

message = "Build the Forma extension with FORMA_BUILD_PYTHON=ON before importing forma"

raise ImportError(message)
