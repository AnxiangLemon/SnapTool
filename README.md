# SnapTool

**English** | [简体中文](README_CN.md)

[![Release](https://img.shields.io/github/v/release/AnxiangLemon/SnapTool?color=0078D4)](https://github.com/AnxiangLemon/SnapTool/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/AnxiangLemon/SnapTool/total?color=brightgreen)](https://github.com/AnxiangLemon/SnapTool/releases)
[![Build](https://github.com/AnxiangLemon/SnapTool/actions/workflows/build.yml/badge.svg)](https://github.com/AnxiangLemon/SnapTool/actions/workflows/build.yml)
![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4)
![License](https://img.shields.io/badge/license-MIT-green)

SnapTool is an open-source Windows screenshot tool built with C++17 and native Windows APIs (Win32 / GDI+ / DWM). It ships as a **single executable of about 0.4 MiB with no third-party DLL dependencies**.
Smart window capture, scrolling long screenshots, native offline OCR, rich annotations, and desktop pinning — all in one portable executable ready to run out of the box.

## Download

- **Direct Download**: [SnapTool.exe (Latest Release)](https://github.com/AnxiangLemon/SnapTool/releases/latest/download/SnapTool.exe)
- **All Releases & Changelogs**: [GitHub Releases](https://github.com/AnxiangLemon/SnapTool/releases)

> Run the portable `.exe` directly. We recommend Windows 10 / 11 x64. SnapTool also supports Windows 7 / Server and hides the OCR controls on systems without native OCR support.

## Demo

| Smart Capture & Annotations | Scrolling Long Screenshot |
| :---: | :---: |
| ![Capture & Annotations](assets/demo-capture.gif) | ![Scrolling Long Screenshot](assets/demo-scroll.gif) |

| Native Offline OCR | Desktop Pinning & Click-Through |
| :---: | :---: |
| ![Offline OCR](assets/demo-ocr.gif) | ![Desktop Pinning](assets/demo-pin.gif) |

## Features

- **Window selection** highlights visible windows on hover using DWM. Click a window or drag to capture any region. Hold `Shift` for a square and fine-tune the selection with eight handles or the arrow keys.
- **Multi-monitor toolbars** scale to the display containing most of the selection (Per-Monitor DPI V2). When space runs out below, both bars move together above, beside, or inside the selection. Buttons wrap on narrow screens. Moving between displays preserves annotation text size.
- **HDR capture** uses tone mapping on supported HDR displays to reduce overexposure in regular and scrolling screenshots while preserving SDR regions.
- **Scrolling Long Screenshot**: Press `L` or click the scroll-capture button after selecting a region. Powered by a **pure C++ zero-dependency stitching engine** supporting both manual mouse-wheel scrolling and one-click auto-scroll (auto-stops at the bottom), automatic sticky header/footer removal, and live side preview.
- **Native Offline OCR (Windows 10/11)**: Press `O` or click the OCR button (also available in pin window right-click menu) to recognize text offline using Windows built-in `Windows.Media.Ocr` and copy directly to clipboard. Dynamically loaded via `combase.dll` so older systems (Windows 7 / Windows Server) degrade silently without missing-DLL errors.
- **Paste as Image or PNG File**: Copying a screenshot writes both `CF_DIB` bitmap data and `CF_HDROP` file paths (auto-managed in `%TEMP%\SnapTool\`, rolling last 10 files) — paste directly as an image in chat/documents, or right-click **Paste** as a `.png` file on the Desktop / File Explorer.
- **Annotation Tools**: Rectangle, Ellipse, Arrow (hold `Shift` to constrain squares, circles, and 0°/45°/90° arrows), Freehand Pen, Translucent Highlighter, True Pixel Mosaic & Gaussian Blur (both freehand brush and rectangle region modes), Auto-incrementing Step Numbers, and Multiline Text (full IME support), with post-draw move/resize editing, 3 stroke/font/blur levels, 8 color presets, and Undo/Redo.
- **Pixel Magnifier & Color Picker**: Live 11×11 zoomed pixel grid with coordinates and color value; press `Shift` to toggle between `#RRGGBB` and `rgb(r, g, b)` and press `C` to copy.
- **Desktop Pinning & Click-Through**: Press `T` to pin captures (including annotations or long screenshots) as always-on-top floating windows, or pin images/text directly from the clipboard via the tray menu. Supports zooming (`15%–500%`), opacity (`Ctrl + Wheel`), OCR, quick save, and **click-through mode** (restorable from the tray menu).
- **Custom Global Hotkeys & Quick Save**: Built-in presets (`Ctrl+Alt+A`, `Alt+A`, `F1`, `Ctrl+Shift+A`, `PrintScreen`) plus a **Custom Hotkey Recorder** (supports non-`Alt` combos like `Ctrl+1` for capturing context menus). Remembers the last save folder and supports dialog-free quick save (`Ctrl+Shift+S`).

## Shortcuts

| Context | Shortcut | Action |
| --- | --- | --- |
| Global | `Ctrl + Alt + A` (customizable) | Start capture (configure presets or record custom hotkey in tray menu) |
| Hovering | `C` / `Shift` | Copy pixel color / Toggle `HEX` & `RGB` format |
| Selecting | Hold `Shift` + Drag | Constrain selection to 1:1 square |
| Editing | `Enter` / `Ctrl + C` | Finish and copy (supports pasting as image or `.png` file) |
| No drawing tool selected | Drag an annotation / Double-click existing text | Move the annotation / Edit the text |
| No drawing tool selected | Drag / Double-click a blank area inside the selection | Move the selection / Finish and copy |
| Editing | `L` | Enter scrolling long screenshot mode |
| Editing | `O` | Recognize text via native offline OCR (Win10/11) |
| Editing | `T` | Pin selection to desktop |
| Editing | `Ctrl + S` / `Ctrl + Shift + S` | Save As (remembers last folder) / Quick Save to last folder |
| Editing | `Ctrl + Z` / `Ctrl + Y` or `Ctrl + Shift + Z` | Undo / Redo annotation |
| Editing | Hold `Shift` while drawing | Lock square / circle / 45°-snapped arrow |
| Editing | Arrow keys / `Shift + Arrow` | Nudge selection by 1px / 10px |
| Editing | Right-click / `Esc` | Right-click resets selection; right-click (no selection) or `Esc` exits |
| Text Input | `Ctrl + Enter` | Commit text annotation |
| Pin Window | `Wheel` / `Ctrl + Wheel` | Zoom (`15%–500%`) / Adjust opacity |
| Pin Window | `Ctrl + S` / `Ctrl + Shift + S` | Save As / Quick Save |
| Pin Window | Double-click / Middle-click / `Esc` | Copy image / Close pin window |

## Build from Source

### Build with MinGW-w64 (recommended)

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 -RunSelfTest
powershell -ExecutionPolicy Bypass -File .\tests\run.ps1
```

`-RunSelfTest` uses synthetic images. The second command builds and runs the standalone regression tests. Both leave the clipboard intact. The build uses `-Oz` when available and falls back to `-Os`. File size varies with the toolchain.

**Use `-RunDesktopSelfTest` only in a dedicated test environment.** It captures the desktop, opens a pin window, and overwrites the clipboard.

### Build with CMake (MinGW / MSVC)

```powershell
cmake -B build
cmake --build build --config Release
```

> Prebuilt binaries are also available on [Releases](https://github.com/AnxiangLemon/SnapTool/releases) and [Actions](https://github.com/AnxiangLemon/SnapTool/actions).

## Project Structure

```text
├── src/
│   ├── common.h          # Virtual screen capture, DWM window enumeration, clipboard & file saving
│   ├── hdr_capture.h     # HDR capture and tone mapping
│   ├── overlay_layout.h  # Per-monitor toolbar placement, wrapping and button geometry
│   ├── ocr.h             # Dynamically loaded Windows 10/11 native offline OCR (Win7/Server safe)
│   ├── renderer.h        # GDI+ annotation rendering, pixel mosaic, magnifier & vector toolbar icons
│   ├── pin_window.h      # Always-on-top pin window (zoom, opacity, click-through, OCR)
│   ├── scroll_capture.h  # Pure C++ vertical long-screenshot stitching engine & live preview
│   ├── capture_overlay.h # Full-screen double-buffered capture overlay & interaction state machine
│   └── main.cpp          # Entry point, tray menu, custom hotkey recorder, config & self-test
├── tests/                # Standalone regression tests and run.ps1
├── .github/workflows/
│   └── build.yml         # GitHub Actions CI & automated Release publishing
├── build.ps1             # One-click PowerShell build script
├── CMakeLists.txt        # CMake build configuration
├── LICENSE               # MIT License
├── README.md             # English documentation
└── README_CN.md          # Simplified Chinese documentation
```

## License

This project is licensed under the [MIT License](LICENSE).

## Author

**AnxiangLemon**
