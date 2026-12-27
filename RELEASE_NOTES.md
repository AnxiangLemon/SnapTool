## Multi-monitor toolbars and HDR capture

Download **SnapTool.exe** below and run it directly on Windows x64. It remains a single portable file with no third-party DLLs.

- **Keep both toolbars in view.** The toolbar and its options move together above, beside, or inside the selection when space runs out below. Buttons wrap on narrow screens. Moving between displays keeps annotation text at the same size.
- **Reduce overexposure on HDR displays.** Regular and scrolling screenshots now use tone mapping on supported HDR displays. SDR regions retain their original colors. Thanks to [@excoilgun](https://github.com/excoilgun) for [PR #2](https://github.com/AnxiangLemon/SnapTool/pull/2).
- **Keep your work when an export fails.** Retry copying, saving, or pinning without losing the selection. If SnapTool cannot render a mosaic or blur, it stops the export. Finish an active stroke before copying.
- **Edit with less redraw work.** Moving the magnifier or hovering over toolbar buttons updates only the affected area. Scrolling captures allocate canvas memory as they grow, and the preview stays clear of the controls.
- **Recognize larger images.** Offline OCR scales its input to the system limit without resizing the original image. You can also redo edits with `Ctrl + Shift + Z` or `Ctrl + Y`.

## 多屏工具栏与 HDR 截图

下载下方的 **SnapTool.exe** 即可在 Windows x64 上运行。仍是单文件绿色版，无需安装第三方 DLL。

- **横竖屏混用时，工具栏不再掉出屏幕。** 选区下方空间不足时，主工具栏和属性栏会一起移到上方、侧面或选区内。窄屏自动换行，跨屏移动时标注字号保持不变。
- **改善 HDR 截图过曝。** 普通截图和滚动长截图在支持的 HDR 屏幕上使用色调映射，保留 SDR 区域的原有颜色。感谢 [@excoilgun](https://github.com/excoilgun) 贡献 [PR #2](https://github.com/AnxiangLemon/SnapTool/pull/2)。
- **导出失败后可以重试。** 复制、保存或贴图失败时保留当前内容。马赛克或模糊合成失败时停止导出。画笔尚未松开时会提示先完成标注。
- **减少重绘和长图内存开销。** 移动放大镜、悬停工具栏时只刷新相关区域。长截图画布随拼接进度申请内存，预览会避开控制条。
- **大图也能使用离线 OCR。** 识别前按系统支持的尺寸等比缩小副本，保留原图尺寸。新增 `Ctrl + Shift + Z` 重做，原有的 `Ctrl + Y` 仍然可用。

[Full changelog · 完整变更记录](https://github.com/AnxiangLemon/SnapTool/compare/v1.4.0...v1.5.0)
