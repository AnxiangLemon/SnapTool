## Ultra-Low Idle Memory & Zero-Copy Capture ⚡

This maintenance release builds on [v1.2.0](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.2.0) with a focused memory-footprint overhaul — cutting peak capture allocation, eliminating post-capture/post-scroll heap retention, deferring GDI+ startup, and compacting idle memory to **~0.2 MB Working Set / ~1.9 MB Private Memory** while remaining a **~367 KB single-file native Win32/C++17 executable**.

### Highlights

- ⚡ **Zero-Copy Virtual Desktop Capture**: `ScreenCaptureData` now reads directly from the 32bpp `DIBSection` buffer (`pBits`) instead of duplicating the entire virtual desktop into an extra pixel `std::vector`, cutting capture peak memory and copy overhead.
- 🧹 **Complete Heap Buffer Release After Capture & Scroll Stitch**:
  - `ScreenCaptureData::Reset()` now releases `windowRects` vector capacity immediately alongside `DeleteObject(hBitmap)`.
  - `CaptureOverlay::Close()` swaps out annotation vectors, redo stacks, toolbar/color/size layout vectors, and toast strings instead of keeping allocated capacity alive.
  - `ScrollStitcher::Reset()` and `ScrollCaptureSession::Close()` now reset the stitcher and swap out `m_pixels`, `m_prevFrame`, and `m_liveFrame`, fixing permanent multi-ten-MB retention after scrolling captures.
  - `PinWindow::~PinWindow()` releases instance tracking capacity when the last pin window closes.
- 🚀 **Lazy GDI+ Startup**: `GdiplusStartup` is deferred until the first capture, scrolling capture, or clipboard pin instead of initializing eagerly in the background tray process.
- 🪶 **Debounced Idle Heap Compaction & Working-Set Trimming**: After cold start or 1.5 s after closing overlays/scroll sessions/dialogs/last pin, SnapTool compacts all process heaps (`HeapCompact`) and trims its idle working set (`SetProcessWorkingSetSize(-1, -1)` when no pin windows are open).
- 📋 **Resilient Clipboard Access & Regression Test**: Added automatic short retry (`OpenClipboardWithRetry`) when external clipboard managers briefly hold the clipboard lock, plus a new `--selftest` regression check verifying full buffer release and idle memory trimming.

---

## 更新说明（简体中文）⚡

本维护版本基于 [v1.2.0](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.2.0) 推出，重点针对**后台常驻内存与工作集占用**进行深度优化，继续保持 **约 367 KB 纯原生 Win32/C++17 单文件、零第三方 DLL 依赖**，将空闲常驻占用压低至 **约 0.2 MB 工作集 / 约 1.9 MB 私有内存**：

- ⚡ **全屏截屏零拷贝复用 DIBSection**：`ScreenCaptureData` 直接复用 32bpp `DIBSection` 底层像素指针（`pBits`），移除整屏像素 `std::vector` 重复拷贝，显著降低截屏瞬间峰值内存。
- 🧹 **截图 / 长截图 / 贴图结束彻底归还堆内存**：
  - `ScreenCaptureData::Reset()`、`CaptureOverlay::Close()`、`PinWindow::~PinWindow()` 通过 `swap` 彻底释放窗口列表、标注栈、撤销栈及 UI 布局缓存容量。
  - 修复 `ScrollCaptureSession::Close()` 未重置拼接器的问题，`ScrollStitcher::Reset()` 改用 `swap` 释放 `m_pixels` / `m_prevFrame` / `m_liveFrame`，彻底解决长截图完成后数十 MB 内存长期驻留的问题。
- 🚀 **GDI+ 按需延迟初始化**：将 `GdiplusStartup` 从程序启动移至首次截图、长截图或剪贴板贴图时按需启动，托盘静默待机更轻量。
- 🪶 **空闲自动堆压缩与工作集整理**：在冷启动及每次截图、长截图、快捷键弹窗或最后一个贴图关闭后的 1.5 秒空闲防抖后，自动执行进程堆压缩（`HeapCompact`）；无贴图窗口时自动整理工作集（`SetProcessWorkingSetSize`）。
- 📋 **剪贴板重试保护与自测回归**：为 `OpenClipboard` 增加短暂重试（避免剪贴板管理器瞬时抢占导致复制/读取失败），并在 `--selftest` 中新增缓存释放与内存整理回归校验。

### Full Changelog
**Full Changelog**: https://github.com/AnxiangLemon/SnapTool/compare/v1.2.0...v1.2.1
