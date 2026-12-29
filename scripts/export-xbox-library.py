#!/usr/bin/env python3
"""Stage SNES games from Tater Tube Server for the original Xbox app."""

import argparse
from hashlib import sha256
from getpass import getpass
import json
from pathlib import Path, PurePosixPath
import re
import sys
from tempfile import NamedTemporaryFile
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, Request, build_opener


MIB = 1024 * 1024
MAX_GAMES = 2048
ROM_TYPES = {".sfc", ".smc", ".zip"}
FILE_ID = re.compile(r"[a-f0-9]{64}")
MANIFEST_HEADER = "# system\ttitle\tpath"


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


class Server:
    def __init__(self, address):
        url = urlsplit(address)
        if (url.scheme not in ("http", "https") or not url.hostname or url.username is not None
                or url.query or url.fragment):
            raise ValueError("Enter the full Tater Tube Server URL, including http:// or https://.")
        self.url = url.geturl().rstrip("/").removesuffix("/api")
        self.opener = build_opener(NoRedirect)
        self.token = None

    def request(self, path, payload=None):
        headers = {"User-Agent": "Tater-Tube-Retro-Xbox-Export"}
        if self.token:
            headers["Authorization"] = f"Bearer {self.token}"
        body = None
        if payload is not None:
            headers["Content-Type"] = "application/json"
            body = json.dumps(payload).encode("utf-8")
        return self.opener.open(Request(self.url + path, data=body, headers=headers), timeout=30)

    def data(self, path, limit, payload=None):
        with self.request(path, payload) as reply:
            body = reply.read(limit + 1)
        if len(body) > limit:
            raise ValueError("The server response is too large.")
        response = json.loads(body)
        if not isinstance(response, dict) or not response.get("success"):
            raise ValueError("The server returned an invalid response.")
        return response.get("data")

    def pair(self, pin):
        if not re.fullmatch(r"[0-9]{6}", pin):
            raise ValueError("Enter the six-digit pairing code from the server.")
        data = self.data("/api/tater/players/pair", 64 * 1024, {"pin": pin, "name": "Xbox Game Center Export"})
        token = data.get("token") if isinstance(data, dict) else None
        if not isinstance(token, str) or not FILE_ID.fullmatch(token):
            raise ValueError("The server did not return a player token.")
        self.token = token


def safe_title(title):
    clean = " ".join(title.split())
    clean = "".join(c for c in clean if c.isprintable())
    return clean.encode("utf-8")[:127].decode("utf-8", errors="ignore").strip() or "Untitled"


def write_manifest(target, rows):
    with NamedTemporaryFile(mode="w", encoding="utf-8", newline="\n",
                            dir=target.parent, delete=False) as temporary:
        path = Path(temporary.name)
        try:
            temporary.write(MANIFEST_HEADER + "\n")
            for system, title, entry in rows:
                temporary.write(f"{system}\t{title}\t{entry}\n")
            temporary.close()
            path.replace(target)
        finally:
            path.unlink(missing_ok=True)


def download_rom(server, rom, title, folder):
    file_id, version, size = rom["id"], rom["version"], rom["size"]
    stem = re.sub(r"[^A-Za-z0-9_-]+", "-", title).strip("-")[:16] or "game"
    stamp = sha256(f"{file_id}/{version}".encode()).hexdigest()[:20]
    filename = f"{stem}-{stamp}{PurePosixPath(rom['name']).suffix.lower()}"
    target = folder / filename
    if target.is_file() and not target.is_symlink() and target.stat().st_size == size:
        return filename

    with server.request(f"/api/v1/player/games/files/{file_id}") as reply:
        if reply.headers.get("X-Game-Version") != version:
            raise ValueError(f"{title} changed on the server. Scan and export again.")
        with NamedTemporaryFile(dir=folder, delete=False) as temporary:
            path = Path(temporary.name)
            try:
                remaining = size
                while remaining:
                    block = reply.read(min(remaining, 64 * 1024))
                    if not block:
                        raise ValueError(f"The download for {title} ended early.")
                    temporary.write(block)
                    remaining -= len(block)
                if reply.read(1):
                    raise ValueError(f"The download for {title} is larger than expected.")
                temporary.close()
                path.replace(target)
            finally:
                path.unlink(missing_ok=True)
    return filename


def snes_rows(server, folder, match, limit):
    data = server.data("/api/v1/player/games/catalog", 96 * MIB)
    games = data.get("games") if isinstance(data, dict) else None
    if not isinstance(games, list):
        raise ValueError("Enable and scan Game Library on Tater Tube Server first.")

    chosen = []
    for game in games:
        if not isinstance(game, dict) or game.get("system") != "snes":
            continue
        title, files = game.get("title"), game.get("files")
        if not isinstance(title, str) or match.casefold() not in title.casefold():
            continue
        if not isinstance(files, list) or len(files) != 1 or not isinstance(files[0], dict):
            continue
        rom = files[0]
        if not all(isinstance(rom.get(key), str) for key in ("id", "name", "version")):
            continue
        if (not FILE_ID.fullmatch(rom["id"]) or PurePosixPath(rom["name"]).suffix.lower() not in ROM_TYPES
                or type(rom.get("size")) is not int or not 0 < rom["size"] <= 32 * MIB):
            continue
        chosen.append((safe_title(title), rom))

    chosen.sort(key=lambda pair: pair[0].casefold())
    if not chosen:
        return []
    folder.mkdir(exist_ok=True)
    return [("snes", title, f"roms/{download_rom(server, rom, title, folder)}")
            for title, rom in chosen[:limit]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app_folder", type=Path)
    parser.add_argument("--server", required=True, help="Full URL of Tater Tube Server")
    parser.add_argument("--match", default="", help="Only export SNES games whose titles contain this text")
    parser.add_argument("--limit", type=int, default=25, help="Maximum number of games per system (default 25)")
    args = parser.parse_args()
    if not 1 <= args.limit <= MAX_GAMES:
        parser.error(f"--limit must be between 1 and {MAX_GAMES}.")
    if not (args.app_folder / "default.xbe").is_file():
        parser.error("Choose the built Xbox app folder containing default.xbe.")

    try:
        server = Server(args.server)
        server.pair(getpass("Tater Tube Server pairing code: ").strip())
        rows = snes_rows(server, args.app_folder / "roms", args.match, args.limit)
        write_manifest(args.app_folder / "games.tsv", rows)
    except (OSError, ValueError) as error:
        print(f"Could not export the game library. {error}", file=sys.stderr)
        return 1
    print(f"Exported {len(rows)} games to {args.app_folder / 'games.tsv'}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
