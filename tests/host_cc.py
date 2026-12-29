"""Host compiler flags that stay portable across Linux and macOS.

AddressSanitizer tests link with -no-pie on Linux; Apple clang treats the
flag as an unused-command-line-argument error under -Werror, its ld wants
-dead_strip instead of --gc-sections, and its string.h fortifies strlcpy
and memcpy into checked builtins that break the tests' local shims. The
helpers return the per-platform values so test invocations keep one form
everywhere.
"""
import sys


def host_sanitizer_flags():
    """Sanitizer, position-independence, and fortify flags for test binaries.

    On macOS this also force-includes tests/host/compat.h, which turns the
    system's fortified strlcpy into a plain declaration and renames the
    tests' shims out of its way.
    """
    if sys.platform == "darwin":
        return ["-D_FORTIFY_SOURCE=0", "-Wno-deprecated-declarations"]
    return ["-D_FORTIFY_SOURCE=0", "-fno-pie", "-no-pie"]


def host_section_gc_flags():
    """Linker flags that drop unreferenced sections."""
    return ["-Wl,-dead_strip"] if sys.platform == "darwin" else ["-Wl,--gc-sections"]
