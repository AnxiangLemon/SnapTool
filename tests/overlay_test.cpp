// 只读取显示器布局。所有绘制都在内存位图中进行，不打开截图遮罩。
#include "../src/scroll_capture.h"
#include <functional>
// 模拟鼠标捕获与释放，隔离前台输入和剪贴板。
static std::function<void()> onRelease;
static int copyCalls;
#define SetCapture(hwnd) (static_cast<void>(hwnd))
#define GetCapture() nullptr
#define ReleaseCapture() do { if (onRelease) onRelease(); } while (false)
#define GetKeyState(key) 0
#define SetFocus(hwnd) (static_cast<void>(hwnd))
#define CopyGdipBitmapToClipboard(hwnd, bmp) (++copyCalls, (bmp) != nullptr)
#include "../src/capture_overlay.h"
#undef CopyGdipBitmapToClipboard
#undef SetFocus
#undef GetKeyState
#undef ReleaseCapture
#undef GetCapture
#undef SetCapture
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

    // 异类工具应能在已有马赛克上开始绘制；切回马赛克工具后可以拖动、撤销。
    static void CheckAnnotationToolPriority() {
        for (auto style : {MosaicStyle::Pixelate, MosaicStyle::Blur}) {
            for (auto tool : {ToolbarAction::ToolPen, ToolbarAction::ToolHighlight,
                              ToolbarAction::ToolArrow, ToolbarAction::ToolRect,
                              ToolbarAction::ToolEllipse, ToolbarAction::ToolStep}) {
                CaptureOverlay o(GetModuleHandleW(nullptr));
                o.m_phase = CaptureOverlay::Phase::Editing;
                o.m_screen.vw = 900;
                o.m_screen.vh = 700;
                o.m_selRect = {20, 20, 880, 680};
                o.m_scale = 1.f;
                auto mouse = [&](UINT msg, POINT pt) {
                    o.HandleMessage(msg, msg == WM_LBUTTONUP ? 0 : MK_LBUTTON,
                                    MAKELPARAM(pt.x, pt.y));
                };
                auto drag = [&](POINT start, POINT end) {
                    mouse(WM_LBUTTONDOWN, start);
                    mouse(WM_MOUSEMOVE, end);
                    mouse(WM_LBUTTONUP, end);
                };
                onRelease = [&] { o.HandleMessage(WM_CAPTURECHANGED, 0, 0); };
                o.HandleToolbarClick(ToolbarAction::ToolMosaic);
                o.m_mosaicMode = MosaicMode::Rect;
                o.m_mosaicStyle = style;
                drag({100, 100}, {400, 400});
                assert(o.m_annotations.size() == 1 && o.m_selectedAnnIdx == 0);
                const auto original = o.m_annotations[0];
                o.HandleToolbarClick(tool);
                const auto active = o.m_tool;
                assert(o.m_selectedAnnIdx == -1);
                const POINT start{210, 210};
                assert(HitTestAnnotationBody(original, start, o.m_scale));
                mouse(WM_MOUSEMOVE, start);
                assert(o.m_hoverAnnIdx == -1);
                mouse(WM_LBUTTONDOWN, start);
                assert(o.m_annDragHandle == AnnHandle::None && o.m_dragMode == CaptureOverlay::DragMode::None);
                if (active != ToolType::Step) assert(o.m_isDrawing && o.m_currentDraw.type == active);
                mouse(WM_MOUSEMOVE, {250, 250});
                mouse(WM_LBUTTONUP, {250, 250});
                assert(o.m_annotations.size() == 2 && o.m_annotations.back().type == active);
                assert(o.m_annotations[0].start.x == original.start.x && o.m_annotations[0].start.y == original.start.y);
                assert(o.m_annotations[0].end.x == original.end.x && o.m_annotations[0].end.y == original.end.y);
                assert(o.m_annotations[0].mosaicStyle == style);
                o.HandleToolbarClick(tool);
                assert(o.m_tool == ToolType::None && o.HitTestEditableAnnotation({320, 320}) == 0);
                mouse(WM_MOUSEMOVE, {320, 320});
                assert(o.m_hoverAnnIdx == 0);
                mouse(WM_LBUTTONDOWN, {320, 320});
                assert(o.m_dragMode == CaptureOverlay::DragMode::None && o.m_selectedAnnIdx == 0 &&
                       o.m_annDragHandle == AnnHandle::Move);
                mouse(WM_LBUTTONUP, {320, 320});
                o.HandleToolbarClick(ToolbarAction::ToolMosaic);
                assert(o.HitTestEditableAnnotation({320, 320}) == 0);
                drag({320, 320}, {335, 340});
                assert(o.m_selectedAnnIdx == 0);
                assert(o.m_annotations[0].start.x == original.start.x + 15 && o.m_annotations[0].start.y == original.start.y + 20);
                o.ActionUndo();
                assert(o.m_annotations.size() == 2 && o.m_annotations[0].start.x == original.start.x);
                onRelease = {};
            }
        }
    }

    // 对全部标注类型进行同类命中、异类过滤、关闭工具和层级顺序校验。
    static void CheckAnnotationTypeFilter() {
        CaptureOverlay o(GetModuleHandleW(nullptr));
        o.m_phase = CaptureOverlay::Phase::Editing;
        o.m_scale = 1.f;
        const ToolType tools[] = {ToolType::None, ToolType::Rect, ToolType::Ellipse, ToolType::Arrow,
                                  ToolType::Pen, ToolType::Highlight, ToolType::Mosaic,
                                  ToolType::Step, ToolType::Text};
        for (auto type : tools) {
            if (type == ToolType::None) continue;
            for (auto mode : {MosaicMode::Brush, MosaicMode::Rect}) {
                if (type != ToolType::Mosaic && mode == MosaicMode::Rect) continue;
                for (auto style : {MosaicStyle::Pixelate, MosaicStyle::Blur}) {
                    if (type != ToolType::Mosaic && style == MosaicStyle::Blur) continue;
                    Annotation a;
                    a.type = type;
                    a.mosaicMode = mode;
                    a.mosaicStyle = style;
                    a.start = {100, 100};
                    a.end = {400, 400};
                    a.points = {{100, 100}, {400, 400}};
                    a.fontSize = kFontPresets[1];
                    a.text = L"Text";
                    POINT pt{110, 110};
                    if (type == ToolType::Rect || type == ToolType::Ellipse) pt = {250, 100};
                    assert(HitTestAnnotationBody(a, pt, o.m_scale));
                    o.m_tool = ToolType::None;
                    o.m_mosaicMode = mode == MosaicMode::Brush ? MosaicMode::Rect : MosaicMode::Brush;
                    o.m_annotations = {a};
                    assert(o.HitTestEditableAnnotation(pt) == 0);
                    // 上层相同类型优先；上层异类标注即使命中，也不能阻挡下层同类。
                    Annotation other = a;
                    other.type = type == ToolType::Step ? ToolType::Pen : ToolType::Step;
                    other.start = pt;
                    other.points = {pt};
                    assert(HitTestAnnotationBody(other, pt, o.m_scale));
                    o.m_annotations = {a, a, other};
                    for (auto tool : tools) {
                        o.m_tool = tool;
                        for (auto activeMode : {MosaicMode::Brush, MosaicMode::Rect}) {
                            o.m_mosaicMode = activeMode;
                            int expected = -1;
                            if (tool == ToolType::None || tool == other.type) expected = 2;
                            else if (tool == type && (type != ToolType::Mosaic || mode == activeMode)) expected = 1;
                            assert(o.HitTestEditableAnnotation(pt) == expected);
                        }
                    }
                }
            }
        }
    }

    // 双击旧文字应进入编辑，而非新建输入框；使用隐藏父窗口，不打开截图遮罩。
    static void CheckTextToolPriority() {
        for (auto tool : {ToolType::None, ToolType::Text, ToolType::Pen}) {
            CaptureOverlay o(GetModuleHandleW(nullptr));
            o.m_hwnd = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 900, 700,
                                       nullptr, nullptr, o.m_hInst, nullptr);
            assert(o.m_hwnd);
            o.m_phase = CaptureOverlay::Phase::Editing;
            o.m_screen.vw = 900;
            o.m_screen.vh = 700;
            o.m_selRect = {20, 20, 880, 680};
            o.m_scale = o.m_textScale = 1.f;
            Annotation text;
            text.type = ToolType::Text;
            text.fontSize = kFontPresets[1];
            text.start = {200, 200};
            text.text = L"Original text";
            o.m_annotations = {text};
            o.m_tool = tool;
            const POINT pt{210, 210};
            assert(HitTestAnnotationBody(text, pt, o.m_scale));
            const LPARAM pos = MAKELPARAM(pt.x, pt.y);
            onRelease = [&] { o.HandleMessage(WM_CAPTURECHANGED, 0, 0); };
            o.HandleMessage(WM_LBUTTONDOWN, MK_LBUTTON, pos);
            if (tool == ToolType::Pen) {
                assert(o.m_isDrawing && !o.m_textEdit && o.m_annDragHandle == AnnHandle::None);
                o.HandleMessage(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(250, 250));
                o.HandleMessage(WM_LBUTTONUP, 0, MAKELPARAM(250, 250));
                assert(o.m_annotations.size() == 2 && o.m_annotations[0].text == text.text);
            } else {
                assert(!o.m_textEdit && o.m_selectedAnnIdx == 0);
                o.HandleMessage(WM_LBUTTONUP, 0, pos);
                o.HandleMessage(WM_LBUTTONDBLCLK, MK_LBUTTON, pos);
                assert(o.m_textEdit && o.m_editingTextAnnIdx == 0);
                assert(o.HitTestEditableAnnotation(pt) == -1);
                assert(SetWindowTextW(o.m_textEdit, L"Edited text"));
                o.CommitTextEdit();
                assert(!o.m_textEdit && o.m_annotations.size() == 1 && o.m_annotations[0].text == L"Edited text");
                o.ActionUndo();
                assert(o.m_annotations.size() == 1 && o.m_annotations[0].text == text.text);
                if (tool == ToolType::Text) {
                    Annotation mosaic;
                    mosaic.type = ToolType::Mosaic;
                    mosaic.mosaicMode = MosaicMode::Rect;
                    mosaic.start = {350, 350};
                    mosaic.end = {500, 500};
                    o.m_annotations.push_back(mosaic);
                    o.HandleMessage(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(400, 400));
                    assert(o.m_textEdit && o.m_editingTextAnnIdx == -1);
                    assert(SetWindowTextW(o.m_textEdit, L"Over mosaic"));
                    o.CommitTextEdit();
                    assert(o.m_annotations.size() == 3 && o.m_annotations[1].type == ToolType::Mosaic &&
                           o.m_annotations[1].start.x == 350 && o.m_annotations.back().text == L"Over mosaic");
                }
            }
            onRelease = {};
        }
    }

    // 关闭工具时，在标注上移动或缩放，在空白处拖动或双击完成截图。
    static void CheckNoToolGestures() {
        constexpr int w = 500, h = 400;
        std::vector<uint32_t> pixels(w * h, 0xff123456u);
        CaptureOverlay o(GetModuleHandleW(nullptr));
        o.m_phase = CaptureOverlay::Phase::Editing;
        o.m_screen.vw = w;
        o.m_screen.vh = h;
        o.m_screen.pixels = pixels.data();
        const RECT initial{20, 20, 460, 360};
        o.m_selRect = initial;
        Annotation mosaic;
        mosaic.type = ToolType::Mosaic;
        mosaic.mosaicMode = MosaicMode::Rect;
        mosaic.start = {100, 100};
        mosaic.end = {250, 250};
        o.m_annotations = {mosaic};
        onRelease = [&] { o.HandleMessage(WM_CAPTURECHANGED, 0, 0); };
        auto mouse = [&](UINT msg, int x, int y) {
            o.HandleMessage(msg, msg == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(x, y));
        };
        mouse(WM_LBUTTONDOWN, 150, 150);
        mouse(WM_LBUTTONUP, 150, 150);
        mouse(WM_LBUTTONDBLCLK, 150, 150);
        assert(!copyCalls && o.m_selectedAnnIdx == 0 && o.m_annDragHandle == AnnHandle::Move);
        mouse(WM_MOUSEMOVE, 165, 160);
        mouse(WM_LBUTTONUP, 165, 160);
        assert(o.m_annotations[0].start.x == 115 && o.m_annotations[0].start.y == 110);
        mouse(WM_LBUTTONDOWN, 265, 260);
        assert(o.m_annDragHandle == AnnHandle::BR);
        mouse(WM_MOUSEMOVE, 285, 290);
        mouse(WM_LBUTTONUP, 285, 290);
        assert(o.m_annotations[0].end.x == 285 && o.m_annotations[0].end.y == 290);
        assert(EqualRect(&o.m_selRect, &initial));

        // 椭圆的角手柄在轮廓外，双击也要保留缩放操作。
        Annotation ellipse;
        ellipse.type = ToolType::Ellipse;
        ellipse.start = {300, 200};
        ellipse.end = {430, 330};
        o.m_annotations.push_back(ellipse);
        mouse(WM_LBUTTONDOWN, 365, 200);
        mouse(WM_LBUTTONUP, 365, 200);
        assert(o.m_selectedAnnIdx == 1 && o.HitTestEditableAnnotation(ellipse.start) == -1);
        mouse(WM_LBUTTONDOWN, 300, 200);
        mouse(WM_LBUTTONUP, 300, 200);
        mouse(WM_LBUTTONDBLCLK, 300, 200);
        assert(!copyCalls && o.m_annDragHandle == AnnHandle::TL);
        mouse(WM_LBUTTONUP, 300, 200);

        mouse(WM_LBUTTONDOWN, 350, 150);
        assert(o.m_selectedAnnIdx == -1 && o.m_dragMode == CaptureOverlay::DragMode::MoveSel);
        mouse(WM_MOUSEMOVE, 360, 155);
        mouse(WM_LBUTTONUP, 360, 155);
        assert(o.m_selRect.left == initial.left + 10 && o.m_selRect.top == initial.top + 5);
        mouse(WM_LBUTTONDOWN, 350, 150);
        mouse(WM_LBUTTONUP, 350, 150);
        mouse(WM_LBUTTONDBLCLK, 350, 150);
        assert(copyCalls == 1 && !o.m_screen.HasPixels());
        onRelease = {};
    }

    // 按住左键绘制时右键重选，延迟的左键松开不能提交已经取消的标注。
    static void CheckCancelDrawing() {
        for (auto tool : {ToolType::Mosaic, ToolType::Pen, ToolType::Rect}) {
            CaptureOverlay o(GetModuleHandleW(nullptr));
            o.m_phase = CaptureOverlay::Phase::Editing;
            o.m_screen.vw = 900;
            o.m_screen.vh = 700;
            o.m_selRect = {20, 20, 880, 680};
            o.m_scale = 1.f;
            o.m_tool = tool;
            o.m_mosaicMode = MosaicMode::Rect;
            auto mouse = [&](UINT msg, WPARAM flags, int x, int y) {
                o.HandleMessage(msg, flags, MAKELPARAM(x, y));
            };
            onRelease = [&] { o.HandleMessage(WM_CAPTURECHANGED, 0, 0); };
            mouse(WM_LBUTTONDOWN, MK_LBUTTON, 180, 180);
            mouse(WM_MOUSEMOVE, MK_LBUTTON, 300, 300);
            assert(o.m_isDrawing);
            mouse(WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 300, 300);
            mouse(WM_RBUTTONUP, MK_LBUTTON, 300, 300);
            assert(o.m_phase == CaptureOverlay::Phase::Hovering && o.m_tool == ToolType::None &&
                   !o.m_isDrawing && o.m_currentDraw.type == ToolType::None &&
                   o.m_dragMode == CaptureOverlay::DragMode::None && o.m_selectedAnnIdx == -1);
            mouse(WM_LBUTTONUP, 0, 300, 300);
            assert(o.m_annotations.empty() && o.m_undoStack.empty());
            mouse(WM_LBUTTONDOWN, MK_LBUTTON, 50, 50);
            mouse(WM_MOUSEMOVE, MK_LBUTTON, 500, 500);
            mouse(WM_LBUTTONUP, 0, 500, 500);
            assert(o.m_phase == CaptureOverlay::Phase::Editing && o.m_tool == ToolType::None &&
                   o.m_annotations.empty() && o.m_selectedAnnIdx == -1);
            onRelease = {};
        }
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
        CheckAnnotationToolPriority();
        CheckAnnotationTypeFilter();
        CheckTextToolPriority();
        CheckNoToolGestures();
        CheckCancelDrawing();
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
