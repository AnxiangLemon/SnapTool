## Interactive Annotation Editing (WeChat-Style Move & Resize) ✨

This release builds on [v1.2.2](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.2.2) to introduce **full post-draw annotation editing**—no more locked shapes or misplaced step badges!

### Highlights

- 🖱️ **Hover, Select & Drag Any Annotation**: Hovering over any existing annotation (Rect, Ellipse, Arrow, Step 1/2/3, Pen, Highlight, Mosaic, Text) automatically switches to a move cursor—click and drag immediately to reposition, even while a drawing tool is active.
- 📐 **Resize Handles & Endpoint Adjustment**:
  - **Arrows**: Drag start or end control handles to freely adjust length and direction (`Shift` snaps to 45° angles).
  - **Rectangles & Ellipses**: Hit-testing targets only the border (so you can still place step badges or annotations inside), with 8 resize handles when selected (`Shift` locks 1:1 aspect ratio on corners).
  - **Step Badges, Freehand & Mosaic**: Drag directly to reposition; moving a Mosaic stroke dynamically re-samples pixels at its new position.
- ✏️ **Double-Click Text Re-Editing**: Double-click any existing text annotation to edit its content, color, or font size in place.
- 🎨 **Live Property Bar & Keyboard Controls**:
  - Change color or stroke/font size of the selected annotation directly from the floating property bar.
  - Press **Arrow keys** to nudge the selected annotation by `1px` (`Shift + Arrow` for `10px`), or press `Delete` / `Backspace` to remove it (step numbering automatically adjusts).
- ↩️ **Full Snapshot Undo/Redo**: Upgraded Undo/Redo (`Ctrl+Z` / `Ctrl+Y`) to state snapshots so moves, resizes, style changes, text edits, and deletions are all cleanly reversible, with complete heap cleanup on close.
- 🧪 **Regression Tests**: Added `--selftest` unit tests covering hit-testing, handle detection, and translation across all annotation types.

---

## 更新说明（简体中文）✨

本版本基于 [v1.2.2](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.2.2) 推出，重点解决「标注画完后位置固定、偏移难以调整」的痛点，新增**微信截图风格的标注二次编辑能力**：

- 🖱️ **悬停即选中、按下即拖动**：鼠标移到任意已绘制标注（矩形、椭圆、箭头、序号标记 1/2/3、画笔、荧光笔、马赛克、文字）上时，光标自动切换为移动手势并显示高亮提示，按下即可直接拖动调整位置（即使当前仍处于标注工具态也无需切换）。
- 📐 **控制手柄拉动与端点微调**：
  - **箭头**：选中后两端显示控制圆点，可随时拉动起点或终点调整指向与长度（按住 `Shift` 支持 45° 吸附）。
  - **矩形 / 椭圆**：精准命中边框轮廓（框内空白处点击不会误选，方便继续在框内打序号或画标注），选中后支持 8 个手柄自由缩放（拉四角按住 `Shift` 保持正方形/正圆）。
  - **序号标记 / 画笔 / 荧光笔 / 马赛克**：可直接整体拖动（马赛克移动后自动对新位置实时重新采样打码）。
- ✏️ **双击文字原地重编辑**：双击已有文字标注即可重新打开输入框修改内容、字号和颜色。
- 🎨 **属性栏实时改色改粗细 & 键盘微调**：
  - 选中标注后可直接通过二级属性栏实时修改颜色和粗细/字号。
  - 选中状态下支持 **方向键** `1px` 微调（`Shift + 方向键` 移动 `10px`），按 `Delete` / `Backspace` 删除选中标注（删除序号后自动续接编号）。
- ↩️ **完整快照式撤销/重做与内存清理**：升级撤销/重做（`Ctrl+Z` / `Ctrl+Y`）为完整状态快照栈，移动、缩放、改色、改字、删除全部可精准撤销与重做；同时优化字体句柄切换与关闭时的堆内存彻底释放，无内存与 GDI 泄露。
- 🧪 **新增回归自测**：在 `--selftest` 中补充矩形、椭圆、箭头、序号、画笔、文字的命中检测、手柄检测与平移单元测试。

### Full Changelog
**Full Changelog**: https://github.com/AnxiangLemon/SnapTool/compare/v1.2.2...v1.3.0
