"""Serves the WebHorus page to this computer only. Needs Python 3.7 or newer, nothing else."""
import functools, http.server, os, socketserver, sys

PORT = 8073


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map,
                      ".js": "text/javascript", ".mjs": "text/javascript", ".wasm": "application/wasm",
                      ".json": "application/json", ".webmanifest": "application/manifest+json", ".svg": "image/svg+xml"}

    def end_headers(self):
        self.send_header("Cache-Control", "no-cache")
        super().end_headers()

    def log_message(self, *args):
        pass


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


if __name__ == "__main__":
    site = os.path.join(os.path.dirname(os.path.abspath(__file__)), "site")
    try:
        server = Server(("127.0.0.1", PORT), functools.partial(Handler, directory=site))
    except OSError as e:
        sys.exit("Cannot use port %d (%s). Is WebHorus already running in another window?" % (PORT, e))
    print("WebHorus is at http://localhost:%d  (Ctrl+C stops it)" % PORT, flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
