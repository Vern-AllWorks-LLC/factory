import socketserver, hashlib, http.server, time
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        if self.path == "/slow":
            time.sleep(3)
        self.send_response(302 if self.path == "/move" else 200)
        self.send_header("Location", "http://localhost:1/")
        self.send_header("X-Many", "one")
        self.send_header("X-Many", "two")
        self.end_headers()
        text = f"{self.command} {self.path} {body} {self.headers.get('X-A')} {self.headers.get('Content-Type')}"
        self.wfile.write(b"\xff" if self.path == "/bad" else text.encode())
    def do_PUT(self):
        size, seen = int(self.headers["Content-Length"]), hashlib.sha256()
        while size > 0:
            piece = self.rfile.read(min(size, 1000))
            seen.update(piece)
            size -= len(piece)
        self.send_response(200)
        self.end_headers()
        self.wfile.write(f"PUT {self.headers['Content-Length']} {seen.hexdigest()}".encode())
    def do_GET(self):
        if self.path != "/ticks":
            return self.do_POST()
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        try:
            for i in range(4):
                self.wfile.write(b"6\r\ntick %d\r\n" % i)
                self.wfile.flush()
                time.sleep(0.1)
            self.wfile.write(b"0\r\n\r\n")
        except OSError:
            pass
        self.close_connection = True
    def log_message(self, *a): pass
class Server(http.server.ThreadingHTTPServer):
    def server_bind(self):  # without looking up the name of this machine, which can take a minute
        socketserver.TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address[:2]
s = Server(("127.0.0.1", 0), H)
s.daemon_threads = True
print(s.server_port, flush=True)
s.serve_forever()
