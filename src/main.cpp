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
    TIMER_IDLE_TRIM     = 1003,
};

enum : int {
    HOTKEY_ID = 1,
};

enum : UINT {
    IDM_CAPTURE_NOW      = 2001,
    IDM_CAPTURE_DELAY_3S = 2002,
    IDM_CAPTURE_DELAY_5S = 2003,
    IDM_PIN_CLIPBOARD         = 2004,
    IDM_CLOSE_ALL_PINS        = 2010,
    IDM_CLEAR_PIN_PASSTHROUGH = 2011,
    IDM_HK_CTRL_ALT_A    = 2101,
    IDM_HK_ALT_A         = 2102,
    IDM_HK_F1            = 2103,
    IDM_HK_CTRL_SHIFT_A  = 2104,
    IDM_HK_PRINTSCREEN   = 2105,
    IDM_HK_CUSTOM        = 2199,
    IDM_AUTOSTART        = 2201,
    IDM_ABOUT            = 2202,
    IDM_EXIT             = 2999,
};

struct HotkeySpec {
    UINT modifiers = 0; // MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN
    UINT vk = 0;

    bool operator==(const HotkeySpec& o) const { return modifiers == o.modifiers && vk == o.vk; }
    bool operator!=(const HotkeySpec& o) const { return !(*this == o); }
    bool IsValid() const { return vk != 0; }
};

struct HotkeyPreset {
    UINT menuId;
    HotkeySpec spec;
    const wchar_t* label;
    const wchar_t* iniKey;
};

static constexpr HotkeyPreset kHotkeyPresets[] = {
    { IDM_HK_CTRL_ALT_A,   { MOD_CONTROL | MOD_ALT,   'A' },         L"Ctrl + Alt + A",   L"ctrl_alt_a" },
    { IDM_HK_ALT_A,        { MOD_ALT,                 'A' },         L"Alt + A",          L"alt_a" },
    { IDM_HK_F1,           { 0,                       VK_F1 },       L"F1",               L"f1" },
    { IDM_HK_CTRL_SHIFT_A, { MOD_CONTROL | MOD_SHIFT, 'A' },         L"Ctrl + Shift + A", L"ctrl_shift_a" },
    { IDM_HK_PRINTSCREEN,  { 0,                       VK_SNAPSHOT }, L"PrintScreen",      L"printscreen" },
};

HINSTANCE g_hInst = nullptr;
HWND g_hostWnd = nullptr;
HWND g_hotkeyDlgWnd = nullptr;
HICON g_appIconLarge = nullptr;
HICON g_trayIcon = nullptr;
NOTIFYICONDATAW g_nid = {};
UINT g_wakeupMsg = 0;
UINT g_taskbarCreatedMsg = 0;
HotkeySpec g_activeHotkey = kHotkeyPresets[0].spec;
HotkeySpec g_preferredHotkey = kHotkeyPresets[0].spec;
bool g_hotkeyRegistered = false;
int g_hotkeyRetryLeft = 0;
std::wstring g_configPath;
std::unique_ptr<snap::ScrollCaptureSession> g_scrollSession;
std::unique_ptr<snap::CaptureOverlay> g_overlay;

// ============================================================
// 快捷键校验、格式化与序列化
// ============================================================
bool IsModifierVk(UINT vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU    || vk == VK_LMENU    || vk == VK_RMENU    ||
           vk == VK_SHIFT   || vk == VK_LSHIFT   || vk == VK_RSHIFT   ||
           vk == VK_LWIN    || vk == VK_RWIN;
}

bool IsSingleKeyAllowedVk(UINT vk) {
    return (vk >= VK_F1 && vk <= VK_F24) ||
           vk == VK_SNAPSHOT || vk == VK_PAUSE || vk == VK_SCROLL || vk == VK_INSERT;
}

bool IsAllowedHotkey(const HotkeySpec& hk) {
    constexpr UINT kAllowedMods = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN;
    if (hk.vk == 0 || hk.vk > 0xFE || IsModifierVk(hk.vk)) return false;
    if ((hk.modifiers & ~kAllowedMods) != 0) return false;

    if (hk.modifiers == 0) {
        return IsSingleKeyAllowedVk(hk.vk);
    }

    // 单独 Shift + 可打印键会干扰正常打字，仅允许配合功能键/特殊键
    if (hk.modifiers == MOD_SHIFT) {
        return IsSingleKeyAllowedVk(hk.vk);
    }

    // 有 Ctrl / Alt / Win 修饰时，禁止绑定 Esc（保留给取消操作）
    if (hk.vk == VK_ESCAPE) return false;

    if ((hk.vk >= 'A' && hk.vk <= 'Z') ||
        (hk.vk >= '0' && hk.vk <= '9') ||
        (hk.vk >= VK_F1 && hk.vk <= VK_F24) ||
        (hk.vk >= VK_NUMPAD0 && hk.vk <= VK_DIVIDE) ||
        (hk.vk >= VK_OEM_1 && hk.vk <= VK_OEM_3) ||
        (hk.vk >= VK_OEM_4 && hk.vk <= VK_OEM_8) ||
        hk.vk == VK_SNAPSHOT || hk.vk == VK_SPACE || hk.vk == VK_INSERT ||
        hk.vk == VK_DELETE || hk.vk == VK_HOME || hk.vk == VK_END ||
        hk.vk == VK_PRIOR || hk.vk == VK_NEXT || hk.vk == VK_PAUSE ||
        hk.vk == VK_UP || hk.vk == VK_DOWN || hk.vk == VK_LEFT || hk.vk == VK_RIGHT) {
        return true;
    }
    return false;
}

int FindPresetIndex(const HotkeySpec& hk) {
    for (int i = 0; i < static_cast<int>(_countof(kHotkeyPresets)); ++i) {
        if (kHotkeyPresets[i].spec == hk) return i;
    }
    return -1;
}

std::wstring FormatVkName(UINT vk) {
    if (vk >= 'A' && vk <= 'Z') return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= '0' && vk <= '9') return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_F1 && vk <= VK_F24) {
        wchar_t buf[16] = {};
        swprintf_s(buf, L"F%u", vk - VK_F1 + 1);
        return buf;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        wchar_t buf[16] = {};
        swprintf_s(buf, L"Num%u", vk - VK_NUMPAD0);
        return buf;
    }
    switch (vk) {
        case VK_SNAPSHOT: return L"PrintScreen";
        case VK_SPACE:    return L"Space";
        case VK_INSERT:   return L"Insert";
        case VK_DELETE:   return L"Delete";
        case VK_HOME:     return L"Home";
        case VK_END:      return L"End";
        case VK_PRIOR:    return L"PageUp";
        case VK_NEXT:     return L"PageDown";
        case VK_PAUSE:    return L"Pause";
        case VK_SCROLL:   return L"ScrollLock";
        case VK_UP:       return L"Up";
        case VK_DOWN:     return L"Down";
        case VK_LEFT:     return L"Left";
        case VK_RIGHT:    return L"Right";
        case VK_OEM_3:    return L"`";
        case VK_OEM_MINUS:return L"-";
        case VK_OEM_PLUS: return L"=";
        case VK_OEM_4:    return L"[";
        case VK_OEM_6:    return L"]";
        case VK_OEM_5:    return L"\\";
        case VK_OEM_1:    return L";";
        case VK_OEM_7:    return L"'";
        case VK_OEM_COMMA:return L",";
        case VK_OEM_PERIOD:return L".";
        case VK_OEM_2:    return L"/";
        default: break;
    }
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (scan != 0) {
        wchar_t name[64] = {};
        if (GetKeyNameTextW(static_cast<LONG>(scan << 16), name, _countof(name)) > 0) {
            return name;
        }
    }
    wchar_t hex[16] = {};
    swprintf_s(hex, L"Key(0x%02X)", vk);
    return hex;
}

std::wstring FormatHotkeyLabel(const HotkeySpec& hk) {
    int preset = FindPresetIndex(hk);
    if (preset >= 0) return kHotkeyPresets[preset].label;

    std::wstring s;
    auto append = [&](const wchar_t* part) {
        if (!s.empty()) s += L" + ";
        s += part;
    };
    if (hk.modifiers & MOD_CONTROL) append(L"Ctrl");
    if (hk.modifiers & MOD_ALT)     append(L"Alt");
    if (hk.modifiers & MOD_SHIFT)   append(L"Shift");
    if (hk.modifiers & MOD_WIN)     append(L"Win");
    append(FormatVkName(hk.vk).c_str());
    return s;
}

std::wstring SerializeHotkeyIni(const HotkeySpec& hk) {
    int preset = FindPresetIndex(hk);
    if (preset >= 0) return kHotkeyPresets[preset].iniKey;
    wchar_t buf[64] = {};
    swprintf_s(buf, L"custom:%u:%u", hk.modifiers, hk.vk);
    return buf;
}

bool ParseHotkeyIni(const wchar_t* str, HotkeySpec& out) {
    if (!str || str[0] == L'\0') return false;
    for (int i = 0; i < static_cast<int>(_countof(kHotkeyPresets)); ++i) {
        if (_wcsicmp(str, kHotkeyPresets[i].iniKey) == 0) {
            out = kHotkeyPresets[i].spec;
            return true;
        }
    }
    unsigned int mod = 0, vk = 0;
    if (swscanf_s(str, L"custom:%u:%u", &mod, &vk) == 2) {
        HotkeySpec parsed{ static_cast<UINT>(mod), static_cast<UINT>(vk) };
        if (IsAllowedHotkey(parsed)) {
            out = parsed;
            return true;
        }
    }
    return false;
}

// ============================================================
// 配置与开机自启
// ============================================================
void LoadConfig() {
    wchar_t key[64] = {};
    GetPrivateProfileStringW(L"Settings", L"Hotkey", L"ctrl_alt_a", key, _countof(key), g_configPath.c_str());
    HotkeySpec parsed;
    if (!ParseHotkeyIni(key, parsed)) {
        parsed = kHotkeyPresets[0].spec;
    }
    g_preferredHotkey = parsed;
    g_activeHotkey = parsed;
}

void SaveConfig() {
    size_t pos = g_configPath.find_last_of(L"\\/");
    if (pos != std::wstring::npos) {
        std::wstring dir = g_configPath.substr(0, pos);
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    }
    std::wstring val = SerializeHotkeyIni(g_preferredHotkey);
    WritePrivateProfileStringW(L"Settings", L"Hotkey", val.c_str(), g_configPath.c_str());
    // 立即将 INI 缓存刷入磁盘，防止异常关机/重启丢失配置
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, g_configPath.c_str());
}

bool IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    wchar_t val[MAX_PATH * 2] = {};
    DWORD sz = sizeof(val);
    DWORD type = 0;
    LONG status = RegQueryValueExW(hKey, kRunRegValue, nullptr, &type, reinterpret_cast<BYTE*>(val), &sz);
    RegCloseKey(hKey);
    if (status != ERROR_SUCCESS || type != REG_SZ) return false;
    val[_countof(val) - 1] = 0;
    wchar_t* path = val;
    size_t n = wcslen(val);
    if (n >= 2 && val[0] == L'"' && val[n - 1] == L'"') {
        val[n - 1] = 0;
        ++path;
    }
    wchar_t exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, _countof(exePath));
    return len && len < _countof(exePath) && !lstrcmpiW(path, exePath);
}

void ToggleAutoStart() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_SET_VALUE | KEY_READ, &hKey) != ERROR_SUCCESS) return;
    if (IsAutoStartEnabled()) {
        RegDeleteValueW(hKey, kRunRegValue);
    } else {
        wchar_t exePath[MAX_PATH] = {};
        DWORD len = GetModuleFileNameW(nullptr, exePath, _countof(exePath));
        if (!len || len >= _countof(exePath)) {
            RegCloseKey(hKey);
            return;
        }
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
    std::wstring tip = std::wstring(kAppTitle) + L"\n快捷键: " + FormatHotkeyLabel(g_activeHotkey);
    wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void UpdateTrayTooltip() {
    std::wstring tip = std::wstring(kAppTitle) + L"\n快捷键: " +
        (g_hotkeyRegistered ? FormatHotkeyLabel(g_activeHotkey) : L"未注册（被占用）");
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

bool ApplyHotkey(const HotkeySpec& hk, bool notify, bool persist = true) {
    if (!IsAllowedHotkey(hk)) return false;

    std::wstring label = FormatHotkeyLabel(hk);
    if (g_hotkeyRegistered && hk == g_activeHotkey) {
        if (persist) {
            g_preferredHotkey = hk;
            g_hotkeyRetryLeft = 0;
            KillTimer(g_hostWnd, TIMER_HOTKEY_RETRY);
            SaveConfig();
        }
        UpdateTrayTooltip();
        if (notify) {
            std::wstring msg = L"截图快捷键已切换为：" + label;
            ShowTrayBalloon(kAppTitle, msg.c_str());
        }
        return true;
    }

    HotkeySpec prevHk = g_activeHotkey;
    bool hadRegistered = g_hotkeyRegistered;
    if (hadRegistered) {
        UnregisterHotKey(g_hostWnd, HOTKEY_ID);
        g_hotkeyRegistered = false;
    }

    if (!RegisterHotKey(g_hostWnd, HOTKEY_ID, hk.modifiers | MOD_NOREPEAT, hk.vk)) {
        if (hadRegistered && prevHk != hk) {
            g_hotkeyRegistered = (RegisterHotKey(g_hostWnd, HOTKEY_ID, prevHk.modifiers | MOD_NOREPEAT, prevHk.vk) != FALSE);
        }
        if (notify) {
            std::wstring msg = L"快捷键 " + label + L" 已被其他程序占用，请更换其他组合。";
            ShowTrayBalloon(kAppTitle, msg.c_str());
        }
        return false;
    }

    g_hotkeyRegistered = true;
    g_activeHotkey = hk;
    if (persist) {
        g_preferredHotkey = hk;
        g_hotkeyRetryLeft = 0;
        KillTimer(g_hostWnd, TIMER_HOTKEY_RETRY);
        SaveConfig();
    }
    UpdateTrayTooltip();
    if (notify) {
        std::wstring msg = L"截图快捷键已切换为：" + label;
        ShowTrayBalloon(kAppTitle, msg.c_str());
    }
    return true;
}

// ============================================================
// 自定义快捷键录制弹窗（纯原生 Win32，DPI 自适应）
// ============================================================
void ShowCustomHotkeyDialog(HWND owner) {
    if (g_hotkeyDlgWnd && IsWindow(g_hotkeyDlgWnd)) {
        SetForegroundWindow(g_hotkeyDlgWnd);
        return;
    }

    static constexpr const wchar_t* kDlgClass = L"SnapTool_CustomHotkeyDlg";
    enum : int { IDC_HK_OK = 3001, IDC_HK_CANCEL = 3002 };

    struct DlgState {
        HotkeySpec captured;
        bool hasCaptured = false;
        bool accepted = false;
        bool done = false;
        bool hintError = false;
        std::wstring hintText = L"提示：截取右键菜单建议使用不含 Alt 的组合（如 Ctrl + 1 或 F1）";
        HWND hDlg = nullptr;
        HWND hOkBtn = nullptr;
        HWND hCancelBtn = nullptr;
        HFONT hFontTitle = nullptr;
        HFONT hFontKey = nullptr;
        HFONT hFontHint = nullptr;
        HFONT hFontBtn = nullptr;
        float dpi = 1.0f;
    };

    auto dlgProc = [](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
        auto* st = reinterpret_cast<DlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg) {
            case WM_NCCREATE: {
                auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
                return TRUE;
            }
            case WM_COMMAND:
                if (st) {
                    UINT id = LOWORD(wParam);
                    if (id == IDC_HK_OK && st->hasCaptured) {
                        st->accepted = true;
                        st->done = true;
                        return 0;
                    } else if (id == IDC_HK_CANCEL) {
                        st->accepted = false;
                        st->done = true;
                        return 0;
                    }
                }
                break;
            case WM_CLOSE:
                if (st) {
                    st->accepted = false;
                    st->done = true;
                }
                return 0;
            case WM_PAINT:
                if (st) {
                    PAINTSTRUCT ps = {};
                    HDC hdc = BeginPaint(hwnd, &ps);
                    RECT rc = {};
                    GetClientRect(hwnd, &rc);

                    HBRUSH bg = CreateSolidBrush(RGB(248, 250, 252));
                    FillRect(hdc, &rc, bg);
                    DeleteObject(bg);

                    auto sc = [&](int v) { return static_cast<int>(v * st->dpi + 0.5f); };
                    SetBkMode(hdc, TRANSPARENT);

                    // 标题说明
                    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, st->hFontTitle));
                    SetTextColor(hdc, RGB(30, 41, 59));
                    RECT rcPrompt = { sc(20), sc(16), rc.right - sc(20), sc(42) };
                    DrawTextW(hdc, L"请直接按下想要的快捷键组合（如 Ctrl + 1、F2、Ctrl + Shift + Q）：",
                              -1, &rcPrompt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    // 快捷键显示框
                    RECT rcBox = { sc(20), sc(48), rc.right - sc(20), sc(102) };
                    HBRUSH boxBg = CreateSolidBrush(RGB(255, 255, 255));
                    HPEN boxPen = CreatePen(PS_SOLID, (std::max)(1, sc(1)),
                                            st->hintError ? RGB(239, 68, 68) : RGB(59, 130, 246));
                    HGDIOBJ oldBr = SelectObject(hdc, boxBg);
                    HGDIOBJ oldPen = SelectObject(hdc, boxPen);
                    RoundRect(hdc, rcBox.left, rcBox.top, rcBox.right, rcBox.bottom, sc(8), sc(8));
                    SelectObject(hdc, oldBr);
                    SelectObject(hdc, oldPen);
                    DeleteObject(boxBg);
                    DeleteObject(boxPen);

                    SelectObject(hdc, st->hFontKey);
                    SetTextColor(hdc, RGB(15, 23, 42));
                    std::wstring keyText = st->hasCaptured ? FormatHotkeyLabel(st->captured) : L"等待按键...";
                    DrawTextW(hdc, keyText.c_str(), -1, &rcBox, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                    // 底部提示语
                    SelectObject(hdc, st->hFontHint);
                    SetTextColor(hdc, st->hintError ? RGB(220, 38, 38) : RGB(100, 116, 139));
                    RECT rcHint = { sc(20), sc(110), rc.right - sc(20), sc(136) };
                    DrawTextW(hdc, st->hintText.c_str(), -1, &rcHint, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(hdc, oldF);
                    EndPaint(hwnd, &ps);
                    return 0;
                }
                break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    };

    static bool s_classRegistered = false;
    if (!s_classRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = dlgProc;
        wc.hInstance = g_hInst;
        wc.hIcon = g_appIconLarge;
        wc.hIconSm = g_trayIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = kDlgClass;
        s_classRegistered = (RegisterClassExW(&wc) != 0);
    }

    // 录制期间暂时注销当前全局热键，避免按到当前快捷键直接拉起截图
    HotkeySpec prevActive = g_activeHotkey;
    bool wasRegistered = g_hotkeyRegistered;
    if (wasRegistered) {
        UnregisterHotKey(g_hostWnd, HOTKEY_ID);
        g_hotkeyRegistered = false;
    }

    POINT curPt = {};
    GetCursorPos(&curPt);
    float dpi = snap::GetDpiScaleForPoint(curPt);
    auto sc = [&](int v) { return static_cast<int>(v * dpi + 0.5f); };

    DlgState st;
    st.captured = g_activeHotkey;
    st.hasCaptured = IsAllowedHotkey(st.captured);
    st.dpi = dpi;

    int clientW = sc(420);
    int clientH = sc(188);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;
    RECT adj = { 0, 0, clientW, clientH };
    AdjustWindowRectEx(&adj, style, FALSE, exStyle);
    int winW = adj.right - adj.left;
    int winH = adj.bottom - adj.top;

    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    HMONITOR hMon = MonitorFromPoint(curPt, MONITOR_DEFAULTTONEAREST);
    GetMonitorInfoW(hMon, &mi);
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - winW) / 2;
    int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - winH) / 2;

    HWND hDlg = CreateWindowExW(exStyle, kDlgClass, L"自定义截图快捷键", style,
                                x, y, winW, winH, owner, nullptr, g_hInst, &st);
    if (!hDlg) {
        if (wasRegistered) {
            g_hotkeyRegistered = (RegisterHotKey(g_hostWnd, HOTKEY_ID, prevActive.modifiers | MOD_NOREPEAT, prevActive.vk) != FALSE);
        }
        return;
    }

    st.hDlg = hDlg;
    g_hotkeyDlgWnd = hDlg;

    st.hFontTitle = CreateFontW(-sc(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    st.hFontKey   = CreateFontW(-sc(20), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    st.hFontHint  = CreateFontW(-sc(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    st.hFontBtn   = CreateFontW(-sc(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");

    int btnW = sc(86);
    int btnH = sc(30);
    int btnY = clientH - sc(44);
    st.hCancelBtn = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    clientW - sc(20) - btnW, btnY, btnW, btnH,
                                    hDlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HK_CANCEL)), g_hInst, nullptr);
    st.hOkBtn     = CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                    clientW - sc(20) - btnW * 2 - sc(10), btnY, btnW, btnH,
                                    hDlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HK_OK)), g_hInst, nullptr);
    SendMessageW(st.hOkBtn, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBtn), TRUE);
    SendMessageW(st.hCancelBtn, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBtn), TRUE);
    EnableWindow(st.hOkBtn, st.hasCaptured ? TRUE : FALSE);

    ShowWindow(hDlg, SW_SHOW);
    SetForegroundWindow(hDlg);
    SetFocus(hDlg);

    auto handleKey = [&](UINT vk) {
        if (IsModifierVk(vk)) return;

        UINT mods = 0;
        if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
        if (GetKeyState(VK_MENU)    & 0x8000) mods |= MOD_ALT;
        if (GetKeyState(VK_SHIFT)   & 0x8000) mods |= MOD_SHIFT;
        if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) mods |= MOD_WIN;

        if (mods == 0 && vk == VK_ESCAPE) {
            st.accepted = false;
            st.done = true;
            return;
        }
        if (mods == 0 && vk == VK_RETURN && st.hasCaptured) {
            st.accepted = true;
            st.done = true;
            return;
        }

        HotkeySpec cand{ mods, vk };
        if (IsAllowedHotkey(cand)) {
            st.captured = cand;
            st.hasCaptured = true;
            st.hintError = false;
            st.hintText = L"已捕获：" + FormatHotkeyLabel(cand) + L"（点击“确定”或按 Enter 保存）";
            EnableWindow(st.hOkBtn, TRUE);
        } else {
            st.hintError = true;
            st.hintText = L"不支持该组合：字母/数字请配合 Ctrl、Alt 或 Win，单键仅支持 F1-F12 / PrintScreen";
        }
        InvalidateRect(hDlg, nullptr, FALSE);
    };

    MSG msg{};
    bool quitting = false;
    while (!st.done) {
        int result = GetMessageW(&msg, nullptr, 0, 0);
        if (result <= 0) {
            if (result == 0) PostQuitMessage(static_cast<int>(msg.wParam));
            quitting = true;
            break;
        }
        bool isDlgMsg = (msg.hwnd == hDlg || IsChild(hDlg, msg.hwnd));
        if (isDlgMsg) {
            if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
                handleKey(static_cast<UINT>(msg.wParam));
                continue;
            }
            if (msg.message == WM_KEYUP && msg.wParam == VK_SNAPSHOT) {
                // PrintScreen 在 Windows 下常仅触发 WM_KEYUP
                handleKey(VK_SNAPSHOT);
                continue;
            }
            if (msg.message == WM_SYSCHAR || msg.message == WM_CHAR) {
                continue; // 避免按 Alt+字母 或空格触发系统提示音/按钮点击
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (IsWindow(hDlg)) DestroyWindow(hDlg);
    g_hotkeyDlgWnd = nullptr;
    if (st.hFontTitle) DeleteObject(st.hFontTitle);
    if (st.hFontKey)   DeleteObject(st.hFontKey);
    if (st.hFontHint)  DeleteObject(st.hFontHint);
    if (st.hFontBtn)   DeleteObject(st.hFontBtn);

    if (quitting || !IsWindow(g_hostWnd)) return;
    if (st.accepted && st.hasCaptured) {
        if (!ApplyHotkey(st.captured, true, true) && wasRegistered) {
            // 新快捷键被占用，恢复录制前正在使用的快捷键
            g_hotkeyRegistered = (RegisterHotKey(g_hostWnd, HOTKEY_ID, prevActive.modifiers | MOD_NOREPEAT, prevActive.vk) != FALSE);
            g_activeHotkey = prevActive;
            UpdateTrayTooltip();
        }
    } else if (wasRegistered) {
        g_hotkeyRegistered = (RegisterHotKey(g_hostWnd, HOTKEY_ID, prevActive.modifiers | MOD_NOREPEAT, prevActive.vk) != FALSE);
        UpdateTrayTooltip();
    }
    snap::RequestIdleMemoryTrim();
}

void PinFromClipboard(HWND owner) {
    if (!snap::EnsureGdiplusStarted()) return;
    auto bmp = snap::CreateBitmapFromClipboard(owner);
    if (!bmp) {
        ShowTrayBalloon(kAppTitle, L"剪贴板中没有可贴图的图片或文字。");
        return;
    }
    POINT pt = {};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    int x = pt.x;
    int y = pt.y;
    if (GetMonitorInfoW(hMon, &mi)) {
        int bw = static_cast<int>(bmp->GetWidth());
        int bh = static_cast<int>(bmp->GetHeight());
        x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - bw) / 2;
        y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - bh) / 2;
    }
    if (!snap::PinWindow::Create(g_hInst, std::move(bmp), x, y))
        ShowTrayBalloon(kAppTitle, L"创建贴图失败，请重试。");
}

void ShowTrayMenu(HWND hwnd) {
    HMENU hMenu = CreatePopupMenu();
    HMENU hHotkeys = CreatePopupMenu();

    std::wstring activeLabel = FormatHotkeyLabel(g_activeHotkey);
    std::wstring capLabel = g_hotkeyRegistered
        ? (L"立即截图 (" + activeLabel + L")")
        : L"立即截图 (快捷键未注册)";
    AppendMenuW(hMenu, MF_STRING, IDM_CAPTURE_NOW, capLabel.c_str());
    SetMenuDefaultItem(hMenu, IDM_CAPTURE_NOW, FALSE);
    AppendMenuW(hMenu, MF_STRING, IDM_CAPTURE_DELAY_3S, L"延时 3 秒截图");
    AppendMenuW(hMenu, MF_STRING, IDM_CAPTURE_DELAY_5S, L"延时 5 秒截图");
    AppendMenuW(hMenu, MF_STRING, IDM_PIN_CLIPBOARD, L"剪贴板贴图（图片/文字）");

    int pinCount = snap::PinWindow::GetCount();
    if (pinCount > 0) {
        wchar_t pinBuf[64] = {};
        swprintf_s(pinBuf, L"关闭所有贴图 (%d)", pinCount);
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        int ptCount = snap::PinWindow::GetClickThroughCount();
        if (ptCount > 0) {
            wchar_t ptBuf[64] = {};
            swprintf_s(ptBuf, L"取消贴图鼠标穿透 (%d)", ptCount);
            AppendMenuW(hMenu, MF_STRING, IDM_CLEAR_PIN_PASSTHROUGH, ptBuf);
        }
        AppendMenuW(hMenu, MF_STRING, IDM_CLOSE_ALL_PINS, pinBuf);
    }

    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    int activePreset = FindPresetIndex(g_activeHotkey);
    for (int i = 0; i < static_cast<int>(_countof(kHotkeyPresets)); ++i) {
        UINT flags = MF_STRING | ((g_hotkeyRegistered && i == activePreset) ? MF_CHECKED : 0);
        AppendMenuW(hHotkeys, flags, kHotkeyPresets[i].menuId, kHotkeyPresets[i].label);
    }
    AppendMenuW(hHotkeys, MF_SEPARATOR, 0, nullptr);
    bool isCustomActive = g_hotkeyRegistered && (activePreset < 0);
    std::wstring customMenuText = isCustomActive
        ? (L"自定义快捷键 (" + activeLabel + L")...")
        : L"自定义快捷键...";
    AppendMenuW(hHotkeys, MF_STRING | (isCustomActive ? MF_CHECKED : 0), IDM_HK_CUSTOM, customMenuText.c_str());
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
    // 保存对话框会嵌套分派消息，期间不能关闭其所属的遮罩、长截图或贴图。
    if (snap::IsSaveDialogOpen()) {
        if (msg == WM_TIMER && wParam == TIMER_DELAY_CAPTURE) {
            KillTimer(hwnd, TIMER_DELAY_CAPTURE);
            return 0;
        }
        if (msg == WM_DO_CAPTURE || msg == WM_HOTKEY || msg == WM_CLOSE ||
            msg == WM_COMMAND || msg == WM_TRAYICON || msg == g_wakeupMsg) return 0;
    }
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
            KillTimer(hwnd, TIMER_IDLE_TRIM);
            if (g_scrollSession && g_scrollSession->IsActive()) g_scrollSession->Close();
            if (g_overlay && !g_overlay->Start()) ShowTrayBalloon(kAppTitle, L"无法创建截图，请稍后重试。");
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_DELAY_CAPTURE) {
                KillTimer(hwnd, TIMER_DELAY_CAPTURE);
                PostMessageW(hwnd, WM_DO_CAPTURE, 0, 0);
            } else if (wParam == TIMER_HOTKEY_RETRY) {
                if (g_hotkeyRegistered && g_activeHotkey == g_preferredHotkey) {
                    g_hotkeyRetryLeft = 0;
                    KillTimer(hwnd, TIMER_HOTKEY_RETRY);
                } else if (ApplyHotkey(g_preferredHotkey, false, false)) {
                    g_hotkeyRetryLeft = 0;
                    KillTimer(hwnd, TIMER_HOTKEY_RETRY);
                    std::wstring msg = L"原快捷键 " + FormatHotkeyLabel(g_preferredHotkey) + L" 已恢复可用。";
                    ShowTrayBalloon(kAppTitle, msg.c_str());
                } else if (--g_hotkeyRetryLeft <= 0) {
                    KillTimer(hwnd, TIMER_HOTKEY_RETRY);
                }
            } else if (wParam == TIMER_IDLE_TRIM) {
                KillTimer(hwnd, TIMER_IDLE_TRIM);
                if ((!g_overlay || !g_overlay->IsActive()) &&
                    (!g_scrollSession || !g_scrollSession->IsActive())) {
                    snap::TrimProcessMemory(snap::PinWindow::GetCount() == 0);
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
            } else if (cmd == IDM_PIN_CLIPBOARD) {
                PinFromClipboard(hwnd);
            } else if (cmd == IDM_CLOSE_ALL_PINS) {
                snap::PinWindow::CloseAll();
            } else if (cmd == IDM_CLEAR_PIN_PASSTHROUGH) {
                snap::PinWindow::ClearAllClickThrough();
            } else if (cmd == IDM_HK_CUSTOM) {
                ShowCustomHotkeyDialog(hwnd);
            } else if (cmd == IDM_AUTOSTART) {
                ToggleAutoStart();
            } else if (cmd == IDM_ABOUT) {
                std::wstring msg =
                    std::wstring(L"SnapTool 桌面截图工具 v") + snap::kAppVersion + L"\n\n"
                    L"作者：AnxiangLemon\n"
                    L"项目：" + snap::kRepoUrl + L"\n"
                    L"特性：纯原生 Win32/GDI+ 单文件，零外部依赖\n\n"
                    L"常用快捷键：\n"
                    L"  " + FormatHotkeyLabel(g_activeHotkey) + L" — 开始截图\n"
                    L"  Enter / Ctrl + C — 完成并复制\n"
                    L"  未选工具时，双击文字可编辑，双击选区空白处可复制\n"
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
                        ApplyHotkey(kHotkeyPresets[i].spec, true);
                        break;
                    }
                }
            }
            return 0;
        }

        case WM_DESTROY:
            snap::g_idleTrimCallback = nullptr;
            KillTimer(hwnd, TIMER_DELAY_CAPTURE);
            KillTimer(hwnd, TIMER_HOTKEY_RETRY);
            KillTimer(hwnd, TIMER_IDLE_TRIM);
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
// --selftest 只用合成图。仅 --selftest-desktop 额外截取真实桌面、写入剪贴板并创建贴图。
// ============================================================
int RunSelfTest(HINSTANCE hInst, bool desktop) {
    // HDR numeric conversion, clipped replacement and scroll backend policy.
    {
        const snap::hdr::Tables lut;
        const RECT area{-2,0,2,2}, clip{-1,0,1,2};
        uint32_t dst[]={1,2,3,4,5,6,7,8};
        uint32_t frame[]={0,0xff000000,0,0xff000000};
        if (snap::hdr::ApplyFrame(frame,area,{-3,0,-1,2},dst) ||
            snap::hdr::ApplyFrame(frame,area,{0,0,0,2},dst) ||
            snap::hdr::ApplyFrame(frame,area,clip,dst)) return 117;
        for (unsigned i=0;i<8;++i) if (dst[i]!=i+1) return 118;
        uint32_t previous=0;
        for (uint16_t i=0;i<0x7c00;++i) {
            const uint16_t gray[]={i,i,i,0};
            const auto value=lut.pixel(gray,1.f);
            if (value<previous || (value&0xffffffu)!=(value&255u)*0x10101u) return 119;
            previous=value;
        }
        const uint16_t white[]={0x3c00,0x3c00,0x3c00,0};
        const uint16_t scaledWhite[]={0x4000,0x4000,0x4000,0};
        const uint16_t gray[]={0x3800,0x3800,0x3800,0};
        const uint16_t invalid[]={0x7c00,0xfc00,0x7e00,0};
        if (previous!=0xffffffffu || lut.pixel(white,1.f)!=0xffffffffu ||
            lut.pixel(scaledWhite,.5f)!=0xffffffffu ||
            lut.pixel(gray,1.f)!=0xffbcbcbcu ||
            lut.pixel(invalid,1.f)!=0xffff0000u ||
            snap::hdr::DecodeHalf(1)!=1.f/16777216.f) return 120;
        const uint16_t red[]={0x3c00,0,0,0x3c00};
        frame[2]=lut.pixel(red,1.f);
        if (frame[2]!=0xffff0000u || !snap::hdr::ApplyFrame(frame,area,clip,dst)) return 121;
        const uint32_t expected[]={1,0,0xff000000,4,5,frame[2],0xff000000,8};
        for (unsigned i=0;i<8;++i) if (dst[i]!=expected[i]) return 122;
        const uint32_t black[]={0xff000000,0xff000000,0xff000000,0xff000000};
        if (!snap::hdr::ApplyFrame(black,area,clip,dst,false) ||
            dst[1]!=black[0] || dst[2]!=black[1] || dst[5]!=black[2] || dst[6]!=black[3]) return 123;

        using snap::hdr::FrameResult;
        using Policy=snap::hdr::ScrollPolicy;
        Policy policy;
        if (snap::hdr::OnNoDesktopUpdate(false)!=FrameResult::Waiting ||
            snap::hdr::OnNoDesktopUpdate(true)!=FrameResult::Ready) return 126;
        if (policy.Accept(FrameResult::Waiting,true)!=FrameResult::Waiting ||
            policy.Accept(FrameResult::Ready,true)!=FrameResult::Ready ||
            policy.mode!=Policy::Mode::Hdr ||
            policy.Accept(FrameResult::Waiting,true)!=FrameResult::Waiting ||
            policy.Accept(FrameResult::Ready,true)!=FrameResult::Ready ||
            policy.Accept(FrameResult::Failed,true)!=FrameResult::Failed ||
            policy.mode!=Policy::Mode::Failed) return 124;
        Policy fallback;
        // Session may return a fully GDI-backed first frame when no HDR
        // monitor was usable. Once established it cannot switch backends.
        if (fallback.Accept(FrameResult::Ready,false)!=FrameResult::Ready ||
            fallback.mode!=Policy::Mode::Gdi ||
            fallback.Accept(FrameResult::Ready,true)!=FrameResult::Failed ||
            fallback.mode!=Policy::Mode::Failed) return 125;
        Policy interruptedGdi;
        if (interruptedGdi.Accept(FrameResult::Ready,false)!=FrameResult::Ready ||
            interruptedGdi.Accept(FrameResult::Failed,false)!=FrameResult::Failed) return 128;
        if (snap::hdr::BlackClip(expected,area,clip)) return 129;
        if (!snap::hdr::BlackClip(dst,area,clip)) return 130;
        using snap::hdr::BatchDecision;
        if (snap::hdr::DecideBatch(false,true,false,false,false)!=BatchDecision::WaitReadback ||
            snap::hdr::DecideBatch(false,false,true,false,false)!=BatchDecision::RetryBase ||
            snap::hdr::DecideBatch(false,true,true,true,false)!=BatchDecision::FinishPartial ||
            snap::hdr::DecideBatch(true,true,false,true,false)!=BatchDecision::WaitReadback ||
            snap::hdr::DecideBatch(true,true,false,true,true)!=BatchDecision::Fail ||
            snap::hdr::DecideBatch(true,false,false,true,false)!=BatchDecision::Publish ||
            // Monitor A has prior valid data and an outstanding copy;
            // monitor B has no first image. Wait briefly for A, then
            // preserve A when it completes and fall back only for B.
            snap::hdr::DecideBatch(false,true,true,true,false,true)!=BatchDecision::WaitReadback ||
            snap::hdr::DecideBatch(false,false,true,true,false,false)!=BatchDecision::FinishPartial ||
            snap::hdr::DecideBatch(false,true,true,true,false,false)!=BatchDecision::FinishPartial) return 131;
        using snap::FinishDisposition;
        using snap::StitchResult;
        if (snap::FinishAfterCapture(StitchResult::CaptureWaiting,true)!=FinishDisposition::Wait ||
            snap::FinishAfterCapture(StitchResult::CaptureWaiting,false)!=FinishDisposition::Wait ||
            snap::FinishAfterCapture(StitchResult::FirstFrame,false)!=FinishDisposition::Finish ||
            snap::FinishAfterCapture(StitchResult::CaptureUnavailable,false)!=FinishDisposition::Finish ||
            snap::FinishAfterCapture(StitchResult::CaptureUnavailable,true)!=FinishDisposition::NoFrame) return 132;
        Policy changed;
        if (changed.Accept(FrameResult::Ready,true)!=FrameResult::Ready ||
            changed.Accept(FrameResult::Ready,false)!=FrameResult::Failed) return 127;
    }
    if (!snap::EnsureGdiplusStarted()) return 9;
    snap::ScreenCaptureData screen;
    // 默认使用合成画布。仅在明确指定桌面测试时截屏、改写剪贴板及创建贴图。
    std::vector<uint32_t> canvas;
    if (desktop) {
        if (!snap::CaptureVirtualScreen(screen, nullptr)) return 10;
    } else {
        screen.vw = 400;
        screen.vh = 300;
        canvas.resize(screen.vw * screen.vh, 0xff808080u);
        screen.pixels = canvas.data();
    }
    if (screen.vw <= 0 || screen.vh <= 0 || !screen.HasPixels()) return 11;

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
    aMos.type = snap::ToolType::Mosaic; aMos.mosaicMode = snap::MosaicMode::Brush;
    aMos.strokeWidth = 12; aMos.points = { { 240, 160 }, { 340, 200 } };
    anns.push_back(aMos);

    snap::Annotation aMosRect;
    aMosRect.type = snap::ToolType::Mosaic; aMosRect.mosaicMode = snap::MosaicMode::Rect;
    aMosRect.mosaicStyle = snap::MosaicStyle::Pixelate;
    aMosRect.strokeWidth = 14; aMosRect.start = { 20, 135 }; aMosRect.end = { 130, 185 };
    anns.push_back(aMosRect);

    snap::Annotation aBlurRect;
    aBlurRect.type = snap::ToolType::Mosaic; aBlurRect.mosaicMode = snap::MosaicMode::Rect;
    aBlurRect.mosaicStyle = snap::MosaicStyle::Blur;
    aBlurRect.strokeWidth = 14; aBlurRect.start = { 150, 135 }; aBlurRect.end = { 230, 185 };
    anns.push_back(aBlurRect);

    snap::Annotation aBlurBrush;
    aBlurBrush.type = snap::ToolType::Mosaic; aBlurBrush.mosaicMode = snap::MosaicMode::Brush;
    aBlurBrush.mosaicStyle = snap::MosaicStyle::Blur;
    aBlurBrush.strokeWidth = 8; aBlurBrush.points = { { 250, 100 }, { 330, 130 } };
    anns.push_back(aBlurBrush);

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

    // 测试剪贴板双格式写入（CF_DIB + CF_HDROP 文件粘贴）
    if (desktop) {
        // 和正常截图一样使用有效的剪贴板所有者。只清理本次实际生成的 PNG。
        struct ClipboardTest {
            HWND owner;
            std::wstring png;
            ~ClipboardTest() {
                if (!png.empty()) DeleteFileW(png.c_str());
                if (owner) DestroyWindow(owner);
            }
        } test{CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInst, nullptr), {}};
        if (!test.owner) return 142;
        if (!snap::CopyGdipBitmapToClipboard(test.owner, bmp.get(), &test.png)) return 16;
        if (!IsClipboardFormatAvailable(CF_DIB)) return 17;
        if (!IsClipboardFormatAvailable(CF_HDROP)) return 18;

        wchar_t dropPath[MAX_PATH] = {};
        if (snap::OpenClipboardWithRetry(test.owner)) {
            if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
                DragQueryFileW(static_cast<HDROP>(hDrop), 0, dropPath, MAX_PATH);
            }
            CloseClipboard();
        }
        if (test.png.empty() || test.png != dropPath || GetFileAttributesW(test.png.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return 19;
        }

        // 测试从剪贴板读取图片与文字生成贴图
        auto fromDib = snap::CreateBitmapFromClipboard(test.owner);
        if (!fromDib || fromDib->GetWidth() != bmp->GetWidth() || fromDib->GetHeight() != bmp->GetHeight()) {
            return 133;
        }

        if (!snap::CopyTextToClipboard(test.owner, L"SnapTool 剪贴板文字贴图自测\n第二行测试")) return 134;
        auto fromText = snap::CreateBitmapFromClipboard(test.owner);
        if (!fromText || fromText->GetWidth() < 120 || fromText->GetHeight() < 48) return 135;

        // 测试贴图创建与立即销毁
        auto* pin = snap::PinWindow::Create(hInst, std::move(bmp), 100, 100);
        if (!pin || snap::PinWindow::GetCount() != 1) return 14;
        snap::PinWindow::CloseAll();
        if (snap::PinWindow::GetCount() != 0) return 15;
    }

    // 使用合成图像测试系统离线 OCR，未安装识别语言时跳过。
    if (snap::IsNativeOcrAvailable()) {
        auto ocrBmp = snap::RenderTextCardBitmap(L"SnapTool OCR 2026");
        std::wstring ocrText;
        if (!ocrBmp || !snap::RecognizeBitmapText(ocrBmp.get(), ocrText)) return 136;
        if (ocrText.find(L"2026") == std::wstring::npos && ocrText.find(L"OCR") == std::wstring::npos)
            return 137;
    }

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

    // 回归测试 5：快捷键配置持久化读写（含预设与自定义组合）、校验与临时回退保护
    {
        if (IsAllowedHotkey({ 0, 'A' })) return 138;              // 禁止单独字母
        if (IsAllowedHotkey({ MOD_SHIFT, 'A' })) return 139;      // 禁止单独 Shift+字母
        if (!IsAllowedHotkey({ MOD_CONTROL, '1' })) return 140;   // 允许 Ctrl + 1
        if (FormatHotkeyLabel({ MOD_CONTROL, '1' }) != L"Ctrl + 1") return 141;

        wchar_t tmpDir[MAX_PATH] = {};
        if (GetTempPathW(MAX_PATH, tmpDir) > 0) {
            std::wstring prevPath = g_configPath;
            HotkeySpec prevPref = g_preferredHotkey;
            HotkeySpec prevActive = g_activeHotkey;

            wchar_t tmpIni[MAX_PATH] = {};
            swprintf_s(tmpIni, L"%sSnapTool_selftest_%lu.ini", tmpDir, GetCurrentProcessId());
            g_configPath = tmpIni;
            DeleteFileW(tmpIni);

            // 5a: 预设 F1 读写 + 临时回退不覆盖
            g_preferredHotkey = kHotkeyPresets[2].spec; // F1
            g_activeHotkey = kHotkeyPresets[0].spec;    // 模拟临时回退到 Ctrl+Alt+A
            SaveConfig();

            g_preferredHotkey = kHotkeyPresets[0].spec;
            g_activeHotkey = kHotkeyPresets[0].spec;
            LoadConfig();
            bool okPreset = (g_preferredHotkey == kHotkeyPresets[2].spec && g_activeHotkey == kHotkeyPresets[2].spec);

            // 5b: 自定义 Ctrl + 1 读写
            HotkeySpec customHk{ MOD_CONTROL, '1' };
            g_preferredHotkey = customHk;
            g_activeHotkey = kHotkeyPresets[0].spec;
            SaveConfig();

            g_preferredHotkey = kHotkeyPresets[0].spec;
            g_activeHotkey = kHotkeyPresets[0].spec;
            LoadConfig();
            bool okCustom = (g_preferredHotkey == customHk && g_activeHotkey == customHk);

            DeleteFileW(tmpIni);
            g_configPath = prevPath;
            g_preferredHotkey = prevPref;
            g_activeHotkey = prevActive;
            if (!okPreset) return 64;
            if (!okCustom) return 65;
        }
    }

    // 回归测试 6：截图缓冲与长图拼接器重置释放容量，以及进程内存整理
    {
        screen.Reset();
        if (screen.hBitmap != nullptr || screen.HasPixels() || screen.windowRects.capacity() != 0) {
            return 66;
        }

        snap::ScrollStitcher resetStitcher;
        std::vector<uint32_t> frame(64 * 64, 0xFF112233u);
        if (resetStitcher.AppendFrame(frame.data(), 64, 64) != snap::StitchResult::FirstFrame) {
            return 67;
        }
        if (resetStitcher.CapacityBytes() == 0) return 67;
        resetStitcher.Reset(0, 0);
        if (resetStitcher.CapacityBytes() != 0) return 67;

        snap::TrimProcessMemory(true);
    }

    // 回归测试 7：中途动态出现吸顶栏 + 失配静止去重 + 上滑无缝恢复
    {
        const int W = 320, H = 240, kDynTop = 32;
        const int kDocH = 900;
        std::vector<uint32_t> doc(static_cast<size_t>(W) * kDocH);
        for (int y = 0; y < kDocH; ++y) {
            for (int x = 0; x < W; ++x) {
                uint32_t r = static_cast<uint32_t>((y * 9 + x * 5 + (y / 11) * 37) & 0xFF);
                uint32_t g = static_cast<uint32_t>((y * 13 + x * 3 + (x / 19) * 31) & 0xFF);
                uint32_t b = static_cast<uint32_t>((y * 5 + x * 7 + ((x ^ y) & 0x3F)) & 0xFF);
                doc[static_cast<size_t>(y) * W + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
        auto makeDynFrame = [&](int scrollOffset, bool withSticky) {
            std::vector<uint32_t> f(static_cast<size_t>(W) * H);
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    if (withSticky && y < kDynTop) {
                        uint32_t v = static_cast<uint32_t>((x * 7 + y * 11) & 0xFF);
                        f[static_cast<size_t>(y) * W + x] = 0xFF182848u | (v << 8) | (255u - v);
                    } else {
                        int dy = scrollOffset + y;
                        f[static_cast<size_t>(y) * W + x] = doc[static_cast<size_t>(dy) * W + x];
                    }
                }
            }
            return f;
        };

        snap::ScrollStitcher dynStitcher;
        int dy = 0;
        auto d0 = makeDynFrame(0, false);
        auto d1 = makeDynFrame(80, false);
        // 滚动中途突然出现 32px 吸顶栏，若 m_stickyTop 被单向锁死为 0 就会失败
        auto d2 = makeDynFrame(160, true);
        auto d3 = makeDynFrame(240, true);
        auto dFar = makeDynFrame(620, true);
        auto dRecover = makeDynFrame(120, true);
        auto dNext = makeDynFrame(310, true);

        if (dynStitcher.AppendFrame(d0.data(), W, H) != snap::StitchResult::FirstFrame) return 68;
        if (dynStitcher.AppendFrame(d1.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 80) return 69;
        if (dynStitcher.AppendFrame(d2.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 80) return 70;
        if (dynStitcher.AppendFrame(d3.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 80) return 71;
        if (dynStitcher.Height() != H + 240) return 72;

        // 连续输入同一失配帧：应保持失配且 FailStreak 递增
        if (dynStitcher.AppendFrame(dFar.data(), W, H, &dy) != snap::StitchResult::MatchFailed) return 73;
        if (dynStitcher.FailStreak() != 1) return 74;
        if (dynStitcher.AppendFrame(dFar.data(), W, H, &dy) != snap::StitchResult::MatchFailed) return 75;

        // 上滑回退到已拼区域后可立即重定位并继续向下接续拼接
        if (dynStitcher.AppendFrame(dRecover.data(), W, H, &dy) != snap::StitchResult::ScrolledUp) return 76;
        if (dynStitcher.FailStreak() != 0) return 77;
        if (dynStitcher.AppendFrame(dNext.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 70) return 78;
        if (dynStitcher.Height() != H + 310) return 79;
        dynStitcher.Reset(0, 0);
        if (dynStitcher.CapacityBytes() != 0) return 80;
    }

    // 回归测试 8：长画布（>3000px）在 FindFrameInCanvas 自适应步长路径下的跨多屏回滚重定位
    {
        const int W = 320, H = 240;
        const int kLongDocH = 3800;
        std::vector<uint32_t> longDoc(static_cast<size_t>(W) * kLongDocH);
        for (int y = 0; y < kLongDocH; ++y) {
            for (int x = 0; x < W; ++x) {
                uint32_t r = static_cast<uint32_t>((y * 11 + x * 3 + (y / 23) * 53) & 0xFF);
                uint32_t g = static_cast<uint32_t>((y * 7 + x * 13 + ((y >> 5) * 41)) & 0xFF);
                uint32_t b = static_cast<uint32_t>((y * 19 + x * 5 + ((x ^ (y >> 2)) & 0x7F)) & 0xFF);
                longDoc[static_cast<size_t>(y) * W + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
        auto makeLongFrame = [&](int offset) {
            std::vector<uint32_t> f(static_cast<size_t>(W) * H);
            memcpy(f.data(), longDoc.data() + static_cast<size_t>(offset) * W,
                   static_cast<size_t>(W) * H * sizeof(uint32_t));
            return f;
        };

        snap::ScrollStitcher longStitcher;
        auto l0 = makeLongFrame(0);
        if (longStitcher.AppendFrame(l0.data(), W, H) != snap::StitchResult::FirstFrame) return 81;
        int dy = 0;
        for (int off = 100; off <= 3000; off += 100) {
            auto lf = makeLongFrame(off);
            if (longStitcher.AppendFrame(lf.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 100) {
                return 82;
            }
        }
        if (longStitcher.Height() != H + 3000) return 83;

        // 模拟大幅回滚到 600px 位置（距底部超过 2400px，走 FindFrameInCanvas 自适应步长路径）
        auto lBack = makeLongFrame(600);
        if (longStitcher.AppendFrame(lBack.data(), W, H, &dy) != snap::StitchResult::ScrolledUp) return 84;
        // 滑回底部接续拼接
        auto lTail = makeLongFrame(3080);
        if (longStitcher.AppendFrame(lTail.data(), W, H, &dy) != snap::StitchResult::Stitched || dy != 80) return 85;
        if (longStitcher.Height() != H + 3080) return 86;
    }

    // 回归测试 9：标注二次编辑（命中检测、控制手柄、整体平移）
    {
        // 矩形：命中边框、不命中内部空白、命中角点手柄、平移生效
        snap::Annotation rectAnn;
        rectAnn.type = snap::ToolType::Rect;
        rectAnn.strokeWidth = 4;
        rectAnn.start = { 100, 100 };
        rectAnn.end = { 260, 220 };
        if (!snap::HitTestAnnotationBody(rectAnn, { 100, 150 }, 1.0f)) return 87;
        if (snap::HitTestAnnotationBody(rectAnn, { 180, 160 }, 1.0f)) return 88;
        if (snap::HitTestAnnotationHandle(rectAnn, { 100, 100 }, 1.0f) != snap::AnnHandle::TL) return 89;
        if (snap::HitTestAnnotationHandle(rectAnn, { 260, 220 }, 1.0f) != snap::AnnHandle::BR) return 90;
        snap::TranslateAnnotation(rectAnn, 25, -15);
        if (rectAnn.start.x != 125 || rectAnn.start.y != 85 || rectAnn.end.x != 285 || rectAnn.end.y != 205) return 91;

        // 椭圆：命中轮廓、不命中圆心空白
        snap::Annotation ellAnn;
        ellAnn.type = snap::ToolType::Ellipse;
        ellAnn.strokeWidth = 4;
        ellAnn.start = { 100, 100 };
        ellAnn.end = { 300, 200 };
        if (!snap::HitTestAnnotationBody(ellAnn, { 200, 100 }, 1.0f)) return 92;
        if (snap::HitTestAnnotationBody(ellAnn, { 200, 150 }, 1.0f)) return 93;

        // 箭头：命中箭身、命中起终点手柄、不命中远处
        snap::Annotation arrowAnn;
        arrowAnn.type = snap::ToolType::Arrow;
        arrowAnn.strokeWidth = 4;
        arrowAnn.start = { 50, 50 };
        arrowAnn.end = { 250, 50 };
        if (!snap::HitTestAnnotationBody(arrowAnn, { 150, 52 }, 1.0f)) return 94;
        if (snap::HitTestAnnotationBody(arrowAnn, { 150, 90 }, 1.0f)) return 95;
        if (snap::HitTestAnnotationHandle(arrowAnn, { 50, 50 }, 1.0f) != snap::AnnHandle::Start) return 96;
        if (snap::HitTestAnnotationHandle(arrowAnn, { 250, 50 }, 1.0f) != snap::AnnHandle::End) return 97;

        // 序号标记：命中圆内、不命中圆外、平移生效
        snap::Annotation stepAnn;
        stepAnn.type = snap::ToolType::Step;
        stepAnn.strokeWidth = 4;
        stepAnn.stepNumber = 1;
        stepAnn.start = { 120, 140 };
        if (!snap::HitTestAnnotationBody(stepAnn, { 125, 145 }, 1.0f)) return 98;
        if (snap::HitTestAnnotationBody(stepAnn, { 170, 140 }, 1.0f)) return 99;
        snap::TranslateAnnotation(stepAnn, 30, 10);
        if (stepAnn.start.x != 150 || stepAnn.start.y != 150) return 100;

        // 画笔折线：命中线段、不命中远处、平移同步更新所有点
        snap::Annotation penAnn;
        penAnn.type = snap::ToolType::Pen;
        penAnn.strokeWidth = 4;
        penAnn.points = { { 10, 10 }, { 110, 10 }, { 110, 110 } };
        if (!snap::HitTestAnnotationBody(penAnn, { 60, 12 }, 1.0f)) return 101;
        if (snap::HitTestAnnotationBody(penAnn, { 40, 80 }, 1.0f)) return 102;
        snap::TranslateAnnotation(penAnn, 5, 7);
        if (penAnn.points[0].x != 15 || penAnn.points[2].y != 117) return 103;

        // 文字标注：命中文本框、不命中外部
        snap::Annotation txtAnn;
        txtAnn.type = snap::ToolType::Text;
        txtAnn.fontSize = 20;
        txtAnn.start = { 200, 200 };
        txtAnn.text = L"测试标注文字";
        if (!snap::HitTestAnnotationBody(txtAnn, { 220, 210 }, 1.0f)) return 104;
        if (snap::HitTestAnnotationBody(txtAnn, { 100, 100 }, 1.0f)) return 105;

        // 矩形马赛克：命中内部区域、不命中外部、命中角点手柄、平移生效
        snap::Annotation mosRectAnn;
        mosRectAnn.type = snap::ToolType::Mosaic;
        mosRectAnn.mosaicMode = snap::MosaicMode::Rect;
        mosRectAnn.strokeWidth = 14;
        mosRectAnn.start = { 80, 90 };
        mosRectAnn.end = { 220, 170 };
        if (!snap::HitTestAnnotationBody(mosRectAnn, { 150, 130 }, 1.0f)) return 106;
        if (snap::HitTestAnnotationBody(mosRectAnn, { 30, 30 }, 1.0f)) return 107;
        if (snap::HitTestAnnotationHandle(mosRectAnn, { 80, 90 }, 1.0f) != snap::AnnHandle::TL) return 108;
        if (snap::HitTestAnnotationHandle(mosRectAnn, { 220, 170 }, 1.0f) != snap::AnnHandle::BR) return 109;
        snap::TranslateAnnotation(mosRectAnn, 15, -10);
        if (mosRectAnn.start.x != 95 || mosRectAnn.start.y != 80 || mosRectAnn.end.x != 235 || mosRectAnn.end.y != 160) return 110;
    }

    // 回归测试 10：高斯模糊渲染（矩形模糊与涂抹模糊的平滑过渡及边界隔离）
    {
        const int W = 120, H = 80;
        std::vector<uint32_t> img(static_cast<size_t>(W) * H, 0xFF000000u);
        for (int y = 0; y < H; ++y) {
            for (int x = W / 2; x < W; ++x) {
                img[static_cast<size_t>(y) * W + x] = 0xFFFFFFFFu;
            }
        }
        snap::ScreenCaptureData fakeScreen;
        fakeScreen.vw = W;
        fakeScreen.vh = H;
        fakeScreen.pixels = img.data();

        snap::Annotation blurRect;
        blurRect.type = snap::ToolType::Mosaic;
        blurRect.mosaicMode = snap::MosaicMode::Rect;
        blurRect.mosaicStyle = snap::MosaicStyle::Blur;
        blurRect.strokeWidth = 14;
        blurRect.start = { 20, 15 };
        blurRect.end = { 100, 65 };

        RECT fullSel = { 0, 0, W, H };
        auto resBmp = snap::RenderFinalBitmap(fakeScreen, fullSel, { blurRect });
        fakeScreen.pixels = nullptr; // 解除指向局部 vector 的借用指针
        if (!resBmp) return 111;

        Gdiplus::Color edgeCol, outLeftCol, outRightCol;
        if (resBmp->GetPixel(W / 2, 40, &edgeCol) != Gdiplus::Ok) return 112;
        if (resBmp->GetPixel(5, 40, &outLeftCol) != Gdiplus::Ok) return 113;
        if (resBmp->GetPixel(W - 5, 40, &outRightCol) != Gdiplus::Ok) return 114;

        // 黑白交界处经高斯模糊应过渡到中间灰阶，且模糊框外部像素完全不受影响
        if (edgeCol.GetR() < 60 || edgeCol.GetR() > 200) return 115;
        if (outLeftCol.GetR() != 0 || outRightCol.GetR() != 255) return 116;
    }

    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int) {
    g_hInst = hInst;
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

    // 按 Windows 参数规则处理引号和末尾空格。只接受单独的自测开关。
    int argc = 0;
    auto argv = lpCmdLine && *lpCmdLine ? CommandLineToArgvW(GetCommandLineW(), &argc) : nullptr;
    const bool desktopTest = argv && argc == 2 && !wcscmp(argv[1], L"--selftest-desktop");
    const bool selfTest = argv && argc == 2 && !wcscmp(argv[1], L"--selftest");
    if (argv) LocalFree(argv);
    if (desktopTest || selfTest) {
        int rc = RunSelfTest(hInst, desktopTest);
        snap::ShutdownGdiplus();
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
        return 0;
    }

    g_configPath = snap::GetAppConfigPath();
    LoadConfig();
    snap::CleanupClipboardTempFiles();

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
        return 2;
    }

    g_scrollSession = std::make_unique<snap::ScrollCaptureSession>(hInst);
    g_overlay = std::make_unique<snap::CaptureOverlay>(hInst, g_scrollSession.get());
    snap::g_notifyCallback = [](const wchar_t* msg) {
        if (msg && g_hostWnd) ShowTrayBalloon(kAppTitle, msg);
    };
    snap::g_idleTrimCallback = []() {
        if (g_hostWnd && IsWindow(g_hostWnd)) {
            SetTimer(g_hostWnd, TIMER_IDLE_TRIM, 1500, nullptr);
        }
    };
    AddTrayIcon();

    bool hkOk = ApplyHotkey(g_preferredHotkey, false, false);
    bool usedFallback = false;
    if (!hkOk) {
        // 启动时首选快捷键被占用：仅临时回退，不覆盖用户保存的配置，并短暂重试以应对开机竞态
        for (int i = 0; i < static_cast<int>(_countof(kHotkeyPresets)); ++i) {
            if (kHotkeyPresets[i].spec != g_preferredHotkey && ApplyHotkey(kHotkeyPresets[i].spec, false, false)) {
                hkOk = true;
                usedFallback = true;
                break;
            }
        }
        g_hotkeyRetryLeft = 8;
        SetTimer(g_hostWnd, TIMER_HOTKEY_RETRY, 2000, nullptr);
    }

    if (hkOk && !usedFallback) {
        std::wstring tip = L"已就绪，按 " + FormatHotkeyLabel(g_activeHotkey) + L" 开始截图。";
        ShowTrayBalloon(kAppTitle, tip.c_str());
    } else if (hkOk && usedFallback) {
        std::wstring tip = L"原快捷键 " + FormatHotkeyLabel(g_preferredHotkey) +
            L" 暂被占用，已临时使用 " + FormatHotkeyLabel(g_activeHotkey) + L"（原配置已保留）。";
        ShowTrayBalloon(kAppTitle, tip.c_str());
    } else {
        ShowTrayBalloon(kAppTitle, L"默认快捷键均被占用，请点击托盘图标打开菜单切换快捷键。");
    }

    if (lpCmdLine && wcsstr(lpCmdLine, L"--capture")) {
        PostMessageW(g_hostWnd, WM_DO_CAPTURE, 0, 0);
    } else {
        SetTimer(g_hostWnd, TIMER_IDLE_TRIM, 2000, nullptr);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    snap::g_idleTrimCallback = nullptr;
    g_overlay.reset();
    g_scrollSession.reset();
    if (hMutex) CloseHandle(hMutex);
    snap::ShutdownGdiplus();
    return 0;
}
