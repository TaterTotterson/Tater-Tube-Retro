# Tater Tube Retro for the original Xbox

This standalone Xbox app runs from the hard drive. Launch it from your usual
dashboard, or configure your BIOS to launch Retro as the dashboard at boot.

## Get started

1. Copy the complete **Tater-Tube-Retro-Xbox** folder to
   **E:\apps** or an applications folder on F: or G:. Keep your configuration,
   ROMs and saves when updating. Launch **default.xbe**.
2. Connect the Xbox to your local network using Ethernet. On the welcome
   screen, enter your Tater Tube Server IPv4 address and port. An example is
   **192.168.1.20:4229**. Use the D-pad to move, **A** to type, **X** to
   erase and **Start** to accept.
3. Open **Players** on your server and create a pairing code. Enter its six
   digits on the Xbox, press **Start**, then select **Pair now**.
4. **B** on the home screen opens Settings. Change the server, choose content
   for offline use, or set the highlight color and sound pack here. **Set up later** lets
   you open local Xbox games before pairing.
5. To play ROMs, [install your emulators](#install-emulators) in the folders
   included with Retro. Your games and any required BIOS files come from you.

The Xbox client connects to Tater Tube Server over HTTP on your LAN. It saves the paired player
token in **retro.cfg** in the app folder. Keep this file private. Forgetting
a server clears the local pairing. Remove the player on the server to revoke
its access. The build includes no address, pairing code or player token.

## What you can open

| Section | What you need |
| --- | --- |
| Tater's Picks | Appears when the server is linked to Tater and has Watch or Play picks. Game picks use the Xbox library and your installed emulators. Opening the list plays Tater's spoken briefing. |
| Over The Air | Open **Over The Air** after pairing. The server discovers your HDHomeRun or uses the address configured in **Over The Air** on the server dashboard. |
| Public Access | Browse the server’s YouTube playlists or select **Start TV Mode** to surf them as channels. |
| The Tube | Movies, TV shows, Continue Watching, Recently Added, Tube TV, and Stream. Stream uses the Newznab provider configured on your server. |
| Tape Deck | Select a track to open the Mixtape player with album art, a cassette, and a live frequency meter. |
| Game Center | Emulated games and Xbox downloads from Tater Tube Server, plus local Xbox titles. |
| PC Link | The [official Sunshine client](https://github.com/SunshineStream/Sunshine-client#original-xbox) is bundled with the release. Choose a PC and pair it in the client. |

Selecting a video opens the experimental Xbox player. Video and Tape Deck
music need a Tater Tube Server build with native Xbox streaming and FFmpeg.
Launching a server catalog ROM or Xbox title from Retro records it in the
server's household game history for future Tater Picks.
Stopping a local movie or episode also saves its viewing event for Watch picks.
Press **A** to pause or resume, **B** to stop, or **Up/Down** to change channels
or tracks. **Left/Right** seeks in movies, episodes, and music.

Choose **The Tube → Tube TV → Start TV Mode** to tune directly to live TV.
In **Public Access → Start TV Mode**, **Up/Down** changes channels and **Left** returns to the previous channel.
In **Tape Deck**, tap **Left/Right** to skip tracks or hold to seek. **X** opens the queue and **Y** shuffles. Press **Y** in the queue to cycle repeat modes.
The **Channel Guide** lists channels and their current programs. In **Stream**,
choose **Search**, **Watch Again**, or a category to find a title. Stream
playback requires a server build with native Xbox output for Stream files.

## Offline Library

In Settings, open **Sync Offline** to choose movies, episodes, and games with
**A**, then press **Y** to download or install them. Retro shows progress for
each item. **Offline Library** groups downloaded videos under The Tube and
installed games under Game Center. It only shows systems, shows, and seasons
with local content, and remains available when the server is offline.

Press **X** on the main Sync Offline screen to clear downloaded videos and
selections after confirmation. Installed games and saves stay. If a new game
needs space, Retro can remove older games it installed. Watch progress and
game time recorded offline are sent to the server after reconnecting.

## Software updates

Open **Settings → Software Update** to check the latest stable release on
[GitHub](https://github.com/TaterTotterson/Tater-Tube-Retro/releases/latest).
Retro also checks quietly in the background and shows **UPDATE** beside the
clock when a newer release is ready. Open Software Update to install it.
The Xbox needs internet access and the correct date and time. When an update
is available, select **Install update**. Retro verifies the download,
replaces the launcher, and restarts. Your pairing, settings, games, emulators,
and saves stay in place.

For the first install, copy both **default.xbe** and **retro-update.xbe** from
the release ZIP. The app stores the previous launcher as **retro-prev.xbe**.
Choose **Restore Previous Build** under **Software Update** to switch back.
If Retro cannot open, use your recovery dashboard to copy **retro-prev.xbe**
over the launcher while Retro is closed.

### Test builds over FTP

The Xbox build script creates a **test-update** folder next to the ZIP. Upload
both **retro-test.xbe** and **retro-test.json** from that folder to **/Retro**
over FTP. Wait for both uploads to finish, then choose **Settings → Software
Update → Install Test Build**. Retro checks that the files match, backs up the
current launcher, and restarts. You can test another build of the same version.

## Live game reporting

On a console with Xbox Debug Monitor (XBDM) enabled, open **Settings →
Live Game Reporting → Install and Enable**. Retro installs its bundled
extension at `E:\DEVKIT\dxt\tater-presence.dxt` and restarts the dashboard.
The paired Tater Tube Server needs to be able to reach the console's Debug
Monitor on the same LAN.

Retro sends the title you chose when it hands off a game. The extension
reports the running Xbox executable, which the server checks before showing
**Now Playing**. For emulated games, the card shows the ROM launched from
Retro. Returning to the dashboard clears the card. If the Xbox powers off
or loses its connection, the card expires after 90 seconds.

Choose **Disable Live Reporting** to remove the Tater extension and restart.
Retro updates an installed Tater extension when its bundled version changes.
Settings shows **Restart required** when an extension update needs to load.
Game Center records launch activity on consoles where XBDM is unavailable.
GitHub app updates include the extension in the XBE: if Live Game Reporting is
enabled, Retro refreshes it on the next launch. If it is Off, updates leave it
Off.

## HD display

Fresh setups start at **480 (Standard)**. For HD, choose **720p**, **1080i**
or **Automatic** under **Settings → Display**. Automatic prefers 720p
when both HD modes are enabled. Enable the HD modes your setup supports
in the Xbox video settings. Retro shows unavailable modes when the console
does not offer them.

Choosing a different mode restarts Retro into a 15-second preview.
Press **A** to keep the picture or **B** to revert. If the TV has no picture,
wait for the preview to revert. Hold **B** while Retro starts to reset a
saved HD mode to 480 when using a different TV.

The menus use a widescreen layout in HD. Emulators and Xbox games set their
display modes when launched.

## Games and controllers

Hold both triggers and press **Back + Black** or **Back + Start** to restart
the configured dashboard. On controllers with shoulder buttons, use **RB**
for Black.

From Home, press **X** for Game Center. In lists, use **Left/Right** to page
and hold **LT/RT** to page quickly. **X** refreshes. **Y** changes a server
game's favorite status. Favorites sort first when reloading. Counts appear
after opening a system.

### Install emulators

The release ZIP includes empty emulator folders beside Retro's **default.xbe**.
It does not include emulator programs, ROMs, or BIOS files.

1. Get a compatible original Xbox emulator and extract it on your computer.
2. Copy its **default.xbe** and all supporting files into the matching folder
   below. For NES, the finished path is
   **Tater-Tube-Retro-Xbox/nes/default.xbe**. Keep the emulator's other folders
   beside that file; avoid an extra nested folder.
3. Repeat for each system you want. If one emulator supports several systems,
   put a complete copy in each matching folder. Add your own BIOS files where
   that emulator requires them.
4. Scan your ROM library in Tater Tube Server, then open **Game Center** and
   press **X** to refresh. Retro shows systems with both games and an installed
   emulator. It downloads a selected ROM from your server when you play it.

| Folder | Compatible emulator |
| --- | --- |
| `snes` | SNES9XBox 1.51 or Snes9x 2005 |
| `nes` | MednafenX-NES |
| `gb`, `gbc`, `gba` | XBoyAdvance |
| `genesis`, `sms`, `gamegear`, `segacd` | NeoGensPlusGX |
| `pce` | MednafenX-PCE |
| `atari2600`, `lynx`, `ngp`, `wswan` | Z26X, MednafenX-Lynx, NeoPopX, WonderSwanX respectively |
| `psx25` | PCSXBox v25 for CHD and PBP |
| `psx` | Older PCSXBox for CUE/BIN |
| `n64` | Surreal64 CE |
| `fbl` | Final Burn Legends; keep its additional driver XBE files |

For Arcade and Neo Geo, **fbl/default.xbe** is required even if your Final Burn
Legends build also includes other driver XBE files. Retro chooses the matching
driver when needed.

### Notes for specific systems

* **Super Nintendo** uses SFC, SMC or ZIP. Put your emulator's **default.xbe**
  and its supporting files in **snes**. If you use the optional Snes9x 2005
  player, **Back + Start** saves and exits it. Other emulators set their own
  in-game menu and return controls.
* **PlayStation** uses PCSXBox v25 in **psx25** for single discs in CHD, PBP
  or CUE with its tracks. Older PCSXBox builds in **psx** can still launch
  CUE/BIN. For BIOS mode, put your own **scph1001.bin** in **psx25/bios**.
  HLE is available for games that work with it.
* **Sega CD** uses NeoGensPlusGX. Use ISO or CUE with supported tracks, and
  place your region’s BIOS in **segacd/bios** as **bios_CD_U.bin**,
  **bios_CD_E.bin** or **bios_CD_J.bin**.
* **Nintendo 64** starts the selected Z64, N64 or V64 ROM in Surreal64 CE.
  Tater sets the emulator’s ROM folder to its download cache and selects the
  included 64 Crew HD skin when the console has 720p enabled. Keep the
  emulator’s **Skins** folder when copying it to the Xbox.
  Performance and video settings depend on the game.
* **Arcade and Neo Geo** use Final Burn Legends. Use its compatible ZIP
  sets with their original driver names. Use a self-contained set and
  install any required BIOS set (e.g. neogeo.zip) in **fbl/roms**. Keep
  **Path.ini** pointed at both **D:\\tater-roms** for Tater’s download and
  **D:\\roms** for BIOS and parent sets you add separately.
* **Xbox Games** shows server games you can install and **HDD XBE**
  shortcuts found in **Games** on E:, F: and G:. Press **X** to refresh.
* Game Center shows systems that have games you can play with the installed
  emulators. Press **X** to pick up changes to your server library.
* Downloads stay in **roms**. The cache tracks up to 48 games. If its index is
  full, it removes its least recently played ROM. When the drive needs space,
  ROMs and Xbox installs on that drive share the same age order. Saves and manually installed files
  are kept separately. Tater keeps one downloaded disc (up to 1 GiB) and
  one arcade set in their own cache folders. Leave space for downloads.

A list holds up to 24,000 titles or 9 MiB of metadata. Oversized entries are
skipped with a notice. Keep the Xbox on a trusted network and use your own game files.

## Download & Play Xbox games

1. Scan your ROM library on Tater Tube Server and match the original Xbox
   folders to **Xbox**. Use compatible ISO, XISO or Stellar v2 CSO images.
   Xbox disc images inside TPAKs work too.
2. Pair Retro with the server, then open **Game Center → Xbox Games**.
3. Choose a title marked **Download & Play**. Retro shows install progress
   and launches the game when it finishes. Select the same title to resume
   an interrupted install. **Installed** games can launch from the hard drive.

In **Settings → Install Drive**, choose **Automatic**, **E:**, **F:** or **G:**.
Automatic picks a drive that can hold the game; a selected drive keeps new Xbox
installs on that partition. When space is short, Retro clears older paused
downloads first, then its least recently played games and ROMs **on the drive
receiving the download**. ROMs remain in Retro's own folder, so they can only
free space on the partition that holds Retro. Cleanup never jumps to another
partition to make room for one install. Game saves and
games you installed yourself live outside this cache. A game can take more
than 4 GB total as long as its individual files fit FATX.

## Browse files on the Xbox

Open **Settings → File Browser** to browse the available **E**, **F**, and **G**
drives or jump to Retro's own folder.

- Press **A** to open a folder or select a file. Press **Y** to open the
  selected item's actions.
- Select **Copy**, open the destination folder, and press **X** to paste a
  file or folder. Retro asks before replacing a file. Press **B** to cancel
  a copy in progress or **Start** to refresh the browser.
- Select **Delete** and confirm to permanently remove the item. Deleting a
  folder removes its contents.
- Open an **.xbe** file and select **Launch Xbox executable**.

## Transfer files while Retro is open

1. FTP starts when Retro gets its network address. Find the address in
   **Settings → FTP File Transfer**.
2. Connect using **passive FTP**, port **21**, username **tater**, and password
   **xbox**. Use a trusted local network because plain FTP is unencrypted.
3. Open **Retro** to jump to the running app’s folder. To install an emulator,
   copy its files into the matching empty folder there. Check that its
   **default.xbe** is directly inside that folder. Open **E**, **F**, or **G**
   to browse the corresponding Xbox drive.
   Press **X** in Game Center to refresh the system list.
4. Choose **Disable FTP** to turn it off and keep it off on future starts.
   Retro also stops FTP when it exits or starts another Xbox app or game.

## Build from this repository

Run **bash scripts/build-xbox.sh** with Docker and Python 3. The output
folder and ZIP under **out/xbox** are for a writable Xbox hard drive. The ISO
is useful for viewing the interface. A disc cannot save pairing or downloads.

Release builds compile Sunshine's official Original Xbox client from its
default branch. **PC Link** opens it from `pclink`. The installer ZIP also
includes its licenses, build revision, and source archive under `sources`.
Sunshine stores its own settings and paired PCs in `E:\UDATA\53554E53`.

For the same bundle locally, run
**XBOX_SUNSHINE=1 bash scripts/build-xbox.sh** with Docker running.

For a personal build with a separate SNES player, run
**XBOX_SNES=1 bash scripts/build-xbox.sh**. The script fetches a pinned
[Snes9x 2005 core](https://github.com/libretro/snes9x2005/tree/a79dfe9047e7fec58808aefe48ad2bf499c7af11).
See the core's copyright and non-commercial terms before distribution.

The following optional paths can also be set for the build.

* **STELLAR_ATTACH** points to the official
  [MakeMHz v1.1.0 helper](https://github.com/MakeMHz/stellar-attach/releases/tag/v1.1.0)
  beside its GPL v2 license named **stellar-attach-LICENSE-GPL-2.0.txt**.
  The build checks the binary hash. See [Stellar's dashboard guide](https://support.makemhz.com/project-stellar/user-guide/netiso/dashboard/legacy).
* **XBOX_PCLINK** points to an extracted original Xbox
  [Sunshine client](https://github.com/SunshineStream/Sunshine-client) package
  containing **default.xbe** and **assets**. Use a clean package.
* The client uses [jsmn](https://github.com/zserge/jsmn/tree/25647e692c7906b96ffd2b05ca54c097948e879c)
  under the MIT license included in **vendor/jsmn.h**.

For a local combined test build, set **XBOX_EMULATORS** to a directory
with a clean **default.xbe** and resources in each emulator folder. Use the
folder names in [Install emulators](#install-emulators). **XBOX_SNES=1** builds
the Snes9x 2005 player if a custom **snes/default.xbe** is unavailable.
Supply BIOS files separately on your Xbox.

For optional offline SNES staging, see **games.example.tsv** or run
**python3 scripts/export-xbox-library.py --help**.

## Credits

The Xbox app is built with [nxdk](https://github.com/XboxDev/nxdk) and uses
[nxdk-audio](https://github.com/Ryzee119/nxdk-audio), BearSSL, and Xvid.
Release ZIPs include [Sunshine's original Xbox client](https://github.com/SunshineStream/Sunshine-client)
for PC Link. The named emulator folders are for independently supplied
emulators; each emulator keeps its own authors and license. See **licenses**
inside the ZIP for the licenses of bundled components.
