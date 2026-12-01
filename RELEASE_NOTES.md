## Native Offline OCR, Paste-as-File & Custom Hotkeys ✨

This release builds on [v1.1.2](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.1.2) with **Windows 10/11 native offline OCR**, **direct PNG file pasting in File Explorer**, a **custom global hotkey recorder**, **clipboard pinning**, **pin click-through mode**, **Shift-constrained drawing**, **quick save**, and **bilingual documentation** — all while remaining a **single ~365 KB native Win32/C++17 executable with zero third-party DLL dependencies**.

### Highlights

- 🔍 **Native Offline OCR (Windows 10/11)**: Press `O` or click the **OCR** button on the capture toolbar (and right-click **识别文字 (OCR)** on any pinned window) to recognize text offline using Windows built-in `Windows.Media.Ocr` and copy it directly to the clipboard. Small selections are automatically upscaled 2× for better accuracy, and redundant spaces between CJK characters are cleaned automatically.
- 🛡️ **Zero-Crash Legacy Compatibility**: OCR is loaded 100% dynamically via `combase.dll` (`RoInitialize` / `RoGetActivationFactory`). On Windows 7, Windows Server, or stripped-down systems without WinRT OCR components, the OCR entry is silently hidden with zero missing-DLL errors.
- 📁 **Paste Screenshots Directly as `.png` Files**: Copying any screenshot (region capture, scrolling long screenshot, or pinned image) now writes both `CF_DIB` bitmap data and `CF_HDROP` file paths (`Preferred DropEffect = Copy`). Paste normally as an image in chat apps/documents, or right-click **Paste** (`Ctrl+V`) as a `.png` file on the Desktop / File Explorer. Temporary files are automatically managed in `%TEMP%\SnapTool\` (rolling last 10 captures).
- ⌨️ **Custom Global Hotkey Recorder**: Open **Tray Menu → 快捷键设置 → 自定义快捷键...** to record any custom shortcut (e.g., `Ctrl + 1`, `Ctrl + Q`, `F2`, `PrintScreen`) in a DPI-aware modal dialog. Using non-`Alt` shortcuts avoids Windows closing right-click context menus when pressing `Alt`. Unsafe bare keys (such as bare letters or `Shift + Letter`) are rejected automatically, and custom bindings persist cleanly in `config.ini`.
- 📌 **Pin Directly from Clipboard (Images & Text)**: Added **剪贴板贴图（图片/文字）** to the tray menu — pin existing clipboard bitmaps (`CF_DIB` / `CF_BITMAP`), copied image files (`CF_HDROP`), or render copied plain text into a clean floating card on your desktop.
- 👻 **Pin Window Click-Through Mode**: Right-click any pinned window → **开启鼠标穿透** to let mouse clicks pass through to underlying apps (automatically switches to semi-transparent with an amber border indicator). Restore all click-through pins anytime via **Tray Menu → 取消贴图鼠标穿透**.
- 📐 **Shift-Constrained Selection & Annotations**: Hold `Shift` while dragging a selection box, rectangle, or ellipse to lock a 1:1 square/circle; hold `Shift` while drawing an arrow to snap cleanly to 0° / 45° / 90° angles.
- 💾 **Remember Last Save Directory & Quick Save (`Ctrl+Shift+S`)**: `Ctrl + S` now remembers and reuses your last save folder across sessions. Press `Ctrl + Shift + S` in capture mode or on any pinned window to save directly to the last folder without a dialog, with a tray notification showing the saved path.
- 🎨 **Color Picker HEX / RGB Toggle**: While hovering in capture mode, press `Shift` to toggle the magnifier and `C` copy output between `#RRGGBB` and `rgb(r, g, b)`.
- 🌐 **Bilingual Documentation**: Added English default `README.md` alongside Simplified Chinese `README_CN.md`.

---

## 更新说明（简体中文）✨

本版本基于 [v1.1.2](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.1.2) 推出，继续坚持 **纯 C++17 / 原生 Win32 单文件（约 365 KB）、零第三方 DLL 依赖**，带来 8 项高频实用功能升级：

- 🔍 **Windows 10/11 原生离线 OCR 文字识别**：截图工具栏新增 OCR 按钮（快捷键 `O`），贴图窗口右键菜单同步支持「识别文字 (OCR)」。调用系统内置 `Windows.Media.Ocr` 离线识别中英文并自动复制到剪贴板；小图自动 2 倍放大提升识别率，自动清理中文字符间多余空格。
- 🛡️ **Win7 / 服务器安全兼容**：OCR 通过 `combase.dll` 全动态加载，在 Windows 7 / Windows Server 或精简版系统上自动静默隐藏入口，**绝不弹窗缺 DLL、绝不闪退**。
- 📁 **支持桌面/文件夹右键直接粘贴为 PNG 文件**：复制截图时同时写入 `CF_DIB` 位图与 `CF_HDROP` 文件路径——在聊天/文档软件里依然粘贴为图片，在桌面或资源管理器中右键可直接「粘贴」（或 `Ctrl+V`）为 `.png` 文件。临时文件自动存放于 `%TEMP%\SnapTool\`，滚动保留最近 10 张并自动清理。
- ⌨️ **自定义全局热键录制**：托盘菜单 →「快捷键设置」→「自定义快捷键...」弹出 DPI 自适应录制窗，直接按键即可绑定任意组合（如 `Ctrl + 1`、`F2`、`Ctrl + Shift + Q` 等），彻底解决含 `Alt` 热键导致右键菜单自动关闭的问题。
- 📌 **剪贴板直接贴图（图片 / 文字）**：托盘菜单新增「剪贴板贴图（图片/文字）」，支持把剪贴板里的位图、复制的图片文件，或复制的一段纯文本直接渲染成卡片置顶贴在桌面上。
- 👻 **贴图鼠标穿透模式**：贴图右键菜单新增「开启鼠标穿透」（自动半透明并切换琥珀色边框），点击穿透至底层窗口；托盘菜单会自动出现「取消贴图鼠标穿透」一键恢复交互。
- 📐 **框选与标注按住 `Shift` 锁定正形与方向**：拖拽选区、画矩形/椭圆时按住 `Shift` 锁定 1:1 正方形/正圆；画箭头时按住 `Shift` 吸附 0° / 45° / 90° 方向。
- 💾 **记住上次保存目录 + `Ctrl + Shift + S` 一键快速保存**：`Ctrl + S` 自动记住并沿用上次保存路径；截图态与贴图窗口均支持 `Ctrl + Shift + S` 免弹窗直存 PNG 并弹托盘路径提示。
- 🎨 **取色器 `HEX` / `RGB` 切换**：悬停取色态按 `Shift` 实时切换 `#RRGGBB` 与 `rgb(r, g, b)` 格式，按 `C` 复制对应色值。
- 🌐 **中英双语文档**：`README.md` 升级为默认英文版，并提供 `README_CN.md` 简体中文对照版。

### Full Changelog
**Full Changelog**: https://github.com/AnxiangLemon/SnapTool/compare/v1.1.2...v1.2.0
