#!/usr/bin/env python3
"""Check 360 preferences and the local FTP server's transfer and path rules."""

from ftplib import FTP, error_perm
from io import BytesIO
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]


class SettingsTest(unittest.TestCase):
    def test_persistence_and_ftp(self):
        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            (work / "game:").mkdir()
            (work / "hdd:").mkdir()
            source = work / "host.c"
            source.write_text(r'''
                #include "ftp.h"
                #include "options.h"
                #include <arpa/inet.h>
                #include <stdio.h>
                int main(void) {
                    Options options;
                    options_load(&options, "game:/retro360-options.cfg");
                    if (options.sound != SOUND_OFF || options.color || options.ftp_enabled ||
                        options.guide_enabled) return 1;
                    if (!options_set_guide(true, "game:/retro360-options.cfg")) return 10;
                    options_load(&options, "game:/retro360-options.cfg");
                    if (!options.guide_enabled) return 11;
                    remove("game:/retro360-options.cfg.guide");
                    FILE *legacy = fopen("game:/retro360-options.cfg", "wb");
                    if (!legacy || fputs("TT360OPT1 2 4 0 0 1\n", legacy) < 0 || fclose(legacy)) return 5;
                    options_load(&options, "game:/retro360-options.cfg");
                    if (!options.guide_enabled || options.color != 2) return 6;
                    options.color = 2; options.sound = 4; options.ftp_enabled = true;
                    options.guide_enabled = false;
                    if (!options_set_guide(false, "game:/retro360-options.cfg")) return 9;
                    if (!options_save(&options, "game:/retro360-options.cfg")) return 2;
                    options_load(&options, "game:/retro360-options.cfg");
                    if (options.color != 2 || options.sound != 4 || !options.ftp_enabled ||
                        options.guide_enabled) return 3;
                    options.guide_enabled = true;
                    if (!options_set_guide(true, "game:/retro360-options.cfg")) return 7;
                    options_load(&options, "game:/retro360-options.cfg");
                    if (!options.guide_enabled) return 8;
                    if (options.install_drive ||
                        !options_set_install_drive(3, "game:/retro360-options.cfg")) return 12;
                    options_load(&options, "game:/retro360-options.cfg");
                    if (options.install_drive != 3) return 13;
                    if (!options_save(&options, "game:/retro360-options.cfg")) return 14;
                    options_load(&options, "game:/retro360-options.cfg");
                    if (options.install_drive != 3) return 15;
                    unsigned short port = 0;
                    if (!ftp_start("127.0.0.1", htonl(0xff000000u), &port)) return 4;
                    printf("%u\n", port); fflush(stdout);
                    getchar();
                    ftp_stop();
                    return 0;
                }
            ''')
            binary = work / "host"
            subprocess.run([
                "cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
                "-pthread", "-I", str(ROOT / "platforms/xbox360"), str(source),
                str(ROOT / "platforms/xbox360/ftp.c"),
                str(ROOT / "platforms/xbox360/ftp_files.c"),
                str(ROOT / "platforms/xbox360/options.c"), "-o", str(binary),
            ], check=True)
            process = subprocess.Popen([str(binary)], cwd=work, stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, text=True)
            try:
                port = int(process.stdout.readline())
                with FTP(timeout=5) as ftp:
                    ftp.connect("127.0.0.1", port)
                    with self.assertRaises(error_perm):
                        ftp.login("wrong", "wrong")
                with FTP(timeout=5) as ftp:
                    ftp.connect("127.0.0.1", port)
                    ftp.login("tater", "xbox")
                    self.assertIn("Retro", ftp.nlst())
                    ftp.cwd("Retro")
                    payload = b"test Xbox 360 FTP upload\0"
                    ftp.storbinary("STOR sample.bin", BytesIO(payload))
                    received = bytearray()
                    ftp.retrbinary("RETR sample.bin", received.extend)
                    self.assertEqual(bytes(received), payload)
                    ftp.rename("sample.bin", "renamed.bin")
                    self.assertEqual(ftp.size("renamed.bin"), len(payload))
                    with self.assertRaises(error_perm):
                        ftp.storbinary("STOR /outside.bin", BytesIO(payload))
                    ftp.delete("renamed.bin")
                    self.assertNotIn("renamed.bin", ftp.nlst())
                self.assertFalse((work / "outside.bin").exists())
            finally:
                process.stdin.write("\n")
                process.stdin.flush()
                self.assertEqual(process.wait(timeout=5), 0)
                process.stdin.close()
                process.stdout.close()


if __name__ == "__main__":
    unittest.main()
