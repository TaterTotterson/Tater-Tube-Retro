#!/usr/bin/env python3
"""Exercise the Arcade manifest and verified, resumable package download."""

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
BLOCK = 1 << 20
VERSION = "8" * 64
NAME = "A" * 42
ID = "a" * 64


class ArcadeSmoke(unittest.TestCase):
    def test_verified_resume(self):
        package = bytearray(BLOCK + 123)
        package[:4] = b"LIVE"
        struct.pack_into(">I", package, 0x340, 0xAD0E)
        struct.pack_into(">I", package, 0x344, 0xD0000)
        struct.pack_into(">I", package, 0x360, 0x584109D8)
        calls = []

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_args):
                pass

            def do_GET(self):
                if self.headers.get("Authorization") != f"Bearer {VERSION}":
                    self.send_error(401)
                    return
                route = urlsplit(self.path)
                if route.path == f"/api/v1/player/games/xbox360/arcade/{ID}/manifest":
                    payload = struct.pack(">4s8s43sI", b"ARC1", b"584109D8", NAME.encode(), len(package))
                elif route.path == f"/api/v1/player/games/xbox360/arcade/{ID}/data":
                    query = parse_qs(route.query)
                    if query.get("version") != [VERSION]:
                        self.send_error(409)
                        return
                    offset = int(query["offset"][0])
                    calls.append(offset)
                    payload = package[offset:offset + BLOCK]
                else:
                    self.send_error(404)
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(payload)))
                self.send_header("X-Game-Version", VERSION)
                corrupt = route.path.endswith("/data") and calls == [0]
                self.send_header("X-Game-SHA256", "0" * 64 if corrupt else sha256(payload).hexdigest())
                self.end_headers()
                self.wfile.write(payload)

        sources = [BEARSSL / "src" / name for name in ("hash/sha2small.c", "codec/dec32be.c", "codec/enc32be.c")]
        flags = shlex.split(subprocess.check_output(["sdl2-config", "--cflags", "--libs"], text=True))
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / "arcade-test"
            subprocess.run([
                "cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-DHOST", "-DTATER_MEDIA_ONLY",
                "-Ixbox", "-Ixbox360", "-isystem", str(BEARSSL / "inc"),
                "-isystem", str(BEARSSL / "src"),
                "xbox360/tests/arcade.c", "xbox360/god.c", "xbox360/paused_cache.c",
                "xbox360/salvia.c", "xbox360/emulators.c",
                "xbox/catalog.c", "xbox/http.c",
                *map(str, sources), *flags, "-o", str(executable),
            ], cwd=ROOT, check=True)
            with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
                thread = Thread(target=server.serve_forever, daemon=True)
                thread.start()
                try:
                    subprocess.run([str(executable), f"127.0.0.1:{server.server_port}"],
                                   cwd=directory, check=True, timeout=30)
                finally:
                    server.shutdown()
                    thread.join()
            self.assertEqual(calls, [0, 0, BLOCK, 0, BLOCK, 0, BLOCK])


if __name__ == "__main__":
    unittest.main()
