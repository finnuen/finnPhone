Direct download latest

Windows 10/11  :  https://github.com/finnuen/finnPhone/releases/latest/download/finnPhone.exe

Android        :  https://github.com/finnuen/finnPhone/releases/latest/download/finnPhone.apk

# finnPhone

Your phone's internet through your computer's cable, and your phone's screen or
camera on the computer. Two programs, one repository:

- **finnPhone.exe** — Windows 10/11. Gives the phone a way out to the network
  through its own connection, and shows the phone's screen or camera.
- **finnPhone.apk** — Android 10 or newer. Routes its traffic through the
  computer when asked, captures the screen or the camera, and takes the
  computer's taps.

They find each other on their own: over the cable with `adb` (used whenever a
cable is plugged in), or over Wi-Fi on the same router.

![finnPhone on the phone and on the computer, beside a speed test of the internet the phone gets through it](assets/screenshot.png)

## Requirements

- The computer: Windows 10 or 11.
- The phone: Android 10 (API 29) or newer.
- Over the cable: USB debugging enabled on the phone, and `adb` on the computer
  (the Android platform-tools).
- Over Wi-Fi: both on the same network, and Windows allowed to accept
  connections for `finnPhone.exe` on private networks the first time it runs.
- Control is off until the accessibility service is switched on, on the phone.

## Building

One command, from a clean clone:

```powershell
.\build.ps1
```

It builds both programs into `build\`, named with the version they contain:

```
build\finnPhone_v<version>.exe
build\finnPhone_v<version>.apk
```

`.\build.ps1 -Win`, `-Android`, `-KeepVersion`, `-Version 1.2` and `-NoTests`
narrow it down. What the build needs is written in [AGENTS.md](AGENTS.md).

## Using it

1. Start `finnPhone.exe`. It shows a six digit PIN.
2. Plug the phone in, or keep both on the same Wi-Fi.
3. Open finnPhone on the phone and tap the computer in the list.
4. Type the PIN the first time. The phone remembers it afterwards.

Then, on the phone:

- **Use this computer's internet** routes all of the phone's traffic through
  the computer: its cable, its speed, its address. Android asks once for
  permission to set up the VPN. The button, or *Stop* in the notification, ends
  it; losing the connection ends it too, so the phone is never left without
  internet.
- **Start mirroring** shows the screen on the computer. *Enable* next to
  *Control* opens Android's accessibility page, which is what lets the computer
  tap and type. The mouse clicks and drags, the wheel scrolls, typing goes into
  the focused field, and the *Phone* menu has Back, Home and Recent apps.
- **Use the camera** sends the phone's camera picture to the computer instead,
  which is what a webcam is for. Android asks once for the camera permission;
  *Switch camera* flips between the lenses. One picture at a time: starting the
  camera stops mirroring, and the other way round. While it runs, *Rotate*,
  *Crop* (full, 16:9, 1:1, 4:3) and the zoom slider reshape the picture, and the
  *Camera* menu on the computer does the same (`Ctrl+R`, `Ctrl+K`, `Ctrl+L`,
  `Ctrl++`, `Ctrl+-`, `Ctrl+0`).

`F11` makes the picture full screen. The window keeps the phone's shape: drag
any edge and the other side follows, so there are never black bars. `Ctrl+V`
pastes the Windows clipboard into the phone's focused field, at the caret;
`Ctrl+C` brings that field's text back to the Windows clipboard. The minimise
button hides the window to the tray (double-click the tray icon to bring it
back); turn that off in *File* if you would rather it went to the taskbar.

Files go both ways as well: drop a file or a folder on the window and it lands
in `Download/finnPhone` on the phone (folders keep their tree), and sharing a
file from any Android app into finnPhone saves it on the computer - the first
one asks which folder, and the answer is remembered. A notification shows the
transfer with its progress, and the app keeps the list of files that moved.

The mirror decodes on the GPU by default (*View → GPU decoding* turns that off),
and the phone sends a 1920-long-edge picture when the computer can decode it,
1280 when it cannot. The cable therefore carries about 10 Mbit/s of High-profile
H.264, which is what keeps text sharp instead of blocky.

Whatever the window shows - the screen or the camera - is also served on this
computer as an MJPEG stream at `http://127.0.0.1:5325/`, which OBS (as a media
source), VLC or a browser can open; `http://127.0.0.1:5325/snapshot` answers one
JPEG. It listens on localhost only, and the port is `stream_port` in
`settings.ini`.

## As a webcam

Other programs - Zoom, Teams, a browser - only accept a camera *device*, and
Windows 10 has no way for an ordinary app to be one. OBS fills that gap.

To use it as a camera: open OBS → *add source* → *Window Capture* → choose
finnPhone → *Start Virtual Camera* → then choose *OBS Virtual Camera* in the app
that needs a camera.

When the stream is running there is a better source than the window: *Media
Source* with `http://127.0.0.1:5325/` (untick *Buffering* - it is on by default
and puts the picture seconds behind). It needs no window, keeps working when
the window is minimised, and has no borders to crop.

## Limits

- Same network only, or a cable. There is no relay and nothing goes through a
  server.
- No audio.
- The lock screen and apps that block capture (`FLAG_SECURE`, most banking
  apps) show as black.
- One phone at a time.
- Android does not let an ordinary app read its clipboard in the background, so
  "copy from the phone" means the text of the field that has focus, not whatever
  you copied in another app.
- The link is not encrypted yet: it is plain on the local network, guarded only
  by the PIN and the token. Do not use it on a network you do not trust.
- A file transfer has no resume: if the connection drops mid-file, the phone
  deletes its half-written copy and the computer sends it again from the start.
- Turning the phone while a capture runs keeps the picture's starting shape, so
  the picture stretches until the capture is restarted.

## Licence

GPL-3.0. See [LICENSE](LICENSE). The tunnel library is MIT and described in
[THIRD-PARTY.md](THIRD-PARTY.md).
