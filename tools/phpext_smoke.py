#!/usr/bin/env python3
"""End-to-end check of direct PHP extension loading.

Loads a real extension binary (an .so built against php-src on POSIX, or an
official php_*.dll on Windows) into a running jhp and calls into it.  No PHP
runtime is involved: the symbols the binary imports are exported by JHP itself.

    python3 tools/phpext_smoke.py --jhp build/bin/jhp \
        --ext-dir /tmp/php-8.3.14/modules --ext bz2 [--php /path/to/php]

With --php the compressed bytes are compared with the reference CLI.
"""
import argparse
import base64
import os
import subprocess
import sys
import tempfile

PROBE = r"""<?js
var info = php_ext_info();
if (info.mode !== 'direct') { echo("FAIL: not in direct mode\n"); exit(1); }
if (!info.loaded) { echo("FAIL: no module loaded: " + info.error + "\n"); exit(1); }
echo("MODULES " + JSON.stringify(info.modules) + "\n");
var data = "jhp phpext smoke test 0123456789";
/* plain JS call syntax: no envelope, no base64 */
if (typeof bzcompress !== "function") { echo("FAIL: bzcompress is not a global\n"); exit(1); }
var c = bzcompress(data);
if (!(c instanceof Uint8Array)) { echo("FAIL: bzcompress did not return bytes\n"); exit(1); }
if (String.fromCharCode(c[0], c[1], c[2]) !== "BZh") { echo("FAIL: not a bzip2 stream\n"); exit(1); }
var back = bzdecompress(c);
if (back !== data) { echo("FAIL: round-trip mismatch: " + back + "\n"); exit(1); }
/* the envelope variant still gives us base64 for the byte comparison */
echo("COMPRESSED " + php_ext_call_bytes("bzcompress", data) + "\n");
echo("PHEXT OK\n");
?>
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jhp", required=True)
    ap.add_argument("--ext-dir", required=True)
    ap.add_argument("--ext", default="bz2")
    ap.add_argument("--php", default=None, help="php CLI for byte comparison")
    args = ap.parse_args()

    fd, path = tempfile.mkstemp(suffix=".jhp")
    os.write(fd, PROBE.encode())
    os.close(fd)
    try:
        cmd = [args.jhp, "--php-ext-dir=" + args.ext_dir,
               "--php-ext-load=" + args.ext, path]
        r = subprocess.run(cmd, capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        if r.returncode != 0 or "PHEXT OK" not in r.stdout:
            sys.stderr.write(r.stderr)
            print("DIRECT EXTENSION SMOKE FAILED", file=sys.stderr)
            return 1

        if args.php:
            line = [l for l in r.stdout.splitlines() if l.startswith("COMPRESSED ")]
            ours = line[0].split(" ", 1)[1] if line else ""
            code = 'echo base64_encode(bzcompress("jhp phpext smoke test 0123456789"));'
            ref = subprocess.run([args.php, "-n", "-d", "extension_dir=" + args.ext_dir,
                                  "-d", "extension=" + args.ext, "-r", code],
                                 capture_output=True, text=True).stdout.strip()
            if ref and ref != ours:
                print("BYTES DIFFER from php CLI\n  jhp: %s\n  php: %s" % (ours, ref),
                      file=sys.stderr)
                return 1
            print("byte-identical to php CLI: %s" % (ref == ours))
    finally:
        os.unlink(path)
    print("phpext smoke OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
