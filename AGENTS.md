# Working on finnPhone

Notes for anyone, or anything, about to change this repository. Read this before
the first edit.

## What this is

Two programs that talk to each other and nothing else. `finnPhone.exe` (Windows,
C++17, Win32, Media Foundation) listens. `finnPhone.apk` (Android, Kotlin,
Compose) always dials: the phone never accepts an inbound connection, which is
why nothing on the phone needs a firewall rule or a port of its own.

The phone captures its screen with `MediaProjection`, encodes H.264 with
`MediaCodec`, and sends access units over one TCP connection. The computer
decodes them with the system H.264 decoder MFT and blits the result with GDI.
A second connection carries control (auth, keepalive, commands). A third will
carry the phone's traffic when the tether is finished.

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

**Gradle 9.3.1 on this machine is broken** - every Kotlin DSL script fails with
`NoSuchMethodError: Settings_gradle.<init>`. The wrapper therefore pins
**9.9.2**, which works, and must stay pinned.

## Where things live

| Path | What |
| --- | --- |
| `win\src\main.cpp` | window, menus, painting, full screen, `--selftest` |
| `win\src\servers.cpp` | control and video listeners, discovery broadcast, session |
| `win\src\adb.cpp` | finds adb, watches `adb devices`, keeps the reverse tunnel |
| `win\src\decoder.cpp` | H.264 → NV12 through the Media Foundation decoder MFT |
| `win\src\surface.cpp` | NV12 → BGRA and the shared "latest frame" surface |
| `win\src\net.cpp` | sockets, line reader, exact reads |
| `win\src\settings.cpp` | `%LOCALAPPDATA%\finnPhone\settings.ini`, one file |
| `win\src\common.cpp` | logging, base64, hex, HMAC, random, `%LOCALAPPDATA%` |
| `android\app\src\main\java\...\net\` | discovery, control link, video writer |
| `android\...\capture\ScreenCapture.kt` | MediaProjection → MediaCodec |
| `android\...\service\MirrorService.kt` | foreground service that owns capture |
| `android\...\ui\HomeScreen.kt` | the whole phone UI |
| `docs\protocol.md` | the wire format. Change it and both sides in one commit |
| `tools\bump-version.ps1` | owns `VERSION` |
| `tools\capture-window.ps1` | screenshots the exe's window and prints colour stats |

`VERSION` at the root is the only place the version lives. CMake and Gradle both
read it. Never edit a version anywhere else.

## Tests

- `finnPhone.exe --selftest` (also run by `.\build.ps1`): base64, hex, an HMAC
  vector, NV12 black and white, the settings shapes, and a real socket pairing
  round trip. Writes `%LOCALAPPDATA%\finnPhone\selftest.txt` and exits non-zero
  on failure.
- `android:testDebugUnitTest`: protocol parsing and the base64/HMAC primitives,
  plain JVM, no device needed.
- `tools\capture-window.ps1` grabs the exe's client area to a PNG and prints how
  many colours it holds. With nothing connected the window has a few hundred;
  with a mirror running it has thousands. That is the only way to check the
  picture without eyes.

## Things that must not change

- **The ports and the WELCOME line.** `WELCOME 1 <sid> <name> VPORT <n>
  [TOKEN <hex>]` is parsed positionally on the phone. The video packet header is
  13 bytes: `u32 len`, `u8 flags`, `u32 width`, `u32 height`, and `len` counts
  the 9 bytes after itself plus the payload. `docs\protocol.md` describes it.
- **The PIN and the token** live in `settings.ini`. The phone keeps the token in
  SharedPreferences under `finnphone`. Losing it just means pairing again; do not
  move either into the registry or into a code constant.
- **`NetworkOnMainThreadException` is the trap here.** Every socket connect and
  every MediaCodec call must run off the main thread. The service does its work
  in `scope.launch(Dispatchers.IO)`; do not move it back.
- **The MediaProjection order**: `startForeground` with
  `FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION` first, then `getMediaProjection`,
  then `createVirtualDisplay`. Android 14+ throws otherwise.
- **COM and Media Foundation on the video thread**: `CoInitializeEx` per thread
  and one `MFStartup` in `wWinMain`. Without them `CoCreateInstance` fails with
  `CO_E_NOTINITIALIZED`.
- **Discovery sends from a socket bound to each adapter's own address.**
  An unbound socket picks one interface by route metric; on a machine with both
  a cable and Wi-Fi the phone then sits on the other interface and sees nothing.
  `SendFrom` in `servers.cpp` is why this works; do not "simplify" it back to one
  socket.
- **The `adb reverse` tunnel belongs to `adb.cpp`.** It re-applies every 15 s
  and when a different device appears, and removes only its own four ports on
  exit. Do not call `adb reverse --remove-all`: that would take away tunnels
  other tools are using.
- **`applicationId`** is `com.finnuen.finnphone`. Changing it means nobody can
  update over the old copy.

## Recipes

**A setting.** `win\src\settings.h` and `settings.cpp` (read and write, with a
default), then wherever it is used. On the phone, `data\Settings.kt`. Never
`GetPrivateProfileString` from anywhere but those two files.

**A command from the computer to the phone.** Add the line to
`docs\protocol.md`, send it from the PC, parse it in `Link.kt`'s read loop, and
act on it in `MirrorService` or `ScreenCapture`. A command that changes the
picture also needs a `KEYFRAME`.

**A new pane or button on the phone.** `ui\HomeScreen.kt` only; it is one
composable with no navigation.

## Known gaps

These are on purpose and are the next work, in order:

1. **Input** (milestone 3): the PC sends `TAP`/`SWIPE`/`KEY`/`TEXT`; the phone
   needs a shell helper over USB (a small jar pushed by the PC, injected with
   `InputManager`) and an `AccessibilityService` for Wi-Fi. The reverse tunnel
   itself is already handled by `adb.cpp`.
2. **Tether** (milestone 4): a SOCKS5 server on the PC (port 5323, sid as the
   username) and a `VpnService` on the phone over `hev-socks5-tunnel`.
3. **TLS** on every connection. Today the link is plaintext on the local
   network and the PIN/token is the only check. This is the one known security
   debt: fix it before the first public release.
4. The update check in both programs.
5. Rotation: the encoder is not rebuilt when the phone turns; the picture keeps
   the size it started with.
6. A session does not move between Wi-Fi and the cable while it is running.
   The transport is chosen when Connect is tapped, preferring the cable.

## Gotchas

- Android 16's screen-capture dialog has two pages and a "sharing scope" menu
  that defaults to *Share one app*. The app must be started with **Share entire
  screen** or it records an empty virtual display.
- The phone only shows its "This computer" row while the reverse tunnel exists.
  If the cable is plugged in and nothing appears, the window says why: no
  `adb.exe`, USB debugging not allowed, or the device offline.
- The `adb reverse` mappings (`tcp:5321` to `tcp:5324`) are what the phone sees
  as `127.0.0.1`. Check them with `adb reverse --list` when the cable path
  misbehaves; `adb.cpp` is the only thing that should be creating them.
- Windows Firewall asks once per new exe path. A rebuilt binary with a new
  version in its name asks again.
- Deleting a file goes to the Recycle Bin, never `Remove-Item`.
