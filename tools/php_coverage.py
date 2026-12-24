#!/usr/bin/env python3
"""PHP core-function coverage audit for JHP.

JHP does not copy PHP's names for everything (docs/COMPAT.md explains the
mapping), but it does aim to *have* a counterpart for each function a real
PHP template tends to call.  This script diffs the names JHP exposes against
the inventory in tools/php-functions.txt.

  python3 tools/php_coverage.py            # matrix + summary
  python3 tools/php_coverage.py --missing  # only the gaps, one per line
  python3 tools/php_coverage.py --strict   # exit 1 if anything is missing

Delegated names (abs -> Math.abs, pi -> Math.PI, ...) count as covered: they
are listed in tools/js-native-map.txt and a template is expected to write the
JavaScript spelling instead.  JHP deliberately ships no such aliases.

Where the names come from:
  * src/js/jhp_prelude.js - the `var api = { ... }` table and every
    `function name(` declaration (the prelude is embedded at compile time,
    so this is exactly what a template sees as a global);
  * ext/*/*.c - `{ "name", handler, argc }` rows in each extension's
    function table (they are registered under the extension's prefix, but
    the base name is what a caller writes, e.g. mb_strlen).
"""
import argparse
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def prelude_names():
    path = os.path.join(ROOT, "src", "js", "jhp_prelude.js")
    with open(path, encoding="utf-8") as fh:
        src = fh.read()
    names = set(re.findall(r"function\s+([A-Za-z_]\w*)\s*\(", src))
    start = src.find("var api = {")
    if start >= 0:
        end = src.find("\n    };", start)
        if end > start:
            names |= set(re.findall(r"([A-Za-z_]\w*)\s*:", src[start:end]))
    return names


def ext_names():
    names = set()
    for path in glob.glob(os.path.join(ROOT, "ext", "*", "*.c")):
        with open(path, encoding="utf-8", errors="replace") as fh:
            src = fh.read()
        for m in re.finditer(r'\{\s*"([a-z0-9_]+)"\s*,\s*[A-Za-z_]\w*\s*,\s*\d+\s*\}', src):
            names.add(m.group(1))
    return names


def native_map():
    """PHP name -> JS spelling, for the functions JHP delegates to JS builtins."""
    path = os.path.join(ROOT, "tools", "js-native-map.txt")
    mapping = {}
    if not os.path.exists(path):
        return mapping
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            name, js = line.split("=", 1)
            mapping[name.strip()] = js.strip()
    return mapping


def read_inventory():
    path = os.path.join(ROOT, "tools", "php-functions.txt")
    cats = []
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            cat, names = line.split(":", 1)
            cats.append((cat.strip(), names.split()))
    return cats


def main():
    # Windows consoles default to a legacy code page (cp1252/cp936); the
    # category names in php-functions.txt are UTF-8, so force UTF-8 output
    # instead of letting print() raise UnicodeEncodeError under CI.
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass

    ap = argparse.ArgumentParser()
    ap.add_argument("--missing", action="store_true", help="print gaps only")
    ap.add_argument("--strict", action="store_true", help="non-zero exit on gaps")
    args = ap.parse_args()

    native = native_map()
    have = prelude_names() | ext_names() | set(native)
    cats = read_inventory()

    total = missing_total = 0
    rows = []
    for cat, names in cats:
        miss = [n for n in names if n not in have]
        total += len(names)
        missing_total += len(miss)
        rows.append((cat, len(names) - len(miss), len(names), miss))

    if args.missing:
        for cat, _, _, miss in rows:
            for name in miss:
                print(f"{cat}\t{name}")
    else:
        for cat, got, all_, miss in rows:
            pct = 100.0 * got / all_ if all_ else 100.0
            flag = "" if not miss else "  missing: " + " ".join(miss)
            print(f"{cat:<12} {got:>3}/{all_:<3} {pct:5.1f}%{flag}")
        pct = 100.0 * (total - missing_total) / total if total else 100.0
        print(f"{'TOTAL':<12} {total - missing_total:>3}/{total:<3} {pct:5.1f}%")
        print(f"JHP exposes {len(have) - len(native)} global names"
              f" (+{len(native)} 个用 JS 内建写法，见 tools/js-native-map.txt)")

    return 1 if (args.strict and missing_total) else 0


if __name__ == "__main__":
    sys.exit(main())
