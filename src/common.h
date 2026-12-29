#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include "resource.h"
#include "hdr_capture.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace snap {

static constexpr const wchar_t* kAppVersion = L"1.5.1";
static constexpr const wchar_t* kRepoUrl    = L"https://github.com/AnxiangLemon/SnapTool";

// 从嵌入的多尺寸 .ico 资源加载匹配当前系统 DPI 的应用图标（共享句柄，无需手动 DestroyIcon）
inline HICON LoadAppIcon(HINSTANCE hInst, bool smallIcon = false) {
    int cx = GetSystemMetrics(smallIcon ? SM_CXSMICON : SM_CXICON);
    int cy = GetSystemMetrics(smallIcon ? SM_CYSMICON : SM_CYICON);
    HICON hIcon = static_cast<HICON>(LoadImageW(
        hInst,
        MAKEINTRESOURCEW(IDI_APP_ICON),
        IMAGE_ICON,
        cx,
        cy,
        LR_DEFAULTCOLOR | LR_SHARED
    ));
    return hIcon ? hIcon : LoadIconW(nullptr, IDI_APPLICATION);
}

// ============================================================
// 基础常量与工具类型
// ============================================================
enum class ToolType {
    None = 0,
    Rect,
    Ellipse,
    Arrow,
    Pen,
    Highlight,
    Mosaic,
    Step,
    Text
};

enum class MosaicMode {
    Brush = 0,
    Rect
};

enum class MosaicStyle {
    Pixelate = 0,
    Blur
};

struct ColorPreset {
    COLORREF rgb;
    const wchar_t* name;
};

static constexpr ColorPreset kColorPresets[] = {
    { RGB(239,  68,  68), L"红色" },
    { RGB(249, 115,  22), L"橙色" },
    { RGB(250, 204,  21), L"黄色" },
    { RGB( 34, 197,  94), L"绿色" },
    { RGB( 59, 130, 246), L"蓝色" },
    { RGB(168,  85, 247), L"紫色" },
    { RGB(255, 255, 255), L"白色" },
    { RGB( 30,  41,  59), L"深灰" },
};

static constexpr int kStrokePresets[3] = { 2, 4, 7 };
static constexpr int kFontPresets[3]   = { 15, 20, 28 };
static constexpr int kMosaicPresets[3] = { 8, 14, 22 };

struct Annotation {
    ToolType type = ToolType::None;
    MosaicMode mosaicMode = MosaicMode::Brush;
    MosaicStyle mosaicStyle = MosaicStyle::Pixelate;
    COLORREF color = RGB(239, 68, 68);
    int strokeWidth = 4;      // 线宽 / 马赛克块大小 / 画笔粗细
    int fontSize = 20;        // 文字字号
    int stepNumber = 1;       // 序号
    POINT start = { 0, 0 };   // 相对虚拟桌面左上角 (0, 0) 的坐标
    POINT end = { 0, 0 };
    std::vector<POINT> points;
    std::wstring text;
};

struct ScreenCaptureData {
    int vx = 0;               // 虚拟桌面左上角 X
    int vy = 0;               // 虚拟桌面左上角 Y
    int vw = 0;               // 虚拟桌面宽
    int vh = 0;               // 虚拟桌面高
    HBITMAP hBitmap = nullptr;
    const uint32_t* pixels = nullptr; // 直接指向 hBitmap 内部自顶向下 BGRA DIBSection 缓冲（零拷贝）
    std::vector<RECT> windowRects; // 转换到虚拟桌面本地坐标 (0..vw, 0..vh)

    ScreenCaptureData() = default;
    ScreenCaptureData(const ScreenCaptureData&) = delete;
    ScreenCaptureData& operator=(const ScreenCaptureData&) = delete;

    bool HasPixels() const { return pixels != nullptr && vw > 0 && vh > 0; }

    void Reset() {
        if (hBitmap) {
            DeleteObject(hBitmap);
            hBitmap = nullptr;
        }
        pixels = nullptr;
        std::vector<RECT>().swap(windowRects);
        vx = vy = vw = vh = 0;
    }

    ~ScreenCaptureData() { Reset(); }

    uint32_t GetPixelSafe(int x, int y) const {
        if (!HasPixels()) return 0xFF000000u;
        x = (std::max)(0, (std::min)(x, vw - 1));
        y = (std::max)(0, (std::min)(y, vh - 1));
        return pixels[static_cast<size_t>(y) * vw + x];
    }
};

// ============================================================
// GDI+ 辅助函数
// ============================================================
inline Gdiplus::Color ToGdipColor(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

inline RECT NormalizeRect(POINT a, POINT b) {
    RECT r;
    r.left   = (std::min)(a.x, b.x);
    r.top    = (std::min)(a.y, b.y);
    r.right  = (std::max)(a.x, b.x);
    r.bottom = (std::max)(a.y, b.y);
    return r;
}

inline int RectWidth(const RECT& r)  { return r.right - r.left; }
inline int RectHeight(const RECT& r) { return r.bottom - r.top; }

inline bool PointInRect(POINT pt, const RECT& r) {
    return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

inline bool GetEncoderClsid(const wchar_t* mimeType, CLSID* pClsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return false;
    std::vector<uint8_t> buf(size);
    auto* pInfo = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(num, size, pInfo) != Gdiplus::Ok) return false;
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(pInfo[i].MimeType, mimeType) == 0) {
            *pClsid = pInfo[i].Clsid;
            return true;
        }
    }
    return false;
}

// ============================================================
// 桌面截屏与窗口枚举
// ============================================================
inline bool IsWindowCloaked(HWND hwnd) {
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked != FALSE;
    }
    return false;
}

inline bool CaptureVirtualScreen(ScreenCaptureData& out, HWND excludeHwnd = nullptr) {
    out.Reset();
    out.vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    out.vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    out.vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    out.vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (out.vw <= 0 || out.vh <= 0) return false;

    // 枚举当前所有可见顶层窗口（按 Z 序从顶到底）
    struct EnumCtx {
        ScreenCaptureData* data;
        HWND exclude;
    } ctx{ &out, excludeHwnd };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lp);
        if (hwnd == c->exclude) return TRUE;
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
        if (IsWindowCloaked(hwnd)) return TRUE;

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (exStyle & WS_EX_TOOLWINDOW) {
            // 允许部分真实可见浮窗，但过滤极小/不可交互工具窗
            wchar_t cls[64] = {};
            GetClassNameW(hwnd, cls, 64);
            if (wcscmp(cls, L"Shell_TrayWnd") != 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") != 0) {
                return TRUE;
            }
        }

        RECT rc = {};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
            GetWindowRect(hwnd, &rc);
        }
        if (rc.right - rc.left < 16 || rc.bottom - rc.top < 16) return TRUE;

        // 转换到虚拟桌面本地坐标并裁剪到屏幕范围
        RECT local;
        local.left   = (std::max)(0L, rc.left - c->data->vx);
        local.top    = (std::max)(0L, rc.top - c->data->vy);
        local.right  = (std::min)(static_cast<LONG>(c->data->vw), rc.right - c->data->vx);
        local.bottom = (std::min)(static_cast<LONG>(c->data->vh), rc.bottom - c->data->vy);
        if (local.right - local.left >= 16 && local.bottom - local.top >= 16) {
            c->data->windowRects.push_back(local);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    // Initialize duplication before the GDI snapshot, so a static desktop
    // has time to provide its first HDR surface without recreating DXGI.
    const RECT captureArea{out.vx, out.vy, out.vx + out.vw, out.vy + out.vh};
    hdr::Session hdrSession;
    hdrSession.Prepare(captureArea);
    if (hdrSession.HasHdr()) DwmFlush();

    // 截取完整虚拟桌面到 32bpp 自顶向下 DIBSection
    HDC hScreenDC = GetDC(nullptr);
    if (!hScreenDC) return false;
    HDC hMemDC = CreateCompatibleDC(hScreenDC);
    if (!hMemDC) {
        ReleaseDC(nullptr, hScreenDC);
        return false;
    }

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = out.vw;
    bmi.bmiHeader.biHeight = -out.vh; // 自顶向下
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    HBITMAP hDib = CreateDIBSection(hScreenDC, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
    if (!hDib || !pBits) {
        DeleteDC(hMemDC);
        ReleaseDC(nullptr, hScreenDC);
        return false;
    }

    HGDIOBJ oldObj = SelectObject(hMemDC, hDib);
    const BOOL copied = oldObj && BitBlt(hMemDC, 0, 0, out.vw, out.vh, hScreenDC, out.vx, out.vy, SRCCOPY | CAPTUREBLT);
    const BOOL flushed = GdiFlush();
    if (oldObj) SelectObject(hMemDC, oldObj);
    if (!copied || !flushed) {
        DeleteDC(hMemDC);
        DeleteObject(hDib);
        ReleaseDC(nullptr, hScreenDC);
        return false;
    }

    // 直接确保 DIBSection 像素 Alpha 全部为 0xFF，零拷贝复用 pBits
    size_t count = static_cast<size_t>(out.vw) * out.vh;
    auto* raw = static_cast<uint32_t*>(pBits);
    hdr::Correct(hdrSession, raw, captureArea);
    for (size_t i = 0; i < count; ++i) {
        raw[i] |= 0xFF000000u;
    }

    out.hBitmap = hDib;
    out.pixels = raw;
    DeleteDC(hMemDC);
    ReleaseDC(nullptr, hScreenDC);
    return true;
}

// ============================================================
// 剪贴板与文件保存
// ============================================================
static constexpr size_t kMaxClipboardTempFiles = 10;

inline std::wstring GetClipboardTempDir() {
    wchar_t tmpBase[MAX_PATH] = {};
    DWORD len = GetTempPathW(MAX_PATH, tmpBase);
    if (len == 0 || len >= MAX_PATH) return L"";

    std::wstring dir(tmpBase, len);
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) {
        dir.pop_back();
    }
    dir += L"\\SnapTool";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

inline void CleanupClipboardTempFiles(size_t keepCount = kMaxClipboardTempFiles,
                                      const std::wstring* current = nullptr) {
    std::wstring dir = GetClipboardTempDir();
    if (dir.empty()) return;

    struct TempFileEntry {
        uint64_t writeTime;
        std::wstring path;
    };
    std::vector<TempFileEntry> files;

    std::wstring pattern = dir + L"\\SnapTool_*.png";
    WIN32_FIND_DATAW fd = {};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        ULARGE_INTEGER uli = {};
        uli.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        uli.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        std::wstring path = dir + L"\\" + fd.cFileName;
        if (current && *current == path) continue;
        files.push_back({ uli.QuadPart, std::move(path) });
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);

    if (files.size() <= keepCount) return;

    std::sort(files.begin(), files.end(), [](const TempFileEntry& a, const TempFileEntry& b) {
        if (a.writeTime != b.writeTime) return a.writeTime > b.writeTime;
        return a.path > b.path;
    });

    for (size_t i = keepCount; i < files.size(); ++i) {
        DeleteFileW(files[i].path.c_str());
    }
}

inline bool SaveNewPng(Gdiplus::Bitmap* bmp, std::wstring dir, const wchar_t* prefix, std::wstring& outPath) {
    outPath.clear();
    if (!bmp || dir.empty()) return false;
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();

    CLSID pngClsid = {};
    if (!GetEncoderClsid(L"image/png", &pngClsid)) return false;

    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t baseName[64] = {};
    swprintf_s(baseName, L"\\%s_%04d%02d%02d_%02d%02d%02d",
               prefix, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    dir += baseName;
    for (int seq = 0; seq <= 99; ++seq) {
        wchar_t suffix[16] = L".png";
        if (seq) swprintf_s(suffix, L"_%d.png", seq);
        std::wstring candidate = dir + suffix;
        // 只清理本次创建的文件。同一秒内重复保存也不能覆盖已有截图。
        HANDLE file = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            return false;
        }
        CloseHandle(file);
        if (bmp->Save(candidate.c_str(), &pngClsid, nullptr) != Gdiplus::Ok) {
            DeleteFileW(candidate.c_str());
            return false;
        }
        outPath = std::move(candidate);
        return true;
    }
    return false;
}

inline bool SaveBitmapToClipboardTempFile(Gdiplus::Bitmap* bmp, std::wstring& outPath) {
    return SaveNewPng(bmp, GetClipboardTempDir(), L"SnapTool", outPath);
}

inline HGLOBAL CreateDropFilesHandle(const std::wstring& filePath) {
    if (filePath.empty()) return nullptr;
    size_t pathBytes = (filePath.size() + 2) * sizeof(wchar_t); // 双 '\0' 结尾
    size_t totalBytes = sizeof(DROPFILES) + pathBytes;
    HGLOBAL hDrop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes);
    if (!hDrop) return nullptr;

    auto* pBuf = static_cast<uint8_t*>(GlobalLock(hDrop));
    if (!pBuf) {
        GlobalFree(hDrop);
        return nullptr;
    }
    auto* df = reinterpret_cast<DROPFILES*>(pBuf);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    memcpy(pBuf + sizeof(DROPFILES), filePath.c_str(), (filePath.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(hDrop);
    return hDrop;
}

inline bool OpenClipboardWithRetry(HWND owner, int maxAttempts = 6, DWORD delayMs = 15) {
    for (int i = 0; i < maxAttempts; ++i) {
        if (OpenClipboard(owner)) return true;
        if (i + 1 < maxAttempts) Sleep(delayMs);
    }
    return false;
}

inline HGLOBAL MakeClipboardData(const void* data, size_t bytes) {
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) return nullptr;
    void* p = GlobalLock(hMem);
    if (!p) {
        GlobalFree(hMem);
        return nullptr;
    }
    memcpy(p, data, bytes);
    GlobalUnlock(hMem);
    return hMem;
}

// 图片和文本是主格式。文件粘贴是附加能力，仅在 CF_HDROP 写入成功时保留 PNG。
inline bool PublishClipboard(HWND owner, UINT format, HGLOBAL data, std::wstring* png = nullptr) {
    const bool opened = data && OpenClipboardWithRetry(owner);
    const bool copied = opened && EmptyClipboard() && SetClipboardData(format, data);
    if (!copied && data) GlobalFree(data);

    bool fileCopied = false;
    if (copied && png) {
        if (HGLOBAL drop = CreateDropFilesHandle(*png)) {
            fileCopied = SetClipboardData(CF_HDROP, drop) != nullptr;
            if (!fileCopied) {
                GlobalFree(drop);
            } else if (UINT fmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT)) {
                const DWORD effect = DROPEFFECT_COPY;
                HGLOBAL handle = MakeClipboardData(&effect, sizeof(effect));
                if (handle && !SetClipboardData(fmt, handle)) GlobalFree(handle);
            }
        }
    }
    if (opened) CloseClipboard();
    if (fileCopied) CleanupClipboardTempFiles(kMaxClipboardTempFiles - 1, png);
    else if (png) {
        DeleteFileW(png->c_str());
        png->clear();
    }
    return copied;
}

inline bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
    HGLOBAL data = MakeClipboardData(text.c_str(), (text.size() + 1) * sizeof(wchar_t));
    return PublishClipboard(owner, CF_UNICODETEXT, data);
}

inline bool CopyGdipBitmapToClipboard(HWND owner, Gdiplus::Bitmap* bmp, std::wstring* publishedPng = nullptr) {
    if (publishedPng) publishedPng->clear();
    if (!bmp) return false;
    UINT w = bmp->GetWidth();
    UINT h = bmp->GetHeight();
    if (!w || !h || w > INT_MAX || h > INT_MAX) return false;

    // 标准自底向上 24bpp CF_DIB，每行补齐到 4 字节。
    const uint64_t stride24 = (uint64_t(w) * 3 + 3) & ~uint64_t(3);
    const uint64_t pixelBytes = stride24 * h;
    if (pixelBytes > MAXDWORD - sizeof(BITMAPINFOHEADER)) return false;
    const size_t totalBytes = sizeof(BITMAPINFOHEADER) + static_cast<size_t>(pixelBytes);

    Gdiplus::Rect rc(0, 0, static_cast<INT>(w), static_cast<INT>(h));
    Gdiplus::BitmapData bd = {};
    if (bmp->LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) != Gdiplus::Ok) {
        return false;
    }

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, totalBytes);
    auto* dst = hMem ? static_cast<uint8_t*>(GlobalLock(hMem)) : nullptr;
    if (!dst) {
        if (hMem) GlobalFree(hMem);
        bmp->UnlockBits(&bd);
        return false;
    }

    auto* hdr = reinterpret_cast<BITMAPINFOHEADER*>(dst);
    memset(hdr, 0, sizeof(BITMAPINFOHEADER));
    hdr->biSize = sizeof(BITMAPINFOHEADER);
    hdr->biWidth = static_cast<LONG>(w);
    hdr->biHeight = static_cast<LONG>(h); // 正数：自底向上
    hdr->biPlanes = 1;
    hdr->biBitCount = 24;
    hdr->biCompression = BI_RGB;
    hdr->biSizeImage = static_cast<DWORD>(pixelBytes);

    uint8_t* dstPixels = dst + sizeof(BITMAPINFOHEADER);
    const auto* srcBase = static_cast<const uint8_t*>(bd.Scan0);
    for (UINT y = 0; y < h; ++y) {
        const uint8_t* srcRow = srcBase + static_cast<ptrdiff_t>(h - 1 - y) * bd.Stride;
        uint8_t* dstRow = dstPixels + static_cast<size_t>(y) * stride24;
        for (UINT x = 0; x < w; ++x) {
            dstRow[x * 3 + 0] = srcRow[x * 4 + 0]; // B
            dstRow[x * 3 + 1] = srcRow[x * 4 + 1]; // G
            dstRow[x * 3 + 2] = srcRow[x * 4 + 2]; // R
        }
        // 对齐填充清零
        for (UINT p = w * 3; p < stride24; ++p) dstRow[p] = 0;
    }

    GlobalUnlock(hMem);
    if (bmp->UnlockBits(&bd) != Gdiplus::Ok) {
        GlobalFree(hMem);
        return false;
    }

    // 同步落盘到 %TEMP%\SnapTool\ 并构造 CF_HDROP，使资源管理器/桌面右键可直接“粘贴”为 PNG 文件
    std::wstring tempPngPath;
    bool saved = SaveBitmapToClipboardTempFile(bmp, tempPngPath);
    const bool copied = PublishClipboard(owner, CF_DIB, hMem, saved ? &tempPngPath : nullptr);
    if (publishedPng) *publishedPng = std::move(tempPngPath);
    return copied;
}

inline std::unique_ptr<Gdiplus::Bitmap> CloneBitmap32bpp(Gdiplus::Bitmap* src) {
    if (!src || src->GetLastStatus() != Gdiplus::Ok) return nullptr;
    UINT w = src->GetWidth();
    UINT h = src->GetHeight();
    if (w == 0 || h == 0) return nullptr;
    auto out = std::make_unique<Gdiplus::Bitmap>(static_cast<INT>(w), static_cast<INT>(h), PixelFormat32bppARGB);
    if (!out || out->GetLastStatus() != Gdiplus::Ok) return nullptr;
    Gdiplus::Graphics g(out.get());
    g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
    if (g.DrawImage(src, 0, 0, static_cast<INT>(w), static_cast<INT>(h)) != Gdiplus::Ok) return nullptr;
    return out;
}

static constexpr size_t kMaxCardChars = 2000;

inline std::wstring ClipboardCardText(const wchar_t* data, size_t capacity) {
    // 超出长度上限的部分只检查是否还有正文，不为整段剪贴板文本分配内存。
    size_t end = 0;
    for (size_t i = 0; i < capacity && data[i]; ++i) {
        if (wcschr(L"\r\n \t", data[i])) continue;
        if (i >= kMaxCardChars) {
            size_t limit = kMaxCardChars;
            if (IS_HIGH_SURROGATE(data[limit - 1])) --limit;
            return std::wstring(data, limit) + L"\n...";
        }
        end = i + 1;
    }
    return std::wstring(data, end);
}

inline std::unique_ptr<Gdiplus::Bitmap> RenderTextCardBitmap(const std::wstring& text) {
    if (text.empty()) return nullptr;
    Gdiplus::Bitmap probe(1, 1, PixelFormat32bppARGB);
    Gdiplus::Graphics pg(&probe);
    pg.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    Gdiplus::FontFamily ff(L"Microsoft YaHei UI");
    Gdiplus::Font font(ff.IsAvailable() ? &ff : Gdiplus::FontFamily::GenericSansSerif(),
                       15.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);

    constexpr float kPadX = 18.0f;
    constexpr float kPadY = 14.0f;
    constexpr float kMaxTextW = 620.0f;
    constexpr float kMaxTextH = 720.0f;

    Gdiplus::RectF layout(0, 0, kMaxTextW, kMaxTextH);
    Gdiplus::RectF bounds;
    pg.MeasureString(text.c_str(), -1, &font, layout, &sf, &bounds);

    int imgW = (std::max)(120, static_cast<int>(std::ceil(bounds.Width + kPadX * 2.0f)));
    int imgH = (std::max)(48, static_cast<int>(std::ceil((std::min)(bounds.Height, kMaxTextH) + kPadY * 2.0f)));

    auto bmp = std::make_unique<Gdiplus::Bitmap>(imgW, imgH, PixelFormat32bppARGB);
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;

    Gdiplus::Graphics g(bmp.get());
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    Gdiplus::SolidBrush bg(Gdiplus::Color(255, 255, 255, 255));
    g.FillRectangle(&bg, 0, 0, imgW, imgH);

    Gdiplus::SolidBrush fg(Gdiplus::Color(255, 15, 23, 42));
    Gdiplus::RectF drawRc(kPadX, kPadY, imgW - kPadX * 2.0f, imgH - kPadY * 2.0f);
    g.DrawString(text.c_str(), -1, &font, drawRc, &sf, &fg);
    return bmp;
}

// 解析连续存放的 CF_DIB。仅直接读取未压缩格式，其余交给系统转换为 CF_BITMAP。
inline void* ClipboardDibPixels(BITMAPINFO* info, size_t bytes) {
    if (!info || bytes < sizeof(BITMAPINFOHEADER)) return nullptr;
    const auto& h = info->bmiHeader;
    if (h.biSize > bytes || (h.biSize != sizeof(BITMAPINFOHEADER) && h.biSize != 52 && h.biSize != 56 &&
        h.biSize != sizeof(BITMAPV4HEADER) && h.biSize != sizeof(BITMAPV5HEADER))) return nullptr;
    if (h.biPlanes != 1 || h.biWidth <= 0 || !h.biHeight || h.biHeight == LONG_MIN) return nullptr;

    const unsigned bpp = h.biBitCount;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return nullptr;
    uint64_t offset = h.biSize;
    if (h.biCompression == BI_BITFIELDS) {
        if (bpp != 16 && bpp != 32) return nullptr;
        // V2 及更高版本的颜色掩码已经包含在头部。
        if (h.biSize == sizeof(BITMAPINFOHEADER)) offset += 3 * sizeof(DWORD);
    } else if (h.biCompression != BI_RGB) {
        return nullptr;
    }
    DWORD colors = h.biClrUsed;
    if (bpp <= 8) {
        if (!colors) colors = 1u << bpp;
        if (colors > (1u << bpp)) return nullptr;
    }
    offset += uint64_t(colors) * sizeof(RGBQUAD);
    const uint64_t stride = ((uint64_t(h.biWidth) * bpp + 31) / 32) * 4;
    const uint64_t height = h.biHeight < 0 ? -h.biHeight : h.biHeight;
    if (offset > bytes || height > (bytes - offset) / stride || h.biSizeImage > bytes - offset) return nullptr;
    return reinterpret_cast<uint8_t*>(info) + offset;
}

inline std::unique_ptr<Gdiplus::Bitmap> CreateBitmapFromClipboard(HWND owner) {
    if (!OpenClipboardWithRetry(owner)) return nullptr;

    std::unique_ptr<Gdiplus::Bitmap> result;

    // 1. 优先读取 CF_DIB 位图
    if (HANDLE hDib = GetClipboardData(CF_DIB)) {
        auto* pInfo = static_cast<BITMAPINFO*>(GlobalLock(hDib));
        if (pInfo) {
            if (void* bits = ClipboardDibPixels(pInfo, GlobalSize(hDib))) {
                std::unique_ptr<Gdiplus::Bitmap> tmp(Gdiplus::Bitmap::FromBITMAPINFO(pInfo, bits));
                result = CloneBitmap32bpp(tmp.get());
            }
            GlobalUnlock(hDib);
        }
    }

    // 2. 回退读取 CF_BITMAP
    if (!result) {
        if (auto hBmp = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP))) {
            std::unique_ptr<Gdiplus::Bitmap> tmp(Gdiplus::Bitmap::FromHBITMAP(hBmp, nullptr));
            result = CloneBitmap32bpp(tmp.get());
        }
    }

    // 3. 读取 CF_HDROP（复制的图片文件）
    if (!result) {
        if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
            wchar_t filePath[MAX_PATH] = {};
            if (DragQueryFileW(static_cast<HDROP>(hDrop), 0, filePath, MAX_PATH) > 0) {
                std::unique_ptr<Gdiplus::Bitmap> tmp(Gdiplus::Bitmap::FromFile(filePath, FALSE));
                result = CloneBitmap32bpp(tmp.get());
            }
        }
    }

    // 4. 读取 CF_UNICODETEXT（将文字渲染为卡片贴图）
    std::wstring clipText;
    if (!result) {
        if (HANDLE hText = GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* pText = static_cast<const wchar_t*>(GlobalLock(hText))) {
                clipText = ClipboardCardText(pText, GlobalSize(hText) / sizeof(wchar_t));
                GlobalUnlock(hText);
            }
        }
    }

    CloseClipboard();

    if (!result && !clipText.empty()) {
        result = RenderTextCardBitmap(clipText);
    }
    return result;
}

// ============================================================
// GDI+ 按需初始化与空闲内存/工作集清理
// ============================================================
inline ULONG_PTR g_gdipToken = 0;
inline bool g_gdipStarted = false;

inline bool EnsureGdiplusStarted() {
    if (g_gdipStarted) return true;
    Gdiplus::GdiplusStartupInput gdipInput;
    if (Gdiplus::GdiplusStartup(&g_gdipToken, &gdipInput, nullptr) == Gdiplus::Ok) {
        g_gdipStarted = true;
        return true;
    }
    return false;
}

inline void ShutdownGdiplus() {
    if (g_gdipStarted) {
        Gdiplus::GdiplusShutdown(g_gdipToken);
        g_gdipToken = 0;
        g_gdipStarted = false;
    }
}

using NotifyCallback = void(*)(const wchar_t* msg);
inline NotifyCallback g_notifyCallback = nullptr;

inline void NotifyUser(const std::wstring& msg) {
    if (g_notifyCallback && !msg.empty()) {
        g_notifyCallback(msg.c_str());
    }
}

using IdleTrimCallback = void(*)();
inline IdleTrimCallback g_idleTrimCallback = nullptr;

inline void RequestIdleMemoryTrim() {
    if (g_idleTrimCallback) {
        g_idleTrimCallback();
    }
}

inline void TrimProcessMemory(bool trimWorkingSet) {
    DWORD cap = GetProcessHeaps(0, nullptr);
    if (cap > 0) {
        std::vector<HANDLE> heaps(cap + 8);
        DWORD count = GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data());
        if (count > heaps.size()) {
            heaps.resize(count);
            count = GetProcessHeaps(count, heaps.data());
        }
        DWORD n = (std::min)(count, static_cast<DWORD>(heaps.size()));
        for (DWORD i = 0; i < n; ++i) {
            if (heaps[i]) {
                HeapCompact(heaps[i], 0);
            }
        }
    }
    if (trimWorkingSet) {
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }
}

inline std::wstring ResolveAppConfigPath() {
    wchar_t base[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, base)) && base[0] != L'\0') {
        std::wstring dir = std::wstring(base) + L"\\SnapTool";
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        return dir + L"\\config.ini";
    }
    wchar_t exePath[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
        std::wstring p(exePath);
        size_t pos = p.find_last_of(L"\\/");
        if (pos != std::wstring::npos) {
            return p.substr(0, pos + 1) + L"SnapTool.ini";
        }
    }
    return L".\\SnapTool.ini";
}

inline const std::wstring& GetAppConfigPath() {
    static const std::wstring path = ResolveAppConfigPath();
    return path;
}

inline std::wstring GetLastSaveDir() {
    wchar_t saved[MAX_PATH] = {};
    const auto& cfg = GetAppConfigPath();
    GetPrivateProfileStringW(L"Settings", L"LastSaveDir", L"", saved, _countof(saved), cfg.c_str());
    if (saved[0] != L'\0') {
        DWORD attr = GetFileAttributesW(saved);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            return saved;
        }
    }
    wchar_t desktop[MAX_PATH] = {};
    SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktop);
    return desktop;
}

inline void SetLastSaveDir(const std::wstring& dir) {
    if (dir.empty()) return;
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return;
    const auto& cfg = GetAppConfigPath();
    WritePrivateProfileStringW(L"Settings", L"LastSaveDir", dir.c_str(), cfg.c_str());
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, cfg.c_str());
}

inline bool QuickSaveGdipBitmap(Gdiplus::Bitmap* bmp, std::wstring& outPath) {
    return SaveNewPng(bmp, GetLastSaveDir(), L"Screenshot", outPath);
}

// 保存框的嵌套消息循环期间，主窗口不能启动新截图或销毁当前编辑窗口。
inline bool g_saveDialogOpen = false;
inline bool IsSaveDialogOpen() { return g_saveDialogOpen; }

inline bool SaveGdipBitmapWithDialog(HWND owner, Gdiplus::Bitmap* bmp) {
    if (!bmp || IsSaveDialogOpen()) return false;
    g_saveDialogOpen = true;
    struct ResetDialogFlag {
        ~ResetDialogFlag() { g_saveDialogOpen = false; }
    } reset;

    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t fileName[MAX_PATH] = {};
    swprintf_s(fileName, L"Screenshot_%04d%02d%02d_%02d%02d%02d.png",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    std::wstring initDir = GetLastSaveDir();

    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"PNG 无损图片 (*.png)\0*.png\0JPEG 图片 (*.jpg)\0*.jpg\0BMP 位图 (*.bmp)\0*.bmp\0";
    ofn.lpstrFile = fileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrInitialDir = initDir.empty() ? nullptr : initDir.c_str();
    ofn.lpstrDefExt = L"png";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (!GetSaveFileNameW(&ofn)) return false;

    std::wstring path(fileName);
    std::wstring ext;
    size_t dot = path.find_last_of(L'.');
    if (dot != std::wstring::npos) {
        ext = path.substr(dot);
        for (auto& ch : ext) ch = static_cast<wchar_t>(towlower(ch));
    }

    CLSID clsid = {};
    bool ok = false;
    if (ext == L".jpg" || ext == L".jpeg") {
        if (!GetEncoderClsid(L"image/jpeg", &clsid)) return false;
        Gdiplus::EncoderParameters ep = {};
        ULONG quality = 95;
        ep.Count = 1;
        ep.Parameter[0].Guid = Gdiplus::EncoderQuality;
        ep.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
        ep.Parameter[0].NumberOfValues = 1;
        ep.Parameter[0].Value = &quality;
        ok = (bmp->Save(path.c_str(), &clsid, &ep) == Gdiplus::Ok);
    } else if (ext == L".bmp") {
        if (!GetEncoderClsid(L"image/bmp", &clsid)) return false;
        ok = (bmp->Save(path.c_str(), &clsid, nullptr) == Gdiplus::Ok);
    } else {
        if (!GetEncoderClsid(L"image/png", &clsid)) return false;
        ok = (bmp->Save(path.c_str(), &clsid, nullptr) == Gdiplus::Ok);
    }

    if (ok) {
        size_t slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            SetLastSaveDir(path.substr(0, slash));
        }
    }
    return ok;
}

// ============================================================
// 仅缓存系统 API 入口，显示器缩放可能在进程运行期间变化。
// ============================================================
inline float GetDpiScaleForMonitor(HMONITOR hMon) {
    using FnGetDpi = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const auto fn = []() -> FnGetDpi {
        HMODULE lib = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return lib ? reinterpret_cast<FnGetDpi>(reinterpret_cast<void*>(GetProcAddress(lib, "GetDpiForMonitor"))) : nullptr;
    }();
    UINT dx = 0, dy = 0;
    if (hMon && fn && SUCCEEDED(fn(hMon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx) {
        return static_cast<float>(dx) / 96.0f;
    }
    HDC hdc = GetDC(nullptr);
    if (!hdc) return 1.0f;
    int dpi = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(nullptr, hdc);
    return dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
}

inline float GetDpiScaleForPoint(POINT screenPt) {
    return GetDpiScaleForMonitor(MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST));
}

} // namespace snap
