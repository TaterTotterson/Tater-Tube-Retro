# xSDK Guide freezes after a direct dashboard boot

## Reproduction

Hardware: Xbox 360 on kernel 2.0.17559, video output 1920 × 1080. xSDK commit `a41a12abf808c9463dc3c0e4a8bed9bb264f4c73`. The title uses `XSDK_DISPLAY_720P` and calls `xsdk_gpu_open`, `xsdk_present_open`, and `xsdk_present_end` each frame. The same failure occurs with [xSDK's small `guide_check` title](https://github.com/xenosworks/xsdk/blob/main/tests/guide_check.c), which can be built as `build/guide_check.xex` from the xSDK Makefile. The current upstream `display.c`, `present.c`, and `gpu.c` match the pinned revision in the relevant paths, so their main-branch versions do not already fix this behavior.

1. Power-cycle and boot directly into the xSDK title through DashLaunch. Do not start another title first.
2. Press Guide. The panel begins appearing, then the Guide stops responding. The title's frame loop and FTP service can continue, but the Guide cannot be closed and the console needs a power cycle.
3. Power-cycle again, start an XDK-built game or Salvia, return to the identical xSDK title, and press Guide. It opens and closes normally.
4. Starting and exiting another xSDK title first does not warm up the Guide.

## Controlled results

| Path | XAM/kernel front-buffer record before xSDK takes GPU | Guide result |
| --- | --- | --- |
| Direct boot into xSDK | 1280 × 720 | Freezes |
| XDK-built game or Salvia, then xSDK | 640 × 480 | Works |
| Another xSDK title, then xSDK | 1280 × 720 | Freezes |

On the failing and working paths, `VdSwap` returns a Guide surface of 852 × 480, format 6, colour space 0. The XAM command buffers are `0xA2A` dwords on the first active swap and `0xABF` afterward. xSDK's swap fences and display flips continue for at least 512 Guide frames during the stuck state.

Two diagnostic changes isolate the display transition:

| Change while staying in 720p | Direct-boot result |
| --- | --- |
| Keep the title's 1280 × 720 buffer and scaler on screen while still submitting XAM's Guide commands | Guide is invisible but responds to input and closes with B |
| Keep the title's buffer on screen, but apply the Guide's 852 × 480 scaler plan | Screen zooms to the top-left and Guide freezes |
| Show the Guide surface and retain only the 720p viewport-size register | Guide still freezes, with horizontal artifacts |
| Draw XAM's returned Guide surface into the title's 720p front buffer while keeping its display plan | Guide opens and closes after direct cold boots |

Fetching XAM's surface is not required for the freeze; changing the display plan is sufficient. Holding just the viewport-size register does not fix it. Compositing XAM's surface into the existing 720p front buffer avoids the failing transition on this console. The exact scaler or display handoff state responsible remains unproven.

[xSDK's hardware notes](https://github.com/xenosworks/xsdk/blob/main/docs/HARDWARE.md) observed XAM's own Guide transition from a 640 × 480 display: it changed the horizontal viewport and scaling to show 852 × 480, while the vertical dimension remained 480. On the failing direct xSDK boot, the displayed title changes from 1280 × 720 to 852 × 480 instead. That vertical transition is a plausible lead, but preserving the viewport-size field alone failed, so this observation does not identify a safe fix.

## Relevant xSDK code

- [`xsdk_present_end`](https://github.com/xenosworks/xsdk/blob/main/src/present.c) switches `Shown` to XAM's surface and computes its scaler plan.
- [`xsdk_display_flip_sized`](https://github.com/xenosworks/xsdk/blob/main/src/display.c) writes the Guide scaler, pitch, and height from the vblank callback before flipping the surface.
- [`xsdk_gpu_swap`](https://github.com/xenosworks/xsdk/blob/main/src/gpu.c) gets XAM's system commands and calls `VdSwap`.

The detailed hardware traces, failed experiments, compositor patch, and optional diagnostic build flags are in [guide-cold-boot.md](guide-cold-boot.md). The normal build now uses the compositor path for 720p. Tests so far cover one console with 1920 × 1080 output.
