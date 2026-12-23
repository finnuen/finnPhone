# finnPhone wire protocol 1

Two programs speak this: `finnPhone.exe` (Windows, the listener) and
`finnPhone.apk` (Android, always the dialer). Nothing on the phone ever accepts
an inbound connection.

All headers are ASCII, one line each, terminated by a single `LF`. Binary data
starts only after a header line has been read. Floats are decimal text.

| Port | UDP/TCP | Purpose |
| --- | --- | --- |
| 5320 | UDP | discovery broadcast, PC → phone |
| 5321 | TCP | control: auth, screen size, commands, input |
| 5322 | TCP | video: H.264 access units, phone → PC |
| 5323 | TCP | tether: SOCKS5 for the phone's traffic |
| 5324 | TCP | input helper over USB - reserved: the tunnel maps it, but input goes through the control link |

Every connection carries its own authentication. The phone opens the control
connection first and gets a session id (`sid`) which the other connections
present.

## Discovery

The PC broadcasts to `255.255.255.255:5320` and to each adapter's directed
broadcast every two seconds:

```
FINNPHONE 1 <name-b64> <tcp-port> <proto>
```

`name-b64` is the computer name, base64 of UTF-8. `proto` is `1`. The phone
takes the packet's source address as the PC's address and ignores its own
broadcasts.

Over USB the phone does not wait for a broadcast: it tries `127.0.0.1:5321`
first, which answers only when `adb reverse` has been set up by the PC.

## Control (5321)

The phone speaks first:

```
HELLO 1 <name-b64> <nonce-hex> <auth>
```

- `nonce-hex` is 16 random bytes.
- `auth` is either `pin:<6 digits>` (first pairing) or
  `hmac:<hex HMAC-SHA256(token, nonce)>`.
- `name-b64` is the phone's model, base64 of UTF-8.

The PC answers one of:

```
WELCOME 1 <sid-hex> <pc-name-b64> VPORT <n> TPORT <n> [TOKEN <token-hex>]
DENY <reason>
```

`reason` is one of `pin`, `auth`, `busy`, `proto`, `locked`. `VPORT` and `TPORT`
are the video and tether ports, so the phone never guesses. `TOKEN` is present
only when the phone authenticated with the PIN; the phone stores it and uses
the HMAC form from then on.

After `WELCOME` the phone may send at any time:

```
SIZE <w> <h> <rotation> <dpi>     screen geometry, degrees 0/90/180/270
PING                              every 5 s, PC answers PONG
```

The PC may send at any time:

```
PING
PONG
KEYFRAME                          ask the phone for an IDR now
STOP <reason>                     the PC is ending the session
```

Control commands, PC → phone, coordinates are normalised to
`0.0`–`1.0` of the screen:

```
TAP <x> <y>
SWIPE <x1> <y1> <x2> <y2> <ms>
SCROLL <x> <y> <direction>       direction > 0 scrolls down
KEY <back|home|recents|notifications>
TEXT <text-b64>                  appended to the focused field

CAM ROTATE                      turn the camera picture a quarter clockwise
CAM CROP                        next crop preset: full, 16:9, 1:1, 4:3
CAM LENS                        front lens <-> back lens
CAM ZOOM <ratio>                digital zoom, 1.0 is none
CAM ZOOMIN / CAM ZOOMOUT / CAM ZOOMRESET
```

`TAP`, `SWIPE` and `SCROLL` become real gestures through the phone's
`AccessibilityService`; `KEY` uses the accessibility global actions; `TEXT` sets
the focused editable node's text to its own text plus the new characters.

## Video (5322)

The phone connects and identifies:

```
VIDEO 1 <sid>
```

The computer answers with one line before any frame arrives:

```
SCALE <max-long-edge>
```

That is its honest decoding capability: 1920 when it has a GPU decoder, 1280
when it does not. The phone picks its capture size from it, so a software-only
computer gets a size its decoder can actually keep up with. A phone that does
not see the line falls back to 1920 over the cable and 1280 over Wi-Fi.

```
uint32 le  payload length      (everything after this field)
uint8      flags               1 = keyframe
uint32 le  width
uint32 le  height
bytes      Annex-B access unit
```

The first payload after connecting and every payload flagged `1` must include
the SPS and PPS the decoder needs. The PC asks for one with `KEYFRAME` when it
has no picture yet or after it has dropped frames.

A new resolution arrives as a new width/height pair on any packet; the PC
re-creates its decoder when they change.

The same stream carries the camera when the phone sends a lens instead of the
screen: same header, same encoder settings. The computer cannot tell the two
apart, so nothing on its side changes.

## Files

Files travel both ways on the control connection. The sender writes one line,
then exactly the announced number of raw bytes; the receiver's line reader must
not read ahead, or the first bytes of the file are lost.

```
FILE <name-b64> <size>     <size> raw bytes follow on this connection
FILESAVED <name-b64>      the phone wrote the file (PC -> phone)
FILEFAIL <name-b64>       the phone could not write it
```

The name is a relative path with `/` separators and the receiver creates the
folders. The phone writes under `Download/finnPhone` through MediaStore; the PC
writes into the folder chosen once for received files.

## Tether (5323)
Standard SOCKS5 (RFC 1928) with username/password authentication (RFC 1929):
the username is the `sid`, the password is `finnphone`. The phone's tunnel
(`hev-socks5-tunnel`) is configured with `socks5.udp: 'tcp'`, so UDP travels
inside the same TCP stream using the hev "UDP in TCP" extension:

- request `CMD = 0x05` (FWD UDP) opens the UDP carrier;
- each datagram is `uint16 le datalen`, `uint8 hdrlen`,
  `ATYP + DST.ADDR + DST.PORT`, then the data.

## Versioning

The leading `1` after the verb is the protocol version. A peer that sees a
version it does not know answers `DENY proto` and stops reading.
