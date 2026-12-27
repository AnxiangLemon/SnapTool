// MinGW-w64 x64，纯内存验证，不打开系统剪贴板。
// g++ -std=c++17 -Os tests/clipboard_test.cpp -o clipboard_test.exe
#include "../src/common.h"
#include <cassert>

int main() {
    const std::wstring cut = L"标题" + std::wstring(1999, L' ') + L"正文";
    assert(snap::ClipboardCardText(cut.data(), cut.size()) == cut.substr(0, 2000) + L"\n...");
    assert(snap::ClipboardCardText(cut.data(), 2001) == L"标题");
    assert(snap::ClipboardCardText(L"ABC\0DEF", 7) == L"ABC");
    const std::wstring emoji = std::wstring(1999, L'a') + L"\U0001F34B";
    assert(snap::ClipboardCardText(emoji.data(), emoji.size()) == emoji.substr(0, 1999) + L"\n...");

    struct {
        BITMAPINFO info;
        BYTE data[1200];
    } dib{};
    auto& h = dib.info.bmiHeader;
    h.biSize = sizeof(BITMAPINFOHEADER);
    h.biWidth = 3;
    h.biHeight = 2;
    h.biPlanes = 1;
    auto check = [&](WORD bits, size_t offset, size_t rowBytes) {
        h.biBitCount = bits;
        const size_t bytes = offset + 2 * rowBytes;
        assert(snap::ClipboardDibPixels(&dib.info, bytes) == reinterpret_cast<BYTE*>(&dib) + offset);
        assert(!snap::ClipboardDibPixels(&dib.info, bytes - 1));
    };

    check(24, 40, 12);  // 3 个 RGB 像素后补齐到 4 字节边界
    h.biHeight = -2;
    check(32, 40, 12);  // 自顶向下
    check(1, 48, 4);
    check(4, 104, 4);
    check(8, 1064, 4);
    h.biClrUsed = 3;
    check(8, 52, 4);
    h.biClrUsed = 0;
    h.biCompression = BI_BITFIELDS;
    check(16, 52, 8);   // 40 字节头之后另有 3 个掩码
    h.biSize = sizeof(BITMAPV4HEADER);
    check(32, 108, 12); // 掩码已包含在头部
    h.biSize = sizeof(BITMAPV5HEADER);
    check(32, 124, 12);
    assert(!snap::ClipboardDibPixels(&dib.info, sizeof(BITMAPINFOHEADER) - 1));
    assert(!snap::ClipboardDibPixels(&dib.info, sizeof(BITMAPV5HEADER) - 1));
}
