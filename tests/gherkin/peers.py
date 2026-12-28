"""A server that tells its placement, as peers read it every second."""

import http.server
import json
import threading
import time

import network
import wsc


class Peer:
    def __init__(self, placement=None, status=200, silent=False, drip=0):
        """`drip`: seconds for each byte of the answer."""
        self.requests = []  # when it was asked
        self.link = wsc.NextHop(network.HERE, 0) if (
            placement and "port" not in placement) else None
        if self.link:
            placement = {**placement, "port": self.link.port}
        self._closed = threading.Event()
        peer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                peer.requests.append(time.monotonic())
                assert self.path == "/api/v1/info/placement", self.path
                if silent:
                    peer._closed.wait()
                    return
                body = json.dumps(placement).encode()
                self.send_response(status)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                for byte in body if drip else []:
                    if peer._closed.wait(drip):
                        return
                    self.wfile.write(bytes([byte]))
                    self.wfile.flush()
                if not drip:
                    self.wfile.write(body)

            def log_message(self, *_):
                pass

        class Server(http.server.ThreadingHTTPServer):
            daemon_threads = True

            def handle_error(self, *_):
                pass  # the server hung up on us, as some scenarios want

        self._server = Server((network.HERE, 0), Handler)
        self.address = f"{network.HERE}:{self._server.server_port}"
        threading.Thread(target=self._server.serve_forever,
                         daemon=True).start()

    def close(self):
        self._closed.set()
        self._server.shutdown()
        self._server.server_close()
        if self.link:
            self.link.close()
