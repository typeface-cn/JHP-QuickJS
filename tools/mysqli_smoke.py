#!/usr/bin/env python3
"""End-to-end check of ext/mysqli against a real MySQL/MariaDB server.

    python3 tools/mysqli_smoke.py                     # localhost defaults
    python3 tools/mysqli_smoke.py --host 10.0.0.5 --port 3306 \
        --user jhp --password secret --db jhptest --jhp build/bin/jhp

The test itself lives in tests/cases/mysqli.jhp; this driver only picks the
binary, points it at the server through the JHP_MYSQL_* variables and reports
the client/server pair so a failing run is easy to reproduce.  With
--create-db it will first provision the database and user (needs a root login)
so a fresh container works unattended.
"""
import argparse
import os
import shutil
import subprocess
import sys


def sh(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jhp", default="build/bin/jhp")
    ap.add_argument("--host", default=os.environ.get("JHP_MYSQL_HOST", "127.0.0.1"))
    ap.add_argument("--port", type=int, default=int(os.environ.get("JHP_MYSQL_PORT", "3306")))
    ap.add_argument("--user", default=os.environ.get("JHP_MYSQL_USER", "jhp"))
    ap.add_argument("--password", default=os.environ.get("JHP_MYSQL_PASS", "jhppass"))
    ap.add_argument("--db", default=os.environ.get("JHP_MYSQL_DB", "jhptest"))
    ap.add_argument("--create-db", action="store_true",
                    help="provision the database and user with the mysql CLI first")
    ap.add_argument("--case", default="tests/cases/mysqli.jhp")
    ap.add_argument("--no-php-parity", action="store_true",
                    help="skip the PHP comparison even when php is installed")
    args = ap.parse_args()

    if args.create_db:
        sql = (
            "CREATE DATABASE IF NOT EXISTS `{db}` DEFAULT CHARACTER SET utf8mb4;"
            "CREATE USER IF NOT EXISTS '{u}'@'%' IDENTIFIED BY '{p}';"
            "CREATE USER IF NOT EXISTS '{u}'@'localhost' IDENTIFIED BY '{p}';"
            "GRANT ALL ON `{db}`.* TO '{u}'@'%';"
            "GRANT ALL ON `{db}`.* TO '{u}'@'localhost';"
            "FLUSH PRIVILEGES;"
        ).format(db=args.db, u=args.user, p=args.password)
        r = sh(["mysql", "-uroot", "-e", sql])
        if r.returncode != 0:
            r = sh(["sudo", "mysql", "-e", sql])
        if r.returncode != 0:
            print("could not provision the database:\n" + (r.stderr or r.stdout))
            return 2
        print("provisioned database %s and user %s" % (args.db, args.user))

    ver = sh(["mysql", "-u" + args.user, "-p" + args.password, "-h", args.host,
              "-P", str(args.port), "-N", "-e", "SELECT VERSION()"])
    if ver.returncode == 0:
        print("server: %s" % ver.stdout.strip())
    else:
        print("warning: mysql CLI check failed, running the JHP case anyway")

    env = dict(os.environ)
    env.update({
        "JHP_MYSQL_TEST": "1",
        "JHP_MYSQL_HOST": args.host,
        "JHP_MYSQL_PORT": str(args.port),
        "JHP_MYSQL_USER": args.user,
        "JHP_MYSQL_PASS": args.password,
        "JHP_MYSQL_DB": args.db,
    })
    r = subprocess.run([args.jhp, "-c", "build/bin", args.case], env=env)
    if r.returncode != 0:
        print("mysqli smoke: FAILED (tests/cases/mysqli.jhp)")
        return 1

    # PHP is the reference implementation: run the twin script and diff the two
    # reports byte for byte when a php binary with mysqli is around.
    if not args.no_php_parity:
        phpb = shutil.which("php")
        if phpb and "mysqli" in sh([phpb, "-m"]).stdout:
            want = subprocess.run([phpb, "tests/mysqli_parity.php"], env=env,
                                  capture_output=True, text=True).stdout
            got = subprocess.run([args.jhp, "-c", "build/bin",
                                  "tests/cases/mysqli_parity.jhp"], env=env,
                                 capture_output=True, text=True).stdout
            if want != got:
                print("mysqli parity: FAILED")
                for a, b in zip(want.splitlines(), got.splitlines()):
                    if a != b:
                        print("  php: %r\n  jhp: %r" % (a, b))
                for a in want.splitlines()[len(got.splitlines()):]:
                    print("  php only: %r" % a)
                for a in got.splitlines()[len(want.splitlines()):]:
                    print("  jhp only: %r" % a)
                return 1
            print("mysqli parity: %d lines identical to PHP" % len(want.splitlines()))
        else:
            print("mysqli parity: skipped (no php with mysqli on PATH)")

    print("mysqli smoke: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
