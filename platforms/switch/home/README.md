# Retro Switch HOME backend source

This directory contains the modified uSystem executable used by the optional
**Boot to Retro** setting. It is based on [uLaunch 1.2.6](https://github.com/XorTroll/uLaunch/tree/1.2.6),
licensed under GPL-2.0. The full source is that tag plus
[`uLaunch-1.2.6.patch`](uLaunch-1.2.6.patch). The patch launches Retro's native
NSO as the visible HOME applet, returns to it when HOME is pressed, and hands
native games and homebrew NROs to uSystem. It closes a suspended title before
starting another. NROs launched from Retro's File Browser or Homebrew Apps are
closed on HOME before Retro reopens. ROM cores launched after a running Switch
game close on HOME; ROM cores launched without one and PC Link can resume. It
also tracks the title temporarily lent to a homebrew app, so
selecting that installed Switch game starts the game rather than resuming the
homebrew app. It waits for the old title's exit event before starting the next
title under the same ID. The original uMenu remains available as a fallback.

The prebuilt `uSystem.nsp` has SHA-256
`050ac3f282a2852c1016fc43506946156a57165916d4f69246e3a28ffaab8af7`.
`build_support.py` verifies both this executable and the pinned upstream
uLaunch release ZIP before assembling `out/switch-home-support`. It converts
Retro's built ELF to a native HOME NSO and records its checksum. The Switch
preview packager puts those support files inside Retro's app folder, leaving
the HOME override disabled until the user selects the toggle.

To rebuild the backend, clone the upstream tag with submodules, apply the patch,
and build `projects/uSystem`. The tested local toolchain used devkitA64, libnx
commit `b156b477`, `switch-libjpeg-turbo` 2.1.2-2, and Python `requests` for
uLaunch's result-code generator. The upstream build commands and dependency
notes are in [uLaunch's README](https://github.com/XorTroll/uLaunch/blob/1.2.6/README.md#building).

Distributing a changed backend requires the corresponding source and license.
The two license files here are included in the Switch release package.
