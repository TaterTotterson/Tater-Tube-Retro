# Switch HOME integration

**Boot to Retro** is an optional setting in the Switch app. It starts Off. The
Switch release ZIP includes a pinned, modified [uLaunch 1.2.6](https://github.com/XorTroll/uLaunch/releases/tag/1.2.6)
backend. Turning the setting On copies that backend and Retro's native HOME
applet to the SD card. After a full restart, Retro opens as the visible HOME
menu. HOME switches between Retro and a suspended game. Launching a different
game closes the suspended one first. Retro shows a launch screen during that
handoff, and skips its startup logo when HOME returns from a game. The separate
game activity module continues to report play time.

When Boot to Retro is On, the backend also launches ROM cores, PC Link, and NROs
chosen in File Browser or Homebrew Apps. Apps launched from those lists close
when HOME returns to Retro. ROM cores launched without a running Switch game
can resume with HOME. A ROM launched after switching away from a Switch game
closes on HOME so Retro can reopen reliably. PC Link can resume. For full-memory
homebrew the backend uses an installed Switch title as the donor, as uLaunch
does. If no Switch game is installed, Retro asks the user to install one before
launching a ROM or homebrew app.

## Return to the normal Switch HOME

1. In Retro, open **Settings → Boot to Retro**.
2. Choose **Off** and confirm.
3. Fully restart the Switch. The normal HOME appears after that restart.

Retro replaces the running HOME applet, so a menu item cannot jump straight to
the stock HOME without restarting. To use Retro as HOME again, launch its NRO
from the regular homebrew menu, turn **Boot to Retro** On, and fully restart.
Boot Logo is a separate setting; changing HOME does not change your boot-logo
choice.

Turning Boot to Retro Off removes only Retro's HOME executable override.
Existing HOME themes under `atmosphere/contents/0100000000001000/romfs` are
preserved. Retro refuses to replace an unrelated HOME override or an existing
uLaunch installation.

The backend falls back to uLaunch's
menu if Retro exits three times rapidly or its native HOME applet is missing.

## Recovery from SD

If a HOME experiment prevents booting, access the SD card from a computer or
Hekate and remove only these files:

```text
atmosphere/contents/0100000000001000/exefs.nsp
switch/tater-tube-retro/home-enabled.flag
```

Keep the `0100000000001000` directory and its `romfs` folder. Restart the
Switch. Retro's other files and the activity module can remain installed.

The backend source patch, pinned upstream version, build notes, and license
are in [home](home/README.md).
