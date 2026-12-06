# Third-party notices

## hev-socks5-tunnel 2.20.0

The phone's tunnel is `hev-socks5-tunnel`, vendored unmodified as
`android/app/libs/hev-socks5-tunnel.aar` (four ABIs and the Java binding).

- Copyright (c) heiher
- MIT License — https://github.com/heiher/hev-socks5-tunnel/blob/main/LICENSE
- Source — https://github.com/heiher/hev-socks5-tunnel

The computer side speaks the same SOCKS5 and UDP-in-TCP wire format; that
implementation in `win/src/proxy.cpp` is this project's own, written from the
published protocol description.

## Build and platform dependencies

The Windows SDK, the Android SDK, AndroidX and Compose, Kotlin, Gradle, CMake
and MinGW-w64 are used to build the programs or are provided by the system.
Nothing of theirs is redistributed in a release: a release carries
`finnPhone.exe` and `finnPhone.apk` and nothing else.
