# finnPhone

Your phone's screen on your computer, and your computer's internet on your
phone. Two programs, one repository:

- **finnPhone.exe** — Windows 10/11. Shows the phone, sends the mouse and
  keyboard to it, and gives it a way out to the network.
- **finnPhone.apk** — Android 7.0 and newer. Captures the screen, injects the
  input, and routes the phone's traffic through the computer when asked.

They find each other on their own: over the cable with `adb` (which is what
gets used when a cable is plugged in), or over Wi-Fi on the same router.

## Status

1.0 is still being built. What works today:

- The phone finds the computer over Wi-Fi on its own, and pairs with the PIN.
- Mirroring works over Wi-Fi, and over the cable once `adb reverse tcp:5321
  tcp:5321` and `tcp:5322` are in place (the program will do that itself when
  the input milestone lands).
- The picture updates live: 30 fps, 574×1280, about 4 Mbit/s.

Still to come: mouse and keyboard control, the internet tether, and TLS on the
link. `AGENTS.md` tracks them.

## Requirements

- The computer: Windows 10 or 11.
- The phone: Android 7.0 (API 24) or newer.
- Over the cable: USB debugging enabled on the phone, and `adb` on the computer
  (the Android platform-tools).
- Over Wi-Fi: both on the same network, and Windows allowed to accept
  connections for `finnPhone.exe` on private networks the first time it runs.

## Building

One command, from a clean clone:

```powershell
.\build.ps1
```

It builds both programs into `build\`, named with the version they contain:

```
build\finnPhone_v1.0.exe
build\finnPhone_v1.0.apk
```

`.\build.ps1 -Win`, `-Android`, `-KeepVersion`, `-Version 1.2` and `-NoTests`
narrow it down. What the build needs is written in [AGENTS.md](AGENTS.md).

## Using it

1. Start `finnPhone.exe`. It shows a six digit PIN.
2. Plug the phone in, or keep both on the same Wi-Fi.
3. Open finnPhone on the phone and tap the computer in the list.
4. Type the PIN the first time. The phone remembers it afterwards.
5. **Start mirroring** on the phone, then allow the screen capture.

The picture appears in the window. `F11` makes it full screen; the mouse wheel
and the keyboard follow.

The phone keeps mirroring with its own screen off? No — the phone screen stays
on while mirroring, because that is what Android lets an app capture without
root.

## Limits

- Same network only. There is no relay, nothing goes through a server, and the
  two devices must be able to reach each other directly.
- No audio.
- The lock screen and apps that block capture (`FLAG_SECURE`, most banking
  apps) show as black.
- One phone at a time.

## Licence

GPL-3.0. See [LICENSE](LICENSE).
