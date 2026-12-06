<p align="center">
  <img src="assets/icons/logo.png" alt="Echo Logo" width="160" />
</p>

<h1 align="center">Echo Client</h1>

<p align="center">
  A lightweight, server-authoritative voice call, live streaming & chat application built with C++20 and Qt 6 (Windows & Linux).
</p>

<img width="1458" height="988" alt="image" src="https://github.com/user-attachments/assets/79e616c5-a264-424e-b590-03370157ef14" />


---

## Why?

I can't wait Teamspeak 6 to update feature like centralize message, stable server (it need to be reinstalled every 2 months to renew the licence). I do love it and use it for a few years now, but for me and my friends that use several communation tools, we only want something simple, lightweight, work out of the box. Back in the old day when Garena still have their own voice chat called AloAlo (the old one), it was simple to use for such simple task. Because of it, I vibed this app (also with brain and sanity) to replicate what I want to have, what are good from Garena and Teamspeak, into this.

---

## Quick Review
- **Doesn't require registering an account to login** (per-server UUID identity)
- **Cross-Platform (Windows & Linux):** Runs natively on Windows (static build) and Linux (X11 & Wayland with PipeWire/PulseAudio).
- **Low-Latency Encrypted Voice & Noise Suppression:** High-performance UDP pipeline with Opus codec (48kHz mono, configurable 16–128 kbps bitrate), VAD, optional real-time STFT Wiener noise suppression, and per-room ChaCha20-Poly1305 AEAD encryption when connected over SSL.
- **Live Streaming (Video + Audio):** Share your screen, application window, or camera with synchronized stereo Opus audio (DXGI/WGC + WASAPI on Windows; X11 + Wayland xdg-desktop-portal + PulseAudio/PipeWire monitor on Linux).
- **Decoupled Architecture:** Talk in one channel while chatting in another without interruption.
- **Privacy & Sliding Window Media:** Chat images are rendered entirely in RAM (up to 20 images buffered) and never written to disk cache. Hard deletion permanently purges message rows and files.
- **Pure QSS Theming & Hot-Reload:** 10+ built-in themes driven by `global_values.ini`. Change themes instantly at runtime without restarting.
- **Granular Permissions, Roles, Room Limits & Moderation:** Power-level hierarchy for channel join and talk powers, per-room voice user capacity limits (`X / Y`), kick, ban/unban, ban list, and full-cascade admin user deletion.
- **Rich Chat:** Live Markdown preview, link embed cards, emoji picker, code blocks, and chunked attachment uploads (up to 10MB).

---

## Building from Source

### Prerequisites

- **Compiler:** MSYS2 UCRT64 GCC 13+ on Windows, or native GCC 13+/Clang on Linux (C++20).
- **Qt Version:** Qt 6.5+ (`core`, `gui`, `widgets`, `svg`, `network`, `multimedia`, plus `dbus` on Linux).
- **Dependencies:**
  - `libtasn1` (ASN.1 DER encoding/decoding. I watched a stream from Tsoding messing around with this, so I tested it out, work so good with TCP than JSON so i use it)
  - `libopus` (Voice & stream audio compression)
  - `FFmpeg` (`libavcodec`, `libswscale`, `libavutil` — H.264/MPEG-4 video encoding/decoding)
  - `zlib`

### Build Instructions

#### Windows (MSYS2 UCRT64)
MSYS2 has moved to **UCRT64** (dropping `mingw64`). Install MSYS2 and use the **MSYS2 UCRT64** shell to install [mingw-w64-ucrt-x86_64-qt6-base](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-qt6-base) and [mingw-w64-ucrt-x86_64-qt6-static](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-qt6-static) (static build). You can use Qt Creator from UCRT64 or build from CLI:

```bash
# 1. Clone repository
git clone https://github.com/yurixahri/echo.git
cd echo

# 2. Run qmake with your UCRT64 static Qt installation
qmake echo.pro -spec win32-g++ "CONFIG+=release"

# 3. Compile
mingw32-make -j$(nproc)
```

The compiled standalone executable will be placed in `release/echo.exe` with bundled assets and styles.

#### Linux (Arch / Ubuntu / Fedora)
Install Qt 6 development packages (`qt6-base`, `qt6-svg`, `qt6-multimedia`), `libtasn1`, `opus`, `ffmpeg`, `zlib`, and optionally `patchelf` (for portable packaging) and `gstreamer` / `gst-plugins-good` + `pipewire` (for Wayland screen capture):

```bash
# 1. Clone repository
git clone https://github.com/yurixahri/echo.git
cd echo

# 2. Build in Release mode
mkdir -p build && cd build
qmake6 ../echo.pro CONFIG+=release
make -j$(nproc)

# 3. (Optional) Package a portable tarball in dist/
cd ..
bash deploy_linux.sh
```

The compiled executable will be placed in `build/echo` (or packaged into `dist/echo-*-linux-x86_64.tar.gz`).

---

## How to Use

1. **Launch Echo:** Run `echo.exe` (Windows) or `./echo` (Linux).
2. **Connect to a Server:** Enter your server IP/domain and port (default `5555`). Toggle SSL if your server runs encrypted.
3. **Voice, Streaming & Audio Settings:** Open Client Settings (gear icon) to configure:
   - Input/output devices, volume, Voice Activity Detection (VAD) threshold, and Noise Suppression.
   - Built-in microphone test with live decibel loopback.
   - Sound effects toggle and volume slider.
   - Live stream encoder, resolution, FPS, and bitrate settings.
4. **Chat, Voice & Live:** Click the phone icon to enter voice, the chat bubble to open channel messaging, and the screen icon in the voice panel to start a live stream.
5. **Config:** All your settings, including your account (your UUID per server), are saved in `config.ini` in the program directory. Keep it safe, or copy it to another machine to keep your identity.
6. **Theme customization:** External QSS files are exposed in `styles/`, so you can clone a theme folder and customize your own styles and colors.

---

## Todo list (if i'm not lazy)

- [x] live streaming (video + audio)
- [x] Linux support (X11 + Wayland)
- [ ] more strictly connection, handshake...

---
## Credits

- **Icons:** Provided by [SVG Repo](https://www.svgrepo.com) under open licenses.
- **Sound Effects:** Provided by [KDE Store (Fresh UI Sound Theme)](https://store.kde.org/p/2328498).

---

## Documentation

- [Full API and protocol reference](docs/API_REFERENCE.md)
- [Client architecture and file index](docs/FILES.md)

---

## License

This project is licensed under the [GNU General Public License v3.0](LICENSE).
