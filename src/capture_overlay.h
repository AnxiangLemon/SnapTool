#pragma once

#include "common.h"
#include "overlay_layout.h"
#include "ocr.h"
#include "renderer.h"
#include "pin_window.h"
#include "scroll_capture.h"

namespace snap {

class CaptureOverlay {
public:
    static constexpr const wchar_t* kClassName = L"SnapTool_CaptureOverlay";

    CaptureOverlay(HINSTANCE hInst, ScrollCaptureSession* scrollSession = nullptr)
        : m_hInst(hInst), m_scrollSession(scrollSession) {
        RegisterClassIfNeeded(hInst);
        m_editDarkBg = CreateSolidBrush(RGB(28, 33, 44));
        m_editLightBg = CreateSolidBrush(RGB(245, 247, 250));
    }

    ~CaptureOverlay() {
        Close();
        if (m_editDarkBg) DeleteObject(m_editDarkBg);
        if (m_editLightBg) DeleteObject(m_editLightBg);
    }

    bool IsActive() const {
        return m_hwnd != nullptr && IsWindow(m_hwnd);
    }

    bool Start() {
        if (IsActive()) {
            SetForegroundWindow(m_hwnd);
            return true;
        }

        if (!EnsureGdiplusStarted()) {
            return false;
        }

        if (!CaptureVirtualScreen(m_screen, nullptr)) {
            return false;
        }

        // 重置状态
        m_phase = Phase::Hovering;
        m_dragMode = DragMode::None;
        m_selRect = { 0, 0, 0, 0 };
        m_hoverWinRect = { 0, 0, 0, 0 };
        m_tool = ToolType::None;
        m_annotations.clear();
        m_undoStack.clear();
        m_redoStack.clear();
        m_stepCounter = 1;
        m_isDrawing = false;
        m_selectedAnnIdx = -1;
        m_hoverAnnIdx = -1;
        m_hoverAnnHandle = AnnHandle::None;
        m_annDragHandle = AnnHandle::None;
        m_annDragMoved = false;
        m_annDragOrig = {};
        m_editingTextAnnIdx = -1;
        m_hoverBtnIdx = -1;
        m_hoverColorIdx = -1;
        m_hoverSizeIdx = -1;
        m_hoverMosaicModeIdx = -1;
        m_hoverMosaicStyleIdx = -1;
        m_pressedToolbarBtn = -1;
        m_rbuttonDown = false;
        m_toastText.clear();

        POINT cur = {};
        GetCursorPos(&cur);
        m_pointerScreen = {};
        m_selectionScreen = {};
        m_textScale = GetDpiScaleForPoint(cur);
        m_displayChanged = false;
        m_cursorLocal = { cur.x - m_screen.vx, cur.y - m_screen.vy };
        UpdateHoverWindow(m_cursorLocal);

        // 创建覆盖完整虚拟桌面的无边框置顶窗口
        m_hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            kClassName, L"SnapToolCapture",
            WS_POPUP | WS_CLIPCHILDREN,
            m_screen.vx, m_screen.vy, m_screen.vw, m_screen.vh,
            nullptr, nullptr, m_hInst, this);

        if (!m_hwnd) {
            m_screen.Reset();
            return false;
        }

        if (!InitBackBuffer()) {
            Close();
            return false;
        }
        Redraw();
        ShowWindow(m_hwnd, SW_SHOW);
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);
        UpdateWindow(m_hwnd);
        return true;
    }

    void Close() {
        bool hadResources = (m_hwnd != nullptr || m_backDC != nullptr || m_srcDC != nullptr ||
                             m_screen.hBitmap != nullptr || !m_annotations.empty() ||
                             !m_undoStack.empty() || !m_redoStack.empty());
        if (GetCapture() == m_hwnd) ReleaseCapture();
        CancelTextEdit();
        if (m_hwnd && IsWindow(m_hwnd)) {
            HWND h = m_hwnd;
            m_hwnd = nullptr;
            DestroyWindow(h);
        }
        FreeBackBuffer();
        m_screen.Reset();
        std::vector<Annotation>().swap(m_annotations);
        std::vector<HistoryState>().swap(m_undoStack);
        std::vector<HistoryState>().swap(m_redoStack);
        m_currentDraw = {};
        m_selectedAnnIdx = -1;
        m_hoverAnnIdx = -1;
        m_hoverAnnHandle = AnnHandle::None;
        m_annDragHandle = AnnHandle::None;
        m_annDragMoved = false;
        m_annDragOrig = {};
        m_editingTextAnnIdx = -1;
        std::vector<ToolbarBtn>().swap(m_toolbarBtns);
        std::vector<RECT>().swap(m_sizeRects);
        std::vector<RECT>().swap(m_colorRects);
        std::vector<RECT>().swap(m_mosaicModeRects);
        std::vector<RECT>().swap(m_mosaicStyleRects);
        std::wstring().swap(m_toastText);
        if (hadResources) {
            RequestIdleMemoryTrim();
        }
    }

private:
    friend struct OverlayTest;
    enum class Phase { Hovering, Selecting, Editing };
    enum class DragMode {
        None, MoveSel,
        ResizeTL, ResizeT, ResizeTR, ResizeR,
        ResizeBR, ResizeB, ResizeBL, ResizeL
    };

    struct HistoryState {
        std::vector<Annotation> annotations;
        int stepCounter = 1;
    };

    struct ToolbarBtn {
        ToolbarAction action;
        RECT rect;
        const wchar_t* tooltip;
        bool isSeparatorAfter = false;
    };

    static void RegisterClassIfNeeded(HINSTANCE hInst) {
        static bool registered = false;
        if (registered) return;
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = StaticWndProc;
        wc.hInstance = hInst;
        wc.hIcon = LoadAppIcon(hInst, false);
        wc.hIconSm = LoadAppIcon(hInst, true);
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
        registered = true;
    }

    bool InitBackBuffer() {
        FreeBackBuffer();
        HDC hdc = GetDC(m_hwnd);
        if (!hdc) return false;
        m_backDC = CreateCompatibleDC(hdc);
        m_srcDC = CreateCompatibleDC(hdc);
        if (m_backDC) m_backBmp = CreateCompatibleBitmap(hdc, m_screen.vw, m_screen.vh);
        ReleaseDC(m_hwnd, hdc);
        if (!m_backBmp || !m_srcDC) return false;
        m_backOld = SelectObject(m_backDC, m_backBmp);
        m_srcOld = SelectObject(m_srcDC, m_screen.hBitmap);
        return m_backOld && m_srcOld;
    }

    void FreeBackBuffer() {
        if (m_srcOld) SelectObject(m_srcDC, m_srcOld);
        if (m_backOld) SelectObject(m_backDC, m_backOld);
        if (m_srcDC) DeleteDC(m_srcDC);
        if (m_backDC) DeleteDC(m_backDC);
        if (m_backBmp) DeleteObject(m_backBmp);
        m_srcDC = m_backDC = nullptr;
        m_srcOld = m_backOld = nullptr;
        m_backBmp = nullptr;
    }

    void UpdateHoverWindow(POINT localPt) {
        m_hoverWinRect = { 0, 0, m_screen.vw, m_screen.vh };
        for (const auto& r : m_screen.windowRects) {
            if (PointInRect(localPt, r)) {
                m_hoverWinRect = r;
                break;
            }
        }
    }

    // 8 个选区边框/角点手柄命中检测（不含内部 MoveSel）
    DragMode HitTestSelectionBorder(POINT pt) const {
        if (m_phase != Phase::Editing) return DragMode::None;
        int tol = static_cast<int>(7 * m_scale);
        int l = m_selRect.left, t = m_selRect.top, r = m_selRect.right, b = m_selRect.bottom;
        int mx = (l + r) / 2, my = (t + b) / 2;

        auto nearPt = [&](int x, int y) {
            return std::abs(pt.x - x) <= tol && std::abs(pt.y - y) <= tol;
        };

        if (nearPt(l, t)) return DragMode::ResizeTL;
        if (nearPt(r, t)) return DragMode::ResizeTR;
        if (nearPt(r, b)) return DragMode::ResizeBR;
        if (nearPt(l, b)) return DragMode::ResizeBL;
        if (nearPt(mx, t) || (std::abs(pt.y - t) <= tol && pt.x > l + tol && pt.x < r - tol)) return DragMode::ResizeT;
        if (nearPt(mx, b) || (std::abs(pt.y - b) <= tol && pt.x > l + tol && pt.x < r - tol)) return DragMode::ResizeB;
        if (nearPt(l, my) || (std::abs(pt.x - l) <= tol && pt.y > t + tol && pt.y < b - tol)) return DragMode::ResizeL;
        if (nearPt(r, my) || (std::abs(pt.x - r) <= tol && pt.y > t + tol && pt.y < b - tol)) return DragMode::ResizeR;
        return DragMode::None;
    }

    // 仅当前工具的同类型标注可编辑；马赛克的涂抹和矩形框选分别命中。
    // 未启用工具时不选择标注，只保留截图选区操作。
    int HitTestEditableAnnotation(POINT pt) const {
        if (m_phase != Phase::Editing || m_tool == ToolType::None) return -1;
        for (int i = static_cast<int>(m_annotations.size()) - 1; i >= 0; --i) {
            if (i == m_editingTextAnnIdx) continue;
            const auto& a = m_annotations[i];
            if (a.type != m_tool || (m_tool == ToolType::Mosaic && a.mosaicMode != m_mosaicMode)) continue;
            if (HitTestAnnotationBody(a, pt, m_scale)) return i;
        }
        return -1;
    }

    HCURSOR GetCursorForDragMode(DragMode dm) const {
        switch (dm) {
            case DragMode::ResizeTL:
            case DragMode::ResizeBR: return LoadCursorW(nullptr, IDC_SIZENWSE);
            case DragMode::ResizeTR:
            case DragMode::ResizeBL: return LoadCursorW(nullptr, IDC_SIZENESW);
            case DragMode::ResizeT:
            case DragMode::ResizeB:  return LoadCursorW(nullptr, IDC_SIZENS);
            case DragMode::ResizeL:
            case DragMode::ResizeR:  return LoadCursorW(nullptr, IDC_SIZEWE);
            case DragMode::MoveSel:  return LoadCursorW(nullptr, IDC_SIZEALL);
            default:                 return LoadCursorW(nullptr, IDC_CROSS);
        }
    }

    HCURSOR GetCursorForAnnHandle(AnnHandle h) const {
        switch (h) {
            case AnnHandle::TL:
            case AnnHandle::BR:    return LoadCursorW(nullptr, IDC_SIZENWSE);
            case AnnHandle::TR:
            case AnnHandle::BL:    return LoadCursorW(nullptr, IDC_SIZENESW);
            case AnnHandle::T:
            case AnnHandle::B:     return LoadCursorW(nullptr, IDC_SIZENS);
            case AnnHandle::L:
            case AnnHandle::R:     return LoadCursorW(nullptr, IDC_SIZEWE);
            case AnnHandle::Start:
            case AnnHandle::End:   return LoadCursorW(nullptr, IDC_HAND);
            case AnnHandle::Move:  return LoadCursorW(nullptr, IDC_SIZEALL);
            default:               return LoadCursorW(nullptr, IDC_CROSS);
        }
    }

    void PushUndoSnapshot(std::vector<Annotation> anns, int stepCounter) {
        constexpr size_t kMaxUndoDepth = 100;
        if (m_undoStack.size() >= kMaxUndoDepth) {
            m_undoStack.erase(m_undoStack.begin());
        }
        m_undoStack.push_back({ std::move(anns), stepCounter });
        m_redoStack.clear();
    }

    void PushCurrentToUndo() {
        PushUndoSnapshot(m_annotations, m_stepCounter);
    }

    void RecomputeStepCounter() {
        int maxStep = 0;
        for (const auto& a : m_annotations) {
            if (a.type == ToolType::Step && a.stepNumber > maxStep) {
                maxStep = a.stepNumber;
            }
        }
        m_stepCounter = maxStep + 1;
    }

    void SyncSubBarFromAnnotation(const Annotation& a) {
        if (a.type == ToolType::Mosaic) {
            m_mosaicMode = a.mosaicMode;
            m_mosaicStyle = a.mosaicStyle;
        } else {
            for (int i = 0; i < static_cast<int>(_countof(kColorPresets)); ++i) {
                if (kColorPresets[i].rgb == a.color) {
                    m_colorIdx = i;
                    break;
                }
            }
        }
        int bestIdx = m_sizeIdx;
        int bestDiff = 0x7fffffff;
        for (int i = 0; i < 3; ++i) {
            int presetVal = (a.type == ToolType::Text)
                ? static_cast<int>(kFontPresets[i] * m_textScale)
                : ((a.type == ToolType::Mosaic) ? kMosaicPresets[i] : kStrokePresets[i]);
            int curVal = (a.type == ToolType::Text) ? a.fontSize : a.strokeWidth;
            int diff = std::abs(presetVal - curVal);
            if (diff < bestDiff) {
                bestDiff = diff;
                bestIdx = i;
            }
        }
        m_sizeIdx = bestIdx;
    }

    ToolType GetSubBarToolType() const {
        if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
            return m_annotations[m_selectedAnnIdx].type;
        }
        return m_tool;
    }

    struct Display {
        HMONITOR monitor = nullptr;
        RECT work{};
        float scale = 1;
    };

    // 工作区在遮罩窗口内的位置可以为正偏移，系统屏幕坐标本身也可能为负。
    void UpdateDisplay(Display& d, HMONITOR monitor) {
        if (d.monitor == monitor && d.work.right > d.work.left) return;
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        d.monitor = monitor;
        const RECT canvas{m_screen.vx, m_screen.vy, m_screen.vx + m_screen.vw, m_screen.vy + m_screen.vh};
        if (!GetMonitorInfoW(monitor, &info) || !IntersectRect(&d.work, &canvas, &info.rcWork)) {
            // 热插拔后原画布可能只覆盖部分显示器。主屏仍与原始画布相交。
            monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
            if (!GetMonitorInfoW(monitor, &info) || !IntersectRect(&d.work, &canvas, &info.rcWork))
                d.work = canvas;
        }
        OffsetRect(&d.work, -m_screen.vx, -m_screen.vy);
        d.scale = GetDpiScaleForMonitor(monitor);
    }

    void UpdatePointerDisplay() {
        POINT pt = {m_cursorLocal.x + m_screen.vx, m_cursorLocal.y + m_screen.vy};
        UpdateDisplay(m_pointerScreen, MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST));
    }

    // 计算浮动工具栏与二级属性栏布局
    void ComputeToolbarLayout() {
        m_toolbarBtns.clear();
        m_colorRects.clear();
        m_sizeRects.clear();
        m_mosaicModeRects.clear();
        m_mosaicStyleRects.clear();
        m_toolbarRect = { 0, 0, 0, 0 };
        m_subBarRect = { 0, 0, 0, 0 };
        if (m_phase != Phase::Editing) {
            UpdatePointerDisplay();
            m_scale = m_pointerScreen.scale;
            m_work = m_pointerScreen.work;
            return;
        }

        if (!m_textEdit || !m_selectionScreen.monitor) {
            RECT desktop = m_selRect;
            OffsetRect(&desktop, m_screen.vx, m_screen.vy);
            UpdateDisplay(m_selectionScreen, MonitorFromRect(&desktop, MONITOR_DEFAULTTONEAREST));
        }
        m_work = m_selectionScreen.work;
        struct Def { ToolbarAction act; const wchar_t* tip; bool sep; };
        static constexpr Def defs[] = {
            { ToolbarAction::ToolRect,      L"矩形",                 false },
            { ToolbarAction::ToolEllipse,   L"椭圆",                 false },
            { ToolbarAction::ToolArrow,     L"箭头",                 false },
            { ToolbarAction::ToolPen,       L"画笔",                 false },
            { ToolbarAction::ToolHighlight, L"荧光笔",               false },
            { ToolbarAction::ToolMosaic,    L"马赛克 / 高斯模糊",    false },
            { ToolbarAction::ToolStep,      L"序号标记",             false },
            { ToolbarAction::ToolText,      L"文字",                 true  },
            { ToolbarAction::Undo,          L"撤销 (Ctrl+Z)",        false },
            { ToolbarAction::Redo,          L"重做 (Ctrl+Y)",        true  },
            { ToolbarAction::ScrollCapture, L"长截图 (L)",           false },
            { ToolbarAction::Ocr,           L"文字识别 OCR (O)",       false },
            { ToolbarAction::Pin,           L"贴到桌面 (T)",           false },
            { ToolbarAction::Save,          L"保存图片 (Ctrl+S)",      false },
            { ToolbarAction::Cancel,        L"取消 (Esc)",             false },
            { ToolbarAction::CopyDone,      L"完成并复制 (Enter)",     false },
        };
        const bool ocr = IsNativeOcrAvailable();
        const ToolType subTool = GetSubBarToolType();
        const bool hasSub = subTool != ToolType::None;
        const auto bar = layout::PlaceToolbar(m_selRect, m_work, m_selectionScreen.scale, ocr, hasSub);
        m_scale = bar.scale;
        m_toolbarRect = bar.main;
        for (const auto& def : defs) {
            if (!ocr && def.act == ToolbarAction::Ocr) continue;
            int i = static_cast<int>(m_toolbarBtns.size());
            m_toolbarBtns.push_back({def.act, bar.Button(i), def.tip, def.sep && !(bar.wrap && i == 7)});
        }

        // 二级属性栏（粗细/字号 + 颜色 或 马赛克形态切换）
        if (hasSub) {
            int subPadX = static_cast<int>(10 * m_scale);
            int szItemW = static_cast<int>(24 * m_scale);
            int colItemW = static_cast<int>(22 * m_scale);
            int modeItemW = static_cast<int>(26 * m_scale);
            int modeItemH = static_cast<int>(24 * m_scale);
            int modeGap = static_cast<int>(4 * m_scale);
            bool isMosaic = (subTool == ToolType::Mosaic);
            bool showColors = !isMosaic;

            int subW = subPadX * 2 + szItemW * 3;
            if (showColors) {
                subW += static_cast<int>(14 * m_scale) + colItemW * static_cast<int>(_countof(kColorPresets));
            } else {
                int groupW = modeItemW * 2 + modeGap;
                subW += static_cast<int>(14 * m_scale) + groupW + static_cast<int>(14 * m_scale) + groupW;
            }
            int sx = bar.sub.left;
            m_subBarRect = bar.sub;
            m_subBarRect.right = sx + subW;
            int ix = sx + subPadX;
            int cy = (bar.sub.top + bar.sub.bottom) / 2;
            for (int i = 0; i < 3; ++i) {
                m_sizeRects.push_back({ ix, cy - szItemW / 2, ix + szItemW, cy + szItemW / 2 });
                ix += szItemW;
            }
            if (showColors) {
                ix += static_cast<int>(14 * m_scale);
                for (size_t i = 0; i < _countof(kColorPresets); ++i) {
                    m_colorRects.push_back({ ix, cy - colItemW / 2, ix + colItemW, cy + colItemW / 2 });
                    ix += colItemW;
                }
            } else {
                ix += static_cast<int>(14 * m_scale);
                for (int i = 0; i < 2; ++i) {
                    m_mosaicModeRects.push_back({ ix, cy - modeItemH / 2, ix + modeItemW, cy + modeItemH / 2 });
                    ix += modeItemW + (i == 0 ? modeGap : 0);
                }
                ix += static_cast<int>(14 * m_scale);
                for (int i = 0; i < 2; ++i) {
                    m_mosaicStyleRects.push_back({ ix, cy - modeItemH / 2, ix + modeItemW, cy + modeItemH / 2 });
                    ix += modeItemW + (i == 0 ? modeGap : 0);
                }
            }
        }
    }

    // ============================================================
    // 文字输入框管理（原生 EDIT 控件，完美支持中文输入法）
    // ============================================================
    void BeginTextEdit(POINT localPt, int editExistingIdx = -1) {
        CommitTextEdit();
        m_editingTextAnnIdx = -1;
        std::wstring initialText;
        if (editExistingIdx >= 0 && editExistingIdx < static_cast<int>(m_annotations.size()) &&
            m_annotations[editExistingIdx].type == ToolType::Text) {
            m_editingTextAnnIdx = editExistingIdx;
            const auto& existing = m_annotations[editExistingIdx];
            SyncSubBarFromAnnotation(existing);
            localPt = { existing.start.x - 3, existing.start.y - 3 };
            initialText = existing.text;
        }
        m_textOrigin = localPt;

        int fontPx = static_cast<int>(kFontPresets[m_sizeIdx] * m_textScale);
        m_textFont = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

        int editW = (std::max)(static_cast<int>(140 * m_textScale), (std::min)(static_cast<int>(360 * m_textScale),
                               static_cast<int>(m_selRect.right - localPt.x - 4)));
        int editH = (std::max)(static_cast<int>(36 * m_textScale), fontPx + static_cast<int>(16 * m_textScale));
        int ex = (std::max)(m_selRect.left + 2, (std::min)(localPt.x, m_selRect.right - editW - 2));
        int ey = (std::max)(m_selRect.top + 2, (std::min)(localPt.y, m_selRect.bottom - editH - 2));
        m_textOrigin = { ex, ey };

        m_textEdit = CreateWindowExW(
            0, L"EDIT", initialText.c_str(),
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            ex, ey, editW, editH,
            m_hwnd, reinterpret_cast<HMENU>(101), m_hInst, nullptr);

        if (m_textEdit) {
            SendMessageW(m_textEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_textFont), TRUE);
            SetWindowSubclassProc(m_textEdit);
            AutoResizeTextEdit();
            if (!initialText.empty()) {
                int len = static_cast<int>(initialText.size());
                SendMessageW(m_textEdit, EM_SETSEL, len, len);
            }
            SetFocus(m_textEdit);
        }
    }

    void SetWindowSubclassProc(HWND hEdit) {
        SetWindowLongPtrW(hEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(hEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&CaptureOverlay::EditSubclassProc)));
    }

    static LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<CaptureOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

        if (msg == WM_KEYDOWN) {
            if (wParam == VK_ESCAPE) {
                self->CancelTextEdit();
                self->Redraw();
                return 0;
            }
            if (wParam == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000)) {
                self->CommitTextEdit();
                self->Redraw();
                return 0;
            }
        }
        LRESULT res = CallWindowProcW(self->m_origEditProc, hwnd, msg, wParam, lParam);
        if (msg == WM_CHAR || msg == WM_KEYUP) {
            self->AutoResizeTextEdit();
        }
        return res;
    }

    void AutoResizeTextEdit() {
        if (!m_textEdit) return;
        int lines = static_cast<int>(SendMessageW(m_textEdit, EM_GETLINECOUNT, 0, 0));
        int fontPx = static_cast<int>(kFontPresets[m_sizeIdx] * m_textScale);
        int needH = (std::max)(1, lines) * (fontPx + 6) + 14;
        RECT rc;
        GetWindowRect(m_textEdit, &rc);
        int curW = rc.right - rc.left;
        int maxH = (std::max)(40, static_cast<int>(m_selRect.bottom - m_textOrigin.y - 2));
        SetWindowPos(m_textEdit, nullptr, 0, 0, curW, (std::min)(needH, maxH), SWP_NOMOVE | SWP_NOZORDER);
    }

    void CommitTextEdit() {
        if (!m_textEdit) return;
        int editIdx = m_editingTextAnnIdx;
        int len = GetWindowTextLengthW(m_textEdit);
        std::wstring txt;
        bool hasNonSpace = false;
        if (len > 0) {
            txt.resize(static_cast<size_t>(len));
            GetWindowTextW(m_textEdit, &txt[0], len + 1);
            for (wchar_t c : txt) {
                if (c != L' ' && c != L'\r' && c != L'\n' && c != L'\t') {
                    hasNonSpace = true;
                    break;
                }
            }
        }

        if (editIdx >= 0 && editIdx < static_cast<int>(m_annotations.size())) {
            auto& target = m_annotations[editIdx];
            COLORREF newColor = kColorPresets[m_colorIdx].rgb;
            int newFontSize = static_cast<int>(kFontPresets[m_sizeIdx] * m_textScale);
            if (!hasNonSpace) {
                PushCurrentToUndo();
                m_annotations.erase(m_annotations.begin() + editIdx);
                m_selectedAnnIdx = -1;
            } else if (target.text != txt || target.color != newColor || target.fontSize != newFontSize) {
                PushCurrentToUndo();
                target.text = std::move(txt);
                target.color = newColor;
                target.fontSize = newFontSize;
                m_selectedAnnIdx = editIdx;
            } else {
                m_selectedAnnIdx = editIdx;
            }
        } else if (hasNonSpace) {
            PushCurrentToUndo();
            Annotation a;
            a.type = ToolType::Text;
            a.color = kColorPresets[m_colorIdx].rgb;
            a.fontSize = static_cast<int>(kFontPresets[m_sizeIdx] * m_textScale);
            a.start = { m_textOrigin.x + 3, m_textOrigin.y + 3 };
            a.text = std::move(txt);
            m_annotations.push_back(std::move(a));
            m_selectedAnnIdx = static_cast<int>(m_annotations.size()) - 1;
        }
        CancelTextEdit();
    }

    void CancelTextEdit() {
        m_editingTextAnnIdx = -1;
        if (m_textEdit) {
            HWND h = m_textEdit;
            m_textEdit = nullptr;
            DestroyWindow(h);
        }
        if (m_textFont) {
            DeleteObject(m_textFont);
            m_textFont = nullptr;
        }
        if (m_hwnd && IsWindow(m_hwnd)) {
            SetFocus(m_hwnd);
        }
    }

    // ============================================================
    // 导出动作：复制 / 保存 / 钉图
    // ============================================================
    void ShowHint(const std::wstring& text) {
        m_toastText = text;
        if (m_hwnd) SetTimer(m_hwnd, 2, 1800, nullptr);
        Redraw();
    }

    bool ReadyToFinish() {
        // 鼠标松开前，预览中的笔迹尚未写入标注列表，不能导出漏掉遮挡的图片。
        if (m_isDrawing) {
            ShowHint(L"请先松开鼠标完成标注");
            return false;
        }
        CommitTextEdit();
        return m_phase == Phase::Editing && !IsRectEmpty(&m_selRect);
    }

    std::unique_ptr<Gdiplus::Bitmap> RenderSelection() {
        if (!ReadyToFinish()) return nullptr;
        auto bmp = RenderFinalBitmap(m_screen, m_selRect, m_annotations);
        if (!bmp) ShowHint(L"图片合成失败，已保留编辑内容，请重试");
        return bmp;
    }

    void ActionCopyAndFinish() {
        auto bmp = RenderSelection();
        if (!bmp) return;
        if (CopyGdipBitmapToClipboard(m_hwnd, bmp.get())) Close();
        else ShowHint(L"复制失败，请重试或按 Ctrl+S 保存");
    }

    void ActionQuickSaveAndFinish() {
        auto bmp = RenderSelection();
        if (!bmp) return;
        std::wstring savedPath;
        if (QuickSaveGdipBitmap(bmp.get(), savedPath)) {
            Close();
            NotifyUser(L"已快速保存到：" + savedPath);
        } else {
            ShowHint(L"快速保存失败，请尝试 Ctrl+S 手动另存为");
        }
    }

    void ActionSaveAndFinish() {
        auto bmp = RenderSelection();
        if (!bmp) return;
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        if (SaveGdipBitmapWithDialog(m_hwnd, bmp.get())) {
            Close();
        } else if (m_hwnd) {
            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            SetForegroundWindow(m_hwnd);
            Redraw();
        }
    }

    void ActionOcrAndFinish() {
        if (!IsNativeOcrAvailable()) {
            ShowHint(L"当前系统不支持内置 OCR 文字识别");
            return;
        }
        auto bmp = RenderSelection();
        if (!bmp) return;
        std::wstring text;
        if (!RecognizeBitmapText(bmp.get(), text) || text.empty()) {
            ShowHint(L"未识别到文字，请尝试放大选区或更换区域");
        } else if (!CopyTextToClipboard(m_hwnd, text)) {
            ShowHint(L"已识别文字，但复制失败，请重试");
        } else {
            Close();
            std::wstring preview = text.size() > 60 ? (text.substr(0, 60) + L"...") : text;
            NotifyUser(L"OCR 识别成功（已复制到剪贴板）：\n" + preview);
        }
    }

    void ActionPinAndFinish() {
        auto bmp = RenderSelection();
        if (!bmp) return;
        int sx = m_screen.vx + m_selRect.left;
        int sy = m_screen.vy + m_selRect.top;
        if (PinWindow::Create(m_hInst, std::move(bmp), sx, sy)) Close();
        else ShowHint(L"创建贴图失败，请重试或保存");
    }

    void ActionStartScrollCapture() {
        if (m_displayChanged) {
            ShowHint(L"显示布局已变化，请退出后重新截图");
            return;
        }
        if (!ReadyToFinish() || RectWidth(m_selRect) < 32 || RectHeight(m_selRect) < 32) return;
        RECT screenRect = {
            m_screen.vx + m_selRect.left,
            m_screen.vy + m_selRect.top,
            m_screen.vx + m_selRect.right,
            m_screen.vy + m_selRect.bottom
        };
        if (m_scrollSession && m_scrollSession->Start(screenRect, m_scale)) Close();
        else ShowHint(L"无法开始长截图，请缩小选区或重试");
    }

    void ActionUndo() {
        CommitTextEdit();
        if (m_undoStack.empty()) return;
        m_redoStack.push_back({ m_annotations, m_stepCounter });
        m_annotations = std::move(m_undoStack.back().annotations);
        m_stepCounter = m_undoStack.back().stepCounter;
        m_undoStack.pop_back();
        m_selectedAnnIdx = -1;
        m_hoverAnnIdx = -1;
        m_hoverAnnHandle = AnnHandle::None;
        Redraw();
    }

    void ActionRedo() {
        CommitTextEdit();
        if (m_redoStack.empty()) return;
        m_undoStack.push_back({ m_annotations, m_stepCounter });
        m_annotations = std::move(m_redoStack.back().annotations);
        m_stepCounter = m_redoStack.back().stepCounter;
        m_redoStack.pop_back();
        m_selectedAnnIdx = -1;
        m_hoverAnnIdx = -1;
        m_hoverAnnHandle = AnnHandle::None;
        Redraw();
    }

    void ActionDeleteSelectedAnnotation() {
        if (m_selectedAnnIdx < 0 || m_selectedAnnIdx >= static_cast<int>(m_annotations.size())) return;
        PushCurrentToUndo();
        bool wasStep = (m_annotations[m_selectedAnnIdx].type == ToolType::Step);
        m_annotations.erase(m_annotations.begin() + m_selectedAnnIdx);
        m_selectedAnnIdx = -1;
        m_hoverAnnIdx = -1;
        m_hoverAnnHandle = AnnHandle::None;
        if (wasStep) {
            RecomputeStepCounter();
        }
        Redraw();
    }

    void HandleToolbarClick(ToolbarAction act) {
        auto toggleTool = [&](ToolType t) {
            CommitTextEdit();
            m_selectedAnnIdx = -1;
            m_hoverAnnIdx = -1;
            m_hoverAnnHandle = AnnHandle::None;
            m_tool = (m_tool == t) ? ToolType::None : t;
            Redraw();
        };
        switch (act) {
            case ToolbarAction::ToolRect:      toggleTool(ToolType::Rect); break;
            case ToolbarAction::ToolEllipse:   toggleTool(ToolType::Ellipse); break;
            case ToolbarAction::ToolArrow:     toggleTool(ToolType::Arrow); break;
            case ToolbarAction::ToolPen:       toggleTool(ToolType::Pen); break;
            case ToolbarAction::ToolHighlight: toggleTool(ToolType::Highlight); break;
            case ToolbarAction::ToolMosaic:    toggleTool(ToolType::Mosaic); break;
            case ToolbarAction::ToolStep:      toggleTool(ToolType::Step); break;
            case ToolbarAction::ToolText:      toggleTool(ToolType::Text); break;
            case ToolbarAction::Undo:          ActionUndo(); break;
            case ToolbarAction::Redo:          ActionRedo(); break;
            case ToolbarAction::ScrollCapture: ActionStartScrollCapture(); break;
            case ToolbarAction::Ocr:           ActionOcrAndFinish(); break;
            case ToolbarAction::Pin:           ActionPinAndFinish(); break;
            case ToolbarAction::Save:          ActionSaveAndFinish(); break;
            case ToolbarAction::Cancel:        Close(); break;
            case ToolbarAction::CopyDone:      ActionCopyAndFinish(); break;
        }
    }

    bool IsToolActive(ToolbarAction act) const {
        return (act == ToolbarAction::ToolRect && m_tool == ToolType::Rect) ||
               (act == ToolbarAction::ToolEllipse && m_tool == ToolType::Ellipse) ||
               (act == ToolbarAction::ToolArrow && m_tool == ToolType::Arrow) ||
               (act == ToolbarAction::ToolPen && m_tool == ToolType::Pen) ||
               (act == ToolbarAction::ToolHighlight && m_tool == ToolType::Highlight) ||
               (act == ToolbarAction::ToolMosaic && m_tool == ToolType::Mosaic) ||
               (act == ToolbarAction::ToolStep && m_tool == ToolType::Step) ||
               (act == ToolbarAction::ToolText && m_tool == ToolType::Text);
    }

    // ============================================================
    // 全屏双缓冲绘制
    // ============================================================
    // 只同步更新命中区域。连续的鼠标消息交由 WM_PAINT 合并，保留每个笔迹采样点。
    void Redraw() {
        if (!m_hwnd || !m_backDC || !m_srcDC) return;
        ComputeToolbarLayout();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    RECT ToolbarDamage() const {
        RECT dirty{};
        UnionRect(&dirty, &m_toolbarRect, &m_subBarRect);
        InflateRect(&dirty, int(100 * m_scale), int(40 * m_scale));
        return dirty;
    }

    void PaintOverlay(const RECT& dirty) {
        // 1. 恢复待重绘区域
        BitBlt(m_backDC, dirty.left, dirty.top, RectWidth(dirty), RectHeight(dirty),
               m_srcDC, dirty.left, dirty.top, SRCCOPY);

        Gdiplus::Graphics g(m_backDC);
        g.SetClip(Gdiplus::Rect(dirty.left, dirty.top, RectWidth(dirty), RectHeight(dirty)));
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

        // 确定亮显区域（选区或悬停窗口）
        RECT activeRect = (m_phase == Phase::Hovering) ? m_hoverWinRect : m_selRect;
        bool hasActive = (RectWidth(activeRect) > 0 && RectHeight(activeRect) > 0);

        // 2. 绘制半透明暗色遮罩（留空选区）
        Gdiplus::SolidBrush maskBr(Gdiplus::Color(125, 0, 0, 0));
        if (!hasActive) {
            g.FillRectangle(&maskBr, 0, 0, m_screen.vw, m_screen.vh);
        } else {
            // 仅在选区外四块矩形铺暗色遮罩，避免全屏 Path 性能开销
            if (activeRect.top > 0)
                g.FillRectangle(&maskBr, 0, 0, m_screen.vw, activeRect.top);
            if (activeRect.bottom < m_screen.vh)
                g.FillRectangle(&maskBr, 0, activeRect.bottom, m_screen.vw, m_screen.vh - activeRect.bottom);
            if (activeRect.left > 0)
                g.FillRectangle(&maskBr, 0, activeRect.top, activeRect.left, RectHeight(activeRect));
            if (activeRect.right < m_screen.vw)
                g.FillRectangle(&maskBr, activeRect.right, activeRect.top, m_screen.vw - activeRect.right, RectHeight(activeRect));
        }

        // 3. 在选区内部裁剪绘制全部标注 + 正在绘制的临时标注
        if (m_phase == Phase::Editing && hasActive) {
            RECT visible{};
            if (IntersectRect(&visible, &dirty, &m_selRect)) {
                g.SetClip(Gdiplus::Rect(visible.left, visible.top, RectWidth(visible), RectHeight(visible)));
                for (int i = 0; i < static_cast<int>(m_annotations.size()); ++i) {
                    if (i == m_editingTextAnnIdx) continue;
                    const auto& a = m_annotations[i];
                    if (a.type == ToolType::Mosaic && !EqualRect(&visible, &m_selRect)) {
                        RECT bounds = GetAnnotationBounds(a), intersection{};
                        // 笔迹拖出画布时，负坐标向零取整，网格对齐和相邻块最多再占两格。
                        int pad = 2 * (std::max)(6, a.strokeWidth);
                        InflateRect(&bounds, pad, pad);
                        if (!IntersectRect(&intersection, &visible, &bounds)) continue;
                    }
                    DrawAnnotation(g, a, m_screen, 0, 0);
                }
                if (m_isDrawing) {
                    DrawAnnotation(g, m_currentDraw, m_screen, 0, 0);
                    if (m_currentDraw.type == ToolType::Mosaic && m_currentDraw.mosaicMode == MosaicMode::Rect) {
                        RECT mr = NormalizeRect(m_currentDraw.start, m_currentDraw.end);
                        if (RectWidth(mr) >= 1 && RectHeight(mr) >= 1) {
                            Gdiplus::Pen guidePen(Gdiplus::Color(210, 56, 189, 248), 1.3f * m_scale);
                            guidePen.SetDashStyle(Gdiplus::DashStyleDash);
                            g.DrawRectangle(&guidePen,
                                            static_cast<float>(mr.left), static_cast<float>(mr.top),
                                            static_cast<float>(RectWidth(mr)), static_cast<float>(RectHeight(mr)));
                        }
                    }
                }
                g.SetClip(Gdiplus::Rect(dirty.left, dirty.top, RectWidth(dirty), RectHeight(dirty)));
            }

            // 在裁剪外绘制悬停提示与选中选框/手柄（避免贴边手柄被裁切）
            if (!m_isDrawing && !m_textEdit) {
                if (m_hoverAnnIdx >= 0 && m_hoverAnnIdx != m_selectedAnnIdx &&
                    m_hoverAnnIdx < static_cast<int>(m_annotations.size()) &&
                    m_annDragHandle == AnnHandle::None && m_dragMode == DragMode::None) {
                    DrawAnnotationSelection(g, m_annotations[m_hoverAnnIdx], false, m_scale);
                }
                if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                    DrawAnnotationSelection(g, m_annotations[m_selectedAnnIdx], true, m_scale);
                }
            }
        }

        // 4. 选区边框 + 8 个调整手柄
        if (hasActive) {
            float borderW = (m_phase == Phase::Hovering) ? (2.5f * m_scale) : (1.5f * m_scale);
            Gdiplus::Pen selPen(Gdiplus::Color(255, 34, 158, 255), borderW);
            g.DrawRectangle(&selPen,
                            static_cast<float>(activeRect.left), static_cast<float>(activeRect.top),
                            static_cast<float>(RectWidth(activeRect)), static_cast<float>(RectHeight(activeRect)));

            if (m_phase == Phase::Editing) {
                float hr = 4.0f * m_scale;
                int l = m_selRect.left, t = m_selRect.top, r = m_selRect.right, b = m_selRect.bottom;
                int mx = (l + r) / 2, my = (t + b) / 2;
                POINT handles[8] = { {l,t}, {mx,t}, {r,t}, {r,my}, {r,b}, {mx,b}, {l,b}, {l,my} };
                Gdiplus::SolidBrush hFill(Gdiplus::Color(255, 34, 158, 255));
                Gdiplus::Pen hBorder(Gdiplus::Color(255, 255, 255, 255), 1.4f);
                for (const auto& hp : handles) {
                    g.FillEllipse(&hFill, hp.x - hr, hp.y - hr, hr * 2, hr * 2);
                    g.DrawEllipse(&hBorder, hp.x - hr, hp.y - hr, hr * 2, hr * 2);
                }
            }

            // 尺寸徽章（左上角上方）
            wchar_t szText[64] = {};
            swprintf_s(szText, L"%d × %d", RectWidth(activeRect), RectHeight(activeRect));
            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font font(&ff, 12.0f * m_scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::RectF measure;
            g.MeasureString(szText, -1, &font, Gdiplus::PointF(0, 0), &measure);
            int badgeW = static_cast<int>(measure.Width + 14 * m_scale);
            int badgeH = static_cast<int>(measure.Height + 6 * m_scale);
            const int pad = int(6 * m_scale);
            int bx = layout::Fit(activeRect.left, badgeW, m_work.left + pad, m_work.right - pad);
            int by = activeRect.top - badgeH - pad;
            RECT badge{bx, by, bx + badgeW, by + badgeH}, overlap{};
            if (by < m_work.top + pad || IntersectRect(&overlap, &badge, &m_toolbarRect) ||
                IntersectRect(&overlap, &badge, &m_subBarRect)) {
                by = activeRect.top + pad;
            }
            by = layout::Fit(by, badgeH, m_work.top + pad, m_work.bottom - pad);

            Gdiplus::GraphicsPath bp;
            AddRoundedRectPath(bp, static_cast<float>(bx), static_cast<float>(by),
                               static_cast<float>(badgeW), static_cast<float>(badgeH), 4.0f * m_scale);
            Gdiplus::SolidBrush badgeBg(Gdiplus::Color(210, 20, 24, 32));
            Gdiplus::SolidBrush badgeTxt(Gdiplus::Color(255, 240, 245, 255));
            g.FillPath(&badgeBg, &bp);
            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            g.DrawString(szText, -1, &font,
                         Gdiplus::RectF(static_cast<float>(bx), static_cast<float>(by),
                                        static_cast<float>(badgeW), static_cast<float>(badgeH)), &sf, &badgeTxt);
        }

        // 5. 浮动工具栏与二级属性栏
        if (m_phase == Phase::Editing && RectWidth(m_toolbarRect) > 0) {
            DrawToolbar(g);
        }

        // 6. 像素放大镜（悬停 / 拖拽选区 / 调整手柄时显示）
        bool showMag = (m_phase == Phase::Hovering) ||
                       (m_phase == Phase::Selecting) ||
                       (m_dragMode >= DragMode::ResizeTL && m_dragMode <= DragMode::ResizeL);
        if (showMag) {
            if (m_phase == Phase::Editing) UpdatePointerDisplay();
            DrawMagnifier(g, m_screen, m_cursorLocal, m_pointerScreen.scale, m_colorRgbMode, m_pointerScreen.work);
        }

        // 7. 顶部轻量提示条（仅悬停态或临时 Toast）
        if (m_phase == Phase::Hovering || !m_toastText.empty()) {
            std::wstring tip = !m_toastText.empty()
                ? m_toastText
                : L"拖拽框选区域  ·  单击选中窗口  ·  按 C 复制色值  ·  右键 / ESC 退出";
            DrawTopHintBanner(g, tip);
        }

    }

    void DrawTopHintBanner(Gdiplus::Graphics& g, const std::wstring& text) {
        int monCenterX = (m_work.left + m_work.right) / 2;
        int monTopY = m_work.top + static_cast<int>(16 * m_scale);

        Gdiplus::FontFamily ff(L"Microsoft YaHei UI");
        Gdiplus::Font font(&ff, 12.5f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::RectF mr;
        g.MeasureString(text.c_str(), -1, &font, Gdiplus::PointF(0, 0), &mr);

        float w = (std::min)(mr.Width + 28 * m_scale, float(RectWidth(m_work) - 8));
        float h = mr.Height + 12 * m_scale;
        float x = monCenterX - w * 0.5f;
        float y = static_cast<float>(monTopY);

        Gdiplus::GraphicsPath path;
        AddRoundedRectPath(path, x, y, w, h, h * 0.5f);
        Gdiplus::SolidBrush bg(Gdiplus::Color(215, 22, 26, 36));
        Gdiplus::Pen border(Gdiplus::Color(80, 255, 255, 255), 1.0f);
        Gdiplus::SolidBrush txtBr(Gdiplus::Color(245, 241, 245, 249));
        g.FillPath(&bg, &path);
        g.DrawPath(&border, &path);

        Gdiplus::StringFormat sf;
        sf.SetAlignment(Gdiplus::StringAlignmentCenter);
        sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(text.c_str(), -1, &font, Gdiplus::RectF(x, y, w, h), &sf, &txtBr);
    }

    void DrawToolbar(Gdiplus::Graphics& g) {
        // 主工具栏圆角阴影背景
        auto drawBarBg = [&](const RECT& r) {
            float x = static_cast<float>(r.left), y = static_cast<float>(r.top);
            float w = static_cast<float>(RectWidth(r)), h = static_cast<float>(RectHeight(r));
            float rad = 7.0f * m_scale;

            Gdiplus::GraphicsPath shPath;
            AddRoundedRectPath(shPath, x + 1, y + 3, w, h, rad);
            Gdiplus::SolidBrush shBr(Gdiplus::Color(100, 0, 0, 0));
            g.FillPath(&shBr, &shPath);

            Gdiplus::GraphicsPath bgPath;
            AddRoundedRectPath(bgPath, x, y, w, h, rad);
            Gdiplus::SolidBrush bgBr(Gdiplus::Color(242, 28, 33, 44));
            Gdiplus::Pen bdPen(Gdiplus::Color(90, 255, 255, 255), 1.0f);
            g.FillPath(&bgBr, &bgPath);
            g.DrawPath(&bdPen, &bgPath);
        };

        drawBarBg(m_toolbarRect);

        Gdiplus::Pen sepPen(Gdiplus::Color(70, 255, 255, 255), 1.0f);
        for (size_t i = 0; i < m_toolbarBtns.size(); ++i) {
            const auto& b = m_toolbarBtns[i];
            bool active = IsToolActive(b.action);
            bool hovered = (static_cast<int>(i) == m_hoverBtnIdx);
            bool disabled = (b.action == ToolbarAction::Undo && m_undoStack.empty()) ||
                            (b.action == ToolbarAction::Redo && m_redoStack.empty());

            if (active || (hovered && !disabled)) {
                Gdiplus::GraphicsPath hp;
                AddRoundedRectPath(hp, static_cast<float>(b.rect.left), static_cast<float>(b.rect.top),
                                   static_cast<float>(RectWidth(b.rect)), static_cast<float>(RectHeight(b.rect)),
                                   5.0f * m_scale);
                Gdiplus::SolidBrush hbr(active
                    ? Gdiplus::Color(230, 37, 99, 235)
                    : Gdiplus::Color(90, 255, 255, 255));
                g.FillPath(&hbr, &hp);
            }

            Gdiplus::Color iconCol(255, 235, 240, 248);
            if (disabled) {
                iconCol = Gdiplus::Color(95, 160, 170, 185);
            } else if (b.action == ToolbarAction::CopyDone) {
                iconCol = Gdiplus::Color(255, 52, 211, 153);
            } else if (b.action == ToolbarAction::Cancel) {
                iconCol = Gdiplus::Color(255, 248, 113, 113);
            } else if (active) {
                iconCol = Gdiplus::Color(255, 255, 255, 255);
            }

            float cx = (b.rect.left + b.rect.right) * 0.5f;
            float cy = (b.rect.top + b.rect.bottom) * 0.5f;
            DrawToolbarIcon(g, b.action, cx, cy, m_scale, iconCol);

            if (b.isSeparatorAfter && i + 1 < m_toolbarBtns.size()) {
                float sx = static_cast<float>(b.rect.right) + 5.0f * m_scale;
                g.DrawLine(&sepPen, sx, b.rect.top + 5 * m_scale, sx, b.rect.bottom - 5 * m_scale);
            }
        }

        // 二级属性栏（粗细圆点 + 颜色色块）
        if (RectWidth(m_subBarRect) > 0) {
            drawBarBg(m_subBarRect);
            const float dotRadii[3] = { 3.0f * m_scale, 5.0f * m_scale, 7.2f * m_scale };
            for (int i = 0; i < static_cast<int>(m_sizeRects.size()); ++i) {
                const RECT& r = m_sizeRects[i];
                float cx = (r.left + r.right) * 0.5f;
                float cy = (r.top + r.bottom) * 0.5f;
                if (i == m_sizeIdx || i == m_hoverSizeIdx) {
                    Gdiplus::SolidBrush hl(i == m_sizeIdx
                        ? Gdiplus::Color(220, 37, 99, 235)
                        : Gdiplus::Color(70, 255, 255, 255));
                    float hr = 10.5f * m_scale;
                    g.FillEllipse(&hl, cx - hr, cy - hr, hr * 2, hr * 2);
                }
                Gdiplus::SolidBrush dotBr(Gdiplus::Color(255, 240, 245, 255));
                float dr = dotRadii[i];
                g.FillEllipse(&dotBr, cx - dr, cy - dr, dr * 2, dr * 2);
            }

            if (!m_colorRects.empty()) {
                float sx = static_cast<float>(m_sizeRects.back().right) + 7.0f * m_scale;
                g.DrawLine(&sepPen, sx, m_subBarRect.top + 8 * m_scale, sx, m_subBarRect.bottom - 8 * m_scale);

                for (int i = 0; i < static_cast<int>(m_colorRects.size()); ++i) {
                    const RECT& r = m_colorRects[i];
                    float cx = (r.left + r.right) * 0.5f;
                    float cy = (r.top + r.bottom) * 0.5f;
                    float cr = 7.2f * m_scale;

                    Gdiplus::SolidBrush cbr(ToGdipColor(kColorPresets[i].rgb));
                    g.FillEllipse(&cbr, cx - cr, cy - cr, cr * 2, cr * 2);

                    if (i == m_colorIdx) {
                        Gdiplus::Pen selP(Gdiplus::Color(255, 255, 255, 255), 2.0f);
                        float orad = cr + 2.0f * m_scale;
                        g.DrawEllipse(&selP, cx - orad, cy - orad, orad * 2, orad * 2);
                    } else if (i == m_hoverColorIdx) {
                        Gdiplus::Pen hovP(Gdiplus::Color(180, 255, 255, 255), 1.3f);
                        float orad = cr + 1.5f * m_scale;
                        g.DrawEllipse(&hovP, cx - orad, cy - orad, orad * 2, orad * 2);
                    }
                }
            } else if (!m_mosaicModeRects.empty()) {
                float sx = static_cast<float>(m_sizeRects.back().right) + 7.0f * m_scale;
                g.DrawLine(&sepPen, sx, m_subBarRect.top + 8 * m_scale, sx, m_subBarRect.bottom - 8 * m_scale);

                auto drawSubBtnBg = [&](const RECT& r, bool active, bool hovered) {
                    if (!active && !hovered) return;
                    Gdiplus::GraphicsPath hp;
                    AddRoundedRectPath(hp, static_cast<float>(r.left), static_cast<float>(r.top),
                                       static_cast<float>(RectWidth(r)), static_cast<float>(RectHeight(r)),
                                       4.5f * m_scale);
                    Gdiplus::SolidBrush hbr(active
                        ? Gdiplus::Color(220, 37, 99, 235)
                        : Gdiplus::Color(70, 255, 255, 255));
                    g.FillPath(&hbr, &hp);
                };

                // 形态切换：涂抹 / 矩形
                for (int i = 0; i < static_cast<int>(m_mosaicModeRects.size()); ++i) {
                    const RECT& r = m_mosaicModeRects[i];
                    bool active = (i == 0 && m_mosaicMode == MosaicMode::Brush) ||
                                  (i == 1 && m_mosaicMode == MosaicMode::Rect);
                    drawSubBtnBg(r, active, i == m_hoverMosaicModeIdx);

                    float cx = (r.left + r.right) * 0.5f;
                    float cy = (r.top + r.bottom) * 0.5f;
                    float s = m_scale * 0.85f;
                    Gdiplus::Color iconCol = active
                        ? Gdiplus::Color(255, 255, 255, 255)
                        : Gdiplus::Color(235, 225, 232, 245);

                    if (i == 0) {
                        DrawToolbarIcon(g, ToolbarAction::ToolPen, cx, cy, s, iconCol);
                    } else {
                        DrawToolbarIcon(g, ToolbarAction::ToolRect, cx, cy, s, iconCol);
                    }
                }

                // 效果切换：像素马赛克 / 高斯模糊
                if (!m_mosaicStyleRects.empty()) {
                    float sx2 = static_cast<float>(m_mosaicModeRects.back().right) + 7.0f * m_scale;
                    g.DrawLine(&sepPen, sx2, m_subBarRect.top + 8 * m_scale, sx2, m_subBarRect.bottom - 8 * m_scale);

                    for (int i = 0; i < static_cast<int>(m_mosaicStyleRects.size()); ++i) {
                        const RECT& r = m_mosaicStyleRects[i];
                        bool active = (i == 0 && m_mosaicStyle == MosaicStyle::Pixelate) ||
                                      (i == 1 && m_mosaicStyle == MosaicStyle::Blur);
                        drawSubBtnBg(r, active, i == m_hoverMosaicStyleIdx);

                        float cx = (r.left + r.right) * 0.5f;
                        float cy = (r.top + r.bottom) * 0.5f;
                        float s = m_scale * 0.85f;
                        Gdiplus::Color iconCol = active
                            ? Gdiplus::Color(255, 255, 255, 255)
                            : Gdiplus::Color(235, 225, 232, 245);

                        if (i == 0) {
                            // 像素马赛克图标（3x3 棋盘格）
                            DrawToolbarIcon(g, ToolbarAction::ToolMosaic, cx, cy, s, iconCol);
                        } else {
                            // 高斯模糊图标（水滴轮廓 + 柔和半透明内芯）
                            Gdiplus::GraphicsPath drop;
                            drop.AddBezier(
                                cx, cy - 6.8f * s,
                                cx + 4.8f * s, cy - 1.2f * s,
                                cx + 6.0f * s, cy + 5.8f * s,
                                cx, cy + 6.4f * s);
                            drop.AddBezier(
                                cx, cy + 6.4f * s,
                                cx - 6.0f * s, cy + 5.8f * s,
                                cx - 4.8f * s, cy - 1.2f * s,
                                cx, cy - 6.8f * s);
                            drop.CloseFigure();

                            Gdiplus::SolidBrush softFill(Gdiplus::Color(115, iconCol.GetR(), iconCol.GetG(), iconCol.GetB()));
                            Gdiplus::Pen dropPen(iconCol, (std::max)(1.4f, 1.65f * s));
                            dropPen.SetLineJoin(Gdiplus::LineJoinRound);
                            g.FillPath(&softFill, &drop);
                            g.DrawPath(&dropPen, &drop);
                        }
                    }
                }

            }
        }

        // 统一在两栏外侧绘制提示，避免上翻时副栏盖住主栏提示。
        const RECT* anchor = nullptr;
        const wchar_t* tip = nullptr;
        if (m_hoverBtnIdx >= 0 && m_hoverBtnIdx < int(m_toolbarBtns.size())) {
            anchor = &m_toolbarBtns[m_hoverBtnIdx].rect;
            tip = m_toolbarBtns[m_hoverBtnIdx].tooltip;
        } else if (m_hoverMosaicModeIdx >= 0 && m_hoverMosaicModeIdx < int(m_mosaicModeRects.size())) {
            anchor = &m_mosaicModeRects[m_hoverMosaicModeIdx];
            tip = m_hoverMosaicModeIdx == 0 ? L"涂抹区域" : L"矩形框选";
        } else if (m_hoverMosaicStyleIdx >= 0 && m_hoverMosaicStyleIdx < int(m_mosaicStyleRects.size())) {
            anchor = &m_mosaicStyleRects[m_hoverMosaicStyleIdx];
            tip = m_hoverMosaicStyleIdx == 0 ? L"像素马赛克" : L"高斯模糊";
        }
        if (!anchor) return;

        Gdiplus::FontFamily ff(L"Microsoft YaHei UI");
        Gdiplus::Font font(&ff, 11.5f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::RectF mr;
        g.MeasureString(tip, -1, &font, Gdiplus::PointF(0, 0), &mr);
        int tw = int(std::ceil(mr.Width + 14 * m_scale));
        int th = int(std::ceil(mr.Height + 6 * m_scale));
        RECT bars{};
        UnionRect(&bars, &m_toolbarRect, &m_subBarRect);
        const int gap = int(6 * m_scale);
        int tx = layout::Fit((anchor->left + anchor->right - tw) / 2, tw, m_work.left + 4, m_work.right - 4);
        int ty = bars.top - th - gap;
        if (ty < m_work.top + 4 || (m_subBarRect.top >= m_toolbarRect.bottom &&
                                     bars.bottom + gap + th <= m_work.bottom - 4))
            ty = bars.bottom + gap;
        if (ty + th > m_work.bottom - 4) return;
        Gdiplus::GraphicsPath tp;
        AddRoundedRectPath(tp, float(tx), float(ty), float(tw), float(th), 4.0f * m_scale);
        Gdiplus::SolidBrush tbg(Gdiplus::Color(235, 15, 18, 26));
        Gdiplus::SolidBrush ttxt(Gdiplus::Color(255, 240, 245, 255));
        g.FillPath(&tbg, &tp);
        Gdiplus::StringFormat sf;
        sf.SetAlignment(Gdiplus::StringAlignmentCenter);
        sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(tip, -1, &font, Gdiplus::RectF(float(tx), float(ty), float(tw), float(th)), &sf, &ttxt);
    }

    // ============================================================
    // 窗口消息处理
    // ============================================================
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;

            case WM_CLOSE:
                if (!IsSaveDialogOpen()) Close();
                return 0;

            case WM_DISPLAYCHANGE:
                if (m_phase != Phase::Editing) {
                    Close();
                    return 0;
                }
                // 保留可导出的快照及标注，禁止继续从改变后的桌面采集长图。
                m_displayChanged = true;
                m_pointerScreen = m_selectionScreen = {};
                SetWindowPos(m_hwnd, nullptr, m_screen.vx, m_screen.vy, m_screen.vw, m_screen.vh,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                ShowHint(L"显示布局已变化，当前截图仍可保存");
                return 0;

            case WM_PAINT: {
                PAINTSTRUCT ps;
                HDC hdc = BeginPaint(m_hwnd, &ps);
                if (m_backDC && m_srcDC && !IsRectEmpty(&ps.rcPaint)) {
                    PaintOverlay(ps.rcPaint);
                    BitBlt(hdc, ps.rcPaint.left, ps.rcPaint.top,
                           ps.rcPaint.right - ps.rcPaint.left,
                           ps.rcPaint.bottom - ps.rcPaint.top,
                           m_backDC, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
                }
                EndPaint(m_hwnd, &ps);
                return 0;
            }

            case WM_CTLCOLOREDIT: {
                HDC hdcEdit = reinterpret_cast<HDC>(wParam);
                COLORREF fg = kColorPresets[m_colorIdx].rgb;
                int luma = (GetRValue(fg) * 299 + GetGValue(fg) * 587 + GetBValue(fg) * 114) / 1000;
                SetTextColor(hdcEdit, fg);
                if (luma < 90) {
                    SetBkColor(hdcEdit, RGB(245, 247, 250));
                    return reinterpret_cast<LRESULT>(m_editLightBg);
                } else {
                    SetBkColor(hdcEdit, RGB(28, 33, 44));
                    return reinterpret_cast<LRESULT>(m_editDarkBg);
                }
            }

            case WM_CAPTURECHANGED: {
                if (m_phase == Phase::Selecting) {
                    m_phase = Phase::Hovering;
                    UpdateHoverWindow(m_cursorLocal);
                }
                if (m_annDragHandle != AnnHandle::None) {
                    if (m_annDragMoved && m_selectedAnnIdx >= 0 &&
                        m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                        std::swap(m_annotations[m_selectedAnnIdx], m_annDragOrig);
                        PushCurrentToUndo();
                        std::swap(m_annotations[m_selectedAnnIdx], m_annDragOrig);
                    }
                    m_annDragHandle = AnnHandle::None;
                    m_annDragMoved = false;
                }
                m_dragMode = DragMode::None;
                m_isDrawing = false;
                m_pressedToolbarBtn = -1;
                m_rbuttonDown = false;
                Redraw();
                return 0;
            }

            case WM_SETCURSOR: {
                if (LOWORD(lParam) == HTCLIENT) {
                    if (m_phase == Phase::Editing) {
                        if (PointInRect(m_cursorLocal, m_toolbarRect) || PointInRect(m_cursorLocal, m_subBarRect)) {
                            SetCursor(LoadCursorW(nullptr, IDC_HAND));
                            return TRUE;
                        }
                        if (m_annDragHandle != AnnHandle::None) {
                            SetCursor(GetCursorForAnnHandle(m_annDragHandle));
                            return TRUE;
                        }
                        if (m_dragMode != DragMode::None) {
                            SetCursor(GetCursorForDragMode(m_dragMode));
                            return TRUE;
                        }
                        if (!m_isDrawing && !m_textEdit) {
                            if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                                AnnHandle ah = HitTestAnnotationHandle(m_annotations[m_selectedAnnIdx], m_cursorLocal, m_scale);
                                if (ah != AnnHandle::None) {
                                    SetCursor(GetCursorForAnnHandle(ah));
                                    return TRUE;
                                }
                            }
                            DragMode borderDm = HitTestSelectionBorder(m_cursorLocal);
                            if (borderDm != DragMode::None) {
                                SetCursor(GetCursorForDragMode(borderDm));
                                return TRUE;
                            }
                            if (HitTestEditableAnnotation(m_cursorLocal) >= 0) {
                                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                                return TRUE;
                            }
                        }
                        if (m_tool == ToolType::Text && PointInRect(m_cursorLocal, m_selRect)) {
                            SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                            return TRUE;
                        }
                        if (m_tool == ToolType::None && PointInRect(m_cursorLocal, m_selRect)) {
                            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                            return TRUE;
                        }
                    }
                    SetCursor(LoadCursorW(nullptr, IDC_CROSS));
                    return TRUE;
                }
                break;
            }

            case WM_LBUTTONDOWN: {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                m_cursorLocal = pt;

                if (m_phase == Phase::Hovering) {
                    m_phase = Phase::Selecting;
                    m_selectAnchor = pt;
                    m_selRect = { pt.x, pt.y, pt.x, pt.y };
                    SetCapture(m_hwnd);
                    Redraw();
                    return 0;
                }

                if (m_phase == Phase::Editing) {
                    // 优先判断工具栏点击（在 WM_LBUTTONUP 释放于同一按钮时才触发，防止误点退出及松开事件穿透）
                    if (PointInRect(pt, m_toolbarRect)) {
                        m_pressedToolbarBtn = -1;
                        for (int i = 0; i < static_cast<int>(m_toolbarBtns.size()); ++i) {
                            if (PointInRect(pt, m_toolbarBtns[i].rect)) {
                                m_pressedToolbarBtn = i;
                                break;
                            }
                        }
                        return 0;
                    }
                    // 判断二级属性栏点击
                    if (PointInRect(pt, m_subBarRect)) {
                        for (int i = 0; i < static_cast<int>(m_sizeRects.size()); ++i) {
                            if (PointInRect(pt, m_sizeRects[i])) {
                                m_sizeIdx = i;
                                if (m_textEdit) {
                                    // 同步更新正在输入的字号（先切换新字体再释放旧句柄，避免悬空 GDI 句柄）
                                    int fontPx = static_cast<int>(kFontPresets[m_sizeIdx] * m_textScale);
                                    HFONT newFont = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
                                    if (newFont) {
                                        HFONT oldFont = m_textFont;
                                        m_textFont = newFont;
                                        SendMessageW(m_textEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_textFont), TRUE);
                                        if (oldFont) DeleteObject(oldFont);
                                        AutoResizeTextEdit();
                                    }
                                } else if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                                    auto& ann = m_annotations[m_selectedAnnIdx];
                                    if (ann.type == ToolType::Text) {
                                        int newFs = static_cast<int>(kFontPresets[m_sizeIdx] * m_textScale);
                                        if (ann.fontSize != newFs) {
                                            PushCurrentToUndo();
                                            ann.fontSize = newFs;
                                        }
                                    } else {
                                        int newSw = (ann.type == ToolType::Mosaic)
                                            ? kMosaicPresets[m_sizeIdx]
                                            : kStrokePresets[m_sizeIdx];
                                        if (ann.strokeWidth != newSw) {
                                            PushCurrentToUndo();
                                            ann.strokeWidth = newSw;
                                        }
                                    }
                                }
                                Redraw();
                                return 0;
                            }
                        }
                        for (int i = 0; i < static_cast<int>(m_colorRects.size()); ++i) {
                            if (PointInRect(pt, m_colorRects[i])) {
                                m_colorIdx = i;
                                if (m_textEdit) {
                                    InvalidateRect(m_textEdit, nullptr, TRUE);
                                } else if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                                    auto& ann = m_annotations[m_selectedAnnIdx];
                                    COLORREF newCol = kColorPresets[m_colorIdx].rgb;
                                    if (ann.type != ToolType::Mosaic && ann.color != newCol) {
                                        PushCurrentToUndo();
                                        ann.color = newCol;
                                    }
                                }
                                Redraw();
                                return 0;
                            }
                        }
                        for (int i = 0; i < static_cast<int>(m_mosaicModeRects.size()); ++i) {
                            if (PointInRect(pt, m_mosaicModeRects[i])) {
                                MosaicMode newMode = (i == 0) ? MosaicMode::Brush : MosaicMode::Rect;
                                m_mosaicMode = newMode;
                                m_tool = ToolType::Mosaic;
                                if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size()) &&
                                    m_annotations[m_selectedAnnIdx].type == ToolType::Mosaic &&
                                    m_annotations[m_selectedAnnIdx].mosaicMode != newMode) {
                                    m_selectedAnnIdx = -1;
                                }
                                Redraw();
                                return 0;
                            }
                        }
                        for (int i = 0; i < static_cast<int>(m_mosaicStyleRects.size()); ++i) {
                            if (PointInRect(pt, m_mosaicStyleRects[i])) {
                                MosaicStyle newStyle = (i == 0) ? MosaicStyle::Pixelate : MosaicStyle::Blur;
                                m_mosaicStyle = newStyle;
                                if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size()) &&
                                    m_annotations[m_selectedAnnIdx].type == ToolType::Mosaic) {
                                    auto& ann = m_annotations[m_selectedAnnIdx];
                                    if (ann.mosaicStyle != newStyle) {
                                        PushCurrentToUndo();
                                        ann.mosaicStyle = newStyle;
                                    }
                                } else {
                                    m_tool = ToolType::Mosaic;
                                }
                                Redraw();
                                return 0;
                            }
                        }
                        return 0;
                    }

                    // 点击输入框外部则提交文字
                    if (m_textEdit) {
                        CommitTextEdit();
                        Redraw();
                        if (m_tool == ToolType::Text && PointInRect(pt, m_selRect)) {
                            int hitIdx = HitTestEditableAnnotation(pt);
                            if (hitIdx < 0) {
                                BeginTextEdit(pt);
                            }
                        }
                        return 0;
                    }

                    // 1. 最高优先级：命中当前已选中标注的控制手柄（箭头端点 / 矩形椭圆8手柄）
                    if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                        AnnHandle ah = HitTestAnnotationHandle(m_annotations[m_selectedAnnIdx], pt, m_scale);
                        if (ah != AnnHandle::None) {
                            m_annDragHandle = ah;
                            m_annDragStartPt = pt;
                            m_annDragOrig = m_annotations[m_selectedAnnIdx];
                            m_annDragMoved = false;
                            SetCapture(m_hwnd);
                            Redraw();
                            return 0;
                        }
                    }

                    // 2. 选区 8 个调整手柄（边框与四角）
                    DragMode borderDm = HitTestSelectionBorder(pt);
                    if (borderDm != DragMode::None) {
                        m_dragMode = borderDm;
                        m_dragStartPt = pt;
                        m_dragStartSel = m_selRect;
                        SetCapture(m_hwnd);
                        Redraw();
                        return 0;
                    }

                    // 3. 命中当前允许编辑的标注时，选中并进入拖动模式。
                    int hitAnn = HitTestEditableAnnotation(pt);
                    if (hitAnn >= 0) {
                        m_selectedAnnIdx = hitAnn;
                        SyncSubBarFromAnnotation(m_annotations[hitAnn]);
                        m_annDragHandle = AnnHandle::Move;
                        m_annDragStartPt = pt;
                        m_annDragOrig = m_annotations[hitAnn];
                        m_annDragMoved = false;
                        SetCapture(m_hwnd);
                        Redraw();
                        return 0;
                    }

                    // 4. 点击空白处：取消当前标注选中
                    if (m_selectedAnnIdx >= 0) {
                        m_selectedAnnIdx = -1;
                        if (m_tool == ToolType::None) {
                            if (PointInRect(pt, m_selRect)) {
                                m_dragMode = DragMode::MoveSel;
                                m_dragStartPt = pt;
                                m_dragStartSel = m_selRect;
                                SetCapture(m_hwnd);
                            }
                            Redraw();
                            return 0;
                        }
                    }

                    // 5. 无工具时点击选区空白处：整体拖动选区
                    if (m_tool == ToolType::None && PointInRect(pt, m_selRect)) {
                        m_dragMode = DragMode::MoveSel;
                        m_dragStartPt = pt;
                        m_dragStartSel = m_selRect;
                        SetCapture(m_hwnd);
                        Redraw();
                        return 0;
                    }

                    // 6. 选区内启动绘图工具
                    if (m_tool != ToolType::None && PointInRect(pt, m_selRect)) {
                        if (m_tool == ToolType::Text) {
                            BeginTextEdit(pt);
                            return 0;
                        }
                        if (m_tool == ToolType::Step) {
                            PushCurrentToUndo();
                            Annotation a;
                            a.type = ToolType::Step;
                            a.color = kColorPresets[m_colorIdx].rgb;
                            a.strokeWidth = kStrokePresets[m_sizeIdx];
                            a.stepNumber = m_stepCounter++;
                            a.start = pt;
                            m_annotations.push_back(std::move(a));
                            m_selectedAnnIdx = static_cast<int>(m_annotations.size()) - 1;
                            Redraw();
                            return 0;
                        }

                        m_isDrawing = true;
                        m_currentDraw = Annotation{};
                        m_currentDraw.type = m_tool;
                        m_currentDraw.mosaicMode = m_mosaicMode;
                        m_currentDraw.mosaicStyle = m_mosaicStyle;
                        m_currentDraw.color = kColorPresets[m_colorIdx].rgb;
                        m_currentDraw.strokeWidth = (m_tool == ToolType::Mosaic)
                            ? kMosaicPresets[m_sizeIdx]
                            : kStrokePresets[m_sizeIdx];
                        m_currentDraw.start = pt;
                        m_currentDraw.end = pt;
                        if (m_tool == ToolType::Pen || m_tool == ToolType::Highlight ||
                            (m_tool == ToolType::Mosaic && m_mosaicMode == MosaicMode::Brush)) {
                            m_currentDraw.points.push_back(pt);
                        }
                        SetCapture(m_hwnd);
                        Redraw();
                        return 0;
                    }
                }
                return 0;
            }

            case WM_MOUSEMOVE: {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                POINT prev = m_cursorLocal;
                m_cursorLocal = pt;

                if (m_phase == Phase::Hovering) {
                    const RECT oldWindow = m_hoverWinRect;
                    const HMONITOR oldMonitor = m_pointerScreen.monitor;
                    UpdateHoverWindow(pt);
                    UpdatePointerDisplay();
                    if (oldMonitor != m_pointerScreen.monitor || !EqualRect(&oldWindow, &m_hoverWinRect)) {
                        Redraw();
                    } else {
                        const auto before = PlaceMagnifier(prev, m_scale, m_work);
                        const auto after = PlaceMagnifier(pt, m_scale, m_work);
                        RECT dirty{};
                        UnionRect(&dirty, &before.box, &after.box);
                        InflateRect(&dirty, 4, 4); // 外框和阴影
                        InvalidateRect(m_hwnd, &dirty, FALSE);
                    }
                    return 0;
                }

                if (m_phase == Phase::Selecting) {
                    POINT endPt = pt;
                    if (GetKeyState(VK_SHIFT) & 0x8000) {
                        int dx = endPt.x - m_selectAnchor.x;
                        int dy = endPt.y - m_selectAnchor.y;
                        int maxX = (dx >= 0) ? (m_screen.vw - m_selectAnchor.x) : m_selectAnchor.x;
                        int maxY = (dy >= 0) ? (m_screen.vh - m_selectAnchor.y) : m_selectAnchor.y;
                        int side = (std::min)((std::max)(std::abs(dx), std::abs(dy)), (std::min)(maxX, maxY));
                        endPt.x = m_selectAnchor.x + (dx >= 0 ? side : -side);
                        endPt.y = m_selectAnchor.y + (dy >= 0 ? side : -side);
                    }
                    m_selRect = NormalizeRect(m_selectAnchor, endPt);
                    Redraw();
                    return 0;
                }

                if (m_phase == Phase::Editing) {
                    if (m_annDragHandle != AnnHandle::None &&
                        m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                        auto& ann = m_annotations[m_selectedAnnIdx];
                        int dx = pt.x - m_annDragStartPt.x;
                        int dy = pt.y - m_annDragStartPt.y;
                        if (std::abs(dx) >= 1 || std::abs(dy) >= 1) {
                            m_annDragMoved = true;
                        }
                        if (m_annDragHandle == AnnHandle::Move) {
                            ann = m_annDragOrig;
                            TranslateAnnotation(ann, dx, dy);
                        } else if (ann.type == ToolType::Arrow &&
                                   (m_annDragHandle == AnnHandle::Start || m_annDragHandle == AnnHandle::End)) {
                            POINT clamped = {
                                (std::max)(m_selRect.left, (std::min)(pt.x, m_selRect.right)),
                                (std::max)(m_selRect.top,  (std::min)(pt.y, m_selRect.bottom))
                            };
                            POINT anchor = (m_annDragHandle == AnnHandle::Start) ? m_annDragOrig.end : m_annDragOrig.start;
                            if (GetKeyState(VK_SHIFT) & 0x8000) {
                                int adx = clamped.x - anchor.x;
                                int ady = clamped.y - anchor.y;
                                double dist = std::hypot(static_cast<double>(adx), static_cast<double>(ady));
                                if (dist >= 1.0) {
                                    constexpr double kStep = 3.14159265358979323846 / 4.0;
                                    double snapped = std::round(std::atan2(static_cast<double>(ady), static_cast<double>(adx)) / kStep) * kStep;
                                    clamped.x = anchor.x + static_cast<LONG>(std::round(std::cos(snapped) * dist));
                                    clamped.y = anchor.y + static_cast<LONG>(std::round(std::sin(snapped) * dist));
                                    clamped.x = (std::max)(m_selRect.left, (std::min)(clamped.x, m_selRect.right));
                                    clamped.y = (std::max)(m_selRect.top,  (std::min)(clamped.y, m_selRect.bottom));
                                }
                            }
                            if (m_annDragHandle == AnnHandle::Start) {
                                ann.start = clamped;
                                ann.end = anchor;
                            } else {
                                ann.start = anchor;
                                ann.end = clamped;
                            }
                        } else if (ann.type == ToolType::Rect || ann.type == ToolType::Ellipse ||
                                   (ann.type == ToolType::Mosaic && ann.mosaicMode == MosaicMode::Rect)) {
                            RECT r = NormalizeRect(m_annDragOrig.start, m_annDragOrig.end);
                            bool isCorner = (m_annDragHandle == AnnHandle::TL || m_annDragHandle == AnnHandle::TR ||
                                             m_annDragHandle == AnnHandle::BR || m_annDragHandle == AnnHandle::BL);
                            if (isCorner && (GetKeyState(VK_SHIFT) & 0x8000)) {
                                POINT anchor = {
                                    (m_annDragHandle == AnnHandle::TL || m_annDragHandle == AnnHandle::BL) ? r.right : r.left,
                                    (m_annDragHandle == AnnHandle::TL || m_annDragHandle == AnnHandle::TR) ? r.bottom : r.top
                                };
                                POINT clamped = {
                                    (std::max)(m_selRect.left, (std::min)(pt.x, m_selRect.right)),
                                    (std::max)(m_selRect.top,  (std::min)(pt.y, m_selRect.bottom))
                                };
                                int adx = clamped.x - anchor.x;
                                int ady = clamped.y - anchor.y;
                                int maxX = (adx >= 0) ? (m_selRect.right - anchor.x) : (anchor.x - m_selRect.left);
                                int maxY = (ady >= 0) ? (m_selRect.bottom - anchor.y) : (anchor.y - m_selRect.top);
                                int side = (std::min)((std::max)(std::abs(adx), std::abs(ady)), (std::min)(maxX, maxY));
                                POINT endPt = {
                                    anchor.x + (adx >= 0 ? side : -side),
                                    anchor.y + (ady >= 0 ? side : -side)
                                };
                                RECT nr = NormalizeRect(anchor, endPt);
                                if (RectWidth(nr) >= 4 && RectHeight(nr) >= 4) {
                                    ann.start = { nr.left, nr.top };
                                    ann.end = { nr.right, nr.bottom };
                                }
                            } else {
                                if (m_annDragHandle == AnnHandle::TL || m_annDragHandle == AnnHandle::L || m_annDragHandle == AnnHandle::BL)
                                    r.left += dx;
                                if (m_annDragHandle == AnnHandle::TR || m_annDragHandle == AnnHandle::R || m_annDragHandle == AnnHandle::BR)
                                    r.right += dx;
                                if (m_annDragHandle == AnnHandle::TL || m_annDragHandle == AnnHandle::T || m_annDragHandle == AnnHandle::TR)
                                    r.top += dy;
                                if (m_annDragHandle == AnnHandle::BL || m_annDragHandle == AnnHandle::B || m_annDragHandle == AnnHandle::BR)
                                    r.bottom += dy;
                                RECT nr = NormalizeRect({ r.left, r.top }, { r.right, r.bottom });
                                nr.left   = (std::max)(m_selRect.left,   nr.left);
                                nr.top    = (std::max)(m_selRect.top,    nr.top);
                                nr.right  = (std::min)(m_selRect.right,  nr.right);
                                nr.bottom = (std::min)(m_selRect.bottom, nr.bottom);
                                if (RectWidth(nr) >= 4 && RectHeight(nr) >= 4) {
                                    ann.start = { nr.left, nr.top };
                                    ann.end = { nr.right, nr.bottom };
                                }
                            }
                        }
                        Redraw();
                        return 0;
                    }

                    if (m_dragMode != DragMode::None) {
                        int dx = pt.x - m_dragStartPt.x;
                        int dy = pt.y - m_dragStartPt.y;
                        RECT r = m_dragStartSel;
                        if (m_dragMode == DragMode::MoveSel) {
                            int w = RectWidth(r), h = RectHeight(r);
                            int nl = (std::max)(0, (std::min)(static_cast<int>(r.left + dx), m_screen.vw - w));
                            int nt = (std::max)(0, (std::min)(static_cast<int>(r.top + dy), m_screen.vh - h));
                            m_selRect = { nl, nt, nl + w, nt + h };
                        } else {
                            if (m_dragMode == DragMode::ResizeTL || m_dragMode == DragMode::ResizeL || m_dragMode == DragMode::ResizeBL)
                                r.left += dx;
                            if (m_dragMode == DragMode::ResizeTR || m_dragMode == DragMode::ResizeR || m_dragMode == DragMode::ResizeBR)
                                r.right += dx;
                            if (m_dragMode == DragMode::ResizeTL || m_dragMode == DragMode::ResizeT || m_dragMode == DragMode::ResizeTR)
                                r.top += dy;
                            if (m_dragMode == DragMode::ResizeBL || m_dragMode == DragMode::ResizeB || m_dragMode == DragMode::ResizeBR)
                                r.bottom += dy;

                            RECT nr = NormalizeRect({ r.left, r.top }, { r.right, r.bottom });
                            nr.left   = (std::max)(0L, nr.left);
                            nr.top    = (std::max)(0L, nr.top);
                            nr.right  = (std::min)(static_cast<LONG>(m_screen.vw), nr.right);
                            nr.bottom = (std::min)(static_cast<LONG>(m_screen.vh), nr.bottom);
                            if (RectWidth(nr) >= 4 && RectHeight(nr) >= 4) {
                                m_selRect = nr;
                            }
                        }
                        Redraw();
                        return 0;
                    }

                    if (m_isDrawing) {
                        POINT clamped = {
                            (std::max)(m_selRect.left, (std::min)(pt.x, m_selRect.right)),
                            (std::max)(m_selRect.top,  (std::min)(pt.y, m_selRect.bottom))
                        };
                        if (m_currentDraw.type == ToolType::Pen ||
                            m_currentDraw.type == ToolType::Highlight ||
                            (m_currentDraw.type == ToolType::Mosaic && m_currentDraw.mosaicMode == MosaicMode::Brush)) {
                            if (m_currentDraw.points.empty() ||
                                std::abs(clamped.x - m_currentDraw.points.back().x) >= 2 ||
                                std::abs(clamped.y - m_currentDraw.points.back().y) >= 2) {
                                m_currentDraw.points.push_back(clamped);
                            } else {
                                return 0;
                            }
                        } else {
                            if (GetKeyState(VK_SHIFT) & 0x8000) {
                                int dx = clamped.x - m_currentDraw.start.x;
                                int dy = clamped.y - m_currentDraw.start.y;
                                if (m_currentDraw.type == ToolType::Rect ||
                                    m_currentDraw.type == ToolType::Ellipse ||
                                    (m_currentDraw.type == ToolType::Mosaic && m_currentDraw.mosaicMode == MosaicMode::Rect)) {
                                    int maxX = (dx >= 0) ? (m_selRect.right - m_currentDraw.start.x) : (m_currentDraw.start.x - m_selRect.left);
                                    int maxY = (dy >= 0) ? (m_selRect.bottom - m_currentDraw.start.y) : (m_currentDraw.start.y - m_selRect.top);
                                    int side = (std::min)((std::max)(std::abs(dx), std::abs(dy)), (std::min)(maxX, maxY));
                                    clamped.x = m_currentDraw.start.x + (dx >= 0 ? side : -side);
                                    clamped.y = m_currentDraw.start.y + (dy >= 0 ? side : -side);
                                } else if (m_currentDraw.type == ToolType::Arrow) {
                                    double dist = std::hypot(static_cast<double>(dx), static_cast<double>(dy));
                                    if (dist >= 1.0) {
                                        constexpr double kStep = 3.14159265358979323846 / 4.0;
                                        double snapped = std::round(std::atan2(static_cast<double>(dy), static_cast<double>(dx)) / kStep) * kStep;
                                        clamped.x = m_currentDraw.start.x + static_cast<LONG>(std::round(std::cos(snapped) * dist));
                                        clamped.y = m_currentDraw.start.y + static_cast<LONG>(std::round(std::sin(snapped) * dist));
                                        clamped.x = (std::max)(m_selRect.left, (std::min)(clamped.x, m_selRect.right));
                                        clamped.y = (std::max)(m_selRect.top,  (std::min)(clamped.y, m_selRect.bottom));
                                    }
                                }
                            }
                            m_currentDraw.end = clamped;
                        }
                        Redraw();
                        return 0;
                    }

                    // 更新工具栏按钮与标注悬停高亮
                    int prevBtn = m_hoverBtnIdx, prevCol = m_hoverColorIdx, prevSz = m_hoverSizeIdx;
                    int prevMosaicMode = m_hoverMosaicModeIdx;
                    int prevMosaicStyle = m_hoverMosaicStyleIdx;
                    int prevHoverAnn = m_hoverAnnIdx;
                    AnnHandle prevHoverHandle = m_hoverAnnHandle;
                    m_hoverBtnIdx = -1;
                    m_hoverColorIdx = -1;
                    m_hoverSizeIdx = -1;
                    m_hoverMosaicModeIdx = -1;
                    m_hoverMosaicStyleIdx = -1;
                    m_hoverAnnIdx = -1;
                    m_hoverAnnHandle = AnnHandle::None;
                    if (PointInRect(pt, m_toolbarRect)) {
                        for (int i = 0; i < static_cast<int>(m_toolbarBtns.size()); ++i) {
                            if (PointInRect(pt, m_toolbarBtns[i].rect)) {
                                m_hoverBtnIdx = i;
                                break;
                            }
                        }
                    } else if (PointInRect(pt, m_subBarRect)) {
                        for (int i = 0; i < static_cast<int>(m_sizeRects.size()); ++i) {
                            if (PointInRect(pt, m_sizeRects[i])) { m_hoverSizeIdx = i; break; }
                        }
                        for (int i = 0; i < static_cast<int>(m_colorRects.size()); ++i) {
                            if (PointInRect(pt, m_colorRects[i])) { m_hoverColorIdx = i; break; }
                        }
                        for (int i = 0; i < static_cast<int>(m_mosaicModeRects.size()); ++i) {
                            if (PointInRect(pt, m_mosaicModeRects[i])) { m_hoverMosaicModeIdx = i; break; }
                        }
                        for (int i = 0; i < static_cast<int>(m_mosaicStyleRects.size()); ++i) {
                            if (PointInRect(pt, m_mosaicStyleRects[i])) { m_hoverMosaicStyleIdx = i; break; }
                        }
                    } else if (!m_textEdit) {
                        if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                            m_hoverAnnHandle = HitTestAnnotationHandle(m_annotations[m_selectedAnnIdx], pt, m_scale);
                        }
                        if (m_hoverAnnHandle == AnnHandle::None && HitTestSelectionBorder(pt) == DragMode::None) {
                            m_hoverAnnIdx = HitTestEditableAnnotation(pt);
                        }
                    }
                    if (prevBtn != m_hoverBtnIdx || prevCol != m_hoverColorIdx || prevSz != m_hoverSizeIdx ||
                        prevMosaicMode != m_hoverMosaicModeIdx || prevMosaicStyle != m_hoverMosaicStyleIdx ||
                        prevHoverAnn != m_hoverAnnIdx || prevHoverHandle != m_hoverAnnHandle) {
                        if (prevHoverAnn != m_hoverAnnIdx || prevHoverHandle != m_hoverAnnHandle) {
                            Redraw();
                        } else {
                            // 仅按钮悬停变化。覆盖新旧提示、阴影，不重算无关区域的模糊。
                            const RECT dirty = ToolbarDamage();
                            InvalidateRect(m_hwnd, &dirty, FALSE);
                        }
                    }
                }
                return 0;
            }

            case WM_LBUTTONUP: {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                m_cursorLocal = pt;

                if (m_pressedToolbarBtn >= 0) {
                    int idx = m_pressedToolbarBtn;
                    m_pressedToolbarBtn = -1;
                    if (m_phase == Phase::Editing && idx < static_cast<int>(m_toolbarBtns.size()) &&
                        PointInRect(pt, m_toolbarBtns[idx].rect)) {
                        HandleToolbarClick(m_toolbarBtns[idx].action);
                    }
                    return 0;
                }

                if (m_phase == Phase::Selecting) {
                    POINT endPt = pt;
                    if (GetKeyState(VK_SHIFT) & 0x8000) {
                        int dx = endPt.x - m_selectAnchor.x;
                        int dy = endPt.y - m_selectAnchor.y;
                        int maxX = (dx >= 0) ? (m_screen.vw - m_selectAnchor.x) : m_selectAnchor.x;
                        int maxY = (dy >= 0) ? (m_screen.vh - m_selectAnchor.y) : m_selectAnchor.y;
                        int side = (std::min)((std::max)(std::abs(dx), std::abs(dy)), (std::min)(maxX, maxY));
                        endPt.x = m_selectAnchor.x + (dx >= 0 ? side : -side);
                        endPt.y = m_selectAnchor.y + (dy >= 0 ? side : -side);
                    }
                    RECT r = NormalizeRect(m_selectAnchor, endPt);
                    if (RectWidth(r) < 6 && RectHeight(r) < 6) {
                        // 单击未拖拽：直接选中当前悬停的窗口
                        m_selRect = m_hoverWinRect;
                    } else {
                        m_selRect = r;
                    }
                    if (RectWidth(m_selRect) >= 4 && RectHeight(m_selRect) >= 4) {
                        m_phase = Phase::Editing;
                    } else {
                        m_phase = Phase::Hovering;
                    }
                    // ReleaseCapture 会同步触发 WM_CAPTURECHANGED，先固定按下时高亮的窗口。
                    ReleaseCapture();
                    Redraw();
                    return 0;
                }

                if (m_annDragHandle != AnnHandle::None) {
                    ReleaseCapture();
                    if (m_annDragMoved && m_selectedAnnIdx >= 0 &&
                        m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                        std::swap(m_annotations[m_selectedAnnIdx], m_annDragOrig);
                        PushCurrentToUndo();
                        std::swap(m_annotations[m_selectedAnnIdx], m_annDragOrig);
                    }
                    m_annDragHandle = AnnHandle::None;
                    m_annDragMoved = false;
                    Redraw();
                    return 0;
                }

                if (m_dragMode != DragMode::None) {
                    ReleaseCapture();
                    m_dragMode = DragMode::None;
                    Redraw();
                    return 0;
                }

                if (m_isDrawing) {
                    ReleaseCapture();
                    m_isDrawing = false;
                    bool valid = false;
                    bool isFreehand = (m_currentDraw.type == ToolType::Pen ||
                                       m_currentDraw.type == ToolType::Highlight ||
                                       (m_currentDraw.type == ToolType::Mosaic && m_currentDraw.mosaicMode == MosaicMode::Brush));
                    if (isFreehand) {
                        valid = !m_currentDraw.points.empty();
                    } else {
                        valid = (std::abs(m_currentDraw.end.x - m_currentDraw.start.x) >= 3 ||
                                 std::abs(m_currentDraw.end.y - m_currentDraw.start.y) >= 3);
                    }
                    if (valid) {
                        ToolType drawnType = m_currentDraw.type;
                        MosaicMode drawnMosaicMode = m_currentDraw.mosaicMode;
                        PushCurrentToUndo();
                        m_annotations.push_back(std::move(m_currentDraw));
                        if (drawnType == ToolType::Rect || drawnType == ToolType::Ellipse || drawnType == ToolType::Arrow ||
                            (drawnType == ToolType::Mosaic && drawnMosaicMode == MosaicMode::Rect)) {
                            m_selectedAnnIdx = static_cast<int>(m_annotations.size()) - 1;
                        } else {
                            m_selectedAnnIdx = -1;
                        }
                    }
                    Redraw();
                    return 0;
                }
                return 0;
            }

            case WM_LBUTTONDBLCLK: {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                if (m_phase == Phase::Editing && !m_textEdit &&
                    !PointInRect(pt, m_toolbarRect) && !PointInRect(pt, m_subBarRect)) {
                    // 双击已有文字标注：重新进入编辑态修改文字
                    int hitAnn = HitTestEditableAnnotation(pt);
                    if (hitAnn >= 0) {
                        if (m_annotations[hitAnn].type == ToolType::Text) {
                            m_selectedAnnIdx = hitAnn;
                            BeginTextEdit(pt, hitAnn);
                            Redraw();
                            return 0;
                        }
                        // 双击在其他标注上不误触发完成截图
                        return HandleMessage(WM_LBUTTONDOWN, wParam, lParam);
                    }
                    if (m_tool == ToolType::None && PointInRect(pt, m_selRect)) {
                        ActionCopyAndFinish();
                        return 0;
                    }
                }
                // 使用标注工具（如序号标记）或连点工具栏按钮时，按普通左键按下处理，不误触发双击完成退出
                return HandleMessage(WM_LBUTTONDOWN, wParam, lParam);
            }

            case WM_RBUTTONDOWN:
                m_rbuttonDown = true;
                return 0;

            case WM_RBUTTONUP: {
                if (!m_rbuttonDown) return 0;
                m_rbuttonDown = false;
                if (m_textEdit) {
                    CancelTextEdit();
                    Redraw();
                    return 0;
                }
                if (m_phase == Phase::Selecting) {
                    if (GetCapture() == m_hwnd) ReleaseCapture();
                    m_phase = Phase::Hovering;
                    UpdateHoverWindow(m_cursorLocal);
                    Redraw();
                    return 0;
                }
                if (m_phase == Phase::Editing) {
                    if (m_displayChanged) {
                        Close();
                        return 0;
                    }
                    // 微信/QQ 肌肉记忆：选区后右键一次取消选区重选，未选区时右键直接退出
                    m_phase = Phase::Hovering;
                    m_tool = ToolType::None;
                    m_annotations.clear();
                    m_undoStack.clear();
                    m_redoStack.clear();
                    m_stepCounter = 1;
                    m_selectedAnnIdx = -1;
                    m_hoverAnnIdx = -1;
                    m_hoverAnnHandle = AnnHandle::None;
                    m_annDragHandle = AnnHandle::None;
                    m_annDragMoved = false;
                    m_annDragOrig = {};
                    m_pressedToolbarBtn = -1;
                    // 右键重选时终止尚未松开左键的绘制或选区拖动，避免旧笔迹再次提交。
                    m_isDrawing = false;
                    m_currentDraw = {};
                    m_dragMode = DragMode::None;
                    if (GetCapture() == m_hwnd) ReleaseCapture();
                    UpdateHoverWindow(m_cursorLocal);
                    Redraw();
                    return 0;
                }
                Close();
                return 0;
            }

            case WM_KEYDOWN: {
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

                if (wParam == VK_ESCAPE) {
                    if (m_textEdit) {
                        CancelTextEdit();
                        Redraw();
                    } else {
                        Close();
                    }
                    return 0;
                }
                if (wParam == VK_RETURN && m_phase == Phase::Editing && !m_textEdit) {
                    ActionCopyAndFinish();
                    return 0;
                }
                if (ctrl && wParam == 'Z') {
                    if (shift) ActionRedo();
                    else ActionUndo();
                    return 0;
                }
                if (ctrl && wParam == 'Y') {
                    ActionRedo();
                    return 0;
                }
                if (ctrl && wParam == 'C') {
                    if (m_phase == Phase::Editing) ActionCopyAndFinish();
                    return 0;
                }
                if (ctrl && wParam == 'S') {
                    if (m_phase == Phase::Editing) {
                        if (shift) ActionQuickSaveAndFinish();
                        else ActionSaveAndFinish();
                    }
                    return 0;
                }
                if (wParam == VK_SHIFT && m_phase == Phase::Hovering && (lParam & (1 << 30)) == 0) {
                    m_colorRgbMode = !m_colorRgbMode;
                    Redraw();
                    return 0;
                }
                if (wParam == 'C' && !ctrl && m_phase == Phase::Hovering) {
                    uint32_t px = m_screen.GetPixelSafe(m_cursorLocal.x, m_cursorLocal.y);
                    int r = (px >> 16) & 0xFF;
                    int gr = (px >> 8) & 0xFF;
                    int b = px & 0xFF;
                    wchar_t colorStr[32] = {};
                    if (m_colorRgbMode) {
                        swprintf_s(colorStr, L"rgb(%d, %d, %d)", r, gr, b);
                    } else {
                        swprintf_s(colorStr, L"#%02X%02X%02X", r, gr, b);
                    }
                    if (CopyTextToClipboard(m_hwnd, colorStr))
                        ShowHint(std::wstring(L"已复制色值 ") + colorStr + L" 到剪贴板");
                    else ShowHint(L"复制失败，请重试");
                    return 0;
                }
                if (wParam == 'O' && !ctrl && m_phase == Phase::Editing && !m_textEdit && IsNativeOcrAvailable()) {
                    ActionOcrAndFinish();
                    return 0;
                }
                if (wParam == 'T' && !ctrl && m_phase == Phase::Editing && !m_textEdit) {
                    ActionPinAndFinish();
                    return 0;
                }
                if (wParam == 'L' && !ctrl && m_phase == Phase::Editing && !m_textEdit) {
                    ActionStartScrollCapture();
                    return 0;
                }
                if ((wParam == VK_DELETE || wParam == VK_BACK) &&
                    m_phase == Phase::Editing && !m_textEdit && m_selectedAnnIdx >= 0) {
                    ActionDeleteSelectedAnnotation();
                    return 0;
                }
                // 方向键微调：有选中标注时微调标注位置，否则微调选区位置
                if (m_phase == Phase::Editing && !m_textEdit &&
                    (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_UP || wParam == VK_DOWN)) {
                    int step = shift ? 10 : 1;
                    int dx = (wParam == VK_LEFT) ? -step : (wParam == VK_RIGHT ? step : 0);
                    int dy = (wParam == VK_UP) ? -step : (wParam == VK_DOWN ? step : 0);
                    if (m_selectedAnnIdx >= 0 && m_selectedAnnIdx < static_cast<int>(m_annotations.size())) {
                        PushCurrentToUndo();
                        TranslateAnnotation(m_annotations[m_selectedAnnIdx], dx, dy);
                    } else {
                        int w = RectWidth(m_selRect), h = RectHeight(m_selRect);
                        int nl = (std::max)(0, (std::min)(static_cast<int>(m_selRect.left + dx), m_screen.vw - w));
                        int nt = (std::max)(0, (std::min)(static_cast<int>(m_selRect.top + dy), m_screen.vh - h));
                        m_selRect = { nl, nt, nl + w, nt + h };
                    }
                    Redraw();
                    return 0;
                }
                return 0;
            }

            case WM_TIMER:
                if (wParam == 2) {
                    KillTimer(m_hwnd, 2);
                    m_toastText.clear();
                    Redraw();
                }
                return 0;

            case WM_DESTROY:
                CancelTextEdit();
                FreeBackBuffer();
                m_hwnd = nullptr;
                return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        CaptureOverlay* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<CaptureOverlay*>(cs->lpCreateParams);
            self->m_hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<CaptureOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->HandleMessage(msg, wParam, lParam)
                    : DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    HINSTANCE m_hInst = nullptr;
    ScrollCaptureSession* m_scrollSession = nullptr;
    HWND m_hwnd = nullptr;
    ScreenCaptureData m_screen;
    HDC m_backDC = nullptr;
    HBITMAP m_backBmp = nullptr;
    HGDIOBJ m_backOld = nullptr;
    HDC m_srcDC = nullptr;
    HGDIOBJ m_srcOld = nullptr;

    Display m_selectionScreen, m_pointerScreen;
    RECT m_work{};
    float m_scale = 1.0f;
    float m_textScale = 1.0f; // 画布字号在本次截图期间固定，独立于工具栏 DPI。
    bool m_displayChanged = false;
    Phase m_phase = Phase::Hovering;
    DragMode m_dragMode = DragMode::None;
    POINT m_cursorLocal = {};
    POINT m_selectAnchor = {};
    POINT m_dragStartPt = {};
    RECT m_dragStartSel = {};
    RECT m_hoverWinRect = {};
    RECT m_selRect = {};

    ToolType m_tool = ToolType::None;
    MosaicMode m_mosaicMode = MosaicMode::Brush;
    MosaicStyle m_mosaicStyle = MosaicStyle::Pixelate;
    int m_colorIdx = 0; // 默认红色
    int m_sizeIdx = 1;  // 默认中等粗细/字号
    int m_stepCounter = 1;
    bool m_isDrawing = false;
    Annotation m_currentDraw;
    std::vector<Annotation> m_annotations;
    std::vector<HistoryState> m_undoStack;
    std::vector<HistoryState> m_redoStack;

    int m_selectedAnnIdx = -1;
    int m_hoverAnnIdx = -1;
    AnnHandle m_hoverAnnHandle = AnnHandle::None;
    AnnHandle m_annDragHandle = AnnHandle::None;
    POINT m_annDragStartPt = {};
    Annotation m_annDragOrig;
    bool m_annDragMoved = false;
    int m_editingTextAnnIdx = -1;

    RECT m_toolbarRect = {};
    RECT m_subBarRect = {};
    std::vector<ToolbarBtn> m_toolbarBtns;
    std::vector<RECT> m_sizeRects;
    std::vector<RECT> m_colorRects;
    std::vector<RECT> m_mosaicModeRects;
    std::vector<RECT> m_mosaicStyleRects;
    int m_hoverBtnIdx = -1;
    int m_hoverColorIdx = -1;
    int m_hoverSizeIdx = -1;
    int m_hoverMosaicModeIdx = -1;
    int m_hoverMosaicStyleIdx = -1;
    int m_pressedToolbarBtn = -1;
    bool m_rbuttonDown = false;

    HWND m_textEdit = nullptr;
    HFONT m_textFont = nullptr;
    HBRUSH m_editDarkBg = nullptr;
    HBRUSH m_editLightBg = nullptr;
    WNDPROC m_origEditProc = nullptr;
    POINT m_textOrigin = {};
    std::wstring m_toastText;
    bool m_colorRgbMode = false;
};

} // namespace snap
