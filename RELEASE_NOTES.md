## Scrolling Capture Reliability & Recovery Fix 📜

This maintenance release builds on [v1.2.1](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.2.1) to resolve an issue in scrolling capture where longer pages could trigger false **"滚动过快，请慢一点"** ("Scrolling too fast") errors and lose all subsequent content.

### Highlights

- 🛡️ **Auto-Scroll Stall Protection & Recovery**: When `PerformAutoScrollStep` encounters `MatchFailed`, it no longer keeps sending downward wheel events (`-3 * WHEEL_DELTA`) that push the viewport past the overlap window. It now pauses to wait for smooth scrolling/rendering to settle, attempts small upward recovery steps (`+1 * WHEEL_DELTA`), and automatically pauses with a clear resume prompt if recovery fails.
- ⚙️ **Adaptive Auto-Scroll Step & Faster Manual Polling**: Auto-scroll wheel step size (`1..3` notches at `240ms`) now adapts to selection height and measured `dy`, while manual scroll polling interval is tightened from `120ms` to `80ms` for higher motion tolerance.
- 📌 **Dynamic Sticky Header/Footer Fallback**: `ScrollStitcher::MatchFramesWithSticky` adds texture verification for `DetectStickyTop` and falls back to real-time or raw sticky bands when primary `min` clamping fails—fixing misdetections when floating headers/toolbars appear mid-scroll.
- 🚀 **Long-Canvas Backtracking & Deduplication**: `FindFrameInCanvas` now uses adaptive coarse steps (`4..12` px) on long canvases (`> 2000px`), fixes sparse/white-background false rejections, and deduplicates consecutive identical failed frames (`m_lastFailedFrame`) to prevent blocking the UI timer thread.
- 🎯 **Improved Coarse/Fine Matching Recall**: Expanded coarse search sampling (`96` cols × up to `72` rows, up to `16` candidates with positive-direction quota), tightened horizontal scrollbar exclusion (`36px`), capped `minOverlap` at `120px`, and refined `beatsZero` for high-correlation (`NCC >= 0.82`) sparse frames.
- 🧪 **Regression Tests**: Added `--selftest` cases covering mid-scroll dynamic sticky headers, failed-frame deduplication with upward recovery, and multi-screen backtracking on `> 3000px` canvases.

---

## 更新说明（简体中文）📜

本维护版本基于 [v1.2.1](https://github.com/AnxiangLemon/SnapTool/releases/tag/v1.2.1) 推出，重点修复**长截图在图片变长后容易误报“滚动过快”并导致后续内容全部丢失**的问题：

- 🛡️ **自动滚动失配保护与自动回退找回**：修复 `PerformAutoScrollStep` 在匹配失败（`MatchFailed`）后仍继续向下发送滚轮导致画面彻底滚飞的缺陷。现在首次失配会暂停滚轮等待平滑滚动/页面渲染稳定，随后尝试 `+1` 格小步上滚找回重叠区；连续失配则自动暂停滚动并提示“滚动过快已暂停，请上滑接续”，避免后续内容丢失。
- ⚙️ **自适应自动滚动步长与更快手滚采样**：自动滚动支持按选区高度与实际滚动位移 `dy` 自适应调节滚轮格数（`1..3` 格，`240ms` 间隔）；手动滚动轮询间隔由 `120ms` 提升至 `80ms`，大幅提升快速手滚容错率。
- 📌 **动态吸顶 / 吸底固定栏回退识别**：为顶部固定栏增加纹理校验避免纯白留白误判，并在主匹配失败时自动回退尝试当前帧实时固定栏与历史稳态固定栏，解决网页下拉一段后才出现悬浮吸顶栏导致的卡死失配。
- 🚀 **长画布回滚性能与失配静止去重**：优化 `FindFrameInCanvas` 在画布超过 `2000px` 后的自适应粗搜步长（`4..12px`），修复白底稀疏页面中位误差阈值误杀找回的问题；新增失配帧去重（`m_lastFailedFrame`），停留在失败画面时不反复扫描全画布阻塞 UI 线程。
- 🎯 **增强大位移与重复纹理匹配召回**：粗搜采样提升至 96 列 × 最多 72 行、候选点增至最多 16 个并保证正向候选配额，右侧滚动条避让留白扩至 `36px`，优化大窗口 `minOverlap` 上限与高相关性（`NCC >= 0.82`）稀疏帧门限。
- 🧪 **新增回归自测**：在 `--selftest` 中新增「滚动中途动态出现吸顶栏 + 失配静止去重 + 上滑恢复」以及「`> 3000px` 长画布跨多屏回滚重定位」回归校验。

### Full Changelog
**Full Changelog**: https://github.com/AnxiangLemon/SnapTool/compare/v1.2.1...v1.2.2
