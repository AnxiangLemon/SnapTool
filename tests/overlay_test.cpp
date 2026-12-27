// 只读取显示器布局。所有绘制都在内存位图中进行，不打开截图遮罩。
#include "../src/scroll_capture.h"
#include <functional>
// 模拟 ReleaseCapture 同步发送 WM_CAPTURECHANGED，不接管真实鼠标。
static std::function<void()> onRelease;
#define ReleaseCapture() do { if (onRelease) onRelease(); } while (false)
#include "../src/capture_overlay.h"
#undef ReleaseCapture
#include <cassert>

namespace snap {

static bool Contains(RECT outer, RECT inner) {
    return !IsRectEmpty(&inner) && inner.left >= outer.left && inner.top >= outer.top &&
           inner.right <= outer.right && inner.bottom <= outer.bottom;
}

static void CheckGeometry() {
    const RECT left{0, 0, 3120, 1984}, sel{1200, 1400, 2800, 2070};
    auto bar = layout::PlaceToolbar(sel, left, 2, true, true);
    assert(bar.main.top == 1304 && bar.main.bottom == 1384);
    assert(bar.sub.top == 1220 && bar.sub.bottom == 1292);
    assert(bar.main.left == 1626 && bar.main.right == 2800);
    assert(layout::PlaceToolbar({50, 0, 150, 1984}, left, 2, true, true).main.left > 150);
    assert(layout::PlaceToolbar({150, 70, 800, 340}, left, 2, true, true).main.top > 340);
    assert(layout::PlaceToolbar(sel, {-1080, 0, 0, 1920}, 2, true, true).wrap);
    for (RECT work : {left, RECT{3120, 0, 5280, 3768}, RECT{-1080, -600, 0, 1280},
                      RECT{0, -1040, 1920, 0}, RECT{40, 30, 640, 480}}) {
        for (float scale : {1.f, 1.25f, 1.5f, 2.f, 2.5f}) {
            for (bool ocr : {false, true}) for (bool sub : {false, true}) {
                for (LONG x : {work.left, work.right}) for (LONG y : {work.top, work.bottom}) {
                    RECT selection{x - 100, y - 100, x + 100, y + 100};
                    for (RECT area : {work, selection}) {
                        auto b = layout::PlaceToolbar(area, work, scale, ocr, sub);
                        RECT overlap{};
                        assert(Contains(work, b.main));
                        assert(sub ? Contains(work, b.sub) : IsRectEmpty(&b.sub));
                        assert(!IntersectRect(&overlap, &b.main, &b.sub));
                        for (int i = 0; i < (ocr ? 16 : 15); ++i) {
                            auto button = b.Button(i);
                            assert(Contains(b.main, button));
                            for (int j = 0; j < i; ++j) {
                                auto prev = b.Button(j);
                                assert(!IntersectRect(&overlap, &button, &prev));
                            }
                        }
                    }
                }
            }
        }
    }
}

struct OverlayTest {
    static HBITMAP Surface(int w, int h, uint32_t*& pixels) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        void* data = nullptr;
        auto bmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &data, nullptr, 0);
        assert(bmp && data);
        pixels = static_cast<uint32_t*>(data);
        return bmp;
    }

    // 对照整帧渲染，验证局部刷新没有遗留旧放大镜、提示文字或阴影。
    static void CheckPaint() {
        CaptureOverlay o(GetModuleHandleW(nullptr));
        constexpr int w = 1080, h = 840;
        const RECT full{0, 0, w, h};
        uint32_t *src, *dst;
        o.m_screen.vw = w;
        o.m_screen.vh = h;
        o.m_screen.hBitmap = Surface(w, h, src);
        o.m_screen.pixels = src;
        for (int i = 0; i < w*h; ++i) src[i] = 0xff000000 | ((i * 137u) & 0xffffff);
        o.m_backBmp = Surface(w, h, dst);
        o.m_backDC = CreateCompatibleDC(nullptr);
        o.m_srcDC = CreateCompatibleDC(nullptr);
        o.m_backOld = SelectObject(o.m_backDC, o.m_backBmp);
        o.m_srcOld = SelectObject(o.m_srcDC, o.m_screen.hBitmap);
        assert(o.m_backOld && o.m_srcOld);
        o.m_work = o.m_hoverWinRect = o.m_pointerScreen.work = full;
        o.m_scale = o.m_pointerScreen.scale = 1.5f;
        o.m_cursorLocal = {792, 520};
        o.PaintOverlay(full);
        auto prev = PlaceMagnifier(o.m_cursorLocal, o.m_scale, full);
        o.m_cursorLocal = {1060, 819};
        auto next = PlaceMagnifier(o.m_cursorLocal, o.m_scale, full);
        RECT dirty{};
        UnionRect(&dirty, &prev.box, &next.box);
        InflateRect(&dirty, 4, 4);
        auto check = [&](RECT damage) {
            RECT clip{};
            assert(IntersectRect(&clip, &full, &damage));
            o.PaintOverlay(clip);
            GdiFlush();
            std::vector<uint32_t> partial(dst, dst + w*h);
            o.PaintOverlay(full);
            GdiFlush();
            assert(std::equal(partial.begin(), partial.end(), dst));
        };
        check(dirty);

        o.m_phase = CaptureOverlay::Phase::Editing;
        o.m_selRect = {100, 80, w - 100, h - 10};
        o.m_tool = ToolType::Mosaic;
        o.m_selectionScreen = {MonitorFromRect(&o.m_selRect, MONITOR_DEFAULTTONEAREST), full, 1.5f};
        o.ComputeToolbarLayout();
        Annotation blur;
        blur.type = ToolType::Mosaic;
        blur.mosaicMode = MosaicMode::Rect;
        blur.mosaicStyle = MosaicStyle::Blur;
        blur.start = {151, 200};
        blur.end = {352, 360};
        o.m_annotations.push_back(blur);
        blur.start = {412, 630};
        blur.end = {671, 730};
        o.m_annotations.push_back(blur);
        o.PaintOverlay(full);
        for (int index : {0, 5, int(o.m_toolbarBtns.size()) - 1, -1}) {
            o.m_hoverBtnIdx = index;
            check(o.ToolbarDamage());
        }

        // 选区内的按钮只存在于预览层，导出时仍是底图像素。
        auto output = o.RenderSelection();
        assert(output && output->GetWidth() == UINT(RectWidth(o.m_selRect)) &&
               output->GetHeight() == UINT(RectHeight(o.m_selRect)));
        const auto& button = o.m_toolbarBtns.back().rect;
        const int x = (button.left + button.right) / 2, y = (button.top + button.bottom) / 2;
        Gdiplus::Color pixel;
        assert(PointInRect({x, y}, o.m_selRect) && dst[y*w+x] != src[y*w+x]);
        assert(output->GetPixel(x - o.m_selRect.left, y - o.m_selRect.top, &pixel) == Gdiplus::Ok);
        assert(pixel.GetValue() == src[y*w+x]);

        // 涂抹中心拖出画布左侧后，靠近零点的网格仍有一部分可见。
        o.m_selRect = {0, 100, 723, 800};
        o.m_selectionScreen.scale = 1.f;
        o.ComputeToolbarLayout();
        Annotation brush;
        brush.type = ToolType::Mosaic;
        brush.strokeWidth = 22;
        brush.points = {{-21, 600}};
        o.m_annotations = {brush};
        o.PaintOverlay(full);
        check({36, 580, 60, 625});

        o.m_currentDraw = brush;
        o.m_isDrawing = true;
        assert(!o.RenderSelection() && !o.m_toastText.empty());
        const auto warning = o.m_toastText;
        o.m_toastText.clear();
        o.ActionStartScrollCapture();
        assert(o.m_isDrawing && o.m_toastText == warning);
        o.m_isDrawing = false;
        assert(o.RenderSelection());

        o.m_phase = CaptureOverlay::Phase::Selecting;
        o.m_screen.windowRects.push_back(o.m_selRect);
        o.m_cursorLocal = {333, 444};
        o.HandleMessage(WM_CAPTURECHANGED, 0, 0);
        assert(o.m_phase == CaptureOverlay::Phase::Hovering && EqualRect(&o.m_hoverWinRect, &o.m_selRect));

        // 光标在相邻窗口边界晃动两像素仍属于单击，保留按下时高亮的窗口。
        const RECT clicked = o.m_hoverWinRect;
        o.m_selectAnchor = {clicked.right - 1, 400};
        o.m_phase = CaptureOverlay::Phase::Selecting;
        onRelease = [&] { o.HandleMessage(WM_CAPTURECHANGED, 0, 0); };
        o.HandleMessage(WM_LBUTTONUP, 0, MAKELPARAM(clicked.right + 1, 400));
        onRelease = {};
        assert(o.m_phase == CaptureOverlay::Phase::Editing && EqualRect(&o.m_selRect, &clicked));
    }

    static BOOL CALLBACK CheckMonitor(HMONITOR monitor, HDC, RECT*, LPARAM data) {
        auto& overlay = *reinterpret_cast<CaptureOverlay*>(data);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        assert(GetMonitorInfoW(monitor, &mi));
        RECT work = mi.rcWork;
        OffsetRect(&work, -overlay.m_screen.vx, -overlay.m_screen.vy);
        overlay.m_selRect = {work.left + 50, work.bottom - 220, work.right - 40, work.bottom};
        overlay.m_phase = CaptureOverlay::Phase::Editing;
        for (auto tool : {ToolType::None, ToolType::Pen, ToolType::Text, ToolType::Mosaic}) {
            overlay.m_tool = tool;
            overlay.ComputeToolbarLayout();
            assert(overlay.m_selectionScreen.monitor == monitor && EqualRect(&overlay.m_work, &work));
            assert(Contains(work, overlay.m_toolbarRect));
            if (tool != ToolType::None) assert(Contains(work, overlay.m_subBarRect));
            int index = 0;
            for (const auto& button : overlay.m_toolbarBtns) {
                auto r = button.rect;
                assert(Contains(overlay.m_toolbarRect, r));
                overlay.HandleMessage(WM_LBUTTONDOWN, 0, MAKELPARAM((r.left + r.right)/2, (r.top + r.bottom)/2));
                assert(overlay.m_pressedToolbarBtn == index++);
            }
            for (auto list : {&overlay.m_sizeRects, &overlay.m_colorRects, &overlay.m_mosaicModeRects,
                              &overlay.m_mosaicStyleRects})
                for (RECT r : *list) assert(Contains(overlay.m_subBarRect, r));
        }
        Annotation text;
        text.type = ToolType::Text;
        text.fontSize = kFontPresets[1] * 2;
        overlay.SyncSubBarFromAnnotation(text);
        assert(overlay.m_sizeIdx == 1 && overlay.m_textScale == 2.f);
        return TRUE;
    }

    static void Run() {
        CheckPaint();
        CaptureOverlay overlay(GetModuleHandleW(nullptr));
        overlay.m_textScale = 2.f;
        overlay.m_screen.vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        overlay.m_screen.vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        overlay.m_screen.vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        overlay.m_screen.vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        assert(EnumDisplayMonitors(nullptr, nullptr, CheckMonitor, reinterpret_cast<LPARAM>(&overlay)));
        assert(overlay.m_selectionScreen.monitor);
    }
};
} // namespace snap

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    assert(snap::EnsureGdiplusStarted());
    snap::CheckGeometry();
    snap::OverlayTest::Run();
    snap::ShutdownGdiplus();
}
