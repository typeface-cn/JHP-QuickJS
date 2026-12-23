#!/usr/bin/env python3
"""Minimal FastCGI client used to smoke-test jhp-fpm.

    python tools/fcgi_smoke.py 127.0.0.1:9123 examples/hello.jhp "Hello, JHP"

Speaks just enough of the protocol (BEGIN_REQUEST / PARAMS / STDIN, then read
STDOUT until END_REQUEST) to prove a worker really answered: it is the same
conversation nginx has with php-fpm, minus the config file fuss.  Exits 0 when
the expected text shows up in the response body.
"""
import socket
import struct
import sys

FCGI_BEGIN_REQUEST = 1
FCGI_END_REQUEST = 3
FCGI_PARAMS = 4
FCGI_STDIN = 5
FCGI_STDOUT = 6
FCGI_RESPONDER = 1
REQ_ID = 1


def record(rtype, content, req_id=REQ_ID):
    padding = (-len(content)) % 8
    return (struct.pack("!BBHHBB", 1, rtype, req_id, len(content), padding, 0)
            + content + b"\x00" * padding)


def encode_len(n):
    if n < 128:
        return bytes([n])
    return struct.pack("!I", n | 0x80000000)


def encode_params(params):
    out = b""
    for k, v in params.items():
        k = k.encode()
        v = v.encode()
        out += encode_len(len(k)) + encode_len(len(v)) + k + v
    return out


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    hostport, script = sys.argv[1], sys.argv[2]
    expect = sys.argv[3] if len(sys.argv) > 3 else "Hello, JHP"
    host, _, port = hostport.rpartition(":")

    params = {
        "GATEWAY_INTERFACE": "CGI/1.1",
        "REQUEST_METHOD": "GET",
        "SCRIPT_FILENAME": script,
        "SCRIPT_NAME": "/" + script.split("/")[-1],
        "QUERY_STRING": "",
        "REQUEST_URI": "/" + script.split("/")[-1],
        "SERVER_PROTOCOL": "HTTP/1.1",
        "SERVER_SOFTWARE": "jhp-fcgi-smoke",
        "REMOTE_ADDR": "127.0.0.1",
        "SERVER_NAME": "localhost",
        "SERVER_PORT": str(port),
        "DOCUMENT_ROOT": ".",
        "CONTENT_LENGTH": "0",
    }

    s = socket.create_connection((host, int(port)), timeout=15)
    s.sendall(record(FCGI_BEGIN_REQUEST, struct.pack("!HB5x", FCGI_RESPONDER, 0)))
    s.sendall(record(FCGI_PARAMS, encode_params(params)))
    s.sendall(record(FCGI_PARAMS, b""))
    s.sendall(record(FCGI_STDIN, b""))

    out = b""
    while True:
        head = s.recv(8)
        if len(head) < 8:
            break
        _, rtype, _, clen, plen, _ = struct.unpack("!BBHHBB", head)
        body = b""
        while len(body) < clen:
            chunk = s.recv(clen - len(body))
            if not chunk:
                break
            body += chunk
        if plen:
            s.recv(plen)
        if rtype == FCGI_STDOUT:
            out += body
        elif rtype == FCGI_END_REQUEST:
            break
    s.close()

    text = out.decode("utf-8", "replace")
    head, _, body = text.partition("\r\n\r\n")
    if not _:
        head, _, body = text.partition("\n\n")
    status = [l for l in head.splitlines() if l.lower().startswith("status:")]
    print("status:", status[0] if status else "200 (implicit)")
    print("body:", body.strip()[:400])
    if expect not in body:
        print("FAILED: %r not in body" % expect)
        return 1
    print("OK: FastCGI round trip works")
    return 0


if __name__ == "__main__":
    sys.exit(main())
