# Working on finnPhone

Notes for anyone, or anything, about to change this repository. Read this before
the first edit.

## What this is

Two programs that talk to each other and nothing else. `finnPhone.exe` (Windows,
C++17, Win32, Media Foundation) listens. `finnPhone.apk` (Android, Kotlin,
Compose) always dials: the phone never accepts an inbound connection, which is
why nothing on the phone needs a firewall rule or a port of its own.

The phone is the one with something to offer and something to fetch:

- **Tether**: a `VpnService` on the phone hands its tun device to
  `hev-socks5-tunnel`, which speaks SOCKS5 to the computer on port 5323. The
  computer resolves and dials through its own connection. UDP travels inside
  that TCP stream ("UDP in TCP"), so QUIC and DNS survive a cable-side tunnel.
- **Mirror**: `MediaProjection` into a hardware H.264 encoder, access units over
  port 5322; the computer decodes with the Media Foundation H.264 MFT and blits
  with GDI.
- **Control**: the computer writes `TAP`/`SWIPE`/`SCROLL`/`KEY`/`TEXT` lines on
  port 5321; an `AccessibilityService` on the phone turns them into real
  gestures.
- **Cable**: `adb reverse` maps the phone's `127.0.0.1` ports to the computer,
  and is set up and repaired by `win\src\adb.cpp`.

## Build

```powershell
.\build.ps1                 # both, version bumped when the code changed
.\build.ps1 -Win            # only the exe
.\build.ps1 -Android -NoTests
```

Output is `build\finnPhone_v<version>.exe` and `build\finnPhone_v<version>.apk`.
The build prints both paths.

Needed, and the build says which one is missing rather than half-succeeding:

- CMake, Ninja, and MinGW-w64 (`g++`). On this machine: CMake in
  `C:\Program Files\CMake`, winlibs in `%LOCALAPPDATA%\Programs\winlibs\mingw64`,
  Ninja from winget. MSVC is **not** installed here; the CMake file works with it
  if it is.
- JDK 21 (`JAVA_HOME`, or `%LOCALAPPDATA%\Programs\jdk21`).
- Android SDK with platform 36 (`ANDROID_HOME`, or
  `%LOCALAPPDATA%\Android\Sdk`). `android\local.properties` points at it and is
  not committed.

**No NDK is needed.** The tunnel is `hev-socks5-tunnel` 2.20.0 (MIT), vendored as
`android\app\libs\hev-socks5-tunnel.aar`; it carries the four `.so` files and the
`hev.htproxy.TProxyService` binding. Replacing it means replacing that file.

**Gradle 9.3.1 on this machine is broken** - every Kotlin DSL script fails with
`NoSuchMethodError: Settings_gradle.<init>`. The wrapper therefore pins
**9.9.2**, which works, and must stay pinned.

## Where things live

| Path | What |
| --- | --- |
| `win\src\main.cpp` | window, menus, painting, full screen, mouse and keys, `--selftest` |
| `win\src\servers.cpp` | control and video listeners, discovery, session |
| `win\src\proxy.cpp` | SOCKS5 for the tether: auth, CONNECT, UDP in TCP |
| `win\src\adb.cpp` | finds adb, watches `adb devices`, keeps the reverse tunnel |
| `win\src\decoder.cpp` | H.264 → NV12 through the Media Foundation decoder MFT |
| `win\src\gpu.cpp` | D3D11 device for hardware decode, and the video processor that does NV12 → BGRA and the scaling |
| `win\src\surface.cpp` | NV12 → BGRA and the shared "latest frame" surface |
| `win\src\net.cpp` | sockets, line reader, exact reads |
| `win\src\settings.cpp` | `%LOCALAPPDATA%\finnPhone\settings.ini`, one file |
| `win\src\stream_server.cpp` | the picture as MJPEG on 127.0.0.1 for OBS and the like |
| `win\src\file_transfer.cpp` | files both ways: dropped files to the phone, shared files from it |
| `android\...\net\LineReader.kt` | lines and raw byte runs from one stream - FILE payloads depend on it |
| `android\...\net\FileTransfer.kt` | writes received files to Download/finnPhone, uploads shared ones |
| `android\...\net\TransferNotice.kt` | the transfer's progress notification (throttled) |
| `android\...\net\TransferLog.kt` | the sent/received history, one text file across launches |
| `android\...\net\` | discovery, control link, video writer, protocol primitives |
| `android\...\capture\ScreenCapture.kt` | MediaProjection → MediaCodec |
| `android\...\capture\CameraCapture.kt` | Camera2 → MediaCodec; the lens and the picture size |
| `android\...\capture\CameraControl.kt` | lens, rotation, crop and zoom - the state both the phone buttons and the PC commands write |
| `android\...\capture\FrameTransform.kt` | the GL matrices: SurfaceTexture's transform, crop and quarter turns composed |
| `android\...\capture\CameraGl.kt` | camera texture → upright picture on the encoder surface (EGL/GL) |
| `android\...\capture\H264Encoder.kt` | the one encoder both captures feed: profile fallback, bitrate, drain |
| `android\...\service\MirrorService.kt` | foreground service that owns the screen capture |
| `android\...\service\CameraService.kt` | foreground service that owns the camera stream |
| `android\...\service\LinkService.kt` | foreground service that keeps the connection alive in the background |
| `android\...\service\TetherService.kt` | VpnService + hev, the internet side |
| `android\...\service\ControlService.kt` | accessibility gestures, input side |
| `android\...\ui\HomeScreen.kt` | the whole phone UI |
| `docs\protocol.md` | the wire format. Change it and both sides in one commit |
| `RELEASENOTE.md` | local only, never committed: the body of the next release, left for the user to review |
| `assets\screenshot.png` | the picture the README shows |
| `tools\bump-version.ps1` | owns `VERSION` |
| `tools\make-icons.ps1` | builds every icon from `assets\icon-source.jpg` |
| `win\src\theme.h` | the one palette the window draws with |
| `android\...\ui\Theme.kt` | the same palette as a Material 3 scheme |
| `assets\icon.png` | the master icon, corners transparent |
| `tools\capture-window.ps1` | screenshots the exe's window and prints colour stats |
| `tools\click-window.ps1` | clicks the exe at a normalised point, for testing |

`VERSION` at the root is the only place the version lives. CMake and Gradle both
read it. Never edit a version anywhere else.

## Tests

- `finnPhone.exe --selftest` (also run by `.\build.ps1`): base64, hex, an HMAC
  vector, NV12 black and white, the settings shapes, a real socket pairing round
  trip, a file sent through that connection and read back from disk, and a
  SOCKS5 CONNECT plus a UDP-in-TCP datagram relayed to local echo servers.
  Writes `%LOCALAPPDATA%\finnPhone\selftest.txt`, exits non-zero on failure.
- `android:testDebugUnitTest`: protocol parsing and the base64/HMAC primitives,
  the line reader with payloads that contain newlines or exceed its buffer, the
  transfer history's line format, and the camera crop/quarter-turn matrices
  against a SurfaceTexture matrix a phone reported. Plain JVM, no device needed.
- `tools\capture-window.ps1` grabs the exe's client area to a PNG and prints how
  many colours it holds. It copies from the screen, not `PrintWindow`, because
  the picture is drawn into a memory buffer and blitted. With nothing connected
  the window has a hundred or so colours; with a mirror running it has hundreds
  or thousands, and the numbers should not swing between the two.
- `tools\click-window.ps1 -X 0.43 -Y 0.59` posts a click at a normalised point
  of the picture, which is how a tap was checked against the phone's own
  `uiautomator dump` coordinates.

## Things that must not change

- **The ports and the WELCOME line.** `WELCOME 1 <sid> <name> VPORT <n>
  TPORT <n> [TOKEN <hex>]` is parsed positionally on the phone. The video packet
  header is 13 bytes: `u32 len`, `u8 flags`, `u32 width`, `u32 height`, and `len`
  counts the 9 bytes after itself plus the payload.
- **UDP in TCP framing.** `u16 datlen`, `u8 hdrlen`, then `atyp + addr + port`,
  then the datagram, and **hdrlen counts the three bytes before it too**, so it
  is `3 + address length`. hev-socks5-core does exactly that; getting it wrong
  silently breaks DNS while TCP still works.
- **The PIN and the token** live in `settings.ini`. The phone keeps the token in
  SharedPreferences under `finnphone`. Losing it just means pairing again; do not
  move either into the registry or into a code constant.
- **The tether is authenticated by the session id.** The SOCKS5 username must
  equal the live sid or the proxy refuses, which is what stops anything else on
  the network from using the computer as an open proxy.
- **`NetworkOnMainThreadException` is the trap here.** Every socket connect and
  every MediaCodec call must run off the main thread.
- **The MediaProjection order**: `startForeground` with
  `FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION` first, then `getMediaProjection`,
  then `createVirtualDisplay`. Android 14+ throws otherwise.
- **A VpnService bound by the system is not destroyed by `stopSelf`.** Close the
  tun (`stopTunnel`) first; that is what removes the VPN and releases the binding.
  The tun file descriptor stays ours (no `detachFd`): `TProxyStartService`
  returns as soon as the tunnel is up, so nothing else will ever close it.
- **Video reads have no timeout.** A still phone screen produces no frames at
  all, and a timeout closes the stream on a picture that has not changed. The
  control link decides when the session is over; the video thread just waits.
- **The picture is cleared when the video connection ends**, not by a timer: a
  timer made a still picture blink to the idle screen between sparse frames.
- **Service state lives in SharedPreferences**, written by the services and
  polled by the screen once a second. Flows in a companion object were not
  reaching the UI, and the buttons lied about what was running.
- **COM and Media Foundation on the video thread**: `CoInitializeEx` per thread
  and one `MFStartup` in `wWinMain`. Without them `CoCreateInstance` fails with
  `CO_E_NOTINITIALIZED`.
- **Discovery sends from a socket bound to each adapter's own address.** An
  unbound socket picks one interface by route metric; on a machine with both a
  cable and Wi-Fi the phone then sits on the other interface and sees nothing.
- **The `adb reverse` tunnel belongs to `adb.cpp`.** It re-applies every 15 s
  and when a different device appears, and removes only its own four ports on
  exit. Do not call `adb reverse --remove-all`.
- **The window keeps the picture's shape.** `WM_GETMINMAXINFO` sets the smallest
  window, and a minimum wider than the picture's fitted width silently clamps
  every fit — that is why the fit did nothing until it dropped to 220 px.
  `WM_SIZE` re-fits, and it does nothing when the width already matches, which is
  what stops it from looping.
- **GPU decoding is the default and the hint decides the picture size.** The PC
  answers `VIDEO 1 <sid>` with `SCALE <edge>`: 1920 with a GPU decoder, 1280
  without. A software decoder cannot keep up with 860x1920 at 30 fps — measured
  at 107% of a core with the picture stuck on its first frame — while a GPU one
  does it at about 24% under motion and 0.6% still. Changing one side of that
  negotiation alone leaves one machine unable to display.
- **The encoder settings are chosen, not inherited.** High profile with CABAC at
  about 0.20 bits per pixel per frame on the cable (0.12 over Wi-Fi) is what
  makes text readable; baseline at a few Mbit/s is blocky. The chain falls back
  profile by profile until the encoder accepts one, and logs which it got.
- **Text goes in at the caret, and a field's hint is not its text.** Compare
  `text` with `hintText` (API 26+), then insert at `textSelectionStart`; appending
  to the hint is what produced `<placeholder>lorem ipsum`.
- **The decoder pads to a multiple of 16 and the padding decodes bright green.**
  The stream header carries the real width, `SetCrop` passes it on, and
  `Nv12ToBgra` converts only that part. The GPU path crops with the video
  processor's source rectangle.
- **The camera and the mirror share the one video stream.** Only one runs at a
  time; the buttons stop the other. Two captures at once would race for the
  single video connection.
- **The EGL config behind the encoder surface must be recordable**
  (`EGLExt.EGL_RECORDABLE_ANDROID`). Without it the gralloc buffers are
  allocated for display, and the encoder dies on the first frame with
  `EglImage dataspace changed` then `UNKNOWN_ERROR`.
- **The camera picture's rotation comes from SurfaceTexture, not from us.**
  Camera2 cannot rotate a Surface output; the transform matrix SurfaceTexture
  hands out already turns the buffer upright for the display orientation (it is
  the preview transform). `CameraGl` only draws with it - applying another
  rotation on top sends the picture turned. The encoder's width and height are
  the swapped camera size, so the aspect ratio stays exact.
- **The control link carries raw bytes after a FILE line.** Both readers must
  hand over exactly the announced bytes and nothing else: the phone uses
  `LineReader` for this reason, never a `BufferedReader`, and the PC's `Conn`
  keeps its leftovers in one place. A receiver that buffers ahead corrupts the
  file and every line after it.
- **`applicationId`** is `com.finnuen.finnphone`. Changing it means nobody can
  update over the old copy.

## Startup order

`wWinMain` does these in this order, and the order matters:

1. `fp::LogInit`, `CoInitializeEx`, `MFStartup`, `fp::NetInit`
2. `fp::LoadSettings`
3. window class, menu, window, fonts, `ShowWindow`, the one-second timer, tray icon
4. `fp::StartAllServers` (control, video, discovery, proxy) and the local
   stream server on `127.0.0.1`
5. `fp::AdbStart` (the reverse tunnel needs the listeners to exist)
6. the update check, if it has been a day
7. the message loop

Anything after step 3 may `PostMessage` to the window; anything before it has no
window to post to. On the phone, `App.onCreate` opens the settings file before
anything reads it, and the services are started only from the screen or the
notification.

## Marked ground - do not edit

- `android\app\libs\hev-socks5-tunnel.aar` - a vendored release (2.20.0). Replacing
  it is a deliberate act, not an edit.
- `assets\icon.png`, `assets\ico\`, `win\res\app.ico`, the Android `res\mipmap-*\ic_launcher.png` and `res\drawable-*\ic_notification.png` - all written by `tools\make-icons.ps1` from `assets\icon-source.jpg` and `assets\notification-source.png`. Change the source and run the tool; never retouch the output.
- `win\build\generated\version_generated.h`, `version_rc.h`, and the Android
  `BuildConfig` - written by the build from `VERSION`.
- `build\`, `win\build\`, `android\app\build\`, `android\.gradle\` - output, lost
  on the next build.
- `VERSION` - only `tools\bump-version.ps1` writes it.

## The look

One light blue, one deep blue-grey ground, in two places only:
`win\src\theme.h` and `android\...\ui\Theme.kt`. Nothing draws with a literal
colour; if a screen needs a new one it belongs in both files, so the window and
the phone cannot drift apart. The icon's own blue (`kBrand` / the Material
primary container) is for fills, not text.

The launcher icon is the blue rounded square from `assets\icon-source.jpg` with
the white corners cleared to transparency - the source's white touches the edge,
so a flood fill from the four corners removes it and leaves the white glyph
alone.

## Recipes

**A setting.** `win\src\settings.h` and `settings.cpp` (read and write, with a
default), then wherever it is used. On the phone, `data\Settings.kt`. Never
`GetPrivateProfileString` from anywhere but those two files.

**A command from the computer to the phone.** Add the line to
`docs\protocol.md`, send it from the PC, parse it in `Link.kt`'s read loop, and
act on it in `MirrorService`, `TetherService` or `ControlService`. A command
that changes the picture also needs a `KEYFRAME`.

**A new pane or button on the phone.** `ui\HomeScreen.kt` only; it is one
composable with no navigation.

**A camera control.** The field in `CameraControl.State` (and its action, which
also saves it to `Settings`), the button in `HomeScreen.kt`, the `CAM ...` line in
`docs\protocol.md` and its dispatch in `net\Link.kt`, and a menu item in
`win\src\main.cpp`. Zoom applies live; anything that changes the picture's
dimensions restarts the capture in `CameraService.kt`.

## Known gaps

1. **TLS.** The link is plaintext on the local network; the PIN and the token are
   the only check. This is the one security debt: fix it before a public release.
2. Rotation: the encoder is not rebuilt when the phone turns; the picture keeps
   the size it started with, so it stretches.
3. A session does not move between Wi-Fi and the cable while it is running. The
   transport is chosen when Connect is tapped, preferring the cable.
4. Control over the cable uses the same accessibility gestures as over Wi-Fi, not
   the smoother `InputManager` injection a cable-side helper would allow. Drags
   are sent as one swipe when the mouse is released rather than tracked live.
5. Copying on the phone only reaches the computer as the focused field's text:
   Android 10+ hides the clipboard from background apps, so a copy made in
   another app cannot be read. Pasting the other way is unlimited.
6. File transfers have no resume and no size limit: a dropped link means the
   file goes again from the start, and a huge file holds the control link's
   writer for its whole trip (the link stays up, keepalives just wait).
7. If the computer's receive folder is deleted, read-only or unwritable, an
   incoming phone-to-computer file is still read off the link to keep it in
   step, then discarded with only a log line — it does not fall back to
   Downloads. Accepted from the 1.10 audit; do not fix unless asked.
8. The phone-to-computer share direction has not been proven on a real
   `content://` share: the computer's receive half is in `--selftest`, the
   phone's upload half was only exercised up to reading the URI (a synthetic
   test cannot grant a URI the way a real share does).
9. One transfer in each direction at once overwrites the other's progress
   text on `TransferNotice` (phone) and the status line (computer):
   last writer wins. Cosmetic only.
10. While the save-folder picker is open, the control thread waits (up to
    120 s) and the phone's write pauses on backpressure; cancelling falls
    back to Downloads without remembering the choice.
11. The transfer history (`transfers.txt`) grows without limit — one line
    per transfer, by design. Only *Clear* on the phone empties it.

## Gotchas

- **Reinstalling the APK turns the accessibility service off.** Android does that
  on purpose; the app says "Off - the computer can only watch" until it is
  switched on again.
- Android 16's screen-capture dialog has two pages and a "sharing scope" menu
  that defaults to *Share one app*. The app must be started with **Share entire
  screen** or it records an empty virtual display.
- The "sharing scope" choice is a dropdown: tap the row showing *Share one app*,
  then choose *Share entire screen*, then *Continue*, then *Start*.
- The phone only shows its "This computer" row while the reverse tunnel exists.
  If the cable is plugged in and nothing appears, the window says why: no
  `adb.exe`, USB debugging not allowed, or the device offline.
- The `adb reverse` mappings (`tcp:5321` to `tcp:5324`) are what the phone sees
  as `127.0.0.1`. Check them with `adb reverse --list` when the cable path
  misbehaves; `adb.cpp` is the only thing that should be creating them.
- Windows Firewall asks once per new exe path. A rebuilt binary with a new
  version in its name asks again.
- Deleting a file goes to the Recycle Bin, never `Remove-Item`.
