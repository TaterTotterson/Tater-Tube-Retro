#!/usr/bin/env python3
"""Exercise the Xbox 360 client with a local server and a synthetic FFmpeg stream."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import shlex
import subprocess
import tempfile
from threading import Thread
import unittest


ROOT = Path(__file__).resolve().parents[2]
TOKEN = "8" * 64
COVER = "b" * 64
PUBLIC = "/api/v1/player/public-access"
NY = "/api/tater/usenet"


class ClientSmoke(unittest.TestCase):
    def test_pair_browse_and_read_stream(self):
        avi = subprocess.check_output([
            "ffmpeg", "-hide_banner", "-loglevel", "error",
            "-f", "lavfi", "-i", "testsrc2=size=720x480:rate=24",
            "-f", "lavfi", "-i", "anullsrc=r=48000:cl=stereo",
            "-t", "1", "-c:v", "mpeg4", "-threads:v", "1", "-vtag", "XVID",
            "-bf", "0", "-pix_fmt", "yuv420p",
            "-c:a", "pcm_s16le", "-f", "avi", "pipe:1",
        ])
        requests = []
        module_catalogs = {
            "/api/tater/recommendations?profile_id=household&retro=1&xbox_systems=xbox360": {
                "tater_link": True,
                "recommendations": [],
                "game_picks": [
                    {"id": COVER, "reason": "A library pick",
                     "kind": "retail",
                     "install": {"titleId": "58410001", "header": "00000000000000000000000000000000", "sizes": [64, 64]},
                     "game": {"id": COVER, "title": "Game Pick", "system": "xbox360"}},
                    {"id": TOKEN, "game": {"id": TOKEN, "title": "Other System", "system": "xbox"}},
                ],
            },
            "/api/test/unlinked-picks": {
                "tater_link": False,
                "items": [{"id": COVER, "title": "Stale Pick", "streamUrl": "/api/test/movie"}],
            },
            "/api/test/short-pick-id": {
                "items": [{"id": "abcdef0123456789abcdef01", "title": "Watch Pick",
                           "launch": {"type": "localFile", "streamUrl": "/api/test/movie"}}],
            },
            "/api/test/legacy-picks": {
                "items": [{"title": "Video Pick", "reason": "Tonight's movie",
                           "launch": {"type": "localFile", "streamUrl": "/api/test/movie"}}],
                "game_picks": [
                    {"id": TOKEN, "reason": "A legacy pick",
                     "game": {"id": TOKEN, "title": "Legacy Pick", "system": "xbox360"}},
                    {"id": COVER, "reason": "An older Arcade pick",
                     "game": {"id": COVER, "title": "Legacy Arcade Pick", "system": "xbox360"}},
                ],
            },
            "/api/test/legacy-empty-picks": {"items": []},
            f"{NY}/items?category_id=local-discover%3Arecent&xbox_browse=1": {
                "items": [{"title": "Recent Film", "streamUrl": "/api/test/movie"}],
            },
            "/api/tater/ota/lineup": {"channels": [{"number": "4.1", "title": "Local 4"}]},
            "/api/tater/tv/lineup?summary=1": {"channels": [{
                "number": "2", "title": "Tube Two", "logoUrl": "/api/test/logo",
                "now": {"title": "Afternoon Feature"},
            }]},
            PUBLIC: {"playlists": [{"id": "PL_sample", "title": "Public Playlist"}]},
            f"{PUBLIC}/PL_sample/items": {"items": [
                {"id": "aBCd_ef-gh1", "title": "First Clip", "duration": "30"},
            ]},
            "/api/tater/music/libraries": {"libraries": [{"title": "Music", "categoryId": "local:music"}]},
            "/api/v1/player/games/catalog?xbox_browse=1&system=snes": {"games": [{
                "id": TOKEN, "title": "ROM Sample", "system": "snes", "genre": "Adventure",
                "files": [{"id": COVER, "name": "Sample.sfc", "version": "v1", "size": "4"}],
            }]},
            "/api/tater/music/albums?category_id=music": {"albums": [{"title": "Album", "key": "album:1"}]},
            "/api/tater/music/tracks?album_id=album%3A1": {"tracks": [{
                "title": "Track", "artist": "Artist", "album": "Album",
                "durationSeconds": 42, "streamUrl": "/api/test/music?source=1",
            }]},
            f"{NY}/catalog": {"categories": [{
                "id": "stream", "children": [{"id": "search", "title": "Search", "type": "search"},
                    {"id": "genres", "title": "Genres", "children": [
                        {"id": "movie:drama", "title": "Drama", "type": "discover"},
                    ]}],
            }]},
            f"{NY}/search?q=Example": {"items": [
                {"title": "Example", "nzbUrl": "https://example.test/item.nzb"},
            ]},
        }

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_args):
                pass

            def send_json(self, status, data, envelope=True):
                payload = json.dumps({"data": data} if envelope else data).encode()
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)

            def do_POST(self):
                payload = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                if self.path == "/api/test/created" and self.headers.get("Authorization") == f"Bearer {TOKEN}":
                    self.send_json(201, {"id": "created"})
                    return
                if self.path == "/api/tater/retro/pick-art" and self.headers.get("Authorization") == f"Bearer {TOKEN}":
                    assert payload["watch_ids"] == [COVER]
                    assert payload["game_ids"] == [TOKEN]
                    self.send_json(200, {"enabled": True, "watch": "iVBORw0KGgoAAAAA",
                                         "play": "iVBORw0KGgoAAAAA"})
                    return
                if self.path == f"{NY}/play" and self.headers.get("Authorization") == f"Bearer {TOKEN}":
                    requests.append(payload)
                    self.send_json(200, {"streams": [{"title": "Episode", "url": "/api/files/stream?id=x"}]},
                                   envelope=False)
                    return
                if self.path != "/api/tater/players/pair":
                    self.send_error(404)
                    return
                requests.append(payload)
                if payload["pin"] != "123456":
                    self.send_json(401, {})
                else:
                    self.send_json(200, {"token": TOKEN})

            def do_GET(self):
                if self.headers.get("Authorization") != f"Bearer {TOKEN}":
                    self.send_error(401)
                    return
                requests.append(self.path)
                if self.path in module_catalogs:
                    self.send_json(200, module_catalogs[self.path])
                elif self.path == "/api/v1/player/home":
                    self.send_json(200, {"padding": "x" * 200000,
                                         "capabilities": {"taterLink": True}})
                elif self.path == "/api/tater/usenet/catalog?xbox_browse=1":
                    self.send_json(200, {"categories": [{"id": "local:movies", "title": "Movies"}]})
                elif self.path == "/api/tater/usenet/items?category_id=local%3Amovies&xbox_browse=1":
                    self.send_json(200, {"items": [{"title": "Test & Picture", "streamUrl": "/api/test/movie"}]})
                elif self.path == "/api/v1/player/games/xbox360/catalog":
                    self.send_json(200, {"games": [
                        {"id": TOKEN, "title": "With cover", "art": COVER + "-version",
                         "install": {"titleId": "11223344", "header": "ABCDEF01", "sizes": [45056, 128]}},
                        {"id": COVER, "title": "Without cover", "art": "/api/invalid"},
                    ]})
                elif self.path == "/api/v1/player/games/xbox360/arcade/catalog":
                    self.send_json(200, {"games": [
                        {"id": COVER, "title": "Arcade Sample", "kind": "arcade",
                         "install": {"titleId": "584109D8", "header": "A" * 42, "sizes": [65536]}},
                    ]})
                elif self.path == "/api/v1/player/games/files/" + COVER:
                    self.send_response(200)
                    self.send_header("Content-Type", "application/octet-stream")
                    self.end_headers()
                    self.wfile.write(b"sample cover")
                elif self.path == "/api/test/music?source=1&retro_output=xbox-pcm-v1":
                    self.send_response(200)
                    self.send_header("X-Tater-Output", "xbox-pcm-v1")
                    self.end_headers()
                    self.wfile.write(b"\0" * 16)
                elif self.path in (
                    "/api/test/movie", "/api/test/truncated",
                    "/api/tater/tv/channel/2/stream?retro_output=xbox-avi-v1&retro_quality=dvd"
                    "&retro_display=wide&retro_codec=mpeg4&retro_start=0",
                ):
                    data = avi[:len(avi) // 2] if self.path.endswith("truncated") else avi
                    self.send_response(200)
                    self.send_header("Transfer-Encoding", "chunked")
                    self.send_header("X-Tater-Output", "xbox-xvid-16x9-v1")
                    self.end_headers()
                    for pos in range(0, len(data), 997):
                        chunk = data[pos:pos + 997]
                        self.wfile.write(f"{len(chunk):x}\r\n".encode() + chunk + b"\r\n")
                    self.wfile.write(b"0\r\n\r\n")
                else:
                    self.send_error(404)

        flags = shlex.split(subprocess.check_output(["sdl2-config", "--cflags", "--libs"], text=True))
        with tempfile.TemporaryDirectory() as directory:
            test = Path(directory) / "check"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-DHOST", "-DTATER_MEDIA_ONLY",
                "-DTATER_XBOX360_ROM",
                "-Ixbox", "-Ixbox360", "xbox360/tests/client.c", "xbox360/client.c", "xbox360/avi.c",
                "xbox/catalog.c", "xbox360/emulators.c", "xbox/http.c", *flags, "-o", str(test),
            ], cwd=ROOT, check=True)
            with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
                thread = Thread(target=server.serve_forever, daemon=True)
                thread.start()
                try:
                    subprocess.run([
                        str(test), f"127.0.0.1:{server.server_port}", str(Path(directory) / "retro360.cfg"),
                    ], check=True, timeout=30)
                finally:
                    server.shutdown()
                    thread.join()
        self.assertEqual(requests[0], {"pin": "123456", "name": "Tater Tube Retro Xbox 360"})
        self.assertEqual(requests.count("/api/tater/usenet/catalog?xbox_browse=1"), 1)
        self.assertIn("/api/v1/player/games/files/" + COVER, requests)
        self.assertIn({"title": "Example", "nzb_url": "https://example.test/item.nzb", "timeout": 300}, requests)


if __name__ == "__main__":
    unittest.main()
