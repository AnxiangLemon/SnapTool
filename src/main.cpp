#include "common.h"
#include "renderer.h"
#include "pin_window.h"
#include "scroll_capture.h"
#include "capture_overlay.h"

#include <memory>

namespace {

static constexpr const wchar_t* kAppTitle      = L"SnapTool 桌面截图工具";
static constexpr const wchar_t* kHostWndClass  = L"SnapTool_NativeHostWnd";
static constexpr const wchar_t* kMutexName     = L"Local\\SnapTool_Native_SingleInstance";
static constexpr const wchar_t* kWakeupMsgName = L"SnapTool_Native_TriggerCapture";
static constexpr const wchar_t* kRunRegKey     = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static constexpr const wchar_t* kRunRegValue   = L"SnapToolNative";

enum : UINT {
    WM_TRAYICON   = WM_APP + 100,
    WM_DO_CAPTURE = WM_APP + 101,
};

enum : UINT_PTR {
    TIMER_DELAY_CAPTURE = 1001,
    TIMER_HOTKEY_RETRY  = 1002,
};

enum : int {
    HOTKEY_ID = 1,
};

enum : UINT {
    IDM_CAPTURE_NOW      = 2001,
    IDM_CAPTURE_DELAY_3S = 2002,
    IDM_CAPTURE_DELAY_5S = 2003,
    IDM_CLOSE_ALL_PINS   = 2010,
    IDM_HK_CTRL_ALT_A    = 2101,
    IDM_HK_ALT_A         = 2102,
    IDM_HK_F1            = 2103,
    IDM_HK_CTRL_SHIFT_A  = 2104,
    IDM_HK_PRINTSCREEN   = 2105,
    IDM_AUTOSTART        = 2201,
    IDM_ABOUT            = 2202,
    IDM_EXIT             = 2999,
};

struct HotkeyPreset {
    UINT menuId;
    UINT modifiers;
    UINT vk;
    const wchar_t* label;
    const wchar_t* iniKey;
};

static constexpr HotkeyPreset kHotkeyPresets[] = {
    { IDM_HK_CTRL_ALT_A,   MOD_CONTROL | MOD_ALT,   'A',         L"Ctrl + Alt + A",   L"ctrl_alt_a" },
    { IDM_HK_ALT_A,        MOD_ALT,                 'A',         L"Alt + A",          L"alt_a" },
    { IDM_HK_F1,           0,                       VK_F1,       L"F1",               L"f1" },
    { IDM_HK_CTRL_SHIFT_A, MOD_CONTROL | MOD_SHIFT, 'A',         L"Ctrl + Shift + A", L"ctrl_shift_a" },
    { IDM_HK_PRINTSCREEN,  0,                       VK_SNAPSHOT, L"PrintScreen",      L"printscreen" },
};

HWND g_hostWnd = nullptr;
HICON g_appIconLarge = nullptr;
HICON g_trayIcon = nullptr;
NOTIFYICONDATAW g_nid = {};
UINT g_wakeupMsg = 0;
UINT g_taskbarCreatedMsg = 0;
int g_hotkeyIdx = 0;
int g_preferredHotkeyIdx = 0;
bool g_hotkeyRegistered = false;
int g_hotkeyRetryLeft = 0;
std::wstring g_configPath;
std::unique_ptr<snap::ScrollCaptureSession> g_scrollSession;
std::unique_ptr<snap::CaptureOverlay> g_overlay;

// ============================================================
// 配置与开机自启
// ============================================================
std::wstring GetConfigPath() {
    wchar_t base[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, base)) && base[0] != L'\0') {
        std::wstring dir = std::wstring(base) + L"\\SnapTool";
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        return dir + L"\\config.ini";
    }
    // 回退到程序同目录，避免无路径前缀时 WritePrivateProfileStringW 写入 Windows 目录失败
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

void LoadConfig() {
    wchar_t key[64] = {};
    GetPrivateProfileStringW(L"Settings", L"Hotkey", L"ctrl_alt_a", key, _countof(key), g_configPath.c_str());
    g_preferredHotkeyIdx = 0;
    for (int i = 0; i < static_cast<int>(_countof(kHotkeyPresets)); ++i) {
        if (_wcsicmp(key, kHotkeyPresets[i].iniKey) == 0) {
            g_preferredHotkeyIdx = i;
            break;
        }
    }
    g_hotkeyIdx = g_preferredHotkeyIdx;
}

void SaveConfig() {
    size_t pos = g_configPath.find_last_of(L"\\/");
    if (pos != std::wstring::npos) {
        std::wstring dir = g_configPath.substr(0, pos);
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    }
    WritePrivateProfileStringW(L"Settings", L"Hotkey", kHotkeyPresets[g_preferredHotkeyIdx].iniKey, g_configPath.c_str());
    // 立即将 INI 缓存刷入磁盘，防止异常关机/重启丢失配置
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, g_configPath.c_str());
}

bool IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    wchar_t val[MAX_PATH * 2] = {};
    DWORD sz = sizeof(val);
    bool exists = (RegQueryValueExW(hKey, kRunRegValue, nullptr, nullptr, reinterpret_cast<BYTE*>(val), &sz) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return exists;
}

void ToggleAutoStart() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_SET_VALUE | KEY_READ, &hKey) != ERROR_SUCCESS) return;
    if (IsAutoStartEnabled()) {
        RegDeleteValueW(hKey, kRunRegValue);
    } else {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exePath) + L"\"";
        RegSetValueExW(hKey, kRunRegValue, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(cmd.c_str()),
                       static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(hKey);
}

// ============================================================
// 托盘提示与全局热键
// ============================================================
void AddTrayIcon() {
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hostWnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = g_trayIcon;
    std::wstring tip = std::wstring(kAppTitle) + L"\n快捷键: " + kHotkeyPresets[g_hotkeyIdx].label;
    wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void UpdateTrayTooltip() {
    std::wstring tip = std::wstring(kAppTitle) + L"\n快捷键: " +
        (g_hotkeyRegistered ? kHotkeyPresets[g_hotkeyIdx].label : L"未注册（被占用）");
    wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void ShowTrayBalloon(const wchar_t* title, const wchar_t* text) {
    NOTIFYICONDATAW nid = g_nid;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_NOSOUND;
    nid.hBalloonIcon = g_appIconLarge;
    wcsncpy_s(nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(nid.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

bool ApplyHotkey(int idx, bool notify, bool persist = true) {
    if (idx < 0 || idx >= static_cast<int>(_countof(kHotkeyPresets))) return false;

    const auto& p = kHotkeyPresets[idx];
    if (g_hotkeyRegistered && idx == g_hotkeyIdx) {
        if (persist) {
            g_preferredHotkeyIdx = idx;
            g_hotkeyRetryLeft = 0;
            KillTimer(g_hostWnd, TIMER_HOTKEY_RETRY);
            SaveConfig();
        }
        UpdateTrayTooltip();
        if (notify) {
            std::wstring msg = std::wstring(L"截图快捷键已切换为：") + p.label;
            ShowTrayBalloon(kAppTitle, msg.c_str());
        }
        return true;
    }

    int prevIdx = g_hotkeyIdx;
    bool hadRegistered = g_hotkeyRegistered;
    if (hadRegistered) {
        UnregisterHotKey(g_hostWnd, HOTKEY_ID);
        g_hotkeyRegistered = false;
    }

    if (!RegisterHotKey(g_hostWnd, HOTKEY_ID, p.modifiers | MOD_NOREPEAT, p.vk)) {
        if (hadRegistered && prevIdx != idx) {
            const auto& old = kHotkeyPresets[prevIdx];
            g_hotkeyRegistered = (RegisterHotKey(g_hostWnd, HOTKEY_ID, old.modifiers | MOD_NOREPEAT, old.vk) != FALSE);
        }
        if (notify) {
            std::wstring msg = std::wstring(L"快捷键 ") + p.label + L" 已被其他程序占用，请更换其他组合。";
            ShowTrayBalloon(kAppTitle, msg.c_str());
        }
        return false;
    }

    g_hotkeyRegistered = true;
    g_hotkeyIdx = idx;
    if (persist) {
        g_preferredHotkeyIdx = idx;
        g_hotkeyRetryLeft = 0;
        KillTimer(g_hostWnd, TIMER_HOTKEY_RETRY);
        SaveConfig();
    }
    UpdateTrayTooltip();
    if (notify) {
        std::wstring msg = std::wstring(L"截图快捷键已切换为：") + p.label;
        ShowTrayBalloon(kAppTitle, msg.c_str());
    }
    return true;
}

void ShowTrayMenu(HWND hwnd) {
    HMENU hMenu = CreatePopupMenu();
    HMENU hHotkeys = CreatePopupMenu();

    std::wstring capLabel = g_hotkeyRegistered
        ? (std::wstring(L"立即截图 (") + kHotkeyPresets[g_hotkeyIdx].label + L")")
        : L"立即截图 (快捷键未注册)";
    AppendMenuW(hMenu, MF_STRING, IDM_CAPTURE_NOW, capLabel.c_str());
    SetMenuDefaultItem(hMenu, IDM_CAPTURE_NOW, FALSE);
    AppendMenuW(hMenu, MF_STRING, IDM_CAPTURE_DELAY_3S, L"延时 3 秒截图");
    AppendMenuW(hMenu, MF_STRING, IDM_CAPTURE_DELAY_5S, L"延时 5 秒截图");

    int pinCount = snap::PinWindow::GetCount();
    if (pinCount > 0) {
        wchar_t pinBuf[64] = {};
        swprintf_s(pinBuf, L"关闭所有贴图 (%d)", pinCount);
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, IDM_CLOSE_ALL_PINS, pinBuf);
    }

    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    for (int i = 0; i < static_cast<int>(_countof(kHotkeyPresets)); ++i) {
        UINT flags = MF_STRING | ((g_hotkeyRegistered && i == g_hotkeyIdx) ? MF_CHECKED : 0);
        AppendMenuW(hHotkeys, flags, kHotkeyPresets[i].menuId, kHotkeyPresets[i].label);
    }
    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hHotkeys), L"快捷键设置");

    UINT autoFlags = MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : 0);
    AppendMenuW(hMenu, autoFlags, IDM_AUTOSTART, L"开机自动启动");
    AppendMenuW(hMenu, MF_STRING, IDM_ABOUT, L"关于 SnapTool");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_EXIT, L"退出");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);

    DestroyMenu(hHotkeys);
    DestroyMenu(hMenu);
}

LRESULT CALLBACK HostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == g_wakeupMsg && g_wakeupMsg != 0) {
        PostMessageW(hwnd, WM_DO_CAPTURE, 0, 0);
        return 0;
    }
    if (msg == g_taskbarCreatedMsg && g_taskbarCreatedMsg != 0) {
        AddTrayIcon();
        return 0;
    }

    switch (msg) {
        case WM_HOTKEY:
            if (wParam == HOTKEY_ID) {
                PostMessageW(hwnd, WM_DO_CAPTURE, 0, 0);
            }
            return 0;

        case WM_DO_CAPTURE:
            if (g_scrollSession && g_scrollSession->IsActive()) g_scrollSession->Close();
            if (g_overlay) g_overlay->Start();
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_DELAY_CAPTURE) {
                KillTimer(hwnd, TIMER_DELAY_CAPTURE);
                if (g_scrollSession && g_scrollSession->IsActive()) g_scrollSession->Close();
                if (g_overlay) g_overlay->Start();
            } else if (wParam == TIMER_HOTKEY_RETRY) {
                if (g_hotkeyRegistered && g_hotkeyIdx == g_preferredHotkeyIdx) {
                    g_hotkeyRetryLeft = 0;
                    KillTimer(hwnd, TIMER_HOTKEY_RETRY);
                } else if (ApplyHotkey(g_preferredHotkeyIdx, false, false)) {
                    g_hotkeyRetryLeft = 0;
                    KillTimer(hwnd, TIMER_HOTKEY_RETRY);
                    std::wstring msg = std::wstring(L"原快捷键 ") + kHotkeyPresets[g_preferredHotkeyIdx].label + L" 已恢复可用。";
                    ShowTrayBalloon(kAppTitle, msg.c_str());
                } else if (--g_hotkeyRetryLeft <= 0) {
                    KillTimer(hwnd, TIMER_HOTKEY_RETRY);
                }
            }
            return 0;

        case WM_TRAYICON:
            if (lParam == WM_LBUTTONUP || lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                ShowTrayMenu(hwnd);
            }
            return 0;

        case WM_COMMAND: {
            UINT cmd = LOWORD(wParam);
            if (cmd == IDM_CAPTURE_NOW) {
                SetTimer(hwnd, TIMER_DELAY_CAPTURE, 180, nullptr);
            } else if (cmd == IDM_CAPTURE_DELAY_3S) {
                SetTimer(hwnd, TIMER_DELAY_CAPTURE, 3000, nullptr);
            } else if (cmd == IDM_CAPTURE_DELAY_5S) {
                SetTimer(hwnd, TIMER_DELAY_CAPTURE, 5000, nullptr);
            } else if (cmd == IDM_CLOSE_ALL_PINS) {
                snap::PinWindow::CloseAll();
            } else if (cmd == IDM_AUTOSTART) {
                ToggleAutoStart();
            } else if (cmd == IDM_ABOUT) {
                std::wstring msg =
                    std::wstring(L"SnapTool 桌面截图工具 v") + snap::kAppVersion + L"\n\n"
                    L"作者：AnxiangLemon\n"
                    L"项目：" + snap::kRepoUrl + L"\n"
                    L"特性：纯原生 Win32/GDI+ 单文件，零外部依赖\n\n"
                    L"常用快捷键：\n"
                    L"  " + std::wstring(kHotkeyPresets[g_hotkeyIdx].label) + L" — 开始截图\n"
                    L"  Enter / 双击选区 — 完成并复制\n"
                    L"  L — 长截图（自动/手动滚动拼接）\n"
                    L"  T — 贴图到桌面\n"
                    L"  Ctrl + S — 另存为图片\n"
                    L"  C（悬停态）— 复制当前像素色值\n"
                    L"  Esc / 右键 — 取消或退出";
                MessageBoxW(hwnd, msg.c_str(), L"关于 SnapTool", MB_OK | MB_ICONINFORMATION);
            } else if (cmd == IDM_EXIT) {
                DestroyWindow(hwnd);
            } else {
                for (int i = 0; i < static_cast<int>(_countof(kHotkeyPresets)); ++i) {
                    if (cmd == kHotkeyPresets[i].menuId) {
                        ApplyHotkey(i, true);
                        break;
                    }
                }
            }
            return 0;
        }

        case WM_DESTROY:
            KillTimer(hwnd, TIMER_DELAY_CAPTURE);
            KillTimer(hwnd, TIMER_HOTKEY_RETRY);
            if (g_hotkeyRegistered) {
                UnregisterHotKey(hwnd, HOTKEY_ID);
                g_hotkeyRegistered = false;
            }
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            if (g_scrollSession) g_scrollSession->Close();
            if (g_overlay) g_overlay->Close();
            snap::PinWindow::CloseAll();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================
// 命令行无交互端到端自测（--selftest）：验证截屏、全部标注渲染、PNG编码与贴图创建
// ============================================================
int RunSelfTest(HINSTANCE hInst) {
    snap::ScreenCaptureData screen;
    if (!snap::CaptureVirtualScreen(screen, nullptr)) return 10;
    if (screen.vw <= 0 || screen.vh <= 0 || screen.pixels.empty()) return 11;

    RECT sel = { 0, 0, (std::min)(400, screen.vw), (std::min)(300, screen.vh) };
    std::vector<snap::Annotation> anns;

    snap::Annotation aRect;
    aRect.type = snap::ToolType::Rect; aRect.start = { 20, 20 }; aRect.end = { 160, 120 };
    anns.push_back(aRect);

    snap::Annotation aEll;
    aEll.type = snap::ToolType::Ellipse; aEll.color = RGB(59, 130, 246); aEll.start = { 180, 20 }; aEll.end = { 320, 110 };
    anns.push_back(aEll);

    snap::Annotation aArr;
    aArr.type = snap::ToolType::Arrow; aArr.color = RGB(34, 197, 94); aArr.start = { 40, 180 }; aArr.end = { 220, 140 };
    anns.push_back(aArr);

    snap::Annotation aPen;
    aPen.type = snap::ToolType::Pen; aPen.points = { { 30, 220 }, { 80, 200 }, { 130, 240 } };
    anns.push_back(aPen);

    snap::Annotation aHi;
    aHi.type = snap::ToolType::Highlight; aHi.color = RGB(250, 204, 21); aHi.points = { { 150, 220 }, { 280, 220 } };
    anns.push_back(aHi);

    snap::Annotation aMos;
    aMos.type = snap::ToolType::Mosaic; aMos.strokeWidth = 12; aMos.points = { { 240, 160 }, { 340, 200 } };
    anns.push_back(aMos);

    snap::Annotation aStep;
    aStep.type = snap::ToolType::Step; aStep.stepNumber = 1; aStep.start = { 60, 60 };
    anns.push_back(aStep);

    snap::Annotation aTxt;
    aTxt.type = snap::ToolType::Text; aTxt.start = { 80, 250 }; aTxt.fontSize = 20; aTxt.text = L"SnapTool 自测OK";
    anns.push_back(aTxt);

    auto bmp = snap::RenderFinalBitmap(screen, sel, anns);
    if (!bmp || bmp->GetWidth() != static_cast<UINT>(snap::RectWidth(sel))) return 12;

    CLSID pngClsid = {};
    if (!snap::GetEncoderClsid(L"image/png", &pngClsid)) return 13;

    // 测试贴图创建与立即销毁
    auto* pin = snap::PinWindow::Create(hInst, std::move(bmp), 100, 100);
    if (!pin || snap::PinWindow::GetCount() != 1) return 14;
    snap::PinWindow::CloseAll();
    if (snap::PinWindow::GetCount() != 0) return 15;

    // 测试长图拼接引擎（含吸顶栏 30px + 吸底栏 24px + 多次向下滚动 + 无变化帧）
    {
        const int W = 320, H = 240, kTop = 30, kBot = 24;
        const int kScrollH = H - kTop - kBot; // 186
        const int kTotalDocH = 700;
        std::vector<uint32_t> doc(static_cast<size_t>(W) * kTotalDocH);
        for (int y = 0; y < kTotalDocH; ++y) {
            for (int x = 0; x < W; ++x) {
                uint32_t r = static_cast<uint32_t>((y * 7 + x * 3 + (y / 13) * 41) & 0xFF);
                uint32_t g = static_cast<uint32_t>((y * 11 + x * 5 + (x / 17) * 29) & 0xFF);
                uint32_t b = static_cast<uint32_t>((y * 17 + x * 2 + ((x ^ y) & 0x3F)) & 0xFF);
                doc[static_cast<size_t>(y) * W + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
        auto makeFrame = [&](int scrollOffset) {
            std::vector<uint32_t> f(static_cast<size_t>(W) * H);
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    if (y < kTop) {
                        uint32_t v = static_cast<uint32_t>((x * 5 + y * 9) & 0xFF);
                        f[static_cast<size_t>(y) * W + x] = 0xFF200000u | (v << 8) | (255u - v);
                    } else if (y >= H - kBot) {
                        uint32_t v = static_cast<uint32_t>((x * 7 + y * 3) & 0xFF);
                        f[static_cast<size_t>(y) * W + x] = 0xFF003000u | (v << 16) | (v & 0xFF);
                    } else {
                        int dy = scrollOffset + (y - kTop);
                        f[static_cast<size_t>(y) * W + x] = doc[static_cast<size_t>(dy) * W + x];
                    }
                }
            }
            return f;
        };

        snap::ScrollStitcher stitcher;
        auto f0 = makeFrame(0);
        auto f1 = makeFrame(75);
        auto f2 = makeFrame(150);
        auto f3 = makeFrame(210);
        int dy1 = 0, dy2 = 0, dy3 = 0;
        if (stitcher.AppendFrame(f0.data(), W, H) != snap::StitchResult::FirstFrame) return 20;
        if (stitcher.AppendFrame(f0.data(), W, H) != snap::StitchResult::NoChange) return 21;
        if (stitcher.AppendFrame(f1.data(), W, H, &dy1) != snap::StitchResult::Stitched || dy1 != 75) return 22;
        if (stitcher.AppendFrame(f2.data(), W, H, &dy2) != snap::StitchResult::Stitched || dy2 != 75) return 23;
        if (stitcher.AppendFrame(f3.data(), W, H, &dy3) != snap::StitchResult::Stitched || dy3 != 60) return 24;
        if (stitcher.Height() != H + 210) return 25;
        auto stitchedBmp = stitcher.BuildBitmap();
        if (!stitchedBmp || stitchedBmp->GetWidth() != static_cast<UINT>(W) ||
            stitchedBmp->GetHeight() != static_cast<UINT>(H + 210)) return 26;
        (void)kScrollH;

        // 回归测试：底部存在半透明暗色渐变 + 1px 分隔线时，中间拼接缝不能残留暗条/分隔线
        auto makeFadeFrame = [&](int scrollOffset) {
            std::vector<uint32_t> f(static_cast<size_t>(W) * H);
            for (int y = 0; y < H; ++y) {
                int dy = scrollOffset + y;
                for (int x = 0; x < W; ++x) {
                    uint32_t px = doc[static_cast<size_t>(dy) * W + x];
                    if (y == H - 14) {
                        px = 0xFF333333u; // 模拟底部 1px 分隔线
                    } else if (y > H - 14) {
                        // 模拟半透明暗色渐变遮挡
                        uint32_t r = ((px >> 16) & 0xFF) / 4;
                        uint32_t g = ((px >> 8) & 0xFF) / 4;
                        uint32_t b = (px & 0xFF) / 4;
                        px = 0xFF000000u | (r << 16) | (g << 8) | b;
                    }
                    f[static_cast<size_t>(y) * W + x] = px;
                }
            }
            return f;
        };
        snap::ScrollStitcher fadeStitcher;
        auto ff0 = makeFadeFrame(0);
        auto ff1 = makeFadeFrame(90);
        int fdy = 0;
        if (fadeStitcher.AppendFrame(ff0.data(), W, H) != snap::StitchResult::FirstFrame) return 27;
        if (fadeStitcher.AppendFrame(ff1.data(), W, H, &fdy) != snap::StitchResult::Stitched || fdy != 90) return 28;
        // 校验原第一帧底部被分隔线/渐变遮挡的行 (y = H - 14 .. H - 1) 已被第二帧清晰内容完整覆盖
        for (int y = H - 14; y < H; ++y) {
            for (int x = 20; x < W - 20; ++x) {
                if (fadeStitcher.Pixels()[static_cast<size_t>(y) * W + x] != doc[static_cast<size_t>(y) * W + x]) {
                    return 29;
                }
            }
        }

        // 回归测试 1：小幅上滑、停顿、继续回退、再下滑经过已拼接区后接续（不能重复拼接）
        {
            int dy = 0;
            auto fUp1 = makeFrame(150);
            auto fUp2 = makeFrame(100);
            auto fBack1 = makeFrame(160);
            auto fNext1 = makeFrame(280);
            if (stitcher.AppendFrame(fUp1.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 30;
            if (stitcher.Height() != H + 210) return 31;
            if (stitcher.AppendFrame(fUp1.data(), W, H, &dy) != snap::StitchResult::NoChange || dy != 0) return 32;
            if (stitcher.AppendFrame(fUp2.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 33;
            if (stitcher.AppendFrame(fBack1.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 34;
            if (stitcher.Height() != H + 210) return 35;
            if (stitcher.AppendFrame(f3.data(), W, H, &dy) != snap::StitchResult::NoChange || dy != 0) return 36;
            if (stitcher.AppendFrame(fNext1.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 70) return 37;
            if (stitcher.Height() != H + 280) return 38;
        }

        // 回归测试 2：大幅向上跳跃超过一屏（回到顶部 0）再平滑下滑接续 + 逐像素校验无重复/错位
        {
            int dy = 0;
            auto fJump0 = makeFrame(0);
            auto fMid1 = makeFrame(90);
            auto fMid2 = makeFrame(180);
            auto fMid3 = makeFrame(250);
            auto fNext2 = makeFrame(340);
            if (stitcher.AppendFrame(fJump0.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 39;
            if (stitcher.AppendFrame(fMid1.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 40;
            if (stitcher.AppendFrame(fMid2.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 41;
            if (stitcher.AppendFrame(fMid3.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 42;
            if (stitcher.Height() != H + 280) return 43;
            if (stitcher.AppendFrame(fNext2.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 60) return 44;
            if (stitcher.Height() != H + 340) return 45;

            for (int k = 0; k < 340 + kScrollH; ++k) {
                for (int x = 20; x < W - 20; ++x) {
                    if (stitcher.Pixels()[static_cast<size_t>(kTop + k) * W + x] != doc[static_cast<size_t>(k) * W + x]) {
                        return 46;
                    }
                }
            }
        }

        // 回归测试 3：白底稀疏文本页面（90%+ 白色背景）向上滚动不能误判为正向偏移而重复拼接
        {
            const int kSparseH = 950;
            std::vector<uint32_t> sparseDoc(static_cast<size_t>(W) * kSparseH, 0xFFFFFFFFu);
            for (int line = 0; line < kSparseH / 22; ++line) {
                int baseY = line * 22 + 6;
                uint32_t seed = static_cast<uint32_t>(line * 2654435761u + 17u);
                int textW = 60 + static_cast<int>(seed % 160);
                int startX = 24 + static_cast<int>((seed >> 8) % 36);
                for (int dyLine = 0; dyLine < 7 && baseY + dyLine < kSparseH; ++dyLine) {
                    for (int x = startX; x < startX + textW && x < W - 32; ++x) {
                        uint32_t hBit = seed ^ (static_cast<uint32_t>(x) * 2654435761u) ^ (static_cast<uint32_t>(dyLine) * 2246822519u);
                        hBit ^= (hBit >> 16);
                        if ((hBit & 3u) == 0u) {
                            sparseDoc[static_cast<size_t>(baseY + dyLine) * W + x] = 0xFF222222u;
                        }
                    }
                }
            }
            auto makeSparseFrame = [&](int scrollOffset) {
                std::vector<uint32_t> f(static_cast<size_t>(W) * H);
                memcpy(f.data(), sparseDoc.data() + static_cast<size_t>(scrollOffset) * W,
                       static_cast<size_t>(W) * H * sizeof(uint32_t));
                return f;
            };

            snap::ScrollStitcher spStitcher;
            int dy = 0;
            auto s0 = makeSparseFrame(0);
            auto s1 = makeSparseFrame(80);
            auto s2 = makeSparseFrame(160);
            auto sUp1 = makeSparseFrame(110);
            auto sUp2 = makeSparseFrame(40);
            auto sDown1 = makeSparseFrame(120);
            auto sDown2 = makeSparseFrame(220);
            auto sFar = makeSparseFrame(650);

            if (spStitcher.AppendFrame(s0.data(), W, H) != snap::StitchResult::FirstFrame) return 47;
            if (spStitcher.AppendFrame(s1.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 80) return 48;
            if (spStitcher.AppendFrame(s2.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 80) return 49;
            if (spStitcher.AppendFrame(sUp1.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 50;
            if (spStitcher.AppendFrame(sUp2.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 51;
            if (spStitcher.AppendFrame(sDown1.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 52;
            if (spStitcher.Height() != H + 160) return 53;
            if (spStitcher.AppendFrame(sDown2.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 60) return 54;
            if (spStitcher.Height() != H + 220) return 55;
            if (spStitcher.AppendFrame(sFar.data(), W, H, &dy) != snap::StitchResult::MatchFailed || dy != 0) return 56;
            if (spStitcher.Height() != H + 220) return 57;
        }

        // 回归测试 4：首帧之后立刻向上滚动，再回到原位并向下接续
        {
            snap::ScrollStitcher topStitcher;
            int dy = 0;
            auto t0 = makeFrame(100);
            auto tUp = makeFrame(40);
            auto tNext = makeFrame(170);
            if (topStitcher.AppendFrame(t0.data(), W, H) != snap::StitchResult::FirstFrame) return 58;
            if (topStitcher.AppendFrame(tUp.data(), W, H, &dy) != snap::StitchResult::ScrolledUp || dy != 0) return 59;
            if (topStitcher.Height() != H) return 60;
            if (topStitcher.AppendFrame(t0.data(), W, H, &dy) != snap::StitchResult::NoChange || dy != 0) return 61;
            if (topStitcher.AppendFrame(tNext.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 70) return 62;
            if (topStitcher.Height() != H + 70) return 63;
        }
    }

    // 回归测试 5：快捷键配置持久化读写，以及临时回退不覆盖已保存配置
    {
        wchar_t tmpDir[MAX_PATH] = {};
        if (GetTempPathW(MAX_PATH, tmpDir) > 0) {
            std::wstring prevPath = g_configPath;
            int prevPref = g_preferredHotkeyIdx;
            int prevActive = g_hotkeyIdx;

            wchar_t tmpIni[MAX_PATH] = {};
            swprintf_s(tmpIni, L"%sSnapTool_selftest_%lu.ini", tmpDir, GetCurrentProcessId());
            g_configPath = tmpIni;
            DeleteFileW(tmpIni);

            g_preferredHotkeyIdx = 2; // F1
            g_hotkeyIdx = 0;          // 模拟当前活动热键临时回退到 Ctrl+Alt+A
            SaveConfig();

            g_preferredHotkeyIdx = 0;
            g_hotkeyIdx = 0;
            LoadConfig();
            DeleteFileW(tmpIni);

            bool ok = (g_preferredHotkeyIdx == 2 && g_hotkeyIdx == 2);
            g_configPath = prevPath;
            g_preferredHotkeyIdx = prevPref;
            g_hotkeyIdx = prevActive;
            if (!ok) return 64;
        }
    }

    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int) {
    // Per-Monitor DPI V2 感知
    using FnSetDpiCtx = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (HMODULE hUser32 = GetModuleHandleW(L"user32.dll")) {
        auto fn = reinterpret_cast<FnSetDpiCtx>(reinterpret_cast<void*>(GetProcAddress(hUser32, "SetProcessDpiAwarenessContext")));
        if (fn) {
            fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        } else {
            SetProcessDPIAware();
        }
    }

    // 初始化 GDI+
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartupInput gdipInput;
    if (Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr) != Gdiplus::Ok) {
        return 1;
    }

    if (lpCmdLine && wcsstr(lpCmdLine, L"--selftest")) {
        int rc = RunSelfTest(hInst);
        Gdiplus::GdiplusShutdown(gdipToken);
        return rc;
    }

    g_wakeupMsg = RegisterWindowMessageW(kWakeupMsgName);
    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    // 单实例保护：已运行时再次双击直接拉起截图
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kHostWndClass, nullptr)) {
            PostMessageW(existing, g_wakeupMsg, 0, 0);
        }
        if (hMutex) CloseHandle(hMutex);
        Gdiplus::GdiplusShutdown(gdipToken);
        return 0;
    }

    g_configPath = GetConfigPath();
    LoadConfig();

    g_appIconLarge = snap::LoadAppIcon(hInst, false);
    g_trayIcon = snap::LoadAppIcon(hInst, true);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HostWndProc;
    wc.hInstance = hInst;
    wc.hIcon = g_appIconLarge;
    wc.hIconSm = g_trayIcon;
    wc.lpszClassName = kHostWndClass;
    RegisterClassExW(&wc);

    g_hostWnd = CreateWindowExW(0, kHostWndClass, kAppTitle, 0, 0, 0, 0, 0, nullptr, nullptr, hInst, nullptr);
    if (!g_hostWnd) {
        if (hMutex) CloseHandle(hMutex);
        Gdiplus::GdiplusShutdown(gdipToken);
        return 2;
    }

    g_scrollSession = std::make_unique<snap::ScrollCaptureSession>(hInst);
    g_overlay = std::make_unique<snap::CaptureOverlay>(hInst, g_scrollSession.get());
    AddTrayIcon();

    bool hkOk = ApplyHotkey(g_preferredHotkeyIdx, false, false);
    bool usedFallback = false;
    if (!hkOk) {
        // 启动时首选快捷键被占用：仅临时回退，不覆盖用户保存的配置，并短暂重试以应对开机竞态
        for (int i = 0; i < static_cast<int>(_countof(kHotkeyPresets)); ++i) {
            if (i != g_preferredHotkeyIdx && ApplyHotkey(i, false, false)) {
                hkOk = true;
                usedFallback = true;
                break;
            }
        }
        g_hotkeyRetryLeft = 8;
        SetTimer(g_hostWnd, TIMER_HOTKEY_RETRY, 2000, nullptr);
    }

    if (hkOk && !usedFallback) {
        std::wstring tip = std::wstring(L"已就绪，按 ") + kHotkeyPresets[g_hotkeyIdx].label + L" 开始截图。";
        ShowTrayBalloon(kAppTitle, tip.c_str());
    } else if (hkOk && usedFallback) {
        std::wstring tip = std::wstring(L"原快捷键 ") + kHotkeyPresets[g_preferredHotkeyIdx].label +
            L" 暂被占用，已临时使用 " + kHotkeyPresets[g_hotkeyIdx].label + L"（原配置已保留）。";
        ShowTrayBalloon(kAppTitle, tip.c_str());
    } else {
        ShowTrayBalloon(kAppTitle, L"默认快捷键均被占用，请点击托盘图标打开菜单切换快捷键。");
    }

    if (lpCmdLine && wcsstr(lpCmdLine, L"--capture")) {
        PostMessageW(g_hostWnd, WM_DO_CAPTURE, 0, 0);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_overlay.reset();
    g_scrollSession.reset();
    if (hMutex) CloseHandle(hMutex);
    Gdiplus::GdiplusShutdown(gdipToken);
    return 0;
}
