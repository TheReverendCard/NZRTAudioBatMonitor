import http.client
from http.server import ThreadingHTTPServer
from pathlib import Path
import runpy
import socket
import sys
from tempfile import TemporaryDirectory
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from install_combined_receiver import install


BASE = b"""from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(204)
        self.end_headers()
class Server(ThreadingHTTPServer):
    def __init__(self, address, root, tokens):
        super().__init__(address, Handler)
        self.root = Path(root)
        self.tokens = tokens
"""


def request(port, path, method, headers=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=2)
    try:
        conn.request(method, path, headers=headers or {})
        reply = conn.getresponse()
        return reply.status, reply.read()
    finally:
        conn.close()


class CombinedStartupTest(unittest.TestCase):
    def test_installed_start_restart_and_port_contention(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "receiver.py"
            path.write_bytes(BASE)
            install(path)
            installed = path.read_bytes()
            install(path)
            self.assertEqual(installed, path.read_bytes())
            backup, = path.parent.glob("receiver.py.pre-stream-*.bak")
            self.assertEqual(backup.read_bytes(), BASE)
            cls = runpy.run_path(str(path))["Server"]
            with socket.socket() as occupied:
                occupied.bind(("127.0.0.1", 0))
                occupied.listen()
                cls.stream_port = occupied.getsockname()[1]
                cls.stream_retry_seconds = 0.05
                for boot in range(2):
                    with cls(("127.0.0.1", 0), directory, ["local", "secondary"]) as legacy:
                        legacy.legacy_port = legacy.server_port
                        # The current RT extension runs this unbound standard loop.
                        worker = threading.Thread(target=ThreadingHTTPServer.serve_forever,
                                                  args=(legacy, 0.02), daemon=True)
                        worker.start()
                        try:
                            self.assertEqual(request(legacy.server_port, "/legacy", "GET")[0], 204)
                            if boot == 0:
                                time.sleep(0.12)
                                occupied.close()
                            for _ in range(80):
                                try:
                                    status, body = request(cls.stream_port, "/stream-clip", "POST")
                                    break
                                except ConnectionRefusedError:
                                    time.sleep(0.05)
                            else:
                                self.fail("Stream listener did not come online")
                            self.assertEqual((status, body), (401, b"unauthorized"))
                            self.assertEqual(request(cls.stream_port, "/stream-event", "POST",
                                                     {"Authorization": "Bearer secondary"})[0], 422)
                        finally:
                            legacy.shutdown()
                            worker.join()
                    with self.assertRaises(ConnectionRefusedError):
                        socket.create_connection(("127.0.0.1", cls.stream_port), timeout=4).close()
