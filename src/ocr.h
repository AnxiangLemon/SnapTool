#pragma once

#include "common.h"

namespace snap {

// ============================================================
// Windows 10/11 原生离线 OCR（全动态加载 combase.dll，Win7/Server 静默降级不报错）
// ============================================================
namespace ocr_detail {

using HSTRING = void*;

struct HSTRING_HEADER {
    union {
        void* Reserved1;
        char Reserved2[24];
    } Reserved;
};

using FnRoInitialize               = HRESULT(WINAPI*)(int);
using FnRoUninitialize             = void(WINAPI*)();
using FnRoGetActivationFactory     = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
using FnWindowsCreateStringRef     = HRESULT(WINAPI*)(PCWSTR, UINT32, HSTRING_HEADER*, HSTRING*);
using FnWindowsGetStringRawBuffer  = PCWSTR(WINAPI*)(HSTRING, UINT32*);
using FnWindowsDeleteString        = HRESULT(WINAPI*)(HSTRING);

struct WinRtApi {
    HMODULE hCombase = nullptr;
    FnRoInitialize              RoInitialize = nullptr;
    FnRoUninitialize            RoUninitialize = nullptr;
    FnRoGetActivationFactory    RoGetActivationFactory = nullptr;
    FnWindowsCreateStringRef    WindowsCreateStringReference = nullptr;
    FnWindowsGetStringRawBuffer WindowsGetStringRawBuffer = nullptr;
    FnWindowsDeleteString       WindowsDeleteString = nullptr;
    bool loaded = false;

    static const WinRtApi& Get() {
        static WinRtApi api = []() {
            WinRtApi a;
            a.hCombase = LoadLibraryW(L"combase.dll");
            if (!a.hCombase) return a;
            a.RoInitialize                 = reinterpret_cast<FnRoInitialize>(reinterpret_cast<void*>(GetProcAddress(a.hCombase, "RoInitialize")));
            a.RoUninitialize               = reinterpret_cast<FnRoUninitialize>(reinterpret_cast<void*>(GetProcAddress(a.hCombase, "RoUninitialize")));
            a.RoGetActivationFactory       = reinterpret_cast<FnRoGetActivationFactory>(reinterpret_cast<void*>(GetProcAddress(a.hCombase, "RoGetActivationFactory")));
            a.WindowsCreateStringReference = reinterpret_cast<FnWindowsCreateStringRef>(reinterpret_cast<void*>(GetProcAddress(a.hCombase, "WindowsCreateStringReference")));
            a.WindowsGetStringRawBuffer    = reinterpret_cast<FnWindowsGetStringRawBuffer>(reinterpret_cast<void*>(GetProcAddress(a.hCombase, "WindowsGetStringRawBuffer")));
            a.WindowsDeleteString          = reinterpret_cast<FnWindowsDeleteString>(reinterpret_cast<void*>(GetProcAddress(a.hCombase, "WindowsDeleteString")));
            a.loaded = a.RoInitialize && a.RoUninitialize && a.RoGetActivationFactory &&
                       a.WindowsCreateStringReference && a.WindowsGetStringRawBuffer && a.WindowsDeleteString;
            return a;
        }();
        return api;
    }
};

template <typename T>
struct ComPtr {
    T* ptr = nullptr;
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    void Reset() {
        if (ptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }
    T** Put() { Reset(); return &ptr; }
    void** PutVoid() { Reset(); return reinterpret_cast<void**>(&ptr); }
    T* operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

struct IWinRtInspectable : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetIids(ULONG* iidCount, IID** iids) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRuntimeClassName(HSTRING* className) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTrustLevel(int* trustLevel) = 0;
};

struct IWinRtAsyncInfo : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32* id) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Status(int* status) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* errorCode) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

struct IWinRtBuffer : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Capacity(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Length(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Length(UINT32 value) = 0;
};

struct IWinRtBufferFactory : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE Create(UINT32 capacity, IWinRtBuffer** value) = 0;
};

struct IWinRtBufferByteAccess : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Buffer(BYTE** value) = 0;
};

struct IWinRtSoftwareBitmap : public IWinRtInspectable {};

struct IWinRtSoftwareBitmapStatics : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE Copy(IWinRtSoftwareBitmap* source, IWinRtSoftwareBitmap** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE Convert(IWinRtSoftwareBitmap* source, int format, IWinRtSoftwareBitmap** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConvertWithAlpha(IWinRtSoftwareBitmap* source, int format, int alpha, IWinRtSoftwareBitmap** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyFromBuffer(IWinRtBuffer* source, int format, INT32 width, INT32 height, IWinRtSoftwareBitmap** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyWithAlphaFromBuffer(IWinRtBuffer* source, int format, INT32 width, INT32 height, int alpha, IWinRtSoftwareBitmap** value) = 0;
};

struct IWinRtOcrLine : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Words(void** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
};

struct IWinRtOcrLineVectorView : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 index, IWinRtOcrLine** item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32* size) = 0;
};

struct IWinRtOcrResult : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Lines(IWinRtOcrLineVectorView** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_TextAngle(void** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
};

struct IWinRtAsyncOpOcrResult : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(void* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(void** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(IWinRtOcrResult** results) = 0;
};

struct IWinRtOcrEngine : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE RecognizeAsync(IWinRtSoftwareBitmap* bitmap, IWinRtAsyncOpOcrResult** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RecognizerLanguage(void** value) = 0;
};

struct IWinRtOcrEngineStatics : public IWinRtInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_MaxImageDimension(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AvailableRecognizerLanguages(void** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsLanguageSupported(void* language, unsigned char* result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromLanguage(void* language, IWinRtOcrEngine** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromUserProfileLanguages(IWinRtOcrEngine** result) = 0;
};

static constexpr IID kIidAsyncInfo             = { 0x00000036, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static constexpr IID kIidBufferFactory         = { 0x71AF914D, 0xC10F, 0x484B, { 0xBC, 0x50, 0x14, 0xBC, 0x62, 0x3B, 0x3A, 0x27 } };
static constexpr IID kIidBufferByteAccess      = { 0x905A0FEF, 0xBC53, 0x11DF, { 0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA } };
static constexpr IID kIidSoftwareBitmapStatics = { 0xDF0385DB, 0x672F, 0x4A9D, { 0x80, 0x6E, 0xC2, 0x44, 0x2F, 0x34, 0x3E, 0x86 } };
static constexpr IID kIidOcrEngineStatics      = { 0x5BFFA85A, 0x3384, 0x3540, { 0x99, 0x40, 0x69, 0x91, 0x20, 0xD4, 0x28, 0xA8 } };

inline HRESULT GetFactory(const wchar_t* className, REFIID iid, void** out) {
    const auto& api = WinRtApi::Get();
    if (!api.loaded) return E_NOTIMPL;
    HSTRING_HEADER hdr = {};
    HSTRING hstr = nullptr;
    HRESULT hr = api.WindowsCreateStringReference(className, static_cast<UINT32>(wcslen(className)), &hdr, &hstr);
    if (FAILED(hr)) return hr;
    return api.RoGetActivationFactory(hstr, iid, out);
}

inline bool IsCjkChar(wchar_t c) {
    return (c >= 0x4E00 && c <= 0x9FFF) ||
           (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x3000 && c <= 0x303F) ||
           (c >= 0xFF00 && c <= 0xFFEF);
}

// 清理 Windows OCR 在中文字符间插入的多余空格，保留英文/数字间的正常空格
inline std::wstring CleanOcrLine(const std::wstring& line) {
    std::wstring out;
    out.reserve(line.size());
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == L' ' && i > 0 && i + 1 < line.size()) {
            if (IsCjkChar(line[i - 1]) && IsCjkChar(line[i + 1])) {
                continue;
            }
        }
        out.push_back(line[i]);
    }
    return out;
}

struct OcrTaskData {
    std::vector<uint8_t> bgra;
    UINT width = 0;
    UINT height = 0;
    std::wstring text;
    bool ok = false;
};

struct RoInitGuard {
    const WinRtApi& api;
    bool shouldUninit = false;
    bool ok = false;

    explicit RoInitGuard(const WinRtApi& a) : api(a) {
        if (!api.loaded) return;
        HRESULT hr = api.RoInitialize(1 /* RO_INIT_MULTITHREADED */);
        shouldUninit = SUCCEEDED(hr);
        ok = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
    }
    ~RoInitGuard() {
        if (shouldUninit) api.RoUninitialize();
    }
    RoInitGuard(const RoInitGuard&) = delete;
    RoInitGuard& operator=(const RoInitGuard&) = delete;
};

inline DWORD WINAPI OcrWorkerThread(LPVOID param) {
    auto* data = static_cast<OcrTaskData*>(param);
    const auto& api = WinRtApi::Get();
    RoInitGuard roGuard(api);
    if (!roGuard.ok) return 1;

    ComPtr<IWinRtOcrEngineStatics> ocrStatics;
    if (FAILED(GetFactory(L"Windows.Media.Ocr.OcrEngine", kIidOcrEngineStatics, ocrStatics.PutVoid()))) {
        return 2;
    }

    ComPtr<IWinRtOcrEngine> engine;
    if (FAILED(ocrStatics->TryCreateFromUserProfileLanguages(engine.Put())) || !engine) {
        return 3;
    }

    ComPtr<IWinRtBufferFactory> bufFactory;
    if (FAILED(GetFactory(L"Windows.Storage.Streams.Buffer", kIidBufferFactory, bufFactory.PutVoid()))) {
        return 4;
    }

    UINT32 byteLen = static_cast<UINT32>(data->bgra.size());
    ComPtr<IWinRtBuffer> buf;
    if (FAILED(bufFactory->Create(byteLen, buf.Put())) || !buf) {
        return 5;
    }
    buf->put_Length(byteLen);

    ComPtr<IWinRtBufferByteAccess> byteAccess;
    if (FAILED(buf->QueryInterface(kIidBufferByteAccess, byteAccess.PutVoid())) || !byteAccess) {
        return 6;
    }
    BYTE* dstPtr = nullptr;
    if (FAILED(byteAccess->Buffer(&dstPtr)) || !dstPtr) {
        return 7;
    }
    memcpy(dstPtr, data->bgra.data(), byteLen);

    ComPtr<IWinRtSoftwareBitmapStatics> bmpStatics;
    if (FAILED(GetFactory(L"Windows.Graphics.Imaging.SoftwareBitmap", kIidSoftwareBitmapStatics, bmpStatics.PutVoid()))) {
        return 8;
    }

    ComPtr<IWinRtSoftwareBitmap> softBmp;
    // BitmapPixelFormat::Bgra8 = 87, BitmapAlphaMode::Premultiplied = 0
    if (FAILED(bmpStatics->CreateCopyWithAlphaFromBuffer(buf.ptr, 87, static_cast<INT32>(data->width),
                                                         static_cast<INT32>(data->height), 0, softBmp.Put())) || !softBmp) {
        return 9;
    }

    ComPtr<IWinRtAsyncOpOcrResult> asyncOp;
    if (FAILED(engine->RecognizeAsync(softBmp.ptr, asyncOp.Put())) || !asyncOp) {
        return 10;
    }

    ComPtr<IWinRtAsyncInfo> asyncInfo;
    if (FAILED(asyncOp->QueryInterface(kIidAsyncInfo, asyncInfo.PutVoid())) || !asyncInfo) {
        return 11;
    }

    int status = 0;
    for (int i = 0; i < 800; ++i) { // 最长等待 8 秒
        if (FAILED(asyncInfo->get_Status(&status))) break;
        if (status != 0 /* Started */) break;
        Sleep(10);
    }
    if (status != 1 /* Completed */) {
        asyncInfo->Cancel();
        return 12;
    }

    ComPtr<IWinRtOcrResult> ocrRes;
    if (FAILED(asyncOp->GetResults(ocrRes.Put())) || !ocrRes) {
        return 13;
    }

    ComPtr<IWinRtOcrLineVectorView> lines;
    if (SUCCEEDED(ocrRes->get_Lines(lines.Put())) && lines) {
        UINT32 count = 0;
        if (SUCCEEDED(lines->get_Size(&count)) && count > 0) {
            for (UINT32 i = 0; i < count; ++i) {
                ComPtr<IWinRtOcrLine> line;
                if (SUCCEEDED(lines->GetAt(i, line.Put())) && line) {
                    HSTRING hLine = nullptr;
                    if (SUCCEEDED(line->get_Text(&hLine)) && hLine) {
                        UINT32 len = 0;
                        PCWSTR raw = api.WindowsGetStringRawBuffer(hLine, &len);
                        if (raw && len > 0) {
                            if (!data->text.empty()) data->text += L"\r\n";
                            data->text += CleanOcrLine(std::wstring(raw, len));
                        }
                        api.WindowsDeleteString(hLine);
                    }
                }
            }
        }
    }

    data->ok = true;
    return 0;
}

inline DWORD WINAPI ProbeOcrThread(LPVOID param) {
    auto* available = static_cast<bool*>(param);
    *available = false;
    const auto& api = WinRtApi::Get();
    RoInitGuard roGuard(api);
    if (!roGuard.ok) return 0;

    ComPtr<IWinRtOcrEngineStatics> ocrStatics;
    if (SUCCEEDED(GetFactory(L"Windows.Media.Ocr.OcrEngine", kIidOcrEngineStatics, ocrStatics.PutVoid())) && ocrStatics) {
        ComPtr<IWinRtOcrEngine> engine;
        if (SUCCEEDED(ocrStatics->TryCreateFromUserProfileLanguages(engine.Put())) && engine) {
            *available = true;
        }
    }
    return 0;
}

} // namespace ocr_detail

// 运行时探测当前系统是否支持原生 OCR（结果缓存，Win7/Server 返回 false 且零报错）
inline bool IsNativeOcrAvailable() {
    static bool s_probed = false;
    static bool s_available = false;
    if (!s_probed) {
        s_probed = true;
        if (ocr_detail::WinRtApi::Get().loaded) {
            bool avail = false;
            HANDLE hThread = CreateThread(nullptr, 0, ocr_detail::ProbeOcrThread, &avail, 0, nullptr);
            if (hThread) {
                WaitForSingleObject(hThread, 3000);
                CloseHandle(hThread);
                s_available = avail;
            }
        }
    }
    return s_available;
}

// 识别 GDI+ 位图中的文字（若图片过小会自动适度放大提升识别率）
inline bool RecognizeBitmapText(Gdiplus::Bitmap* bmp, std::wstring& outText) {
    outText.clear();
    if (!bmp || !IsNativeOcrAvailable()) return false;

    UINT origW = bmp->GetWidth();
    UINT origH = bmp->GetHeight();
    if (origW == 0 || origH == 0) return false;

    // 过小截图（如单行小字）放大 2x 显著提升 Windows OCR 识别准确率
    UINT w = origW;
    UINT h = origH;
    std::unique_ptr<Gdiplus::Bitmap> scaled;
    Gdiplus::Bitmap* srcBmp = bmp;
    if (origW < 120 || origH < 48) {
        w = (std::min)(origW * 2, 4096u);
        h = (std::min)(origH * 2, 4096u);
        scaled = std::make_unique<Gdiplus::Bitmap>(static_cast<INT>(w), static_cast<INT>(h), PixelFormat32bppARGB);
        if (scaled && scaled->GetLastStatus() == Gdiplus::Ok) {
            Gdiplus::Graphics g(scaled.get());
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.DrawImage(bmp, 0, 0, static_cast<INT>(w), static_cast<INT>(h));
            srcBmp = scaled.get();
        } else {
            w = origW;
            h = origH;
        }
    }

    Gdiplus::Rect rc(0, 0, static_cast<INT>(w), static_cast<INT>(h));
    Gdiplus::BitmapData bd = {};
    if (srcBmp->LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Gdiplus::Ok) {
        return false;
    }

    ocr_detail::OcrTaskData task;
    task.width = w;
    task.height = h;
    task.bgra.resize(static_cast<size_t>(w) * h * 4);
    const auto* srcBase = static_cast<const uint8_t*>(bd.Scan0);
    for (UINT y = 0; y < h; ++y) {
        memcpy(task.bgra.data() + static_cast<size_t>(y) * w * 4,
               srcBase + static_cast<size_t>(y) * bd.Stride,
               static_cast<size_t>(w) * 4);
    }
    srcBmp->UnlockBits(&bd);

    HANDLE hThread = CreateThread(nullptr, 0, ocr_detail::OcrWorkerThread, &task, 0, nullptr);
    if (!hThread) return false;
    DWORD waitRes = WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);
    if (waitRes != WAIT_OBJECT_0 || !task.ok) return false;

    outText = std::move(task.text);
    return true;
}

} // namespace snap
