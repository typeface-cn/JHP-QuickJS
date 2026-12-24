#!/usr/bin/env python3
"""Check that jhp-cgi refuses a body larger than jhp.post_max_size.

    python tools/post_limit_smoke.py build/bin/jhp-cgi tests/cases/body.jhp

Spawns the CGI binary with a private ini (post_max_size = 1K), feeds it a 4 KiB
body and expects a "Status: 413" line: the body used to be truncated to the cap
and then executed against half a request.
"""
import os
import subprocess
import sys
import tempfile


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    cgi, script = sys.argv[1], os.path.abspath(sys.argv[2])
    fd, ini = tempfile.mkstemp(suffix=".ini")
    with os.fdopen(fd, "w") as f:
        f.write("post_max_size = 1K\n")
    env = {
        "JHP_INI": ini,
        "SCRIPT_FILENAME": script,
        "REQUEST_METHOD": "POST",
        "CONTENT_LENGTH": "4096",
        "SERVER_PROTOCOL": "HTTP/1.1",
        "SERVER_SOFTWARE": "post-limit-smoke",
        "GATEWAY_INTERFACE": "CGI/1.1",
    }
    try:
        res = subprocess.run([cgi], input=b"a" * 4096, env=env,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
    finally:
        os.unlink(ini)
    out = res.stdout.decode("utf-8", "replace")
    head = out.split("\r\n\r\n")[0]
    print(head.replace("\r\n", " | "))
    if " 413 " not in head:
        print("FAILED: no 413 status line")
        return 1
    print("OK: oversized POST rejected")
    return 0


if __name__ == "__main__":
    sys.exit(main())
