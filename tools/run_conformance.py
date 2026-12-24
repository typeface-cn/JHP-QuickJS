#!/usr/bin/env python3
"""Replay tests/conformance/cases.txt through jhp and diff against PHP.

    python3 tools/run_conformance.py [--jhp build/bin/jhp] [--expected FILE]
                                     [--verbose] [--write-actual FILE]

expected.txt holds the PHP answers recorded by tools/gen_conformance.php, so the
comparison is "same expression, PHP said X, JHP said Y" per case.  Value
comparison is structural: 2 and 2.0 are equal (PHP keeps the float type, JS does
not), and any thrown error collapses to __ERR__ on both sides.
"""
from __future__ import annotations

import argparse
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
CONF = ROOT / "tests/conformance"

ERR = "__ERR__"


def canon(v):
    """Normalise a parsed JSON value so PHP/JS type noise does not show up."""
    if v is None or isinstance(v, bool):
        return v
    if isinstance(v, (int, float)):
        if isinstance(v, float) and v.is_integer() and abs(v) < 2 ** 53:
            return int(v)
        return v
    if isinstance(v, str):
        if v.startswith(ERR):
            return ERR
        return v
    if isinstance(v, list):
        return [canon(x) for x in v]
    if isinstance(v, dict):
        return {str(k): canon(x) for k, x in v.items()}
    return v


def load_expected(path: pathlib.Path):
    rows = {}
    order = []
    for lineno, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        if "\t" not in line:
            raise SystemExit(f"{path}:{lineno}: expected name<TAB>json")
        name, raw = line.split("\t", 1)
        if name in rows:
            raise SystemExit(f"{path}:{lineno}: duplicate name {name!r}")
        order.append(name)
        try:
            rows[name] = canon(json.loads(raw))
        except json.JSONDecodeError:
            rows[name] = raw  # __ERR__ style markers
    return rows, order


def run_jhp(jhp: pathlib.Path, script: pathlib.Path):
    proc = subprocess.run([str(jhp), str(script)], capture_output=True, text=True, timeout=600)
    if proc.returncode != 0:
        raise SystemExit(
            "jhp exited with %d\n--- stdout ---\n%s\n--- stderr ---\n%s"
            % (proc.returncode, proc.stdout, proc.stderr)
        )
    rows = {}
    order = []
    for line in proc.stdout.splitlines():
        if "\t" not in line:
            continue
        name, raw = line.split("\t", 1)
        order.append(name)
        try:
            rows[name] = canon(json.loads(raw))
        except json.JSONDecodeError:
            rows[name] = raw
    return rows, order


def short(v, limit=120):
    try:
        s = json.dumps(v, ensure_ascii=False)
    except TypeError:
        s = repr(v)
    return s if len(s) <= limit else s[: limit - 3] + "..."


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("--jhp", default=str(ROOT / "build/bin/jhp"))
    ap.add_argument("--expected", default=str(CONF / "expected.txt"))
    ap.add_argument("--cases", default=str(CONF / "cases.txt"))
    ap.add_argument("--write-actual", default=None)
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args(argv)

    jhp = pathlib.Path(args.jhp)
    if not jhp.exists():
        raise SystemExit(f"jhp binary not found: {jhp}")

    expected, order = load_expected(pathlib.Path(args.expected))

    with tempfile.TemporaryDirectory() as tmp:
        script = pathlib.Path(tmp) / "conformance.jhp"
        subprocess.run(
            [sys.executable, str(ROOT / "tools/gen_conformance_cases.py"),
             "-o", str(script), args.cases],
            check=True, capture_output=True, text=True,
        )
        actual, actual_order = run_jhp(jhp, script)

    if args.write_actual:
        out = pathlib.Path(args.write_actual)
        out.write_text(
            "".join(f"{n}\t{json.dumps(actual[n], ensure_ascii=False)}\n" for n in actual_order),
            encoding="utf-8",
        )

    missing = [n for n in order if n not in actual]
    extra = [n for n in actual_order if n not in expected]
    diffs = [(n, expected[n], actual[n]) for n in order if n in actual and actual[n] != expected[n]]

    if args.verbose:
        for n in order:
            if n in actual:
                mark = "ok " if actual[n] == expected[n] else "DIFF"
                print(f"{mark} {n}: php={short(expected[n])} jhp={short(actual[n])}")

    for n, e, a in diffs:
        print(f"DIFF {n}\n     php: {short(e)}\n     jhp: {short(a)}")
    for n in missing:
        print(f"MISSING {n}: jhp printed no result")
    for n in extra:
        print(f"EXTRA {n}: not in expected.txt")

    total = len(order)
    bad = len(diffs) + len(missing) + len(extra)
    print(f"\nconformance: {total - bad}/{total} match"
          f" ({len(diffs)} value diffs, {len(missing)} missing, {len(extra)} extra)")
    if bad:
        print("FAIL")
        return 1
    print("CONFORMANCE OK")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
