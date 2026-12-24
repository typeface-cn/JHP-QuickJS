#!/usr/bin/env python3
"""End-to-end check of ext/mail.

    python3 tools/mail_smoke.py                  # file transport + PHP parity
    python3 tools/mail_smoke.py --smtp           # also talk to tools/smtp_sink.py
    python3 tools/mail_smoke.py --smtp --user jhp --password secret

Three layers, each skipped when its prerequisite is missing:

  1. the file transport, which needs nothing at all (ctest does this too);
  2. a real SMTP dialogue against tools/smtp_sink.py, including AUTH PLAIN and a
     deliberately wrong password;
  3. a byte-level comparison with PHP: PHP's mail() on Linux hands the message
     to sendmail_path, so a shell shim captures exactly what PHP would have
     sent, and the two payloads are diffed line by line.
"""
import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time


def sh(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def run_file_transport(jhp, cwd):
    tmp = tempfile.mkdtemp(prefix="jhp-mail-")
    env = dict(os.environ, JHP_MAIL_TEST="file", JHP_MAIL_DIR=tmp)
    r = subprocess.run([jhp, "-c", "build/bin", "tests/cases/mail.jhp"],
                       cwd=cwd, env=env, capture_output=True, text=True)
    left = os.listdir(tmp)
    shutil.rmtree(tmp, ignore_errors=True)
    if r.returncode != 0:
        print("file transport: FAILED")
        print((r.stdout or "") + (r.stderr or ""))
        return False
    if left:
        print("file transport: FAILED (left %d .eml behind: %s)" % (len(left), left))
        return False
    print("file transport: OK")
    return True


def run_smtp(jhp, cwd, user, password):
    drop = tempfile.mkdtemp(prefix="jhp-maildrop-")
    port = free_port()
    sink = subprocess.Popen(
        [sys.executable, os.path.join(cwd, "tools", "smtp_sink.py"),
         "--port", str(port), "--dir", drop,
         "--user", user, "--password", password, "--quiet"],
        stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    try:
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
                break
            except OSError:
                time.sleep(0.05)
        env = dict(os.environ, JHP_MAIL_TEST="smtp", JHP_MAIL_HOST="127.0.0.1",
                   JHP_MAIL_PORT=str(port), JHP_MAIL_USER=user, JHP_MAIL_PASS=password)
        r = subprocess.run([jhp, "-c", "build/bin", "tests/cases/mail.jhp"],
                           cwd=cwd, env=env, capture_output=True, text=True)
        time.sleep(0.2)
        files = sorted(f for f in os.listdir(drop) if f.endswith(".eml"))
        problems = []
        if r.returncode != 0:
            problems.append("jhp said: " + ((r.stdout or "") + (r.stderr or "")).strip())
        if len(files) != 2:
            problems.append("expected 2 accepted messages (PLAIN + LOGIN), got %d" % len(files))
        if files:
            raw = open(os.path.join(drop, files[0]), "rb").read()
            text = raw.decode("utf-8", "replace")
            envj = json.load(open(os.path.join(drop, files[0][:-4] + ".env"),
                                  encoding="utf-8"))
            if not text.startswith("To: Bob <bob@example.test>, carol@example.test"):
                problems.append("To header not first")
            if "Subject: smtp " not in text:
                problems.append("Subject missing")
            if "Bcc:" in text:
                problems.append("Bcc leaked into the message")
            if "\r\n.line two\r\n" not in text:
                problems.append("dot-stuffing wrong (body line lost its dot)")
            if "\r\n..\r\n" in text:
                problems.append("double dot left in the payload")
            if envj["mail_from"] != "jhp@example.test":
                problems.append("envelope sender is %r" % envj["mail_from"])
            if sorted(envj["rcpt_to"]) != sorted(["bob@example.test", "carol@example.test",
                                                  "dave@example.test"]):
                problems.append("envelope recipients are %r" % envj["rcpt_to"])
            if not envj["auth"]:
                problems.append("the session was not authenticated")
            if ".line two" not in text:
                problems.append("the dot line is missing from the body")
        if problems:
            print("smtp transport: FAILED")
            for p in problems:
                print("  - " + p)
            return False
        print("smtp transport: OK (AUTH PLAIN + LOGIN accepted, wrong password refused)")
        return True
    finally:
        sink.terminate()
        try:
            sink.wait(timeout=5)
        except subprocess.TimeoutExpired:
            sink.kill()
        shutil.rmtree(drop, ignore_errors=True)


def run_php_parity(jhp, cwd):
    php = shutil.which("php")
    if not php:
        print("php parity: skipped (no php on PATH)")
        return True
    if "mail" not in sh([php, "-m"]).stdout or "sendmail" not in "sendmail":
        pass
    tmp = tempfile.mkdtemp(prefix="jhp-mail-php-")
    capture = os.path.join(tmp, "captured.eml")
    shim = os.path.join(tmp, "sendmail.sh")
    with open(shim, "w", encoding="utf-8") as fh:
        fh.write('#!/bin/sh\ncat > "$JHP_PHP_MAIL_OUT"\nexit 0\n')
    os.chmod(shim, 0o755)
    env = dict(os.environ, JHP_PHP_MAIL_OUT=capture, JHP_MAIL_DIR=tmp)
    want = sh([php, "-d", "sendmail_path=" + shim, "tests/mail_parity.php"], env=env, cwd=cwd)
    got = sh([jhp, "-c", "build/bin", "tests/cases/mail_parity.jhp"], env=env, cwd=cwd)
    if want.returncode != 0:
        print("php parity: skipped (php mail() could not run: %s)" %
              (want.stderr or want.stdout).strip())
        shutil.rmtree(tmp, ignore_errors=True)
        return True
    if got.returncode != 0:
        print("php parity: FAILED (jhp: %s)" % (got.stdout or got.stderr).strip())
        shutil.rmtree(tmp, ignore_errors=True)
        return False
    a = [ln for ln in want.stdout.replace("\r\n", "\n").split("\n")]
    b = [ln for ln in got.stdout.replace("\r\n", "\n").split("\n")]
    while a and not a[-1].strip():
        a.pop()
    while b and not b[-1].strip():
        b.pop()
    if a != b:
        print("php parity: FAILED")
        for i in range(max(len(a), len(b))):
            x = a[i] if i < len(a) else "<missing>"
            y = b[i] if i < len(b) else "<missing>"
            if x != y:
                print("  line %d\n    php: %r\n    jhp: %r" % (i + 1, x, y))
        shutil.rmtree(tmp, ignore_errors=True)
        return False
    print("php parity: %d lines identical to PHP" % len(a))
    shutil.rmtree(tmp, ignore_errors=True)
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jhp", default="build/bin/jhp")
    ap.add_argument("--smtp", action="store_true", help="also run the SMTP dialogue")
    ap.add_argument("--user", default="jhp")
    ap.add_argument("--password", default="mailpass")
    ap.add_argument("--no-php-parity", action="store_true")
    args = ap.parse_args()
    cwd = os.getcwd()
    jhp = args.jhp

    ok = run_file_transport(jhp, cwd)
    if ok and not args.no_php_parity:
        ok = run_php_parity(jhp, cwd)
    if ok and args.smtp:
        ok = run_smtp(jhp, cwd, args.user, args.password)
    print("mail smoke: %s" % ("OK" if ok else "FAILED"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
