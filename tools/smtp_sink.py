#!/usr/bin/env python3
"""A tiny SMTP sink for testing jhp_mail (and anything else that speaks SMTP).

    python3 tools/smtp_sink.py --port 2525 --dir /tmp/maildrop \
        --user jhp --password secret

Speaks just enough RFC 5321 to be useful: greeting, EHLO/HELO, AUTH PLAIN and
AUTH LOGIN, MAIL/RCPT/DATA, RSET, NOOP, QUIT.  Every accepted message is stored
twice:

    <dir>/msg-<n>.eml   the message as received (dot-unstuffed, CRLF kept)
    <dir>/msg-<n>.env   JSON with the envelope (helo, mail_from, rcpt_to)

With --once N the server exits after N accepted messages, which is what a CI
step wants; without it, it runs until interrupted.
"""
import argparse
import base64
import json
import os
import socket
import socketserver
import sys
import threading

AP = argparse.ArgumentParser()
AP.add_argument("--host", default="127.0.0.1")
AP.add_argument("--port", type=int, default=2525)
AP.add_argument("--dir", default="/tmp/jhp-maildrop")
AP.add_argument("--user", default="")
AP.add_argument("--password", default="")
AP.add_argument("--once", type=int, default=0, help="exit after N messages")
AP.add_argument("--quiet", action="store_true")
ARGS = AP.parse_args()

os.makedirs(ARGS.dir, exist_ok=True)
_lock = threading.Lock()
_count = 0


def log(msg):
    if not ARGS.quiet:
        print("[smtp-sink] " + msg, flush=True)


class Handler(socketserver.StreamRequestHandler):
    def send(self, line):
        self.wfile.write((line + "\r\n").encode())
        self.wfile.flush()

    def handle(self):
        global _count
        state = {"auth": False, "from": None, "rcpt": [], "helo": None}
        self.send("220 jhp-sink ESMTP ready")
        while True:
            raw = self.rfile.readline()
            if not raw:
                return
            line = raw.decode("utf-8", "replace").rstrip("\r\n")
            verb = line.split(" ", 1)[0].upper()
            arg = line[len(verb):].strip()

            if verb in ("EHLO", "HELO"):
                state["helo"] = arg
                if verb == "EHLO":
                    self.wfile.write(b"250-jhp-sink\r\n")
                    if ARGS.user:
                        self.wfile.write(b"250-AUTH PLAIN LOGIN\r\n")
                    self.wfile.write(b"250-8BITMIME\r\n")
                    self.wfile.write(b"250-SIZE 10485760\r\n")
                    self.wfile.write(b"250 OK\r\n")
                    self.wfile.flush()
                else:
                    self.send("250 jhp-sink")
            elif verb == "AUTH":
                if not ARGS.user:
                    self.send("503 5.5.1 authentication not enabled")
                    continue
                mech = arg.split(" ", 1)[0].upper()
                rest = arg[len(mech):].strip()
                if mech == "PLAIN":
                    payload = rest or self._challenge("")
                    try:
                        parts = base64.b64decode(payload).split(b"\0")
                        user = parts[-2].decode()
                        pw = parts[-1].decode()
                    except Exception:
                        user = pw = None
                    state["auth"] = (user == ARGS.user and pw == ARGS.password)
                    self.send("235 2.7.0 authenticated" if state["auth"]
                              else "535 5.7.8 authentication failed")
                elif mech == "LOGIN":
                    u = rest or self._challenge("VXNlcm5hbWU6")
                    p = self._challenge("UGFzc3dvcmQ6")
                    try:
                        user = base64.b64decode(u).decode()
                        pw = base64.b64decode(p).decode()
                    except Exception:
                        user = pw = None
                    state["auth"] = (user == ARGS.user and pw == ARGS.password)
                    self.send("235 2.7.0 authenticated" if state["auth"]
                              else "535 5.7.8 authentication failed")
                else:
                    self.send("504 5.5.4 unrecognised authentication mechanism")
            elif verb == "MAIL":
                if ARGS.user and not state["auth"]:
                    self.send("530 5.7.0 authentication required")
                    continue
                state["from"] = arg.split(":", 1)[-1].strip().strip("<>")
                state["rcpt"] = []
                self.send("250 2.1.0 sender ok")
            elif verb == "RCPT":
                state["rcpt"].append(arg.split(":", 1)[-1].strip().strip("<>"))
                self.send("250 2.1.5 recipient ok")
            elif verb == "DATA":
                self.send("354 end with <CRLF>.<CRLF>")
                chunks = []
                while True:
                    line = self.rfile.readline()
                    if not line or line in (b".\r\n", b".\n"):
                        break
                    if line.startswith(b".."):
                        line = line[1:]
                    chunks.append(line)
                data = b"".join(chunks)
                with _lock:
                    _count += 1
                    n = _count
                    base = os.path.join(ARGS.dir, "msg-%03d" % n)
                    with open(base + ".eml", "wb") as fh:
                        fh.write(data)
                    with open(base + ".env", "w", encoding="utf-8") as fh:
                        json.dump({"helo": state["helo"], "mail_from": state["from"],
                                   "rcpt_to": state["rcpt"], "auth": state["auth"]},
                                  fh, indent=2)
                log("message %d accepted (%d bytes, %d rcpt)" % (n, len(data), len(state["rcpt"])))
                self.send("250 2.0.0 queued as %03d" % n)
                if ARGS.once and n >= ARGS.once:
                    threading.Timer(0.2, self.server.shutdown).start()
            elif verb == "RSET":
                state["from"] = None
                state["rcpt"] = []
                self.send("250 2.0.0 reset")
            elif verb == "NOOP":
                self.send("250 2.0.0 ok")
            elif verb == "QUIT":
                self.send("221 2.0.0 bye")
                return
            else:
                self.send("502 5.5.2 command not implemented")

    def _challenge(self, b64prompt):
        if b64prompt:
            self.send("334 " + b64prompt)
        else:
            self.send("334 ")
        raw = self.rfile.readline().decode("utf-8", "replace").strip()
        return raw


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    with Server((ARGS.host, ARGS.port), Handler) as srv:
        log("listening on %s:%d, dropping messages into %s" % (ARGS.host, ARGS.port, ARGS.dir))
        try:
            srv.serve_forever(poll_interval=0.1)
        except KeyboardInterrupt:
            pass
    log("stopped after %d message(s)" % _count)
    return 0


if __name__ == "__main__":
    sys.exit(main())
