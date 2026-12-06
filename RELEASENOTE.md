# finnPhone 1.0

- **The phone's screen on the computer, in the phone's own shape**
  The window takes the picture's aspect ratio, so dragging any edge keeps it free
  of black bars, and `F11` fills the screen. The picture is decoded on the GPU
  and scaled there — about a quarter of one core while the screen is moving, and
  nearly nothing when it is still.

- **The mouse and keyboard use the phone**
  A click is a tap, a drag is a swipe, the wheel scrolls. Typing lands at the
  cursor in the focused field, `Ctrl+V` pastes the Windows clipboard into it, and
  `Ctrl+C` brings that field's text back. Back, Home and Recent apps sit in the
  *Phone* menu.

- **The phone gets the computer's internet**
  One tap sends every app through the computer: its cable, its address, its DNS,
  so the phone gets the computer's speed instead of the router's. Losing the
  connection stops the tunnel by itself, so the phone is never left offline.

- **The cable sets itself up**
  Plug the phone in and the app opens its own adb tunnel; nothing is typed. Over
  Wi-Fi it finds the computer on the network instead. A six digit PIN pairs the
  two once, and the phone remembers it afterwards.

- **Sharp text, at about 10 Mbit/s**
  Over the cable the phone captures at 860×1920 and encodes High profile with
  CABAC at about 0.2 bits per pixel per frame, which is what keeps small text
  readable instead of blocky.

- **The link is not encrypted yet**
  It is plain on the local network, guarded by the pairing token. Prefer the
  cable, or a network you trust, until TLS lands.

finnPhone.exe

SHA256: `f38b80ee28e416cdd27f02337e01658bbdb41bc10044a1b5da0646a39061ad07`
Size: 1205766 bytes

finnPhone.apk

SHA256: `97868dc7addd7d557afea73e4676eb4b515010894aad2915e0edba2bc7858524`
Size: 19693995 bytes

<!-- These are the files built from this commit. If anything is rebuilt before
     the release is cut, replace both digests with Get-FileHash of the files
     actually uploaded; a stale hash is worse than none. -->
