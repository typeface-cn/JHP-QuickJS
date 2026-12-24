#!/usr/bin/env python3
"""Generate src/compat/jhp_zend_stubs.c from tools/php8_abi_imports.txt.

A PHP extension binary from an official build imports ~900 Zend symbols from
php8ts.dll.  JHP implements the layer that function-only extensions actually
use (see jhp_zend_core.c / jhp_zend_api.c); everything left over still has to
*exist* or the binary will not load at all.  This script emits those leftovers
as inert stubs.

Two details make the stubs resolvable by name:

* MSVC x64 decorates __vectorcall functions as name@@<bytes>, and php-src marks
  hot API functions ZEND_FASTCALL (= __vectorcall there).  That is where
  zend_hash_find@@16 comes from.  Declaring a stub with the same convention and
  the same parameter byte count reproduces the decorated name exactly.
* On POSIX the very same imports are undecorated, so the stubs are plain.

Data symbols (module_registry, php_file_le_stream, ...) are emitted as zeroed
blocks, not functions: the extension reads through those addresses.

Usage:
    python3 tools/zend_abi_gen.py            # rewrite the generated file
    python3 tools/zend_abi_gen.py --check    # fail if it is out of date
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SYMS = os.path.join(ROOT, "tools", "php8_abi_imports.txt")
OUT = os.path.join(ROOT, "src", "compat", "jhp_zend_stubs.c")

# Symbols that are data, not code.  A null/zeroed block is the right shape: the
# extension takes the address, or reads an int/pointer out of it.
DATA_SYMBOLS = {
    "core_globals_offset", "sapi_globals_offset", "file_globals_id",
    "module_registry", "sapi_module", "std_object_handlers",
    "php_file_le_stream", "php_file_le_pstream",
    "php_stream_stdio_ops", "php_stream_socket_ops", "php_stream_ftp_wrapper",
    "php_stream_http_wrapper", "php_stream_xport_ops",
    "php_pcre_mctx", "php_pcre_cctx",
    "zend_known_strings", "zend_one_char_string", "zend_empty_string",
    "zend_empty_array", "zend_ce_exception", "zend_ce_error",
    "zend_ce_type_error", "zend_ce_value_error", "zend_ce_argument_count_error",
    "zend_ce_arithmetic_error", "zend_ce_throwable", "zend_ce_error_exception",
    "zend_standard_class_def",
}


# Only PHP-owned symbols may be exported by the host.  php8ts.dll also re-exports
# libc and third-party entry points (zlib's inflate/crc32, libxml2's html*,
# libiconv, gettimeofday...).  Exporting those from jhp8ts.dll would hijack the
# real library inside our own process: an inert stub named gettimeofday made
# every clock read in JHP return garbage.  They are skipped; an extension that
# needs one fails to load with a clear "undefined symbol" instead.
OWNED_PREFIXES = (
    "zend_", "_zend", "php_", "_php", "zif_", "tsrm_", "ts_", "sapi_",
    "_emalloc", "_ecalloc", "_erealloc", "_efree", "_estr", "_safe_",
    "_convert", "_array_init", "_object", "_is_numeric",
    "module_", "add_", "_add_", "zval_", "smart_", "string_", "compare_",
    "concat_", "gc_", "convert_to_", "array_init", "object_init", "object_",
    "instanceof", "is_numeric_string", "std_object_handlers",
    "core_globals", "executor_globals", "file_globals", "ap_php_",
    "get_active_function_name", "display_ini_entries", "expand_filepath",
    "virtual_", "array_set_zval_key", "cfg_get_", "compile_string",
    "destroy_op_array", "get_function_or_method_name", "get_timezone_info",
    "is_zend_ptr", "display_link_numbers",
)
# Windows-only: PHP provides its own gettimeofday there, so extensions import it.
WINDOWS_ONLY = {"gettimeofday"}


def owned(name):
    if name in WINDOWS_ONLY:
        return True
    return name.startswith(OWNED_PREFIXES)


def implemented():
    """Names this repository defines itself (functions and data)."""
    names = set()
    for path in glob.glob(os.path.join(ROOT, "src", "compat", "jhp_zend_*.c")) + \
            [os.path.join(ROOT, "src", "compat", "jhp_phpext.c")]:
        if path.endswith("jhp_zend_stubs.c") or not os.path.exists(path):
            continue
        src = open(path, encoding="utf-8").read()
        for m in re.finditer(r"JHP_API\s+[^;{}]*?\b(\w+)\s*\(", src):
            names.add(m.group(1))
        for m in re.finditer(r"JHP_API\s+[^;{}()]*?\b(\w+)\s*(\[[^\]]*\])?\s*(?:=|;)", src):
            names.add(m.group(1))
    return names


def main():
    check = "--check" in sys.argv
    have = implemented()
    imports = [ln.strip() for ln in open(SYMS, encoding="utf-8") if ln.strip()]

    plain = []       # undecorated imports
    decorated = []   # (base, bytes)
    skipped = 0
    kept = []
    for sym in imports:
        if not owned(sym.split("@@")[0]):
            skipped += 1
            continue
        kept.append(sym)
    imports = kept
    for sym in imports:
        if "@@" in sym:
            base, _, size = sym.partition("@@")
            try:
                n = int(size)
            except ValueError:
                base, n = sym, 0
            decorated.append((base, n))
        else:
            plain.append(sym)

    lines = [
        "/* Generated by tools/zend_abi_gen.py - do not edit.",
        " *",
        " * Inert stubs for the Zend symbols JHP does not implement.  They exist so",
        " * that an official PHP extension binary finds every import it needs and can",
        " * be loaded; calling one of them returns nothing useful and logs nothing.",
        " * Regenerate after changing the import list:",
        " *     python3 tools/zend_abi_gen.py",
        " */",
        '#include "jhp_zend_abi.h"',
        "#if defined(_WIN32)",
        "#  include <winsock2.h>",
        "#endif",
        "",
        "#if defined(_WIN32) && defined(_M_X64)",
        "#  define ZH_STUB_FASTCALL __vectorcall",
        "#else",
        "#  define ZH_STUB_FASTCALL",
        "#endif",
        "",
    ]

    count = 0
    for base, nbytes in decorated:
        if base in have:
            continue
        pad = max(nbytes // 8, 1)
        params = ", ".join("uint64_t a%d" % i for i in range(pad))
        body = "".join("(void)a%d;" % i for i in range(pad))
        lines.append("#if defined(_WIN32) && defined(_M_X64)")
        lines.append("/* %s@@%d */" % (base, nbytes))
        lines.append("JHP_API void ZH_STUB_FASTCALL %s(%s) { %s }" % (base, params, body or "(void)0;"))
        lines.append("#else")
        lines.append("JHP_API void %s(void) { }" % base)
        lines.append("#endif")
        count += 1

    for name in plain:
        if name in have:
            continue
        if name == "gettimeofday":
            lines.append("#if defined(_WIN32)")
            lines.append("/* Windows only: PHP ships its own; on POSIX libc owns this name */")
            lines.append("JHP_API int gettimeofday(struct timeval *tv, void *tz) {")
            lines.append("    FILETIME ft; ULARGE_INTEGER li; (void)tz;")
            lines.append("    GetSystemTimeAsFileTime(&ft);")
            lines.append("    li.LowPart = ft.dwLowDateTime; li.HighPart = ft.dwHighDateTime;")
            lines.append("    li.QuadPart = (li.QuadPart - 116444736000000000ULL) / 10;")
            lines.append("    if (tv) { tv->tv_sec = (long)(li.QuadPart / 1000000);")
            lines.append("              tv->tv_usec = (long)(li.QuadPart % 1000000); }")
            lines.append("    return 0;")
            lines.append("}")
            lines.append("#endif")
            count += 1
            continue
        if name in DATA_SYMBOLS:
            lines.append("JHP_API uint64_t %s[8] = {0};   /* data symbol, zeroed */" % name)
        else:
            lines.append("JHP_API void %s(void) { }" % name)
        count += 1

    text = "\n".join(lines) + "\n"

    if check:
        old = open(OUT, encoding="utf-8").read() if os.path.exists(OUT) else ""
        if old != text:
            print("jhp_zend_stubs.c is out of date; run tools/zend_abi_gen.py", file=sys.stderr)
            return 1
        print("jhp_zend_stubs.c is up to date (%d stubs)" % count)
        return 0

    with open(OUT, "w", encoding="utf-8") as fh:
        fh.write(text)
    print("skipped %d non-PHP (libc/third-party) symbols" % skipped)
    print("wrote %s: %d stubs (%d decorated, %d plain)" %
          (OUT, count, sum(1 for b, _ in decorated if b not in have),
           sum(1 for p in plain if p not in have)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
