#!/usr/bin/env python3
"""Starts local HTTP (ranges/auth), SOCKS5 (auth) and FTP servers, then runs pd_tests."""
import base64, hashlib, http.server, os, random, select, socket, socketserver, subprocess, sys, tempfile, threading, time

DATA = random.Random(7).randbytes(3 * 1024 * 1024 + 123)
socks_connections = 0

class Http(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/auth.bin" and self.headers.get("Authorization") != "Basic " + base64.b64encode(b"ana:s3cret").decode():
            self.send_response(401); self.send_header("WWW-Authenticate", "Basic realm=x")
            self.send_header("Content-Length", "0"); self.end_headers(); return
        if path == "/missing":
            self.send_response(404); self.send_header("Content-Length", "0"); self.end_headers(); return
        start, end, code = 0, len(DATA) - 1, 200
        rng = self.headers.get("Range")
        if rng and path != "/noranges.bin":
            a, b = rng.split("=")[1].split("-")
            start, end, code = int(a), int(b) if b else len(DATA) - 1, 206
        self.send_response(code)
        self.send_header("ETag", '"v1"')
        self.send_header("Content-Length", str(end - start + 1))
        if code == 206: self.send_header("Content-Range", f"bytes {start}-{end}/{len(DATA)}")
        if path == "/named": self.send_header("Content-Disposition", 'attachment; filename="../../evil name.zip"')
        self.end_headers()
        try:
            for i in range(start, end + 1, 65536):
                self.wfile.write(DATA[i:min(i + 65536, end + 1)])
                if path == "/slow.bin": time.sleep(0.04)
        except (BrokenPipeError, ConnectionResetError):
            pass

def recv(s, n):
    out = b""
    while len(out) < n:
        chunk = s.recv(n - len(out))
        if not chunk: raise ConnectionError
        out += chunk
    return out

class Socks(socketserver.BaseRequestHandler):
    def handle(self):
        global socks_connections
        c = self.request
        try:
            _, n = recv(c, 2); methods = recv(c, n)
            if 2 not in methods: c.sendall(b"\x05\xff"); return
            c.sendall(b"\x05\x02")
            _, ul = recv(c, 2); user = recv(c, ul); pw = recv(c, recv(c, 1)[0])
            if (user, pw) != (b"u", b"p"): c.sendall(b"\x01\x01"); return
            c.sendall(b"\x01\x00")
            _, _, _, atyp = recv(c, 4)
            host = socket.inet_ntoa(recv(c, 4)) if atyp == 1 else recv(c, recv(c, 1)[0]).decode()
            port = int.from_bytes(recv(c, 2), "big")
            up = socket.create_connection((host, port))
            socks_connections += 1
            c.sendall(b"\x05\x00\x00\x01\x7f\x00\x00\x01\x00\x00")
            while True:
                for s in select.select([c, up], [], [])[0]:
                    d = s.recv(65536)
                    if not d: return
                    (up if s is c else c).sendall(d)
        except (ConnectionError, OSError):
            pass

class Server(socketserver.ThreadingMixIn, socketserver.TCPServer):
    daemon_threads = True
    allow_reuse_address = True
    def handle_error(self, *a): pass

def serve(cls, handler):
    s = cls(("127.0.0.1", 0), handler)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s.server_address[1]

def start_ftp(root):
    try:
        from pyftpdlib.authorizers import DummyAuthorizer
        from pyftpdlib.handlers import FTPHandler
        from pyftpdlib.servers import ThreadedFTPServer
    except ImportError:
        print("pyftpdlib not installed: FTP test skipped")
        return 0
    import logging
    logging.basicConfig(level=logging.CRITICAL)
    auth = DummyAuthorizer(); auth.add_anonymous(root)
    FTPHandler.authorizer = auth
    srv = ThreadedFTPServer(("127.0.0.1", 0), FTPHandler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv.address[1]

with tempfile.TemporaryDirectory() as root:
    with open(os.path.join(root, "file.bin"), "wb") as f: f.write(DATA)
    env = dict(os.environ,
               PD_HTTP=str(serve(Server, Http)), PD_SOCKS=str(serve(Server, Socks)),
               PD_FTP=str(start_ftp(root)), PD_EXPECTED=os.path.join(root, "file.bin"))
    code = subprocess.run([sys.argv[1]], env=env, timeout=240).returncode
    print(f"SOCKS connections relayed: {socks_connections}")
    sys.exit(code if code else (0 if socks_connections > 0 else 1))
