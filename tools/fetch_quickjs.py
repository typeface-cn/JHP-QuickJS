#!/usr/bin/env python3
"""Fetch a QuickJS source tree instead of vendoring one.

    python tools/fetch_quickjs.py                    # pinned release, print path
    python tools/fetch_quickjs.py --print-dir        # only the path, for scripts
    python tools/fetch_quickjs.py --version v0.18.0  # pin another release
    python tools/fetch_quickjs.py --version latest   # newest upstream release
    python tools/fetch_quickjs.py --sha256 <hex>     # pin the archive too
    python tools/fetch_quickjs.py --dest /tmp/qjs    # where to unpack

QuickJS is not stored in this repository: configure downloads a pinned release
(overridable with -DJHP_QUICKJS_VERSION) and caches the unpacked tree, so a
second configure is a no-op.

Reproducibility: the default is the release this version was verified against,
and its archive hash is pinned in PINNED_SHA256.  A build against another
release is repeatable once you also give its hash (--sha256 / JHP_QUICKJS_SHA256);
`--sha256 none` is the explicit opt-out (mirrors whose tarballs differ).

Sources, in order:
  1. https://github.com/quickjs-ng/quickjs/releases/latest  (redirect only, no API)
  2. git ls-remote --tags (used when the redirect is blocked)
  3. FALLBACK_VERSION, baked in so a fully offline machine still has a name to
     ask for in its local cache

If the archive is already in the cache, its hash is verified before it is
reused, so a poisoned cache is caught as well.
"""
import argparse
import hashlib
import hmac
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
FALLBACK_VERSION = "v0.19.0"

# sha256 of the codeload tarball for a release, i.e. the artefact this project
# was actually built and tested against.  Add an entry after bumping the pin.
PINNED_SHA256 = {
    "v0.19.0": "99e20b45dc75293abad3a795957de1a5302e16bdbc707c93550aaf20c9891baf",
}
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


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def expected_sha256(version, override):
    """What the archive must hash to, or None when nothing is pinned."""
    if override:
        if override.lower() in ("none", "off", "no"):
            return None
        return override.lower()
    env = os.environ.get("JHP_QUICKJS_SHA256")
    if env:
        return env.lower()
    return PINNED_SHA256.get(version)


def verify_archive(path, version, override):
    want = expected_sha256(version, override)
    got = sha256_file(path)
    if want is None:
        log("warning: no sha256 pinned for %s (archive %s); pass --sha256 or "
            "JHP_QUICKJS_SHA256 to make this build reproducible" % (version, got))
        return True
    if len(want) != 64 or not hmac.compare_digest(got, want):
        raise SystemExit("sha256 mismatch for QuickJS %s:\n  expected %s\n  got      %s"
                         % (version, want, got))
    log("sha256 ok (%s)" % got)
    return True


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


def fetch(version, dest_root, force=False, sha256=None):
    if version == "latest":
        version = newest_version()
    version = version or FALLBACK_VERSION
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
    # verify before unpacking - a cached archive is checked every time
    verify_archive(archive, version, sha256)
    unpack(archive, target)
    log("unpacked %s -> %s (engine %s)" % (version, target, have_version_macro(target)))
    return target


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", help="release tag, e.g. v0.18.0 (default: pinned %s; 'latest' tracks upstream)" % FALLBACK_VERSION)
    ap.add_argument("--dest", default=None, help="cache directory (default: %s)" % cache_root())
    ap.add_argument("--print-dir", action="store_true",
                    help="print only the source directory, for CMake or a shell")
    ap.add_argument("--force", action="store_true", help="re-download and re-unpack")
    ap.add_argument("--sha256", default=None,
                    help="expected sha256 of the archive (\"none\" to skip the check)")
    args = ap.parse_args()

    dest = args.dest or os.environ.get(ENV_DIR + "_CACHE") or cache_root()
    path = fetch(args.version, dest, args.force, args.sha256)
    if args.print_dir:
        sys.stdout.write(path + "\n")
    else:
        log("source tree: %s" % path)
        sys.stdout.write(path + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
