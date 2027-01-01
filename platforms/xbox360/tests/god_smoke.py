#!/usr/bin/env python3
"""Test the GoD install client with a local HTTP server and a scratch drive."""

from hashlib import sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import Thread
from urllib.parse import parse_qs, urlsplit
import os
import shlex
import struct
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
BEARSSL = Path(os.environ.get("BEARSSL_ROOT", ROOT.parent / ".cache/xbox/bearssl")).resolve()
CHUNK = 1 << 20


class InstallSmoke(unittest.TestCase):
    def test_resume_preflight_and_evict_only_managed(self):
        requests = []
        header = b"L" * 0xB000
        data = b"D" * (CHUNK + 16)
        version = "8" * 64

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_args):
                pass

            def do_GET(self):
                if self.headers.get("Authorization") != f"Bearer {version}":
                    self.send_error(401)
                    return
                route = urlsplit(self.path)
                game, action = route.path.split("/")[-2:]
                index = "abcdef".index(game[0])
                query = parse_qs(route.query)
                size = 32 * CHUNK if index == 3 else len(data)
                if action == "manifest":
                    identifier = f"{'ABCDEF'[index]}1B2C3D4".encode()
                    payload = struct.pack(">4s8s38sHII", b"GOD1", b"11223344", identifier, 2, len(header), size)
                elif action == "data" and query.get("version") == [version]:
                    part, offset = int(query["part"][0]), int(query["offset"][0])
                    requests.append((index, part, offset))
                    payload = (header, data)[part][offset:offset + CHUNK]
                else:
                    self.send_error(404)
                    return
                self.send_response(200)
                self.send_header("X-Game-Version", version)
                corrupt = action == "data" and index == 0 and requests == [(0, 0, 0)]
                trailing = action == "data" and index == 0 and requests == [(0, 0, 0), (0, 0, 0)]
                chunked = action == "data" and part == 1
                if chunked:
                    self.send_header("Transfer-Encoding", "chunked")
                elif index != 0:
                    self.send_header("Content-Length", str(len(payload)))
                self.send_header("X-Game-SHA256", "0" * 64 if corrupt else sha256(payload).hexdigest())
                self.end_headers()
                if chunked:
                    for offset in range(0, len(payload), 8191):
                        block = payload[offset:offset + 8191]
                        self.wfile.write(f"{len(block):x}\r\n".encode() + block + b"\r\n")
                    self.wfile.write(b"0\r\n\r\n")
                else:
                    self.wfile.write(payload + b"!" if trailing else payload)

        flags = shlex.split(subprocess.check_output(["sdl2-config", "--cflags", "--libs"], text=True))
        sources = [BEARSSL / "src" / name for name in ("hash/sha2small.c", "codec/dec32be.c", "codec/enc32be.c")]
        with tempfile.TemporaryDirectory() as directory:
            test = Path(directory) / "check"
            subprocess.run([
                "cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-DHOST", "-DTATER_MEDIA_ONLY",
                "-Ixbox", "-Ixbox360", "-isystem", str(BEARSSL / "inc"), "-isystem", str(BEARSSL / "src"),
                "xbox360/tests/god.c", "xbox360/arcade_install.c", "xbox360/paused_cache.c",
                "xbox360/salvia.c", "xbox360/emulators.c",
                "xbox/catalog.c", "xbox/http.c", *map(str, sources), *flags, "-o", str(test),
            ], cwd=ROOT, check=True)
            with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
                thread = Thread(target=server.serve_forever, daemon=True)
                thread.start()
                try:
                    subprocess.run(
                        [str(test), f"127.0.0.1:{server.server_port}"], cwd=directory, check=True, timeout=30,
                    )
                finally:
                    server.shutdown()
                    thread.join()
        self.assertEqual([request for request in requests if request[0] == 0],
                         [(0, 0, 0), (0, 0, 0), (0, 0, 0), (0, 1, 0), (0, 1, CHUNK)])
        self.assertFalse(any(request[0] == 3 for request in requests))
        self.assertEqual([request for request in requests if request[0] == 4],
                         [(4, 0, 0), (4, 1, 0), (4, 1, CHUNK)] * 2)


if __name__ == "__main__":
    unittest.main()
