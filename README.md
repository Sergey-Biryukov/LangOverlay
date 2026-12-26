# LangOverlay

A tiny Windows tray app that shows a large, semi-transparent indicator of the current keyboard language (UA, EN, …) in the center of the screen for about a second whenever the input language changes.

## Features
- Smooth fade-in / fade-out, rounded dark translucent badge
- Works in regular and modern (UWP) apps, multi-monitor aware, DPI-aware
- Tray menu: start with Windows, interface language (English / Українська / Русский), exit
- No installation, no keyboard hooks — it only watches the active layout

## Download
Get the latest version from the [Releases](https://github.com/Sergey-Biryukov/langoverlay/releases/latest) page and run `LangOverlay.exe`.

## Build
Linux (mingw-w64): `./build.sh` — builds `LangOverlay.exe` and the Ukrainian-only `LangOverlayUA.exe` (`-DUA_ONLY`)
