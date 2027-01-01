#!/usr/bin/env python3
"""Exercise the Switch FTP server on a temporary host directory."""

from ftplib import FTP, error_perm
from io import BytesIO
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess


ROOT = Path(__file__).resolve().parents[1]
MAIN = r'''
#include "ftp.h"
#include <arpa/inet.h>
#include <stdio.h>
int main(void) {
    unsigned short port = 0;
    if (!ftp_start("127.0.0.1", htonl(0xffffff00u), "12345678", &port)) return 2;
    printf("%u\n", port);
    fflush(stdout);
    getchar();
    ftp_stop();
    return 0;
}
'''


def main():
    with TemporaryDirectory() as temp:
        directory = Path(temp)
        share = directory / "share"
        share.mkdir()
        sd = directory / "sd"
        sd.mkdir()
        (sd / "Example [01000000].nsp").write_bytes(b"package")
        (share / "pairing.txt").write_text("private")
        (share / "tater-tube-retro-switch.nro").write_bytes(b"active")
        (share / "tater-tube-retro-switch-backup.nro.bak").write_bytes(b"backup")
        source = directory / "main.c"
        source.write_text(MAIN)
        binary = directory / "ftp-smoke"
        subprocess.run([
            "cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-pthread",
            f'-DTATER_FTP_ROOT="{share}/"',
            f'-DTATER_FTP_SD_ROOT="{sd}/"', "-I", str(ROOT / "source"),
            str(ROOT / "source/ftp.c"), str(ROOT / "source/ftp_files.c"),
            str(source), "-o", str(binary),
        ], check=True)
        process = subprocess.Popen([str(binary)], stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, text=True)
        try:
            port = int(process.stdout.readline().strip())
            with FTP() as ftp:
                ftp.connect("127.0.0.1", port, timeout=5)
                ftp.login("tater", "12345678")
                assert ftp.nlst() == ["SD", "Retro"]
                ftp.cwd("SD")
                assert "Example [01000000].nsp" in ftp.nlst()
                ftp.cwd("/")
                ftp.cwd("Retro")
                assert "pairing.txt" not in ftp.nlst()
                name = "tater-tube-retro-switch-test.nro"
                ftp.storbinary(f"STOR {name}", BytesIO(b"first"))
                ftp.storbinary(f"STOR {name}", BytesIO(b"second"))
                output = BytesIO()
                ftp.retrbinary(f"RETR {name}", output.write)
                assert output.getvalue() == b"second"
                assert ftp.size(name) == 6
                for command in ("STOR tater-tube-retro-switch.nro",
                                "STOR tater-tube-retro-switch-backup.nro.bak",
                                "RETR pairing.txt"):
                    try:
                        ftp.sendcmd(command)
                    except error_perm:
                        pass
                    else:
                        raise AssertionError(f"FTP accepted {command}")
                ftp.delete(name)
                assert name not in ftp.nlst()
                ftp.cwd("../../")
                assert ftp.pwd() == "/"
        finally:
            process.stdin.write("\n")
            process.stdin.flush()
            process.wait(timeout=10)
            assert process.returncode == 0
    print("Switch FTP transfers and protected paths passed")


if __name__ == "__main__":
    main()
