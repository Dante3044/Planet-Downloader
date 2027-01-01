# Planet Downloader (Windows x64)

C++17 + libcurl core, Win32 + WebView2 shell, React UI embedded in the exe. No browser extension.

```
CMakeLists.txt, vcpkg.json        build
native/include, native/src/core   portable engine, queue, IPC, yt-dlp wrapper
native/src/win                    window, tray, translucency, WebView2, DPAPI, RAS, proxy
native/tests                      core tests with local HTTP/SOCKS5/FTP servers
src/                              UI (src/ipc = contract, bridge, browser preview)
scripts/                          make-icons.ps1, fetch-tools.ps1
docs/                             IPC.md, MILESTONES.md
```

## Build on Windows
Requires Visual Studio (C++), vcpkg, Node 22. The workflow `.github/workflows/build.yml` does the same.
```
./scripts/make-icons.ps1
npm ci; npm run build
# extract the Microsoft.Web.WebView2 NuGet package to .deps/webview2
cmake -S . -B build -A x64 -DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static -DPD_WEBVIEW2_DIR="$PWD/.deps/webview2"
cmake --build build --config Release
./scripts/fetch-tools.ps1 -Destination build/Release
```

## Before your first release
- **Logo:** `assets/planet-logo.png` is a redrawn stand-in. Replace it with your original PNG; CI regenerates all icons.
- **Requirements:** Microsoft Edge WebView2 Runtime (preinstalled on Windows 11 and most Windows 10).
- **Data:** `%AppData%\PlanetDownloader\`. Create `portable.flag` next to the exe to use `.\data`.

## Known limits
- Modern VPNs cannot be dialled; the adapter requirement pauses downloads but is not a kill switch.
- The speed limit is shared across direct downloads; yt-dlp jobs get a fixed share when they start.
- System proxy ignores Windows' bypass list (use the app's bypass field).
- WAV/FLAC from lossy online sources do not gain quality.
- Download only content you have the right to download. FFmpeg builds used by the tools script are GPL: review licences before redistributing.
