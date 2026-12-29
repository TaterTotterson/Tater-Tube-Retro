# Xbox 360 Guide freeze on direct Retro boot

Hardware reproduction on kernel 2.0.17559, with the console output at 1920 × 1080:

1. Boot directly into Retro through DashLaunch, with Retro's display set to 720p.
2. Press Guide. Its panel begins to appear, then stops responding. Retro's FTP and frame loop remain active. The console must be power-cycled.
3. Boot directly into Retro, launch a 360 game, return to Retro, then press Guide. It opens and closes normally. Starting Aurora before Retro also makes Guide work.
4. Launching and exiting xSDK's `guide-check.xex` before Retro does not make Guide work.
5. Launching Salvia before Retro also makes Guide work, as does launching a regular 360 game.

The working game path and failing direct path use the same Retro binary. The normal display scaler registers after Retro takes the GPU match on both paths: viewport `0x050002D0`, taps `0x00000101`, horizontal filter `0x00000100`, vertical filter `0x01000100`, and both scale factors `0x00AAAAA0`. DashLaunch's `launch.xex` is resident on both paths; `xbLive.xex`, `connectx.xex`, and `Nova.xex` are absent on both. Disabling Retro's app heartbeat and game activity plugin did not change the failure.

The difference is in XAM's graphics state **before** Retro takes the GPU:

| Path | XAM front buffer | Viewport | XAM device handle |
| --- | --- | --- | --- |
| Direct Retro boot, freezes | 1280 × 720 | `0x050002D0` | `0x787F0E80` |
| After a 360 game, works | 640 × 480 | `0x028001E0` | `0x78690700` |
| After `guide-check.xex`, freezes | 1280 × 720 | `0x050002D0` | `0x787F0E80` |

While Guide is stuck, xSDK continues to submit XAM's command buffer and flip its surface for hundreds of frames. This is not a simple stopped Retro render loop. The XAM device and front-buffer difference is correlated with the working path, but has not yet been proven to cause the freeze.

Tests that did not fix the direct boot: a 10 second delay before opening the GPU, an xSDK GPU open/close before the normal open, sending XAM a 640 × 480 display description after opening at 720p, skipping Retro controller polling while system UI is open, changing the XEX system flag to Aurora's value, and loading `xbLive` and ConnectX manually. Console output display mode lets Guide respond to input but cannot show its surface; returning to 720p reproduces the freeze. The xSDK minimal Guide test reproduces the freeze on a direct Retro boot.

The next SDK investigation should compare the official Direct3D game's device teardown with xSDK's `VdInitializeEngines`/`VdShutdownEngines` path, especially what recreates XAM's graphics device and changes its front buffer to 640 × 480. Do not change `launch.ini` or treat missing optional plugins as the cause without a new controlled test. The user's `launch.ini` was restored after plugin isolation.

## Salvia comparison (2026-12-27)

[Salvia's build instructions](https://github.com/danibiker/Salvia/blob/main/COMPILING.md) require Xbox 360 Extensions for Visual Studio 2.0.21256.0. Salvia does not use xSDK. Its [Xbox SDL video driver](https://github.com/danibiker/Salvia/blob/main/libs/libSDLx360/SDL/src/video/xbox/SDL_xboxvideo.c) calls `Direct3DCreate9(D3D_SDK_VERSION)` and `IDirect3D9_CreateDevice` with a back buffer and presentation parameters. Retro instead calls xSDK's `xsdk_gpu_open` and `xsdk_present_open`; xSDK takes the GPU through `VdInitializeEngines`, initializes a ring buffer, sends XAM display notification 1, calls `VdSwap` each frame, and flips front buffers through display registers. There is no Salvia-specific Guide repair routine in its video startup path.

This points to a side effect of normal Xbox 360 Direct3D device creation or title teardown: both Salvia and retail games leave XAM in the state where Guide subsequently opens in Retro, while launching another xSDK title does not. It does not yet identify which Direct3D call or kernel state transition is necessary. In particular, xSDK's [issue #6](https://github.com/xenosworks/xsdk/issues/6) documents a related dashboard-versus-title front-buffer mismatch, but the exact buffer dimensions in that report differ from the direct-boot state measured here; treat it as supporting evidence, not a confirmed root cause.

Before patching xSDK, capture `VdGetCurrentDisplayInformation`, `VdGlobalXamDevice`, and the first Guide-active `VdGetSystemCommandBuffer` on both boot paths. The current xSDK code already sends XAM event 1 and swaps XAM's Guide surface, so repeating either call without measuring the remaining difference is unlikely to isolate the defect. A fix should make Guide work on a direct boot with the Salvia/game warm-up removed.

`XBOX360_XSDK_GUIDE_TRACE=1 bash scripts/build-xbox360.sh` applies the temporary `patches/xsdk-guide-trace.patch` during the xSDK build. It logs the first four Guide-active swaps in Retro's `default.log`: XAM's device pointer, kernel front-buffer size, system command-buffer flags, returned surface size and format, and swap fence. A normal build removes the trace patch from the cached xSDK tree. Compare a direct Retro boot with a post-game or post-Salvia boot before making a production SDK change.

The console trace captured on 2026-12-27 confirms the difference while Guide is open:

| Path | Kernel front buffer | XAM Guide surface returned by `VdSwap` | Format / colour | Guide result |
| --- | --- | --- | --- | --- |
| Direct Retro boot | 1280 × 720 | 852 × 480 | 6 / 0 | Panel starts, then freezes |
| Retro after a 360 game | 640 × 480 | 852 × 480 | 6 / 0 | Opens and closes |

In both traces XAM supplies three rotating command buffers of `0xA2A` then `0xABF` dwords, the first buffer's word 7 is 1 and later buffers' is 0, and xSDK's swap fences and present counts advance. The direct boot continued through at least 512 Guide frames while its UI was stuck. The returned Guide surface, format and xSDK flip loop therefore do not explain the difference by themselves. The kernel display record and XAM graphics state inherited from the previous title remain the strongest leads. Their correlation does not prove which field causes the freeze, so a fork should carry a production change only after a cold-boot hardware test passes.

Older Retro builds need a game or Aurora launch before using Guide. The 720p compositor path below has passed direct cold-boot tests.

## Comparing the XDK graphics path from public traces

[Salvia's Xbox video backend](https://github.com/danibiker/Salvia/blob/main/libs/libSDLx360/SDL/src/video/xbox/SDL_xboxvideo.c) creates a Direct3D 9 device through the official runtime. An [Xenia trace of an XDK-built title](https://gist.github.com/Nukem9/b5701699bf5d73545f5e) records `VdInitializeEngines` with non-null PFP and ME microcode pointers, followed by ring setup, `VdInitializeScalerCommandBuffer`, and `VdPersistDisplay`. xSDK calls `VdInitializeEngines` with null microcode pointers, programs its own scaler registers, and does not call `VdPersistDisplay`. The engine flags differ among XDK title traces; one [other title trace](https://gist.github.com/JohnGodgames/620e630d260764cc5ba2) uses xSDK's `0x4F810000` flag, so that flag alone is not an identified defect.

These are candidates, not a diagnosis. Xenia stubs or approximates several of these kernel calls, and its trace does not show which one changes the physical console's XAM device state. xSDK's own [hardware notes](https://github.com/xenosworks/xsdk/blob/main/docs/HARDWARE.md) document that a direct `VdInitializeScalerCommandBuffer` experiment prevented return to Aurora, so do not add that call without a narrowly scoped test. Supplying or copying proprietary XDK microcode into an open-source xSDK build is not an appropriate shortcut. A controlled comparison should isolate the graphics device creation or release transition on hardware and verify that Guide opens after a direct cold boot before any production patch or fork.

## Official XDK reference inspection (2026-12-28)

The [21256.3 archive entry](https://archive.org/details/xbox-360-sdk-21256.3_202204) contains a self-extracting InstallShield package. Its outer ZIP matched the archive's MD5, `37057e74b8e0ef7ea4e0d912de723f4d`. Read-only inspection of the embedded cabinets found the XDK documentation, headers, and compiled Xbox `d3d9.lib`. The installer was not run, and no XDK files were added to this repository.

The XDK documentation says `IDirect3DDevice9::RenderSystemUI` is deprecated and does nothing. It therefore does not identify a missing Guide call in xSDK. `PersistDisplay` is documented for preserving a screen across quick reboots or device resets; its existence does not mean it is needed on every normal Guide frame.

The `d3d9.lib` COFF symbol tables show that its `initialize.obj` references `VdGetCurrentDisplayInformation`, `VdSetDisplayMode`, `VdInitializeEngines`, and `VdShutdownEngines`; `scaler.obj` references `VdInitializeScalerCommandBuffer`; `swap.obj` references `VdGetSystemCommandBuffer`, `VdSwap`, and `VdPersistDisplay`. These are object-level references, not proof that every call executes on Salvia's path or that any one call repairs Guide. xSDK already calls `VdSwap`; its existing hardware probes found `VdSetDisplayMode` alone left the display record unchanged and direct `VdInitializeScalerCommandBuffer` probes broke return to Aurora. Do not port either call blindly.

The next useful comparison is to record the kernel front-buffer description and XAM graphics device at multiple points while an XDK-built title such as Salvia starts, presents, and exits, then do the same for an xSDK title. This can show exactly when the XDK path changes XAM's record to 640 × 480. A resulting xSDK change must pass a direct cold-boot Guide test before use in Retro.

An opt-in plugin build provides this read-only trace: `XBOX360_TRACE_TITLE_DISPLAY=1 bash scripts/build-xbox360.sh`. Its `retro-presence4.xex` logs the first eleven seconds after each title change and any later front-buffer or device change to `retro-presence.log`, prefixed `guide-state`. A normal build omits the trace. On the tested console, the trace plugin was uploaded as `retro-presence4-guide-test.xex`; Retro installs it on the next cold boot and keeps the previous plugin as a rollback copy. The comparison run needs only a direct boot into Retro, one Salvia launch, and a return to Retro. Leave Guide closed.

The 2026-12-28 trace of that sequence found:

| Point | Kernel front-buffer record | Global graphics device |
| --- | --- | --- |
| Direct boot, Retro running | 1280 × 720 | 0 |
| Salvia, first four seconds | 1280 × 720 | `0x4003E000` |
| Salvia, after four seconds | 864 × 480 | `0x4003E000` |
| Returned to Retro, first sample | 640 × 480 | 0 |
| Returned to Retro, one second later | 1280 × 720 | 0 |

The output remained 1920 × 1080. This shows that the *current* kernel front-buffer record alone does not explain the Guide result: Retro settles at 1280 × 720 on both paths. The transition through Salvia's Direct3D device and its return to XAM is the stronger lead. Salvia's 864 × 480 front buffer also gives a concrete 480-line size for an isolated xSDK Guide test, with no Retro UI change. The normal plugin, SHA-256 `fb8abc0750e433cc102865f80a9dd7b9782725bbbc99ae84cee192ba54811968`, is staged to replace the trace on the next cold boot.

An isolated test title built with `XBOX360_GUIDE_480P_TEST=1 bash scripts/build-xbox360.sh` uses the diagnostic `patches/xsdk-guide-480p.patch`. It opens xSDK at 864 × 480 on a widescreen progressive output, skips the normal 720p splash, and presents a changing-color screen. Its SHA-256 is `23038892d45e7136c68f0c2d7739703d9cd12196e063b404ebefa7dc5b9316af`. The normal xSDK cache was restored afterward, and normal Retro and plugin builds matched the active production hashes.

This diagnostic did **not** make Guide usable. The first run froze without pressing Guide. On the second run the app stayed responsive but Guide did not appear. The log confirmed an 864 × 480 display and reached frame 120, but did not identify why the first run froze or whether XAM drew an invisible Guide on the second. The test XEX was removed from the console, and the original activity plugin was verified active. Do not offer this mode as a Retro display setting or infer from this test that 480 lines alone fix the cold-boot issue.

## Isolating the Guide display change

Two cold-boot tests keep Retro at 720p and continue running XAM's Guide command buffers through `VdSwap`:

| Diagnostic | Displayed buffer while Guide is active | Display scaler | Result |
| --- | --- | --- | --- |
| `XBOX360_XSDK_GUIDE_HIDE_SURFACE=1` | Retro's 1280 × 720 buffer | Retro's 1280 × 720 plan | Guide is invisible, responds to input, and closes with B |
| `XBOX360_XSDK_GUIDE_SCALER_ONLY=1` | Retro's own 1280 × 720 buffer | XAM's 852 × 480 Guide plan | Screen zooms into the top-left and Guide freezes |

The second test reproduces the freeze without displaying or reading XAM's surface. The scaler or viewport transition is sufficient to trigger it on this cold boot; XAM's surface address is not necessary. This also makes the earlier microcode difference a weaker explanation for this particular failure, because XAM's commands ran while the Guide responded in the first test. The cold-boot XAM display record is still 1280 × 720, while the working post-game record is 640 × 480. A plausible, unproven mechanism is that changing the hardware viewport to 480 lines while cold-boot XAM expects a 720-line scan prevents its Guide transition from completing.

`XBOX360_XSDK_GUIDE_KEEP_VIEWPORT=1` displayed XAM's Guide surface but retained the 720p viewport field while applying the other Guide scaler values. On a direct cold boot, Guide still froze; the picture also developed horizontal artifact lines. The console was rebooted before its frozen-state log could be read, but the active XEX hash confirmed that this diagnostic was installed. The viewport register alone is therefore not the fix. The other scaler values, surface pitch and height, or their interaction with cold-boot XAM state remain possible causes. Do not ship any of these diagnostic variants or keep changing individual display registers without a more specific model of the D3D/XAM handoff.

## 720p Guide compositor

Normal builds apply `patches/xsdk-guide-compositor.patch`. xSDK still queues XAM's Guide commands through `VdSwap`, but Retro samples the returned Guide surface and draws it into its own 1280 × 720 front buffer before the present fence. It keeps the title's 720p display plan in place throughout. If the returned address or pitch is unsuitable, the Guide remains invisible and a log entry records why. The patch can be disabled with `XBOX360_XSDK_GUIDE_COMPOSITOR=0`; the older display diagnostics automatically disable it.

An isolated title is built with `XBOX360_GUIDE_COMPOSITOR_TEST=1 bash scripts/build-xbox360.sh`. On a direct cold boot, its Guide appeared and responded. Its `guide-composite.log` recorded an aligned `0x01BE6000` source, 852 × 480 with pitch 864, copied into rotating 1280 × 720 front buffers for over 1,000 Guide frames. The isolated title SHA-256 was `e926629834866eb894ce4a24153ddb07ddb988f9c6331b5d922b55e208d382d6`.

The first Retro test build then opened and closed Guide after a direct cold boot. A second direct cold boot opened and closed Guide twice. Its active XEX SHA-256 was `a7a1f0ffdab2c66b507a38b0ecee84d147ef9a5f695b95bc1c30c26cd5de6e26`; `default.log` confirmed the same surface dimensions and over 512 composited Guide frames. The normal build adds a GPU completion wait before freeing the blit shaders during shutdown. It was installed and Guide opened and closed after another direct cold boot. Its active XEX SHA-256 was `e837a74ba5dfea162b96b2cbb43a8559ccd4c5c9bd77d6d2f36f71465e2a0558`; the log confirmed compositing through 128 frames. The normal activity plugin remained at its previous SHA-256 `fb8abc0750e433cc102865f80a9dd7b9782725bbbc99ae84cee192ba54811968`. The standalone test XEX was removed from the console. Further hardware testing is needed for alternate video output modes and long sessions.
