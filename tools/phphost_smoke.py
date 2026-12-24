#!/usr/bin/env python3
"""Drive JHP's PHP extension host against a real PHP runtime directory.

    python tools/phphost_smoke.py --jhp build/bin/jhp --php-host C:\php --ext openssl

The point of the host is that JHP can run *PHP's own* extension binaries
(php_openssl.dll and friends), which are compiled against php8ts.dll.  This
script therefore needs a real PHP distribution - the official Windows zip is
enough, nothing has to be built:

    https://windows.php.net/downloads/releases/php-8.6.1-Win32-vs18-x64.zip

It runs tests/cases/phphost-live.jhp twice: once through JHP's host, and - when
php.exe is present in the same directory - once through php.exe itself with the
same extensions, and compares the answers.  Exit code 0 means byte-identical.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LIVE = os.path.join(ROOT, "tests", "cases", "phphost-live.jhp")

# the same expressions on both sides; openssl_encrypt with a fixed key and IV is
# deterministic, so the two runtimes must agree byte for byte
CROSS_CHECK = (
    "echo openssl_encrypt('secret','aes-128-cbc','0123456789abcdef',0,'0123456789abcdef'),"
    "\"|\",strlen(openssl_encrypt('another','aes-256-cbc','0123456789abcdef0123456789abcdef',0,'0123456789abcdef'));"
)


def run(cmd, **kw):
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **kw)
    return proc.returncode, proc.stdout.decode("utf-8", "replace")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jhp", required=True, help="jhp executable")
    ap.add_argument("--php-host", required=True, help="directory holding php8ts.dll")
    ap.add_argument("--ext", default="openssl", help="comma separated extensions")
    ap.add_argument("--php", default=None, help="php executable for the cross-check")
    args = ap.parse_args()

    if not os.path.isfile(LIVE):
        print("missing %s" % LIVE, file=sys.stderr)
        return 2

    rc, out = run([args.jhp, "--php-host=" + args.php_host, "--php-ext=" + args.ext, LIVE])
    sys.stdout.write(out)
    if rc != 0 or "phphost-live OK" not in out or "FAIL:" in out:
        print("phphost: JHP could not run PHP's extensions (rc=%d)" % rc, file=sys.stderr)
        return 1

    php = args.php or os.path.join(args.php_host, "php.exe")
    if not os.path.isfile(php):
        php = os.path.join(args.php_host, "php")
    if not os.path.isfile(php):
        print("phphost: php executable not found next to the runtime, "
              "skipping the cross-check against real PHP")
        return 0

    ext_dir = os.path.join(args.php_host, "ext")
    rc, php_out = run([php, "-n",
                       "-d", "extension_dir=" + ext_dir]
                      + [x for e in args.ext.split(",") if e for x in ("-d", "extension=" + e.strip())]
                      + ["-r", CROSS_CHECK])
    if rc != 0:
        print("phphost: php itself failed to run the cross-check (rc=%d)" % rc, file=sys.stderr)
        sys.stdout.write(php_out)
        return 1

    # JHP side of the same expressions, through the host
    jhp_expr = os.path.join(ROOT, "tests", "cases", "_phphost_cross.jhp")
    with open(jhp_expr, "w", encoding="utf-8") as fh:
        fh.write("<?js\necho php_eval(%r);\njs?>\n" % CROSS_CHECK)
    try:
        rc, jhp_out = run([args.jhp, "--php-host=" + args.php_host,
                           "--php-ext=" + args.ext, jhp_expr])
    finally:
        os.unlink(jhp_expr)
    jhp_out = jhp_out.strip()
    php_out = php_out.strip()
    if jhp_out != php_out:
        print("phphost: mismatch\n  jhp: %r\n  php: %r" % (jhp_out, php_out), file=sys.stderr)
        return 1
    print("phphost: cross-check against php matches: %s" % jhp_out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
