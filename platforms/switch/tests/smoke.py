#!/usr/bin/env python3
"""Exercise the portable Switch client against the paired-player API shape."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Thread
import base64
import json
import re
import struct
import subprocess


ROOT = Path(__file__).resolve().parents[1]
TOKEN = "a" * 64
NAME = b"0123456789abcdef0123456789abcdef.cnmt.nca\x00"
PACKAGE = (struct.pack("<4sIII", b"PFS0", 1, len(NAME), 0) +
           struct.pack("<QQII", 0, 64, 0, 0) + NAME +
           bytes(range(64))).ljust(4096, b"\x00")
VOICE = b"RIFF" + b"\x00" * (5 * 1024 * 1024)


class Handler(BaseHTTPRequestHandler):
    lineup_calls = 0

    def log_message(self, *_args):
        pass

    def send_json(self, value, chunked=False):
        data = json.dumps({"data": value}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        if chunked:
            self.send_header("Transfer-Encoding", "chunked")
        else:
            self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        if chunked:
            self.wfile.write(f"{len(data):X}\r\n".encode() + data + b"\r\n0\r\n\r\n")
        else:
            self.wfile.write(data)

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        if self.path == "/api/tater/players/pair":
            assert json.loads(body) == {"pin": "123456", "name": "Tater Tube Retro Switch"}
            self.send_json({"token": TOKEN})
        elif self.path == "/api/tater/retro/pick-art":
            request = json.loads(body)
            assert request["watch_ids"] == ["watch-1"]
            assert request["game_ids"] == ["game-1"]
            self.send_json({"enabled": True, "watch": base64.b64encode(b"watch-art").decode(),
                            "play": base64.b64encode(b"play-art").decode()})
        elif self.path == "/api/tater/tts/requests":
            request = json.loads(body)
            assert request["recommendation_id"] == "watch-1"
            assert request["game_id"] == "game-1"
            self.send_json({"id": "voice-1", "status": "pending"})
        elif self.path == "/api/tater/usenet/play":
            request = json.loads(body)
            assert request == {"title": "Stream Movie", "nzb_url": "https://indexer.example/get?id=7",
                               "timeout": 300}
            stream = {"streams": [{"title": "Stream Movie.mkv",
                "url": f"http://127.0.0.1:{self.server.server_port}/api/files/stream?path=movie.mkv&player_token={TOKEN}"}],
                "_tater_play_state_id": "nzb-7", "_tater_nzb_url": request["nzb_url"]}
            data = json.dumps(stream).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        else:
            self.send_error(404)

    def do_GET(self):
        assert self.headers["Authorization"] == "Bearer " + TOKEN
        if self.path.startswith("/api/tater/recommendations?"):
            self.send_json({"tater_link": True, "batch": {"id": "batch-1"},
                "items": [{"id": "watch-1", "title": "Test Film", "reason": "Watch tonight",
                           "launch": {"streamUrl": "http://127.0.0.1/api/tater/local/stream?path=film.mp4",
                                      "poster": "/api/test-art.png"}}],
                "game_picks": [{"id": "game-1", "reason": "Play tonight",
                                "game": {"id": "game-1", "system": "switch"}}]})
            return
        if self.path == "/api/tater/tts/requests/voice-1":
            self.send_json({"id": "voice-1", "status": "ready"})
            return
        if self.path == "/api/tater/tts/requests/voice-1/audio":
            data = VOICE
            self.send_response(200)
            self.send_header("Content-Type", "audio/wav")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        if self.path == "/api/tater/music/tracks?album_id=album-1":
            self.send_json({"tracks": [{"title": "Track One", "artist": "Artist",
                                      "album": "Album", "durationSeconds": 91,
                                      "streamUrl": "http://127.0.0.1/api/tater/local/stream?path=track.flac"}]})
            return
        if self.path == "/api/tater/music/albums?category_id=local%3Aswitch-music-test":
            self.send_json({"albums": [{"title": "Retro Test", "categoryId": "local:switch-music-test",
                                      "key": "music:c3dpdGNoLW11c2ljLXRlc3Q:0:UmV0cm8gVGVzdA",
                                      "path": "Retro Test", "type": "album"}]})
            return
        if self.path == "/api/tater/music/tracks?album_id=music%3Ac3dpdGNoLW11c2ljLXRlc3Q%3A0%3AUmV0cm8gVGVzdA":
            self.send_json({"tracks": [{"title": "Switch Video Test Audio", "artist": "UNKNOWN ARTIST",
                                      "album": "Retro Test", "categoryId": "local:switch-music-test",
                                      "sourceIndex": 0, "path": "Retro Test/Switch Video Test Audio.flac",
                                      "streamUrl":
                                      "http://127.0.0.1/api/tater/local/stream?path=track.flac"}]})
            return
        if self.path == "/api/v1/player/games/switch/bundles/file-1":
            self.send_json({"applicationId": 0x0100D870045B6000, "packages": [
                {"role": "base", "titleId": 0x0100D870045B6000,
                 "titleVersion": 0, "file": {"id": "file-1",
                 "name": "Sample [0100D870045B6000][v0].nsp", "size": 4096,
                 "version": "v1"}},
                {"role": "update", "titleId": 0x0100D870045B6800,
                 "titleVersion": 65536, "file": {"id": "file-2",
                 "name": "Sample [0100D870045B6800][v65536].nsp", "size": 8192,
                 "version": "v2"}}]})
            return
        if self.path == "/api/tater/tv/lineup?summary=1":
            type(self).lineup_calls += 1
            if type(self).lineup_calls == 1:
                self.send_error(503, "Guide refresh in progress")
            else:
                self.send_json({"channels": [{"title": "Test Channel",
                                               "number": "01",
                                               "logoUrl": "/api/test-art.png",
                                               "streamUrl": "http://127.0.0.1/test"}]})
            return
        if self.path == "/api/tater/ota/lineup":
            self.send_json({"channels": [{"number": "4.1", "title": "Local News",
                                           "streamUrl": "/api/tater/ota/stream?channel=4.1"}]})
            return
        if self.path == "/api/v1/player/public-access":
            self.send_json({"playlists": [{"id": "PL_sample_123", "title": "Community Videos"}]})
            return
        if self.path == "/api/v1/player/public-access/PL_sample_123/items":
            self.send_json({"items": [{"id": "aBCd_ef-gh1", "title": "Community Film", "duration": 75}]})
            return
        if self.path == "/api/test-art.png":
            data = b"art-bytes"
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        if self.path == "/api/v1/player/games/files/rom-1":
            data = bytes(range(64))
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("X-Game-Version", "rom-v1")
            self.end_headers()
            self.wfile.write(data)
            return
        if self.path == "/api/v1/player/games/switch/files/file-1":
            match = re.fullmatch(r"bytes=(\d+)-(\d+)", self.headers["Range"])
            assert match
            first, last = map(int, match.groups())
            assert 0 <= first <= last < len(PACKAGE)
            data = PACKAGE[first:last + 1]
            self.send_response(206)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Range", f"bytes {first}-{last}/4096")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("X-Game-Version", "v1")
            self.end_headers()
            self.wfile.write(data)
            return
        if self.path == "/api/tater/usenet/catalog?xbox_browse=1":
            self.send_json({"categories": [
                {"id": "tube-tv", "title": "Tube TV", "type": "tubeTv"},
                {"id": "local", "title": "Local media", "children": [
                    {"id": "local:movies", "title": "Movies", "type": "local"}]}]}, chunked=True)
        elif self.path == "/api/tater/usenet/catalog":
            self.send_json({"categories": [{"id": "stream", "title": "Stream", "children": [
                {"title": "Search", "type": "search"},
                {"id": "watch-again", "title": "Watch Again", "type": "watchAgain"},
                {"title": "Discover", "children": [
                    {"id": "movie:top", "title": "Popular Movies", "type": "discover"}]},
                {"title": "Trending", "children": [
                    {"id": "movie:today", "title": "Movies Today", "type": "trending",
                     "category": "movie", "time": "today"}]},
                {"id": "5070", "title": "Movies", "type": "newznab"}]}]})
        elif self.path == "/api/tater/usenet/items?category_id=5070&xbox_browse=1":
            self.send_json({"items": [{"title": "Stream Movie", "mediaType": "movie",
                "nzbUrl": "https://indexer.example/get?id=7"}]})
        elif self.path == "/api/tater/usenet/discover?catalog=movie%3Atop":
            self.send_json({"items": [{"title": "Discovery Movie", "type": "discovery",
                "searchQuery": "Discovery Movie"}]})
        elif self.path == "/api/tater/usenet/trending?category=movie&period=today":
            self.send_json({"items": [{"title": "Trending Movie", "mediaType": "movie",
                "nzbUrl": "https://indexer.example/get?id=8"}]})
        elif self.path == "/api/tater/usenet/items?category_id=local%3Amovies&xbox_browse=1":
            self.send_json({"items": [{"title": "Season 1", "type": "localFolder", "categoryId": "movies",
                                       "poster": "/api/test-art.png",
                                       "sourceIndex": 0, "path": "Season 1"}]})
        elif self.path == "/api/tater/usenet/items?category_id=local%3Amovies&source=0&path=Season%201&xbox_browse=1":
            self.send_json({"items": [{"title": "Episode 1", "categoryId": "movies",
                                       "sourceIndex": 0, "path": "Season 1/Episode 1.mp4",
                                       "streamUrl": "http://127.0.0.1/api/tater/local/stream?path=episode.mp4"}]})
        elif self.path == "/api/tater/usenet/items?category_id=local-discover%3Aseries&xbox_browse=1&full=1":
            self.send_json({"items": [{"title": "Example Show", "mediaType": "show",
                                       "categoryId": "local:tv", "sourceIndex": 1,
                                       "path": "Example Show"}]})
        elif self.path == "/api/tater/usenet/items?category_id=local%3Atv&source=1&path=Example%20Show&xbox_browse=1":
            self.send_json({"items": [{"title": "Season 1", "mediaType": "season",
                                       "categoryId": "local:tv", "sourceIndex": 1,
                                       "path": "Example Show/Season 1"}]})
        elif self.path == "/api/tater/usenet/items?category_id=local%3Atv&source=1&path=Example%20Show%2FSeason%201&xbox_browse=1":
            self.send_json({"items": [{"title": "Episode 1", "mediaType": "episode",
                                       "categoryId": "local:tv", "sourceIndex": 1,
                                       "path": "Example Show/Season 1/Episode 1.mp4",
                                       "streamUrl": "/api/tater/local/stream?path=episode.mp4"}]})
        elif self.path == "/api/v1/player/games/catalog?system=switch&xbox_browse=1&switch_base=1":
            self.send_json({"games": [{"id": "game-1", "title": "Sample Game",
                                       "system": "switch", "folder": "nsp/base",
                                       "switchInstall": {"applicationId": 0x0100D870045B6000,
                                       "packages": [
                                       {"role": "base", "titleId": 0x0100D870045B6000,
                                        "titleVersion": 0, "file": {"id": "file-1",
                                        "name": "Sample [0100D870045B6000][v0].nsp",
                                        "size": 4096, "version": "v1"}},
                                       {"role": "update", "titleId": 0x0100D870045B6800,
                                        "titleVersion": 65536, "file": {"id": "file-2",
                                        "name": "Sample [0100D870045B6800][v65536].nsp",
                                        "size": 8192, "version": "v2"}}]},
                                       "files": [{"id": "file-1",
                                       "name": "Sample.nsp", "size": 4096,
                                       "version": "v1"}, {"id": "file-2",
                                       "name": "Card.xci", "size": 4096,
                                       "version": "v1"}]},
                                      {"id": "game-2", "title": "Unsupported Card",
                                       "system": "switch", "files": [{"id": "file-3",
                                       "name": "Other.xci", "size": 4096,
                                       "version": "v1"}]}] +
                            [{"id": f"noise-{i}", "title": f"Unrelated {i}",
                              "system": "switch", "files": [{"id": f"other-{i}",
                              "name": "Other.xci", "size": 4096, "version": "v1"}]}
                             for i in range(1200)]})
        elif self.path == "/api/v1/player/games/catalog?system=nes&xbox_browse=1":
            self.send_json({"games": [{"id": "nes-1", "title": "ROM Test",
                "system": "nes", "files": [{"id": "rom-1", "name": "ROM Test.nes",
                "size": 64, "version": "rom-v1"}]},
                {"id": "nes-2", "title": "Unsupported File", "system": "nes",
                 "files": [{"id": "rom-2", "name": "bad.exe", "size": 8,
                            "version": "rom-v1"}]}]})
        else:
            self.send_error(404)


def main():
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with TemporaryDirectory() as directory:
            binary = Path(directory) / "client-smoke"
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            str(ROOT / "source/client.cpp"), str(ROOT / "tests/client_smoke.cpp"),
                            "-o", str(binary)], check=True)
            (Path(directory) / "sdmc:/switch/tater-tube-retro").mkdir(parents=True)
            subprocess.run([str(binary), str(server.server_port)], cwd=directory, check=True)
    finally:
        server.shutdown()
        thread.join()
        server.server_close()


if __name__ == "__main__":
    main()
