# Switch game activity module

This optional Atmosphère sysmodule reports the running Switch application to
the paired Tater Tube Server. It uses the same `pairing.txt` as Retro, so no
second pairing code is needed. It reports start, a heartbeat every 30 seconds,
and stop when the application process ends. The server records the title and
time played in game activity and Current Playing. On a server with the Switch
application ID resolver, matching base games use their Game Library artwork.
While Retro is open, the module sends the existing app-presence heartbeat so
the server shows Tater Tube Retro running instead of the homebrew donor title.
Install the current Switch Retro release before enabling this module so Retro
itself is excluded from game activity. In Retro, choose **Settings → Game
Activity → On**, confirm, then fully restart. Turning it Off and restarting
stops the module. This setting is Off on a fresh install.

The module does not replace HOME. Its title ID is `4200000000005452`.

The Switch release ZIP places the module at
`sdmc:/switch/tater-tube-retro/activity-support/exefs.nsp`. The Settings toggle
copies it to Atmosphère and enables it. For manual installation or recovery,
copy it to the path below using an SD card file manager or a computer. If
building from source, use devkitPro `switch-dev`:

```sh
make -C platforms/switch/activity
```

Copy the module to:

```text
sdmc:/atmosphere/contents/4200000000005452/exefs.nsp
```

Create an empty
`sdmc:/atmosphere/contents/4200000000005452/flags/boot2.flag` to start it
on the next full boot. To disable it, remove only `boot2.flag` and reboot. To
remove it completely, delete the `4200000000005452` folder. Keep SD card or
Hekate file access available for the first boot test.

The module writes event-only diagnostics to
`sdmc:/switch/tater-tube-retro/activity.log`. It does not log the player token.
Retro writes its current process ID to `activity-running.pid` while open so
the module does not count Retro itself as a Switch game.

The module tracks Switch application processes. RetroArch cores and
other NROs use Retro's ROM handoff to report the loaded game rather than
the application used to start homebrew. Completed native game reports are
queued on the SD card if the server is unavailable and replayed after it
reconnects. Time spent on HOME while a game is
suspended may still count until we validate focus detection on hardware.
