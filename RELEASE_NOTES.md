## Enhanced Privacy Redaction: Rectangle Mosaic & Gaussian Blur ✨

This release builds on [v1.3.0](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.3.0) to upgrade the privacy redaction tool with **Rectangle Region Selection** and **Gaussian Blur**, while keeping the single-file executable lightweight (~400 KB) and zero-dependency.

### Highlights

- 🟦 **Rectangle Region Redaction**: Switch between **Freehand Brush** and **Rectangle Region** directly in the Mosaic secondary property bar. Drag to cleanly redact blocks of text, keys, phone numbers, or chat messages with pixel-accurate edges (hold `Shift` for a 1:1 square).
- 💧 **Native Gaussian Blur**: Added a pure C++, zero-dependency **3-Pass O(1) Sliding-Window Gaussian Blur** engine (with padded sampling to eliminate edge seams and automatic 2× bilinear downsampling for smooth 60fps dragging on large/4K regions). Works seamlessly with both **Freehand Brush** (anti-aliased round `TextureBrush` strokes) and **Rectangle Region**.
- 🔄 **Live Style Switching & Full Editing**:
  - Select any existing mosaic/blur annotation and click the **Pixelate / Blur** toggle in the property bar to switch styles in place with full Undo/Redo support.
  - Rectangle redactions support click-inside dragging, 8-handle resizing (`Shift` locks square), 3 strength levels, arrow-key nudging, and `Delete`/`Backspace` removal.
- 🧪 **Regression Tests**: Added `--selftest` cases covering rectangle mosaic, rectangle/brush Gaussian blur rendering, hit-testing, handle resizing, and smooth edge-transition verification.

---

## 更新说明（简体中文）✨

本版本基于 [v1.3.0](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.3.0) 推出，重点升级截图隐私打码能力（回应 [#1](https://github.com/AnxiangLemon/SnapTool/issues/1)），在保持单文件约 400 KB、零外部依赖与主工具栏极简布局的前提下，新增**矩形框选打码**与**高斯模糊**：

- 🟦 **新增「矩形框选」打码形态**：点击「马赛克 / 高斯模糊」工具后，可在二级属性栏自由切换 **涂抹区域 / 矩形框选**；拖拽拉框即可一次性整齐遮挡大段文字、手机号、密钥或聊天记录，边缘精准裁剪不溢出（按住 `Shift` 锁定 1:1 正方形）。
- 💧 **新增「高斯模糊」效果**：纯 C++ 实现零依赖 **3-Pass O(1) 滑动窗口高斯模糊**引擎（外扩采样消除边界色差，大面积拖拽自动 2× 双线性降采样确保高分屏下流畅 60fps），同时支持 **涂抹模糊**（圆润抗锯齿笔触）与 **矩形模糊**。
- 🔄 **原地无损切换与完整二次编辑**：
  - 选中已绘制的打码标注后，可在二级属性栏一键实时切换 **像素马赛克 / 高斯模糊** 或 **3 档颗粒与模糊强度**，并完整接入快照撤销/重做（`Ctrl+Z` / `Ctrl+Y`）。
  - 矩形打码画完后支持点击内部整体拖动、8 手柄自由缩放、方向键微调及 `Delete` / `Backspace` 删除。
- 🧪 **补充回归自测**：在 `--selftest` 中新增矩形马赛克、矩形/涂抹高斯模糊渲染及黑白阶跃边缘平滑过渡与边界隔离验证。

### Full Changelog
**Full Changelog**: https://github.com/AnxiangLemon/SnapTool/compare/v1.3.0...v1.4.0
