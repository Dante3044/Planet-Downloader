# Milestones: each layer builds and verifies on its own

Rule: a milestone is done only when its check passes **and** all earlier checks still pass.

| # | Layer | Build / check | Exit criteria | Status in this delivery |
|---|---|---|---|---|
| M0 | UI + preview engine | `npm run build`, `npm run dev` | toolbar, sidebar, modals, onboarding work | built, type-checked, main flows click-tested in headless Chromium (preview engine) |
| M1 | libcurl engine | `cmake -S . -B build && ctest --test-dir build` | segmented, no-range, auth, SOCKS5, FTP, rate limit, resume | passing on Linux (also ASan/UBSan, TSan) |
| M2 | Controller, IPC, registration, persistence | same ctest | guard, queue, restart-resume, secrets, delete | passing on Linux |
| M3 | yt-dlp / ffmpeg wrapper | ctest (stand-in yt-dlp) then real tools | real YouTube 2160p mux, MP3/WAV/FLAC, pause/resume | stand-in passes; real yt-dlp+ffmpeg passed once on a local MP4 (MKV, MP3, WAV, FLAC); **real sites, 2160p and pause/resume untested** |
| M4 | Win32 shell + WebView2 | CI artifact | window loads, IPC round-trip, onboarding once | cross-compiled and linked with MinGW; **never run** |
| M5 | Tray, translucency, hotkeys, clipboard, autostart | manual list below | all pass on Win10 22H2 and Win11 | **never run** |
| M6 | Proxy, RAS, VPN gate, sessions | manual list below | | SOCKS5 tested; Windows-specific parts **never run** |
| M7 | Release | code signing, installer | | not started |

## Manual Windows checklist (M4–M6)
1. First launch asks for a username; relaunch never asks again.
2. Win11 22H2+: Acrylic and Mica visible behind surfaces, text opaque. Win10: layered alpha fallback.
3. Minimize and close go to the overflow area; tray menu Open / Add URL / Start-Stop queue / Exit; downloads continue while hidden.
4. Restart Explorer: tray icon returns. Launch twice: first window is focused.
5. Ctrl+Alt+U / Ctrl+Alt+P; a conflicting hotkey shows a warning.
6. Clipboard suggestion appears only when enabled and never starts a download.
7. Autostart entry in HKCU\...\Run appears/disappears with the checkbox.
8. Completed file has Mark-of-the-Web (SmartScreen prompts on an unsigned exe).
9. Non-ASCII user name and folder names work.
10. System proxy with PAC; RAS dial/hang-up; disabling the VPN adapter pauses and re-enabling resumes.
