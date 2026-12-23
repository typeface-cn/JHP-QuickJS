#!/usr/bin/env python3
"""Fetch a QuickJS source tree instead of vendoring one.

    python tools/fetch_quickjs.py                    # newest release, print path
    python tools/fetch_quickjs.py --print-dir        # only the path, for scripts
    python tools/fetch_quickjs.py --version v0.18.0  # pin one release
    python tools/fetch_quickjs.py --dest /tmp/qjs    # where to unpack

QuickJS is not stored in this repository: every configure downloads the release
you ask for (newest by default) so a build always runs against current upstream.
The unpacked tree is cached, so a second configure is a no-op.

Sources, in order:
  1. https://github.com/quickjs-ng/quickjs/releases/latest  (redirect only, no API)
  2. git ls-remote --tags (used when the redirect is blocked)
  3. FALLBACK_VERSION, baked in so a fully offline machine still has a name to
     ask for in its local cache
"""
import argparse
import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request

REPO = "quickjs-ng/quickjs"
FALLBACK_VERSION = "v0.18.0"
REQUIRED = ("quickjs.c", "quickjs.h", "libregexp.c", "libunicode.c", "dtoa.c")
ENV_DIR = "JHP_QUICKJS_DIR"


def log(msg):
    sys.stderr.write("[quickjs] %s\n" % msg)


def cache_root():
    base = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    return os.path.join(base, "jhp", "quickjs")


def newest_version():
    url = "https://github.com/%s/releases/latest" % REPO
    try:
        req = urllib.request.Request(url, method="HEAD",
                                     headers={"User-Agent": "jhp-build"})
        with urllib.request.urlopen(req, timeout=30) as resp:   # no redirect follow
            loc = resp.headers.get("Location") or resp.geturl()
        m = re.search(r"/tag/(v[0-9][^/?#]*)$", loc)
        if m:
            return m.group(1)
    except Exception as exc:                        # noqa: BLE001
        log("latest release lookup failed (%s), trying git" % exc)

    try:
        out = subprocess.run(["git", "ls-remote", "--tags", "--refs",
                              "https://github.com/%s" % REPO],
                             stdout=subprocess.PIPE, timeout=60, check=True).stdout.decode()
        tags = re.findall(r"refs/tags/(v[0-9][0-9.]*)$", out, re.M)
        if tags:
            key = lambda t: tuple(int(x) for x in t.lstrip("v").split(".") if x.isdigit())
            return max(tags, key=key)
    except Exception as exc:                        # noqa: BLE001
        log("git lookup failed (%s)" % exc)

    log("using baked-in %s" % FALLBACK_VERSION)
    return FALLBACK_VERSION


def download(version, dest_file):
    # a tag by default; "main" (or any branch name) tracks upstream HEAD
    ref = "heads" if version in ("main", "master") else "tags"
    urls = ["https://codeload.github.com/%s/tar.gz/refs/%s/%s" % (REPO, ref, version),
            "https://github.com/%s/archive/refs/%s/%s.tar.gz" % (REPO, ref, version)]
    last = None
    for attempt in range(3):
        for url in urls:
            try:
                log("downloading %s" % url)
                req = urllib.request.Request(url, headers={"User-Agent": "jhp-build"})
                with urllib.request.urlopen(req, timeout=120) as resp:
                    data = resp.read()
                if len(data) < 100000:
                    raise RuntimeError("suspiciously small archive (%d bytes)" % len(data))
                with open(dest_file, "wb") as f:
                    f.write(data)
                log("got %d bytes" % len(data))
                return
            except Exception as exc:                # noqa: BLE001
                last = exc
                log("download failed (%s)" % exc)
        time.sleep(2 * (attempt + 1))
    raise SystemExit("could not download QuickJS %s: %s" % (version, last))


def unpack(archive, target):
    tmp = target + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    with tarfile.open(archive, "r:*") as tf:
        members = tf.getmembers()
        # strip the single top-level directory the archive carries
        tops = {m.name.split("/")[0] for m in members if m.name.strip("/")}
        if len(tops) != 1:
            raise SystemExit("unexpected archive layout: %r" % sorted(tops)[:3])
        top = tops.pop()
        for m in members:
            parts = m.name.split("/")
            if len(parts) < 2 or not parts[1]:
                continue
            m.name = "/".join(parts[1:])
            try:
                tf.extract(m, tmp, filter="data")   # py>=3.12: no path escapes
            except TypeError:                       # older Python
                tf.extract(m, tmp)
    missing = [f for f in REQUIRED if not os.path.isfile(os.path.join(tmp, f))]
    if missing:
        shutil.rmtree(tmp, ignore_errors=True)
        raise SystemExit("archive %s lacks %s" % (os.path.basename(archive), ", ".join(missing)))
    if os.path.isdir(target):
        shutil.rmtree(target)
    os.rename(tmp, target)


def have_version_macro(path):
    """quickjs.h carries QJS_VERSION_MAJOR/MINOR/PATCH; nice for the log."""
    try:
        text = open(os.path.join(path, "quickjs.h"), encoding="utf-8", errors="replace").read()
    except OSError:
        return ""
    nums = []
    for key in ("QJS_VERSION_MAJOR", "QJS_VERSION_MINOR", "QJS_VERSION_PATCH"):
        m = re.search(r"#define\s+%s\s+(\d+)" % key, text)
        nums.append(m.group(1) if m else "?")
    return ".".join(nums)


BRANCH_REFS = ("main", "master")
BRANCH_TTL = 24 * 3600      # a branch moves:refresh a stale checkout once a day


def stale(path, ttl):
    try:
        return (time.time() - os.path.getmtime(path)) > ttl
    except OSError:
        return True


def fetch(version, dest_root, force=False):
    version = version or newest_version()
    target = os.path.join(dest_root, "quickjs-" + version.lstrip("v"))
    if os.path.isdir(target) and not force:
        if version in BRANCH_REFS and stale(target, BRANCH_TTL):
            log("%s is a branch and older than %dh, refreshing" % (version, BRANCH_TTL // 3600))
            force = True
        else:
            log("%s already unpacked at %s" % (version, target))
            return target

    os.makedirs(dest_root, exist_ok=True)
    archive = os.path.join(dest_root, "quickjs-%s.tar.gz" % version.lstrip("v"))
    if force or not os.path.isfile(archive):
        download(version, archive)
    unpack(archive, target)
    log("unpacked %s -> %s (engine %s)" % (version, target, have_version_macro(target)))
    return target


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", help="release tag, e.g. v0.18.0 (default: newest)")
    ap.add_argument("--dest", default=None, help="cache directory (default: %s)" % cache_root())
    ap.add_argument("--print-dir", action="store_true",
                    help="print only the source directory, for CMake or a shell")
    ap.add_argument("--force", action="store_true", help="re-download and re-unpack")
    args = ap.parse_args()

    dest = args.dest or os.environ.get(ENV_DIR + "_CACHE") or cache_root()
    path = fetch(args.version, dest, args.force)
    if args.print_dir:
        sys.stdout.write(path + "\n")
    else:
        log("source tree: %s" % path)
        sys.stdout.write(path + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
