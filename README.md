<p align="center">
  <img src="assets/images/startup/sunset-arcade-tv.png" alt="Tater Tube Retro" width="380">
</p>

# Tater Tube Retro

Turn your Raspberry Pi, handheld, Steam Deck, Linux PC, original Xbox, Xbox
360, or Nintendo Switch into a retro TV and game console. Tune in to a channel built from your own
shows, play an album, or pick up a game where you left off.

**[Download the latest release](https://github.com/TaterTotterson/Tater-Tube-Retro/releases/latest)**
· [Pair your server](#connect-your-media)
· [Controls](#everyday-controls)
· [Games and saves](#games-and-storage)
· [What's new](CHANGELOG.md)

**Retro** runs on your device. [Tater Tube Server](https://github.com/TaterTotterson/tater-tube-server#quick-start)
runs on your computer or NAS and shares your movies, shows, music, games,
YouTube playlists, and live broadcasts from your HDHomeRun. **PC Link** works without the server.

> **Already using Tater?** [Read the 2.0 upgrade guide](#upgrading-to-20)
> before updating. Most players can update directly from Settings.

## Choose your device

For a first install, open the [release page](https://github.com/TaterTotterson/Tater-Tube-Retro/releases)
and look for **v2.2.0 or newer**. Pi and handheld images boot straight into
Retro. Steam Deck and Linux use an installer. Xbox consoles use a folder you
copy to their hard drive. Switch uses a ZIP you extract to the SD card.

| Your device | What to download | Setup |
| --- | --- | --- |
| Raspberry Pi 4 with a CRT TV | `crt-ntsc` or `crt-pal` to match your TV | [Pi 4 guide](INSTALL.md#composite-video) |
| Raspberry Pi 5 with HDMI | `pi5-hdmi-auto` | [Pi 5 guide](INSTALL.md#pi-5-hdmi-auto) |
| Anbernic or TrimUI | The image for your exact model | [Match your handheld](HANDHELDS.md) |
| Steam Deck | `Install-Tater-Tube.desktop` | [Steam Deck guide](docs/STEAM-DECK-INSTALL.md#steam-deck) |
| Linux PC (x86_64) | `install-steam-deck.sh` | [Linux guide](docs/STEAM-DECK-INSTALL.md#linux-pc) |
| Original Xbox with homebrew support | `...-xbox.zip` | [Original Xbox guide](platforms/xbox/README.md#get-started) |
| Xbox 360 with homebrew support | `...-xbox360.zip` | [Xbox 360 guide](platforms/xbox360/README.md#get-started) |
| Original Switch, Lite, or OLED with homebrew support | `...-switch.zip` | [Switch guide](platforms/switch/README.md#get-started) |

The console guides also cover emulator setup, software updates, and PC Link.
The [Switch guide](platforms/switch/README.md#get-started) covers its optional
Boot to Retro setting and how to return to the normal Switch HOME.

### Raspberry Pi and handhelds

1. Download the matching image. If you see `.part001` and `.part002`,
   [join the parts first](#if-the-image-is-split-into-parts).
2. **Back up your SD card.** Flashing erases it. Write the `.img.gz` or
   `.img.xz` file with Raspberry Pi Imager or balenaEtcher.
3. Insert the card and power on. On dual-slot handhelds, use **TF1/INT**.
   The handheld prepares the card and restarts once on its own.
4. Connect to your home network. Handhelds walk you through Wi-Fi on first
   launch. Then [pair your server](#connect-your-media).

The [muOS edition](HANDHELDS.md) supports **14 handhelds with built-in Wi-Fi**.

- **Anbernic** — RG Vita Pro, RG34XX H, RG34XX SP, RG35XX H, RG35XX PLUS,
  RG35XX PRO, RG35XX SP, RG40XX H, RG40XX V, RGCUBEXX, and RG SP.
- **TrimUI** — Brick, Brick Pro, and Smart Pro.

### If the image is split into parts

Put **every numbered part**, the matching `.parts.json` file, and
`join-images.py` from the same release in one folder. Open a terminal in
that folder and replace `your-image.parts.json` with your downloaded filename.

```sh
python3 join-images.py "your-image.parts.json"
```

Wait for **Verified image ready to flash**. **Only flash the joined image.**

### Steam Deck and desktop Linux

Keep at least **4 GB free** during installation. Use your normal Linux account.

- **Steam Deck** — Switch to Desktop Mode, open `Install-Tater-Tube.desktop`,
  and allow it to run. Return to Gaming Mode and open **Library → Non-Steam → Tater Tube**.
- **Linux PC** — From your download folder, run
  `bash install-steam-deck.sh --no-add-to-steam`. Open **Tater Tube** from your
  applications menu. Omit `--no-add-to-steam` if you want a Steam shortcut.

### Original Xbox and Xbox 360

- **Original Xbox** — Copy the extracted `Tater-Tube-Retro-Xbox` folder to
  `E:\apps`, or an apps folder on F: or G:, and launch `default.xbe`.
  [Install your own Xbox emulators](platforms/xbox/README.md#install-emulators)
  in the empty, named folders beside the launcher. The release includes the
  Sunshine PC Link client.
- **Xbox 360** — Copy the complete extracted `Tater-Tube-Retro-Xbox360` folder
  to `Hdd1:/Apps` and launch `default.xex` from a homebrew dashboard. The
  release includes Salvia for ROMs and MoonX360 for PC Link beside the app.

On either console, enter your server address and a pairing code on first
launch. Add your own games and any required BIOS files; Retro downloads ROMs
from your paired server when you select them in Game Center.
On Xbox 360, the Guide also offers Recent, My Games, My Apps, and a file
browser while a game is running.

## Connect your media

1. **On your computer or NAS**, [set up Tater Tube Server](https://github.com/TaterTotterson/tater-tube-server#quick-start).
   In **Media libraries**, enable **Share media with players**, add a folder,
   and select **Save & scan**. For [games](#games-and-storage) and
   [YouTube](#explore-the-home-screen), use their separate library settings.
2. **On the server**, open **Players → Pair player → Create code**.
3. **On Retro**, enter the server address and port, such as `192.168.1.5:8080`,
   and the six-digit code. Choose **Pair now**.

One pairing covers all your libraries. If you chose **Set up later**, press
**Back** on the home screen and open **Settings → Tater Tube Server**.

On Raspberry Pi, you can also open `http://YOUR-PI-IP:24024/setup` on a phone
or computer on the same network. Replace `YOUR-PI-IP` with the Pi's address.

## Explore the home screen

| Section | Try this |
| :---: | --- |
| <img src="assets/images/sections/tube.png" width="64" alt=""><br>**The Tube** | Browse movies and shows, or use **Stream** when your server has a Newznab provider. **Tube TV → Start TV Mode** follows your server's channel schedule. |
| <img src="assets/images/sections/tape.png" width="64" alt=""><br>**Tape Deck** | Play an album on the Mixtape screen. Tap left or right to skip, hold to seek, or press **X** for the queue. |
| <img src="assets/images/sections/games.png" width="64" alt=""><br>**[Game Center](#games-and-storage)** | Browse games by system or launch a port. Press **Menu** or **F** on a game to add or remove a favorite. |
| <img src="assets/images/sections/public.png" width="64" alt=""><br>**Public Access** | Pick a YouTube video or start **TV Mode** for shuffled channels. Keep the server online while watching. |
| <img src="assets/images/sections/air.png" width="64" alt=""><br>**[Over The Air](INSTALL.md#over-the-air-setup)** | Watch live broadcasts from an HDHomeRun tuner on your network. |
| <img src="assets/images/sections/pc.png" width="64" alt=""><br>**[PC Link](INSTALL.md#pc-link-setup)** | Stream games and apps from a PC running Sunshine. |

**Want to add YouTube playlists?** On the server, open **Library → YouTube**.
Choose **Playlist Shop → Public Access Starter** or paste a public or unlisted
playlist link into **My playlists**. Open **Public Access** on Retro to watch.

**Channel surfing** — Press **Up** or **Down** to change channels. In Tube TV,
try channel **100** for TaterText or **999** for the scrolling Tater Guide.

## Everyday controls

The bottom of each screen shows the shortcuts for your current selection.
On the home screen, highlight **The Tube** and press **X** to jump to TV shows.

| To do this | Use |
| --- | --- |
| Move through menus | D-pad or stick |
| Open an item | Confirm, usually **A**, or **Enter** |
| Go back or open Settings from home | Back, usually **B**, or **Esc** |
| Exit a game or cancel a game download | The button shown on screen; console emulator shortcuts vary |
| See your own button layout | **Settings → System → Quick Controls Guide** |

- Startup is silent. Go to **Settings → Menu Sounds → Sound Pack** and
  press left or right to preview the navigation sounds. New installs use
  **Sunset Arcade**. Turn **Menu Sounds** off for a quiet menu.
- **Show or hide features** in **Settings → Features** with left or right.
- **Test or remap a controller** in **Settings → Gamepad → Controller Setup**.
- **Change game controls** in Game Center. Highlight a system or game and
  press the button beside **Controls** (X on Xbox or keyboard).
  Confirm the new layout within 15 seconds or Retro restores the previous one.
- **On handhelds**, open **Settings → System → Device Settings** for Wi-Fi,
  Bluetooth, brightness, sound, and power. Tap Power to sleep or wake.
  [Power and sleep settings](HANDHELDS.md#power-and-sleep)
- **On handhelds with RGB lights**, use **Settings → Appearance** to match
  the theme color, adjust brightness, or pulse with music.
  [Theme Lighting and Music Pulse](HANDHELDS.md#theme-lighting)

## Games and storage

Bring your own game files (ROMs) and any required system files (BIOS).
If your games are on a NAS, give Tater Tube Server access to that folder.

1. On the server, open **Game library → ROM & BIOS folders**. Choose your
   folders and select **Save and scan**.
2. Check **Systems → Needs review only**. Assign any unmatched folders to the
   right system and save your changes.
3. Open **Game Center** on Retro. Each system shows its game count. To reload
   the list, use **Settings → Features → Game Center → Refresh games**.

**Downloads and offline play** — Cartridge Link shows when your library is
loading. Pick a game and the dial-up screen shows download speed and time
remaining. You can play offline once the game, emulator, and any required BIOS
are on your device.

**Sync Offline** — In Settings, open **Sync Offline** and choose movies,
individual episodes, or games with **A**. Press **Y** there to prepare videos on
the server and download or install your selections. Progress shows each item
and its transfer. **Offline Library** opens **The Tube** for downloaded movies
and episodes, and **Game Center** for games installed on the device. It only
shows systems, shows, and seasons with content stored locally. Games installed
from Game Center appear there; games installed through Sync Offline also show
as installed in Game Center. Both lists work without the server. On the main
Sync Offline screen, press **X** and confirm to remove downloaded offline
videos and clear your choices. Installed games and saves stay; the normal
oldest-played cleanup can remove games later if space is needed.

Watch progress and game time from Offline Library are saved on the device while
the server is unavailable. Retro sends that history after reconnecting, then
removes each local report only when the server accepts it. This applies to the
desktop, Pi, handheld, Xbox, Xbox 360, and Switch players. Native Switch and
Xbox 360 games need their optional game activity modules for background play
time; the original Xbox records the elapsed time when a game launched from
Retro returns to the dashboard.

**Game activity** — Devices that send live play updates, including the Xbox
360 for supported console games, show the active game and elapsed time on the
server dashboard. The original Xbox records a game launched from Retro as
recently played; it cannot report live play time after the game takes over.

**Storage on Pi, handhelds, Steam Deck, and Linux** — Open **Settings → System →
Game Storage** to see usage, change the limit, or clear downloads. Auto uses up
to half the drive, capped at **128 GB**. When space runs low, Retro removes the
least recently played downloads first. Your saves and the originals on the
server stay in place. On Xbox and Xbox 360, **Settings → Install Drive** lets
you choose where native games install. Cleanup stays on the drive receiving
the download; see the [Xbox](platforms/xbox/README.md#download--play-xbox-games)
and [Xbox 360](platforms/xbox360/README.md#install-drive) guides.

**Switching devices** — On devices with **Sync saves**, save in the game, exit
normally, and wait for **Syncing saves** to finish. Save states need identical
emulator builds. Paired players share game history and favorites through the
server.

**D-pad or stick?** PlayStation and classic digital systems let you move with
either by default. In **Game Center → Controls**, save a setting for a whole
system or just one game. Choose **Use System Setting** to remove a game's
exception. Choices stay on this device. Standalone ports use their own controls.

| If you want to… | Choose |
| --- | --- |
| Play a classic game with either control | **Both as D-pad** |
| Use true analog sticks in a compatible PlayStation game | **DualShock** |
| Let the emulator decide when to use analog movement | **Automatic** |
| Move in a stick-only game using the D-pad at full speed | **Both as Stick**. This takes over the D-pad's other actions. |
| Keep the D-pad and sticks independent | **Separate** |

**Controller backups** — Use **Settings → Features → Game Center → More options**
to back up or restore this player's controls. Restart Retro after restoring.

**Missing a system or game?** Available emulators and ports vary by device.
Keep disc tracks together and check the [system and BIOS guide](INSTALL.md#system-folders-and-firmware)
or [game ports guide](modules/retro/ports/README.md). For enhanced SNES games,
see [Super Famicom MSU-1 setup](https://github.com/TaterTotterson/tater-tube-server#super-famicom-msu-1).

## Tater's Picks

When recommendations are ready, **Tater's Picks** appears on the home screen.
Press **Left** or **Right** to switch between **Watch** for movies and shows
and **Play** for games your device can run. On Pi and handhelds, press **X** to
hear the suggestions or **Y** for *Not for me*. Xbox and Xbox 360 play Tater's
voice when Picks opens, if narration is available.

For personalized suggestions, link your server to [Tater](https://taterassistant.com)
and install **Tater Tube Core**. Core uses your viewing and game history to
prepare both lists. For a spoken welcome, set up speech in Tater and turn on
**Settings → Features → The Tube → More options → Picks welcome** in Retro.

**Optional pixel art for Picks** — Choose a **Generate** model in **Tater → Images**.
Use **Tater Tube Core → Settings → Art & voice → Pixel art for Tater’s Picks**
to turn these illustrations on or off. Movie, TV and game libraries always
show their regular artwork.

## Upgrading to 2.0

**Before you update**, add your libraries and YouTube playlists to Tater Tube
Server. Retro 2.0 replaces direct Plex, Emby, Jellyfin, RetroNAS, and local
folder connections with one server pairing. Existing pairings carry over.
Older local and RetroNAS game saves stay in their original folders and
do not transfer automatically to server games.

Open **Settings → System → Check For Updates**. Retro selects the right
update for your device and keeps your settings, saves, and downloads. Only
reflash an SD card if the release instructions call for it.
Retro also checks quietly after startup and shows **UPDATE** beside the clock
when a newer build is available.

**Already using the original Steam edition?** If the updater cannot find 2.0,
close the app and [run the Retro installer](docs/STEAM-DECK-INSTALL.md#upgrading-from-the-original-steam-edition)
under the same Linux account. You can keep your Steam shortcut.

## Need help?

- **Can't connect?** Open **Settings → System → Connection Checks** to test
  your network and server. Check that the address includes the server port.
- **Missing Steam shortcut or unresponsive buttons?** See the
  [Steam Deck guide](docs/STEAM-DECK-INSTALL.md#steam-deck).
- **Found a bug?** [Report it here](https://github.com/TaterTotterson/Tater-Tube-Retro/issues)
  with your device, Retro version, and what happened.

[Website](https://tatertube.tv) · [Release notes](CHANGELOG.md) ·
[Build from source](BUILDING.md) · [Local control API](INSTALL.md#local-control-api)

## Credits and license

Tater Tube started as a fork of
[anthonycaccese/240-MP](https://github.com/anthonycaccese/240-MP). The handheld
edition builds on [muOS](https://muos.dev) and its device support.

The original Xbox app is built with [nxdk](https://github.com/XboxDev/nxdk)
and bundles [Sunshine's Xbox client](https://github.com/SunshineStream/Sunshine-client)
for PC Link. The Xbox 360 app is built with [xSDK](https://github.com/xenosworks/xsdk)
and bundles [MoonX360](https://github.com/fransley2/MoonX360) for PC Link and
[Salvia](https://github.com/danibiker/Salvia) for ROMs. Original Xbox emulators are
supplied by the user. Bundled components keep their own licenses and notices
in the console release ZIPs.

The Switch app uses [libnx](https://github.com/switchbrew/libnx), selected
[RetroArch](https://www.retroarch.com/) cores, and an optional HOME backend
based on [uLaunch](https://github.com/XorTroll/uLaunch). Its optional logo is
built with [switch-logo-patcher](https://github.com/friedkeenan/switch-logo-patcher).
Switch package notices list the bundled components and their licenses.

Tater Tube is licensed under the [GNU General Public License v3.0](LICENSE).
The [Tater Trademark Policy](TRADEMARKS.md) covers the Tater name and logo.
