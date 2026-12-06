# Echo Client Architecture & File Index

## 1. Overview

Echo is a lightweight, server-authoritative voice, live streaming, and chat client built with C++20 and Qt 6 (Windows static MSYS2 UCRT64 & Linux). It avoids excessive class abstractions, favoring procedural, header-only modules where Qt subclassing is not strictly required.

For the complete TCP/UDP API, wire fields, response events, and event diagrams,
see [API_REFERENCE.md](API_REFERENCE.md).

---

## 2. Core Entry & Window Management

- **[main.cpp](../main.cpp)**
  - Application entry point.
  - Initializes ASN.1 definitions (`ChatProtocol.asn`).
  - Reads configuration (`config.ini`) and loads startup theme.
  - Registers ASN.1 response event dispatcher.
  - Configures application identity, branding, and taskbar icon (`logo_small.ico`).

- **[mainwindow.h](../mainwindow.h)** / **[mainwindow.cpp](../mainwindow.cpp)**
  - Frameless main window container with custom draggable titlebar.
  - Instantiates `QSplitter` layout: `side_bar` (left), `main_area` (center), and `chat_area` (right).
  - Handles auto-reconnect timer (3s interval), maintaining previous voice channel.
  - Persists and restores window geometry, maximized state, and splitter sizes via `config.ini`.
  - Implements dynamic theme hot-reloading (`set_ui_style()`).
  - Clears preview image cache on exit (`closeEvent` and destructor).

---

## 3. Data Types (`common/`)

- **[common/types.h](../common/types.h)**
  - Defines core enumerations: `ASN1_EVENT`, `ASN1_RESPONE_EVENT`, `MESSAGE_TYPE`, `VOICE_PACKET_TYPE`.
  - Defines data structs: `server_t`, `room_t`, `voice_user_t`, `chat_message_t`, `user_info_t`, `member_item_t`, `role_t`, `user_role_item_t`.
  - Implements natural sorting helper `natural_sort_less_than` using `QCollator` with numeric mode enabled.

---

## 4. Utility Modules (`utils/`)

- **[utils/config.h](../utils/config.h)** / **[utils/config.cpp](../utils/config.cpp)**
  - Thread-safe configuration manager with `QReadWriteLock`.
  - Manages audio settings, default port (`5555`), theme selection, saved servers, per-server room passwords, and per-server user volumes (`[servers/serverX/user_volumes]`).
  - Implements non-blocking `write_config_async()` via `QThreadPool` with atomic generation counter to coalesce rapid writes (e.g. slider drags).
  - Keeps synchronous `write_config()` exclusively for application shutdown.

- **[utils/udp_crypto.h](../utils/udp_crypto.h)**
  - Header-only RFC 8439 ChaCha20-Poly1305 AEAD implementation for per-room UDP voice & stream encryption (`udp_encrypt_packet`, `udp_decrypt_packet`).

- **[utils/asn1_parser.h](../utils/asn1_parser.h)**
  - Wrapper around `libtasn1`.
  - `ClientNetworkWorker`: Dedicated network thread managing `QTcpSocket` / `QSslSocket`.
  - Implements ASN.1 tree parsing, DER encoding, integer sign-extension handling, and chunk decoding.

- **[utils/theme.h](../utils/theme.h)**
  - Theme engine driving 10 visual styles via `global_values.ini` key-value pairs.
  - Substitutes `${token}` placeholders into `.qss` template stylesheets at runtime.
  - Provides dynamic SVG and PNG colorization (`colored_svg`, `colored_png`).

- **[utils/markdown_helper.h](../utils/markdown_helper.h)**
  - Parses Markdown syntax for chat rendering (bold, italic, underline, blockquotes, code blocks, links).
  - Implements `sanitize_markdown_html` to strip unsafe HTML tags (`<script>`, `<iframe>`, `<style>`, `<font>`) and clamp inline font sizes to prevent UI exploits.

---

## 5. Functional Subsystems (`functions/`)

- **[functions/voice.h](../functions/voice.h)**
  - Low-latency UDP voice pipeline running on dedicated `VoiceWorker` and `VoiceUdpWorker` threads.
  - Supports per-room ChaCha20-Poly1305 AEAD encryption (with previous-key fallback during server key rotation) when SSL is enabled.
  - Audio capture via `QAudioSource` (48kHz mono 16-bit PCM) and playback via `QAudioSink` (non-blocking `reset()` teardown).
  - Audio encoding/decoding via `libopus`.
  - Voice Activity Detection (VAD) with decibel threshold calculation and optional real-time 512-pt STFT Wiener noise suppression.
  - Microphone testing facility with audio loopback and 12 FPS throttled meter updates.
  - Per-user volume attenuation stored and retrieved per server.

- **[functions/sound.h](../functions/sound.h)**
  - Sound effect subsystem for `voice_join.wav`, `voice_leave.wav`, `poke.wav`, and `message.wav`.
  - **Windows / macOS:** Main-thread `QSoundEffect` pool with configurable volume and output device.
  - **Linux:** In-memory WAV PCM loader with detached `dlopen("libpulse-simple.so.0")` playback to avoid Qt6 `QSoundEffect` GLib `QSocketNotifier` issues.

- **[functions/stream.h](../functions/stream.h)** / **[functions/stream_audio.h](../functions/stream_audio.h)**
  - Live video streaming pipeline on dedicated `StreamEncoder`, `StreamDecoder`, and `StreamAudioOut` threads.
  - FFmpeg H.264 (`h264_nvenc`, `h264_amf`, `libx264`) and MPEG-4 encoding/decoding with SPS/PPS caching and chunked UDP transport.
  - Synchronized 48kHz stereo Opus stream audio capture (WASAPI loopback on Windows; `libpulse-simple` `@DEFAULT_MONITOR@` on Linux) and playback.

- **[functions/stream_capture_win.h](../functions/stream_capture_win.h)** / **[functions/stream_capture_linux.h](../functions/stream_capture_linux.h)**
  - Platform-specific screen & window capture: DXGI Desktop Duplication + Windows Graphics Capture (WGC) on Windows; X11 `libX11` + `QScreen::grabWindow` and Wayland `xdg-desktop-portal` ScreenCast + PipeWire/GStreamer on Linux.

- **[functions/user.h](../functions/user.h)**
  - Handles authentication, PoW challenge solving, 5s manual reconnect cooldown, admin privilege claiming, member profile querying, and admin moderation (kick, ban/unban, ban list, delete user).

- **[functions/room.h](../functions/room.h)**
  - Room management client handlers: create room, join room, update room, leave room.

- **[functions/role.h](../functions/role.h)**
  - Role management handlers: create role, update role permissions, delete role, assign user roles.

- **[functions/file.h](../functions/file.h)**
  - File transfer pipeline: chunked uploads and downloads.
  - Enforces avatar MIME and magic byte validation (PNG, JPEG, GIF, BMP, WEBP, AVIF).
  - In-memory temporary preview cache management in `%temp%/echo_preview/`.
  - Multi-platform detached file manager opening (`explorer.exe /select,"<path>"`).

---

## 6. User Interface (`ui/`)

- **[ui/chat_area.h](../ui/chat_area.h)**
  - Full chat room view with auto-expanding input, live preview, formatting toolbar, and file drag-and-drop.
  - In-memory sliding window media architecture: holds up to 20 images in RAM, unloading offscreen assets without touching disk.
  - Built-in emoji picker popup with standard UTF-8 emojis.
  - Anti-spam rate limiter (5 messages / 2 seconds).

- **[ui/server_header.h](../ui/server_header.h)**
  - Top header displaying server name, Disconnect, My Profile, Server Users, and Server Menu (`⋯`).

- **[ui/room_view.h](../ui/room_view.h)**
  - Tree-style list of rooms showing occupants, voice user capacity (`X / Y`), password locks, and speaking indicators.

- **[ui/voice_panel.h](../ui/voice_panel.h)**
  - Bottom-left status card showing active voice channel, mute/deafen buttons, and disconnect button.

- **[ui/server_list.h](../ui/server_list.h)**
  - Collapsible sidebar widget listing saved servers for quick reconnect.

- **[ui/toast.h](../ui/toast.h)**
  - Non-intrusive floating notification cards anchored above all dialogs.

- **[ui/popup.h](../ui/popup.h)** / **[ui/popup.cpp](../ui/popup.cpp)**
  - Base modal dialog with background blur and dynamic recentering on window resize/move.

- **[ui/chat_embed.h](../ui/chat_embed.h)**
  - OpenGraph / link preview embed cards rendered inside chat messages with dynamic theme hot-reload.

- **[ui/server_users_panel.h](../ui/server_users_panel.h)**
  - Dockable right-side member roster panel (persisted in `config.ini`) with left-click quick profile and context menu actions (profile, poke, roles, kick, ban, delete user).

- **[ui/stream_picker_popup.h](../ui/stream_picker_popup.h)** / **[ui/stream_viewer.h](../ui/stream_viewer.h)**
  - Stream source picker (Screen, Window, Camera + resolution/FPS/bitrate/audio) and standalone stream viewer window with volume/mute/fullscreen controls.

- **[ui/ban_list_popup.h](../ui/ban_list_popup.h)**
  - Admin dialogs for banning users, viewing/unbanning the server ban list, and permanent cascade user deletion.

- **Dialog Popups:**
  - `ui/connection_popup.h`: Server connection status and errors.
  - `ui/password_popup.h`: Server and room password prompts.
  - `ui/settings_popup.h`: General (Theme, Cache Purge), Voice (Device, VAD, Noise Suppression, Test), Audio (Playback, SFX), Streaming (Encoder, Quality), and About (Version, Qt Version, Updates).
  - `ui/my_info.h`: Current user profile, avatar upload, and uptime.
  - `ui/user_info_popup.h`: Target user profile card displaying assigned roles and moderation actions.
  - `ui/server_users_popup.h`: Full server member roster popup with poke and profile shortcuts.
  - `ui/user_volume_popup.h`: Slider to adjust individual user playback volume.
  - `ui/roles_popup.h` & `ui/user_roles_popup.h`: Role creation and assignment management.
  - `ui/create_room.h` & `ui/room_settings_popup.h`: Room creation and configuration.
  - `ui/claim_admin.h`: Dialog to input initial server setup key.

---

## 7. Packaging & Deployment

- **[deploy_linux.sh](../deploy_linux.sh)**
  - Bundles `Echo`, `ChatProtocol.asn`, `assets/`, `styles/`, non-system shared libraries (`lib/`), Qt6 plugins (`plugins/`), `qt.conf`, and `Echo.desktop` into a portable `dist/Echo-*-linux-x86_64.tar.gz` archive.
