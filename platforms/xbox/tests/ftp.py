"""Exercise the same FTP service with a desktop client and a temporary drive."""

from ftplib import FTP, error_perm
from io import BytesIO
from pathlib import Path
import subprocess
import sys


def refused(command):
    try:
        command()
    except error_perm as error:
        assert str(error).startswith(("530 ", "550 ")), error
    else:
        raise AssertionError("FTP accepted an unauthorized operation")


Path("E").mkdir()
install = Path("F/Apps/Renamed Retro")
install.mkdir(parents=True)
install.joinpath("default.xbe").write_bytes(b"test executable")
Path("outside.txt").write_bytes(b"outside the Xbox drive")
Path("E/shortcut").symlink_to("../outside.txt")
server = subprocess.Popen(
    [sys.argv[1], "--ftp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True
)
try:
    port = int(server.stdout.readline())
    with FTP(timeout=5) as rejected:
        rejected.connect("127.0.0.1", port)
        refused(lambda: rejected.cwd("/E"))
        refused(lambda: rejected.login("tater", "00000000"))
    with FTP(timeout=5) as client, FTP(timeout=5) as browse:
        client.connect("127.0.0.1", port)
        client.login("tater", "xbox")
        assert client.nlst() == ["E", "F", "Retro"]
        assert dict(client.mlsd())["Retro"]["type"] == "dir"
        client.cwd("/retro")
        assert client.pwd() == "/Retro"
        assert client.nlst() == ["default.xbe"]
        assert client.mkd("nes") == "/Retro/nes"
        client.cwd("nes")
        assert client.storbinary("STOR default.xbe", BytesIO(b"test emulator")).startswith("226 ")
        assert (install / "nes/default.xbe").read_bytes() == b"test emulator"
        client.cwd("..")
        assert client.pwd() == "/Retro"
        client.cwd("..")
        assert client.pwd() == "/"
        refused(lambda: client.sendcmd("RNFR /Retro"))
        refused(lambda: client.rmd("/Retro"))
        assert client.sendcmd("EPSV").startswith("229 ")
        assert client.mkd("/E/Test Files") == "/E/Test Files"
        client.cwd("/e/Test Files")
        assert client.pwd() == "/E/Test Files"
        refused(lambda: client.cwd("../../../../C"))
        refused(lambda: client.retrbinary("RETR /E/shortcut", BytesIO().write))
        refused(lambda: client.storbinary("STOR /E/.tater-ftp-00000000.tmp", BytesIO(b"reserved")))

        payload = bytes(range(256)) * 1000
        assert client.storbinary("STOR example.xbe", BytesIO(payload)).startswith("226 ")
        assert client.size("example.xbe") == len(payload)
        output = BytesIO()
        assert client.retrbinary("RETR example.xbe", output.write).startswith("226 ")
        assert output.getvalue() == payload
        assert client.storbinary("STOR example.xbe", BytesIO(b"replacement")).startswith("226 ")
        output = BytesIO()
        assert client.retrbinary("RETR example.xbe", output.write).startswith("226 ")
        assert output.getvalue() == b"replacement"
        client.rename("example.xbe", "renamed.xbe")
        assert dict(client.mlsd())["renamed.xbe"]["size"] == "11"
        client.delete("renamed.xbe")
        client.cwd("..")
        client.rmd("Test Files")
        refused(lambda: client.rmd("/E"))
        assert Path("outside.txt").read_bytes() == b"outside the Xbox drive"

        client.storbinary("STOR resumable.bin", BytesIO(b"original"))
        with client.transfercmd("STOR resumable.bin") as transfer:
            transfer.sendall(b"incomplete upload")
            browse.connect("127.0.0.1", port)
            browse.login("tater", "xbox")
            browse.cwd("/E")
            assert browse.nlst() == ["resumable.bin"]
            server.communicate("stop\n", timeout=5)
        assert Path("E/resumable.bin").read_bytes() == b"original"
        assert not list(Path("E").glob(".tater-ftp-*"))
    assert server.returncode == 0
finally:
    if server.poll() is None:
        server.kill()
        server.communicate()

print("Xbox FTP login, passive listing, upload, download, rename and interrupted transfer passed")
