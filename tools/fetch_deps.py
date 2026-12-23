#!/usr/bin/env python3
"""fetch_deps.py - everything a JHP build needs from the network.

  python tools/fetch_deps.py                 # newest QuickJS, print its path
  python tools/fetch_deps.py --quickjs v0.18.0   # ... or one specific release
  python tools/fetch_deps.py --apache        # httpd headers + import libs
  python tools/fetch_deps.py --apache-full   # ... plus the whole httpd tree
                                             # (bin/httpd.exe), for the real
                                             # LoadModule smoke test
  python tools/fetch_deps.py --apache --apache-zip C:\\downloads\\httpd.zip

QuickJS is not vendored in the repository; the download itself lives in
fetch_quickjs.py and is cached per version, so this is a thin wrapper that also
handles httpd.  CMake runs the same script if you never call this one.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FETCH_QUICKJS = os.path.join(ROOT, "tools", "fetch_quickjs.py")
APACHE_DIR = os.path.join(ROOT, "third_party", "apache")
APACHE_DIST = os.path.join(ROOT, "third_party", "apache-dist")
APACHE_INDEX = "https://www.apachelounge.com/download/"
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) jhp-fetch-deps/1.0"


def urlopen(url, timeout):
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    return urllib.request.urlopen(req, timeout=timeout)


def log(msg):
    print("[fetch_deps] " + msg)


def ensure_quickjs(version=None, dest=None):
    """Download (or reuse) a QuickJS tree and report where it landed."""
    cmd = [sys.executable, FETCH_QUICKJS, "--print-dir"]
    if version:
        cmd += ["--version", version]
    if dest:
        cmd += ["--dest", dest]
    try:
        out = subprocess.run(cmd, stdout=subprocess.PIPE, check=True).stdout.decode().strip()
    except (OSError, subprocess.CalledProcessError) as exc:
        log("quickjs: fetch failed (%s)" % exc)
        return False
    log("quickjs: sources at " + out)
    ensure_quickjs.path = out
    return True


def find_apache_zip_url():
    """Ask apachelounge for the newest VS17 x64 httpd zip."""
    try:
        with urlopen(APACHE_INDEX, 30) as r:
            html = r.read().decode("utf-8", "replace")
    except Exception as exc:  # noqa: BLE001 - network problems are expected
        log("apache: cannot reach download index (%s)" % exc)
        return None
    # Apache Lounge names the archives httpd-2.4.72-261209-Win64-VS18.zip and
    # bumps the VS tag whenever they move to a newer toolset, so accept any
    # VSxx and pick the newest version (then the newest toolset).
    cands = re.findall(
        r'href="([^"]*/binaries/httpd-2\.4\.(\d+)-\d+-[Ww]in64-[Vv][Ss](\d+)\.zip)"',
        html)
    if not cands:
        log("apache: no win64 build found on the index page")
        return None
    best = max(cands, key=lambda c: (int(c[1]), int(c[2])))
    url = best[0]
    log("apache: index offers httpd-2.4.%s (VS%s)" % (best[1], best[2]))
    if url.startswith("/"):
        url = "https://www.apachelounge.com" + url
    return url


def install_apache_zip(zip_path):
    dest_inc = os.path.join(APACHE_DIR, "include")
    dest_lib = os.path.join(APACHE_DIR, "lib")
    os.makedirs(dest_inc, exist_ok=True)
    os.makedirs(dest_lib, exist_ok=True)
    n_h = n_l = 0
    with zipfile.ZipFile(zip_path) as z:
        for name in z.namelist():
            low = name.lower().replace("\\", "/")
            base = os.path.basename(low)
            # keep the tree below include/ and lib/ (apr headers live in apr-1/)
            if "/include/" in low and base.endswith(".h"):
                rel = low.split("/include/", 1)[1]
                dst = os.path.join(dest_inc, *rel.split("/"))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with z.open(name) as src, open(dst, "wb") as out:
                    shutil.copyfileobj(src, out)
                n_h += 1
            elif "/lib/" in low and base.endswith(".lib"):
                rel = low.split("/lib/", 1)[1]
                dst = os.path.join(dest_lib, *rel.split("/"))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with z.open(name) as src, open(dst, "wb") as out:
                    shutil.copyfileobj(src, out)
                n_l += 1
    log("apache: %d headers, %d import libraries" % (n_h, n_l))
    return n_h > 0


def install_apache_full(zip_path):
    """Unpack the complete Apache tree, for the LoadModule smoke test."""
    if os.path.isdir(APACHE_DIST):
        shutil.rmtree(APACHE_DIST)
    os.makedirs(APACHE_DIST, exist_ok=True)
    with zipfile.ZipFile(zip_path) as z:
        z.extractall(APACHE_DIST)
    for name in os.listdir(APACHE_DIST):
        cand = os.path.join(APACHE_DIST, name, "bin", "httpd.exe")
        if os.path.isfile(cand):
            log("apache: full tree at " + os.path.dirname(os.path.dirname(cand)))
            return True
    log("apache: no bin/httpd.exe inside the archive")
    return False


def ensure_apache(zip_arg, full=False):
    if os.path.isfile(os.path.join(APACHE_DIR, "include", "httpd.h")):
        log("apache: headers already present")
        if not full:
            return True
    if zip_arg:
        if os.path.isfile(zip_arg):
            ok = install_apache_zip(zip_arg)
            if full:
                ok = install_apache_full(zip_arg) and ok
            return ok
        url = zip_arg
    else:
        url = find_apache_zip_url()
        if not url:
            return False
    log("apache: downloading " + url)
    try:
        with urlopen(url, 120) as r:
            data = r.read()
    except Exception as exc:  # noqa: BLE001
        log("apache: download failed (%s)" % exc)
        return False
    fd, tmp = tempfile.mkstemp(suffix=".zip")
    os.close(fd)
    try:
        with open(tmp, "wb") as f:
            f.write(data)
        ok = install_apache_zip(tmp)
        if full:
            ok = install_apache_full(tmp) and ok
        return ok
    finally:
        os.unlink(tmp)


def main():
    ap = argparse.ArgumentParser(description="fetch JHP build dependencies")
    ap.add_argument("--quickjs", nargs="?", const="", default=None,
                    metavar="TAG", help="QuickJS release to fetch (default: newest)")
    ap.add_argument("--quickjs-dest", help="cache directory for QuickJS trees")
    ap.add_argument("--skip-quickjs", action="store_true",
                    help="do not touch QuickJS (build against JHP_QUICKJS_DIR)")
    ap.add_argument("--apache-full", action="store_true",
                    help="also unpack bin/httpd.exe (real LoadModule test)")
    ap.add_argument("--apache", action="store_true",
                    help="also fetch Apache httpd 2.4 headers and import libraries")
    ap.add_argument("--apache-zip", default=None,
                    help="local zip or URL of an Apache Lounge httpd build")
    args = ap.parse_args()

    ok = True
    if not args.skip_quickjs:
        ok = ensure_quickjs(args.quickjs if args.quickjs else None, args.quickjs_dest)
        if ok and getattr(ensure_quickjs, "path", ""):
            print("JHP_QUICKJS_DIR=" + ensure_quickjs.path)
    if args.apache or args.apache_full:
        ok = ensure_apache(args.apache_zip, full=args.apache_full) and ok
    if not ok:
        log("some dependencies are missing - see the messages above")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
