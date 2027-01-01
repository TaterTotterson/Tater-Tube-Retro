# Tater Tube Retro for Xbox 360

This Xbox 360 app pairs with Tater Tube Server for movies, shows, music, live
TV, and games. You can launch it from a homebrew dashboard such as Aurora or
set it as your dashboard in DashLaunch. The server needs native Xbox playback
and FFmpeg for video and audio.

## Get started

1. Download the Xbox 360 installer ZIP from the [Retro release page](https://github.com/TaterTotterson/Tater-Tube-Retro/releases/latest).
2. Extract the ZIP and copy the complete `Tater-Tube-Retro-Xbox360` folder to
   `Hdd1:/Apps/`. In Aurora's file browser, open
   `Hdd1:/Apps/Tater-Tube-Retro-Xbox360/default.xex`. Keep the plugin and
   other files beside the launcher.
3. Select **Pair Tater Tube Server** and enter the server's IPv4 address and
   port, such as `192.168.1.20:4229`. Open **Players** on the server and create
   a six-digit code. Enter it on the Xbox 360 and select **Pair this Xbox 360**.
4. Open **The Tube**, then **Movies and TV Shows**, choose a library, and
   select a title. Open **Game Center** for Xbox 360 games.
5. To play ROMs or use PC Link, keep the bundled `salvia` and `pclink` folders
   beside `default.xex`. Add your own ROMs and any required BIOS files.

Use the D-pad or left stick to move and **A** to select. On the keypad, **X**
erases and **Start** accepts the entry. In a list, **Left/Right** or **LB/RB**
jump a page. Hold **LT/RT** to keep paging quickly. **X** refreshes the library.
Artwork appears to the right after you pause on an item.
**B** returns to the previous screen or stops playback. From home, **B**
opens Settings and **X** opens Game Center.
Choose **Tater Tube Server** in Settings to change servers. The Back button
stops playback and cancels active transfers; **B** returns through menus.

The console connects directly to the server over HTTP on the local network.
The app saves the player token in `retro360.cfg` beside `default.xex`. Keep that
file private. Remove the player under **Players** on the server to revoke its
token.

## Sections

| Section | What you can open |
| --- | --- |
| Tater's Picks | Appears when the server is linked to Tater and has Watch or Play picks. Opening the list plays Tater's spoken briefing. |
| The Tube | Movies and TV shows, Continue Watching, Recently Added, Tube TV and the Channel Guide. Stream opens the Newznab catalog configured on your server. |
| Over The Air | Local channels from the HDHomeRun configured in Tater Tube Server. |
| Public Access | Server YouTube playlists and TV Mode. TV Mode plays through each playlist as a channel. |
| Tape Deck | Music libraries, albums and tracks, with album art, an animated cassette and a live frequency meter in the player. |
| Game Center | Xbox 360 Games on Demand and Xbox Live Arcade from the server and installed HDD or USB content, installed Indie Games, and server ROMs launched through Salvia. Matching local packages appear once and say Play. |
| PC Link | Opens the [MoonX360 companion](https://github.com/fransley2/MoonX360) in the release's `pclink` folder. Pair the PC in MoonX360. If it is missing, Retro explains where to copy it. A standalone copy at `Hdd1:\Apps\MoonX360\default.xex` also works. |

In the player, **A** pauses or resumes. **Up/Down** changes live channels.
**Left/Right** skips tracks in Tape Deck and seeks by 30 seconds in local
movies and episodes. **Settings → File Browser** lets you browse storage,
launch `.xex` apps, and copy or delete files. Select a file for its actions;
press **Y** on a folder for its actions. After copying an item, open the
destination folder and press **X** to paste it.

## Settings

The first Settings rows are Tater Tube Server, Offline Library, Sync Offline,
and File Browser. FTP, Software Update, Features, Highlight Color, Menu Sounds,
Display, Install Drive, and Controls follow.
Features controls which Home sections appear. Color, sounds, feature choices,
display mode, and FTP state are saved separately from the pairing token in
`retro360-options.cfg` beside `default.xex`. The Install Drive choice uses a
small `.drive` file beside it so older Retro builds can still read their settings.

### Offline Library

Open **Sync Offline** to choose movies, episodes, and games with **A**, then
press **Y** to download or install them. Retro shows progress for each item.
**Offline Library** groups downloaded videos under The Tube and installed GoD,
Arcade, Indie, and ROM games under Game Center. Empty systems, shows, and
seasons stay hidden. These lists work when the server is offline.

Press **X** on the main Sync Offline screen to clear downloaded videos and
selections after confirmation. Installed games and saves remain. When a new
game needs space, Retro can remove older games it installed under its normal
storage rules. Offline watch progress and supported game sessions are sent
to the server after reconnecting; the game activity plugin records native
360 play time while a game is running.

### Install Drive

Choose **Automatic**, **Internal hard drive**, or a mounted USB drive in
**Settings → Install Drive**. GoD and Arcade downloads use the selected drive.
If that drive needs room, Retro removes older paused downloads first, then
its least recently played installed games and ROMs on that same drive. It
does not delete from another drive to make one install fit. Salvia ROMs stay
beside Retro, so they can only free space on the drive that holds Retro.
Changing the setting does not move existing games; Game Center can still play
them from their original drives.

To boot Retro as the Xbox 360 dashboard with DashLaunch, set `[Paths]` →
`Default` in `Hdd:\launch.ini` to
`Hdd:\Apps\Tater-Tube-Retro-Xbox360\default.xex`. Keep an Aurora button
shortcut in the INI so you can still open it for maintenance.

The Guide works after a direct cold boot into Retro with the xSDK compositor
fix included in the build. Guide Home shows temperatures, the Retro version,
and a scrolling file browser that can launch XEX apps. Games & Apps has Recent,
My Games, and My Apps. Recent tracks games and ROMs launched through Retro;
My Games lists installed 360 content and Salvia ROMs. My Apps lists XEX apps
found under `App`, `Apps`, `Applications`, or `Homebrew` on the mounted HDD and
USB drives. Retro refreshes these indexes when it starts. See
[the Guide cold boot investigation](docs/guide-cold-boot.md) for the display
diagnosis.

Selected Guide menu rows use Retro's Highlight Color setting. The plugin reads
color changes from `retro360-options.cfg` while it runs, so reopening the Guide
after changing the setting does not require a reboot. Guide tabs keep their
system appearance.

FTP is off until enabled in **Settings → FTP File Transfer**. The address is
shown there after the console has an IP address. Connect in passive mode to
port **2121** with username `tater` and password `xbox`. The shares are
`Retro`, `Hdd1`, and mounted `Usb0`–`Usb2`; the server accepts clients on the
same local /24 network. FTP transfers are unencrypted, so use it on a trusted
local network. Aurora's separate FTP server can remain on port 21.

To update Retro, open **Settings → Software Update → Check GitHub for updates**.
Retro also checks quietly in the background and shows **UPDATE** beside the
clock when a newer release is ready. Open Software Update to install it.
If a newer version is available, select **Install version …**. Retro downloads
and checks the release, saves the previous build, then restarts. Keep
`retro-update.xex` beside `default.xex`; both are in the Xbox 360 install ZIP.
This updates Retro and its Guide/game activity plugin. Fully power-cycle the
console after updating if Tater Guide is On, so the new plugin loads. The
setting stays On or Off through updates. For a first install, copy the full
ZIP contents.

To test a new build without replacing the running app, upload
`default-test.xex` beside `default.xex`, then choose **Software Update →
Install uploaded test build**. The bundled `retro-update.xex` switches the
files and restarts Retro. **Restore previous build** reverses the last test
install.

**Tater Guide** is the last Settings option. Turn it On to load the bundled
`retro-presence4.xex` after pairing. New installs start Off; existing setups
that already used the Guide stay On after updating. Turning it Off takes
effect after a full power-cycle because the plugin stays loaded in memory
until then. The plugin reads the active Xbox 360
Title ID and reports play and thirty-second heartbeats to the paired
server's Now Playing view, including while a game is running. The server
saves play time for games matched to its catalog for future Tater Picks.
ROMs launched from Retro record a recent play. The plugin writes diagnostics
to `retro-presence.log` in Retro's HDD app folder. The paired server config
must be in that folder. It remains loaded until the console
reboots and is not added to `launch.ini`.
Stopping a local movie or episode saves a viewing event for Watch picks.
While Retro itself is open, it reports a paired app heartbeat every thirty
seconds so Server's Player status shows that Retro is running. This heartbeat
stops when Retro exits to a game; the game plugin reports gameplay separately.
When Retro opens again, its app heartbeat clears the previous game from Now
Playing. If Retro does not reopen, game presence expires on the server.

## PC Link

Release builds take the latest stable MoonX360 from its official GitHub
release. The installer bundles the companion in `pclink`, with its licenses
and notices. The matching source archive is in `sources` in the ZIP.
Keep any existing `pclink/moonlight` folder when updating to preserve MoonX360
settings and paired PCs.
If you updated Retro over the air, copy `pclink` from the release ZIP once;
the app update replaces the launcher but does not download companion apps.

## Install Xbox 360 games

Update Tater Tube Server to a build that includes Xbox 360 Download & Play.
Scan your Games on Demand library, open **Xbox 360 Games** in Retro, and
select a title. Retro starts the game once the install is complete. Select an
installed game to start it again, or reselect an interrupted download to
resume it. If the system returns a launch error, press **Back** to return to
Aurora, where the installed game is available.

Retro checks the internal hard drive and mounted USB drives. It resumes a
partial download on its original drive when there is room. For a new download,
it prefers the internal drive, then the USB drive with the most free space.
Installed GoD packages on either drive appear alongside server games. Retro
matches packages by title ID and package filename, so a game already on the
console shows **Play** without a second server row. **Xbox Live Arcade** lists
complete server `000D0000` packages and installed HDD or USB packages. Select a
server title to download and install its verified package into the same content
folder, or reselect an interrupted download to resume it. **Indie Games** scans
the XNA `00000002` content folder on the console. Arcade games use the console's
package launch path. Indie
games launch through the console's XNA Title Launcher using their package
filename and content device ID. The XNA Indie Player title update must be
installed under `584E07D2/000B0000`. The console's normal license checks
remain in effect.

Each Games on Demand download stays together on one drive under
`Content\0000000000000000\<TitleID>\00007000`. Press **X** to refresh the game
list after connecting or disconnecting a drive. If space runs low, Retro
clears older paused GoD and Arcade downloads on the selected drive first.
GoD installs can then remove completed Retro-installed GoD packages, oldest
played first. Arcade installs leave completed packages in place. Games you
installed yourself are left alone. Tater Tube Server can
serve package files directly or from TPAKs.

## Play ROMs through Salvia

The release ZIP includes [Salvia](https://github.com/danibiker/Salvia) in
`Tater-Tube-Retro-Xbox360/salvia`. Copy the complete Retro folder to
`Hdd1:/Apps/` and leave Salvia's `default.xex`, `cores`, `config`, and assets
inside `salvia`. Retro uses this bundled copy only; you do not need a
separate emulator download. If you previously installed Salvia in
`Hdd1:/Apps/Salvia`, copy any BIOS files you need into the bundled
`salvia/system` folder. The older standalone folder is left untouched.

1. Add your own BIOS or supporting files in `salvia/system` where Salvia
   requires them for a system. Scan your ROM folders on Tater Tube Server,
   then open **Game Center** in Retro and press **X** to refresh.
2. Select a ROM. Retro downloads it into the bundled `salvia/roms/`, checks the
   download, and launches it with the matching Salvia core. Once downloaded,
   that game shows **Play**. Disc games and arcade sets may need their BIOS,
   parent set, or track files as well.

If you have ROMs cached by an earlier Retro build in `Hdd1:/Apps/Salvia/roms`,
you can copy that `roms` folder into Retro's bundled `salvia` folder, including
its `.verified` files, or let Retro download selected games again.

You do not need to copy your full ROM library to the Xbox 360; Retro fetches
the game you select from your server.

## Credits

Retro for Xbox 360 is built with [xSDK](https://github.com/xenosworks/xsdk)
and uses [Xvid](https://www.xvid.com/) for video playback.
The release includes [MoonX360](https://github.com/fransley2/MoonX360) for PC
Link and [Salvia](https://github.com/danibiker/Salvia) for ROMs. It includes
licenses, notices, MoonX360's matching source archive, and a link to Salvia's
tagged source. Salvia's menu music is omitted.

## Build and test from source

Run `bash scripts/build-xbox360.sh` with Docker to build locally. The first
build compiles the xSDK PowerPC toolchain; Docker keeps it for later builds.

To include both companions as the release does, run
`XBOX360_MOONX360=1 XBOX360_SALVIA=1 bash scripts/build-xbox360.sh`. The builder writes
`out/xbox360/Tater-Tube-Retro-Xbox360.zip`.

Run `python3 platforms/xbox360/tests/smoke.py` on a host with a C compiler,
SDL2 development headers, and FFmpeg. It checks pairing, saved settings,
module catalogs, stream negotiation, and parsing 480p Xvid and PCM streams,
including a truncated stream.

Run `python3 platforms/xbox360/tests/god_smoke.py` to check GoD block
verification, resume, and cache eviction against a temporary workspace. Set
`BEARSSL_ROOT` to the BearSSL source checkout if it is outside the original
Xbox build cache at `.cache/xbox/bearssl`.

For a hardware check, confirm dashboard launch, pairing after a restart, and
picture and audio on a title played from The Tube.
