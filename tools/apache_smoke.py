#!/usr/bin/env python3
"""Load jhp8apache2_4 into a real httpd and exercise the handler.

    python tools/apache_smoke.py --httpd /usr/sbin/apache2 \
        --module build-ap/bin/jhp8apache2_4.so

Compiling the module only proves it links; this proves httpd accepts it as a
handler, imports the request, runs the template and sends a sane response.
Checks: GET with query string, POST form body, custom + duplicate headers,
response status, and an error status with no body (httpd renders its page).

Works with a distro httpd (module path, MPM loaded as a module) and with
Apache Lounge on Windows (MPM built in, modules next to httpd.exe).
"""
import argparse
import http.client
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

PAGES = {
    "probe.jhp": """<?js
header("X-Jhp-Test: yes");
header("Set-Cookie: jhpa=1; Path=/");
header("Set-Cookie: jhpb=2; Path=/");
var q = isset($_GET.q) ? $_GET.q : "";
var p = isset($_POST.name) ? $_POST.name : "";
echo("get=" + q + ";post=" + p + ";" + $_SERVER.REQUEST_METHOD);
js?>
""",
    "status.jhp": """<?js http_response_code(404); header("X-Jhp-Test: nf"); ?>
gone-here
""",
    "empty500.jhp": """<?js http_response_code(500); ?>
""",
}


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def find_modules(bindir):
    for cand in (os.path.join(bindir, "..", "modules"), bindir,
                 "/usr/lib/apache2/modules", "/usr/lib64/httpd/modules"):
        if os.path.isdir(cand) and any(n.startswith("mod_") for n in os.listdir(cand)):
            return os.path.abspath(cand)
    return None


def write_conf(path, server_root, module, docroot, port, logs, modules):
    q = lambda p: p.replace("\\", "/")          # noqa: E731 - httpd wants it
    lines = [
        'ServerRoot "%s"' % q(server_root),
        "Listen 127.0.0.1:%d" % port,
        "ServerName localhost",
        "PidFile %s/httpd.pid" % q(logs),
        "ErrorLog %s/error.log" % q(logs),
        "LogLevel info",
    ]
    have_authz = False
    if modules:
        # A distro httpd loads exactly one MPM as a module; Apache Lounge has
        # mpm_winnt built in.
        mpm_loaded = False
        for name, stem in (("mpm_event_module", "mod_mpm_event"),
                           ("mpm_prefork_module", "mod_mpm_prefork"),
                           ("authz_core_module", "mod_authz_core")):
            if name.startswith("mpm_") and mpm_loaded:
                continue
            for ext in (".so", ".dll"):
                cand = os.path.join(modules, stem + ext)
                if os.path.exists(cand):
                    lines.append('LoadModule %s "%s"' % (name, q(cand)))
                    if name == "authz_core_module":
                        have_authz = True
                    else:
                        mpm_loaded = True
                    break
    lines.append('LoadModule jhp8_module "%s"' % q(module))
    lines += ['DocumentRoot "%s"' % q(docroot),
              '<Directory "%s">' % q(docroot),
              "    SetHandler application/x-httpd-jhp"]
    if have_authz:
        lines.append("    Require all granted")
    lines.append("</Directory>")
    open(path, "w", newline="\n").write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--httpd", required=True, help="httpd / apache2 binary")
    ap.add_argument("--module", required=True, help="jhp8apache2_4 module")
    ap.add_argument("--modules", help="directory with mod_*.so / mod_*.dll")
    ap.add_argument("--keep", action="store_true", help="keep the temp tree")
    args = ap.parse_args()

    module = os.path.abspath(args.module)
    tmp = tempfile.mkdtemp(prefix="jhp-apache-")
    logs = os.path.join(tmp, "logs")
    docroot = os.path.join(tmp, "www")
    os.makedirs(logs, exist_ok=True)
    os.makedirs(docroot, exist_ok=True)
    for name, body in PAGES.items():
        open(os.path.join(docroot, name), "w", newline="\n").write(body)

    moddir = os.path.dirname(module)
    modules = args.modules or find_modules(os.path.dirname(os.path.abspath(args.httpd)))
    port = free_port()
    conf = os.path.join(tmp, "httpd.conf")
    write_conf(conf, tmp, module, docroot, port, logs, modules)

    # the module's own dependencies have to be loadable from the temp root
    for extra in os.listdir(moddir):
        if extra.lower().endswith(".dll") and extra.lower() != os.path.basename(module).lower():
            shutil.copy2(os.path.join(moddir, extra), os.path.join(tmp, extra))
    env = dict(os.environ)
    env["PATH"] = moddir + os.pathsep + env.get("PATH", "")

    proc = subprocess.Popen([args.httpd, "-f", conf, "-D", "FOREGROUND"],
                            cwd=tmp, env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    base = "http://127.0.0.1:%d" % port

    def get(path, data=None, headers=None):
        r = urllib.request.Request(base + path, data=data, headers=headers or {})
        try:
            with urllib.request.urlopen(r, timeout=10) as resp:
                return resp.status, resp.headers, resp.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as exc:
            return exc.code, exc.headers, exc.read().decode("utf-8", "replace")

    failures = []
    try:
        deadline = time.time() + 25
        ready = False
        while time.time() < deadline and proc.poll() is None:
            try:
                get("/probe.jhp")
                ready = True
                break
            except Exception:                   # noqa: BLE001 - still starting
                time.sleep(0.3)
        if not ready:
            print("FAIL: httpd never answered")
            out = proc.stdout.read() if proc.poll() is not None else b""
            err = os.path.join(logs, "error.log")
            if os.path.exists(err):
                out += open(err, "rb").read()
            print(out.decode("utf-8", "replace")[-3000:])
            return 1

        st, hd, body = get("/probe.jhp?q=abc")
        print("GET   %d %s" % (st, body.strip()))
        if st != 200 or "get=abc;post=;GET" not in body:
            failures.append("query string / request method")

        st, hd, body = get("/probe.jhp?q=z", b"name=Bob+Lee&k=v",
                           {"Content-Type": "application/x-www-form-urlencoded"})
        print("POST  %d %s" % (st, body.strip()))
        if "post=Bob Lee" not in body:
            failures.append("form body -> $_POST")

        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        conn.request("GET", "/probe.jhp?q=1")
        resp = conn.getresponse()
        resp.read()
        cookies = resp.msg.get_all("Set-Cookie") or []
        print("COOKIE", cookies, resp.msg.get("X-Jhp-Test"))
        if cookies != ["jhpa=1; Path=/", "jhpb=2; Path=/"]:
            failures.append("duplicate Set-Cookie")
        if resp.msg.get("X-Jhp-Test") != "yes":
            failures.append("custom response header")
        conn.close()

        # chunked upload: no Content-Length at all, the classic 411 trap
        conn = socket.create_connection(("127.0.0.1", port), timeout=10)
        conn.sendall(b"POST /probe.jhp HTTP/1.1\r\nHost: x\r\n"
                     b"Content-Type: application/x-www-form-urlencoded\r\n"
                     b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
        payload = b"name=Chunky&k=v"
        conn.sendall(("%x\r\n" % len(payload)).encode() + payload + b"\r\n0\r\n\r\n")
        raw = b""
        while True:
            part = conn.recv(65536)
            if not part:
                break
            raw += part
        conn.close()
        body = raw.split(b"\r\n\r\n", 1)[-1].decode("utf-8", "replace")
        print("CHUNK %s" % " ".join(body.replace("\r", "").split("\n")[1:3]).strip())
        if "post=Chunky" not in body:
            failures.append("chunked request body -> $_POST")

        st, hd, body = get("/status.jhp")
        print("404   %d %s" % (st, body.strip()))
        if st != 404 or "gone-here" not in body or hd.get("X-Jhp-Test") != "nf":
            failures.append("http_response_code(404)")

        # several worker threads at once: the engine is thread safe and the
        # module must not share request state between them
        import threading
        bad = []

        def one(i):
            try:
                code, _, txt = get("/probe.jhp?q=w%d" % i,
                                   ("name=w%d" % i).encode(),
                                   {"Content-Type": "application/x-www-form-urlencoded"})
                if "get=w%d;post=w%d" % (i, i) not in txt:
                    bad.append((i, txt[:60]))
            except Exception as exc:            # noqa: BLE001
                bad.append((i, repr(exc)))

        ths = [threading.Thread(target=one, args=(i,)) for i in range(16)]
        for t in ths:
            t.start()
        for t in ths:
            t.join()
        print("PARALLEL 16 requests, %d bad" % len(bad))
        if bad:
            failures.append("parallel requests: %r" % (bad[:3],))

        st, hd, body = get("/empty500.jhp")
        print("500   %d (%d bytes, httpd error page)" % (st, len(body)))
        if st != 500 or "Internal Server Error" not in body:
            failures.append("error status with empty body")
    finally:
        try:
            proc.terminate()
            proc.wait(timeout=10)
        except Exception:                       # noqa: BLE001
            proc.kill()
        if args.keep:
            print("kept:", tmp)
        else:
            shutil.rmtree(tmp, ignore_errors=True)

    if failures:
        print("FAILED: " + "; ".join(failures))
        return 1
    print("OK: Apache module served every case")
    return 0


if __name__ == "__main__":
    sys.exit(main())
