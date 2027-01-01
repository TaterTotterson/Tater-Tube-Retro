# Tater Tube Retro for Nintendo Switch

This app runs on a homebrew-enabled original Switch, Switch Lite, or Switch
OLED. Download the Switch ZIP from the Retro release page. The
app uses [libnx](https://github.com/switchbrew/libnx) and SDL2, and pairs with
Tater Tube Server through the same **Players** page as the other devices.

## Get started

1. Extract the complete Switch ZIP to the root of your SD card. If you
   built only the NRO, copy it to
   `sdmc:/switch/tater-tube-retro/tater-tube-retro-switch.nro`. The first copy
   enables Retro's FTP server and in-app updater.
2. Launch Retro from the Switch homebrew menu. On Tater Tube Server, open
   **Players** and create a six-digit pairing code.
3. Choose **Connect to Tater Tube Server** in Retro. Enter the server's LAN
   address and port, such as `192.168.1.20:4229`, then the pairing code.

The ZIP includes optional HOME, boot-logo, and game-activity files. None of
these changes the system until you enable it. ROMs and BIOS files are supplied
by you.
GitHub updates refresh any of these three features that you have enabled;
features left Off remain Off. Fully restart after updating to load new system files.

## Watch, listen, and play

| Home section | What it offers |
| --- | --- |
| Tater's Picks | Watch and Play cards, artwork, and Tater's spoken briefing. It appears only when the paired server is linked to Tater Core. You can browse while Tater speaks. |
| The Tube | Movies, series, Continue Watching, Recently Added, Tube TV, and Stream. |
| Over The Air | HDHomeRun channels configured on the server. |
| Public Access | The server's video playlists. |
| Tape Deck | Albums and tracks with cover art, a cassette, and an audio meter. |
| Game Center | Switch games to install or launch, and classic ROMs to download and play. |
| PC Link | Opens a separately installed Moonlight NRO. |

Videos and music play inside Retro. The server prepares Switch-compatible
video, including Over The Air channels and Public Access; use a server build
with Switch playback support. The server shares the HDHomeRun tuner feed with
other viewers. A Tube TV channel that has not started recently may take about
30 seconds to open.

In **The Tube → Stream**, browse a category, Search, Discover, Trending, or
Watch Again. Select a result while the server prepares it, then select the
video file to play. Press **B** to cancel the wait. Stream needs a Newznab
provider configured on the server.

During video playback, **A** pauses or resumes, **Left/Right** seeks 15 seconds
in a movie or episode, **Up/Down** changes Tube TV or Over The Air channels,
and **B** returns to the list. Tape Deck controls are described [below](#tape-deck).

## Settings and offline use

Press **B on Home** to open Settings. The first rows are **Tater Tube Server**,
**Offline Library**, **Sync Offline**, and **File Browser**. The rest include
Homebrew Apps, FTP, Software Update, Features, Highlight Color, Menu Sounds,
Display, Controls, Game Activity, Boot Logo, and Boot to Retro. Selected artwork appears after
you pause scrolling. Hold Up or Down to scroll, Left/Right or L/R to move a
page, and ZL/ZR to jump four pages.

In **Sync Offline**, choose movies, episodes, Switch games, and ROMs with **A**.
Press **Y** to download or install the selection; Retro shows progress for each
item. **Offline Library** groups downloaded videos under The Tube and installed
games under Game Center. It hides empty systems, shows, and seasons, and works
without the server. Games installed through Sync Offline also say **Play** in
the normal Game Center. Synced video artwork is saved on the SD card so movie,
series, and season posters can appear offline.

Press **X** on the main Sync Offline screen to clear downloaded offline videos
and selections after confirmation. Installed games and saves stay. When an
install needs space, Retro can remove older games that it installed itself.
Offline watch progress and ROM play sessions are saved on the SD card and sent
after reconnecting. Turn on **Settings → Game Activity** to install the bundled
module that also saves native Switch game sessions for later reporting. Confirm
and fully restart the Switch. Turning it Off stops the module after a full
restart. [Game Activity details](activity/README.md) explain manual recovery.

**Homebrew Apps** lists NROs under `sdmc:/switch` and its subfolders. Select an
app to launch it; pairing is not needed. File Browser can also launch NROs
elsewhere on the SD card. Some apps may need to run from the regular homebrew
menu. **Menu Sounds** has six packs plus Off; Sunset Arcade is the default.
Switch display resolution is set in the console's system settings.

### Switch HOME and boot logo

**Boot to Retro** starts Off. Turn it On and fully restart to make Retro the
visible Switch HOME. HOME then switches between Retro and a suspended game.
To return to the normal Switch HOME, open **Settings → Boot to Retro**, turn
it **Off**, and **fully restart the Switch**. This cannot switch the HOME menu
instantly. To use Retro as HOME again, launch it from the regular homebrew menu,
turn Boot to Retro On, and restart. [HOME setup and recovery](HOME.md) has more
detail.

**Boot Logo** is separate. It changes the small logo before HOME loads, asks
for confirmation, and takes effect after a full restart. It does not control
which HOME menu starts. [Boot logo details](boot-logo/README.md) are here.

## PC Link

PC Link opens Moonlight when its NRO is installed at
`sdmc:/switch/Moonlight-Switch.nro` or
`sdmc:/switch/tater-tube-retro/pclink/moonlight.nro`. Moonlight is supplied
separately. With Boot to Retro On, the HOME backend launches Moonlight using an
installed Switch title as its full-memory donor. From the regular homebrew
menu, hold **R** while opening a Switch game before launching Retro and PC Link.

## Install Switch games

In the server's **Game Library**, map your Switch folder as **Switch**. Put NSPs
in `base`, `updates`, and `dlc` folders, then run **Save and scan**. These
folders can be directly under the Switch folder or inside an `nsp` folder:

```text
Switch/
  base/
  updates/
  dlc/
```

Or:

```text
Switch/
  nsp/
    base/
    updates/
    dlc/
```

Game-specific subfolders are fine. Keep the `[16-digit title ID][vVersion].nsp`
suffix on filenames. The folders identify base games, updates, and DLC; title
IDs match content to its game. A flat folder with all three kinds mixed
together does not provide that distinction.

Game Center shows one row per base game. Select it to install the base, newest
matching update, and matching DLC. The row then says **Play**. Press **X** if
an update or DLC is still missing. Already installed content is skipped. DLC
that requires an update absent from your library remains pending. The same
steps work for NSPs stored in TaterPaks: the server reconstructs them during
download. Retro verifies package contents and removes incomplete content if
you cancel or a transfer fails; packages completed earlier remain installed.
This uses the regular Game Library, not the separate Tater Foil catalog.

When SD space is low, Retro removes the least recently launched game that
**Retro installed**, then checks space again. This applies to both NSP games
and downloaded ROMs. Retro protects the game being installed and any Switch
game currently running. Save data and games installed outside Retro stay in
place. Removing an NSP game also removes its update and DLC. If there is still
not enough space, the install stops with a message. NSP installs made before
this storage record was added are not removed automatically.

The installer checks each package's title and parent application ID. Base
games, updates, DLC, and direct launch have been tested on a Switch.

## Tape Deck

Tape Deck streams tracks through the server's audio path and shows the cover,
cassette, meter, progress, and controls. Press **A** to pause, **Left/Right**
for the previous or next track, and **B** to stop.

## Classic ROMs

Game Center has a **Switch Games** section plus selectable sections for NES, SNES, Game Boy, Game Boy Color, Game Boy Advance,
Master System, Game Gear, and Atari 2600 libraries from the same paired server.
Select a ROM to download it to `sdmc:/switch/tater-tube-retro/roms/` and start
the matching RetroArch core. The row then says **Play**. Canceling with B
deletes the partial download. Existing TaterPaks use the server's regular game
file endpoint, so they are unpacked by the server as the ROM downloads.

RetroArch for Switch packages each core in its own NRO. The release ZIP
contains Retro and the selected cores. Extract it to the root of the SD card.
The cores go under
`sdmc:/retroarch/cores/` (the path used by RetroArch itself):

| Server system | RetroArch core NRO |
| --- | --- |
| NES | `fceumm_libretro_libnx.nro` |
| SNES | `bsnes_libretro_libnx.nro` |
| Game Boy and Game Boy Color | `mgba_libretro_libnx.nro` |
| Game Boy Advance | `mgba_libretro_libnx.nro` |
| Master System and Game Gear | `gearsystem_libretro_libnx.nro` |
| Atari 2600 | `stella_libretro_libnx.nro` |

The packager verifies pinned checksums for
[official Switch core downloads](https://buildbot.libretro.com/nightly/nintendo/switch/libnx/).
Release builds use a dated archive so the selected binaries stay reproducible.
Their source projects and licenses are recorded in `THIRD_PARTY_NOTICES`.
From the regular homebrew menu, ROM launching requires a loader that supports
`envSetNextLoad`. With Boot to Retro On, the HOME backend launches RetroArch
using an installed Switch title as its full-memory donor. If no Switch game is
installed, Retro asks you to install one before launching ROMs or homebrew apps.
After switching from a Switch game to a ROM, pressing HOME closes the ROM and
returns to Retro. A ROM launched without a running Switch game can be resumed
with HOME. The release ZIP includes the selected cores. ROMs and BIOS files are
supplied by the user.

## FTP and test builds

From Home, press **B**, then open **FTP File Transfer** and enable FTP. The menu shows
the Switch address and its eight-digit password. Connect to port **2121** with
username `tater`, that password, and passive FTP. The **SD** share is the
whole SD card; **Retro** is a shortcut to `sdmc:/switch/tater-tube-retro/`.
The server accepts clients on
the same local /24 network. FTP is unencrypted, so use it on a trusted local
network. The setting and password stay saved on the SD card. The active NRO,
its backup, and pairing settings are protected from direct FTP changes.

**Software Update** checks the latest GitHub release in the background and shows
an update notice beside the clock when a newer Switch build is available. Open
**Software Update → Check GitHub for updates** to refresh manually, then choose
**Install GitHub update** to download and verify both the Retro NRO and HOME
applet before installing. Retro keeps the previous build for restoration. If
GitHub is unavailable, Home continues working and you can try again later. A
new release may include extra RetroArch cores or optional support files in its
installer ZIP; those files are installed from the ZIP rather than replaced by
the in-app update.

For each new FTP test build:

1. Build the Switch NRO and run `python3 platforms/switch/tools/stage_test.py`.
2. Upload the NRO, JSON manifest, and native HOME NSO in `platforms/switch/test-update/` into the **Retro**
   FTP share. Wait for all three transfers to complete.
3. In Retro, press **B** on Home, then choose **Software Update → Install uploaded test build**.
   Retro shows a wait screen, checks the files against the JSON manifest, and saves the previous
   build. If Boot to Retro is On, it updates the NRO and HOME applet together.

**Restore previous build** reverses the last test install. If a test build
cannot start at all, its previous NRO remains on the SD card as
`tater-tube-retro-switch-backup.nro.bak` beside the NRO that was launched, for
recovery from a separate file manager.

**Controls:** A selects, B opens Settings from Home or goes back and cancels an install elsewhere, Up/Down moves one
row, Left/Right and L/R move a page, ZL/ZR jumps four pages, and Plus exits. Pairing is saved on the SD card under
`sdmc:/switch/tater-tube-retro/`.

## Build from source

Set `DEVKITPRO` and `DEVKITA64`, and put the devkitA64 and Switch portlibs
`bin` directories on `PATH`. Build the pinned libnx used by Retro before
building the app; the older libnx on some devkitPro installations can crash
when a worker thread exits:

```sh
platforms/switch/tools/build_libnx.sh
```

The Makefile uses that pinned build by default, and the release workflow builds
the same revision. Install devkitPro's
`switch-ffmpeg` package, or
build the pinned Switch FFmpeg port without root access:

```sh
platforms/switch/tools/build_ffmpeg.sh
```

The shared menu artwork build needs Python 3 with Pillow. If Pillow is installed
for a different Python interpreter, pass `UI_PYTHON=/path/to/python3` to make.

Then run (set `FFMPEG_PREFIX` to the path printed by the script if you used it):

```sh
make -C platforms/switch FFMPEG_PREFIX="$(pwd)/out/switch-ffmpeg/install"
```

The output is `platforms/switch/tater-tube-retro-switch.nro`. The portable
server client can be checked on a development machine with:

```sh
python3 platforms/switch/tests/smoke.py
```

## How game downloads work

Game Center uses the regular paired-player game catalog, the Switch install
bundle endpoint and `/api/v1/player/games/switch/files/:id` for byte ranges.
The server serves original NSP packages and reconstructs TaterPaks in place.
The client checks file versions, the NSP table and decrypted content metadata
before each install. It reads the Switch's installed-content records to show
Play and any missing update or DLC count.
ROMs use `/api/v1/player/games/files/:id` and are saved to the SD card before
the matching RetroArch core NRO is started.
