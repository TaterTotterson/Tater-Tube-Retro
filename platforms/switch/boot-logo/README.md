# Optional Tater Tube Retro Switch boot logo

This small logo replaces the Nintendo Switch logo shown during boot. It is
separate from Retro's startup screen and **Boot to Retro** setting.

To install, extract the full Switch release ZIP to the root of your Switch SD
card, then select **Settings → Boot Logo → On** in Retro and restart. The ZIP
places support files inside Retro's app folder; the setting copies its patches
into Atmosphère. GitHub updates refresh the patches automatically while Boot
Logo is On.
Select **Boot Logo → Off** and restart to remove them. The patches activate only
for the Switch build IDs included in the ZIP. If the original logo still
appears, your firmware's build ID may not yet be supported by the
[upstream patcher](https://github.com/friedkeenan/switch-logo-patcher).

To restore the original logo, remove only
`atmosphere/exefs_patches/TaterTubeRetroBootLogo` from the SD card and restart.
Remove any other custom Switch-logo patch before installing this one so two
patches do not target the same image.

The Switch ZIP records the exact upstream patcher commit, supported build IDs, and
patch checksums in `switch/tater-tube-retro/boot-logo/patch-manifest.json`.
Each release build fetches the latest upstream code and generates patches from
the included 308×350 Retro logo. The setting starts Off.
