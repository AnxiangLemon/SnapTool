// MinGW-w64 x64，独立内存测试。仅在测试链接时模拟位图锁定失败。
// g++ -std=c++17 -Os tests/renderer_test.cpp "-Wl,--wrap=GdipBitmapLockBits" -lgdiplus -lgdi32 -o renderer_test.exe
#include "../src/renderer.h"
#include <cassert>

using namespace Gdiplus;

static int locks, failOn;
extern "C" GpStatus WINGDIPAPI __real_GdipBitmapLockBits(GpBitmap*, const GpRect*, UINT, PixelFormat, BitmapData*);
extern "C" GpStatus WINGDIPAPI __wrap_GdipBitmapLockBits(GpBitmap* bitmap, const GpRect* rect,
                                                        UINT mode, PixelFormat format, BitmapData* data) {
    if (++locks == failOn) return OutOfMemory;
    return __real_GdipBitmapLockBits(bitmap, rect, mode, format, data);
}

static void TestMasks(const snap::ScreenCaptureData& screen) {
    const RECT crop{4, 4, 120, 120};
    snap::Annotation a;
    a.type = snap::ToolType::Mosaic;
    a.strokeWidth = 8;
    a.start = {8, 8};
    a.end = {48, 48};
    a.points = {{16, 16}, {40, 40}, {16, 16}, {40, 40}};
    for (auto mode : {snap::MosaicMode::Rect, snap::MosaicMode::Brush}) {
        for (auto style : {snap::MosaicStyle::Pixelate, snap::MosaicStyle::Blur}) {
            a.mosaicMode = mode;
            a.mosaicStyle = style;
            failOn = locks = 0;
            auto out = snap::RenderFinalBitmap(screen, crop, {a});
            assert(out);
            Color c;
            assert(out->GetPixel(12, 12, &c) == Ok && c.GetR() > 0 && c.GetR() < 255);
            assert(out->GetPixel(96, 96, &c) == Ok && c.GetR() == 0);

            // 第一次锁底图。矩形和模糊笔刷还需锁第二张临时位图。
            int lockCount = (mode == snap::MosaicMode::Brush && style == snap::MosaicStyle::Pixelate) ? 1 : 2;
            for (int i = 1; i <= lockCount; ++i) {
                locks = 0;
                failOn = i;
                assert(!snap::RenderFinalBitmap(screen, crop, {a}) && locks == i);
            }
            failOn = 0;
            Bitmap canvas(128, 128, PixelFormat32bppARGB);
            Graphics busy(&canvas);
            HDC dc = busy.GetHDC();
            assert(dc && !snap::DrawAnnotation(busy, a, screen, 0, 0));
            busy.ReleaseHDC(dc);
        }
    }
    a.points = {{-100, -100}};
    assert(snap::RenderFinalBitmap(screen, crop, {a}));
    a.points.clear();
    assert(snap::RenderFinalBitmap(screen, crop, {a}));

    // 大区域降采样及奇数边界。
    a.mosaicMode = snap::MosaicMode::Rect;
    a.start = {0, 0};
    a.end = {551, 591};
    auto large = snap::RenderFinalBitmap(screen, {0, 0, 560, 600}, {a});
    Color c;
    assert(large && large->GetPixel(210, 211, &c) == Ok && c.GetR() > 0 && c.GetR() < 255);
    assert(large->GetPixel(558, 598, &c) == Ok && c.GetR() == 0);
}

static void TestMagnifier(const snap::ScreenCaptureData& screen) {
    const RECT work{20, 40, 540, 460};
    Bitmap target(560, 600, PixelFormat32bppARGB);
    for (LONG y : {work.top, work.bottom - 1}) {
        for (LONG x : {work.left, work.right - 1}) {
            {
                Graphics g(&target);
                g.Clear(Color(0, 0, 0, 0));
                snap::DrawMagnifier(g, screen, {x, y}, 1.0f, false, work);
            }
            // 翻转位置后，中央格仍是光标处的像素。
            Color center;
            int cx = x + (x == work.left ? 86 : -86);
            int cy = y + (y == work.top ? 86 : -144);
            assert(target.GetPixel(cx, cy, &center) == Ok && center.GetValue() == screen.GetPixelSafe(x, y));
            BitmapData data = {};
            Rect all(0, 0, 560, 600);
            assert(target.LockBits(&all, ImageLockModeRead, PixelFormat32bppARGB, &data) == Ok);
            int count = 0;
            for (int row = 0; row < all.Height; ++row) {
                auto* pixels = reinterpret_cast<const uint32_t*>(static_cast<BYTE*>(data.Scan0) + row * data.Stride);
                for (int col = 0; col < all.Width; ++col) {
                    if (pixels[col] >> 24) {
                        assert(snap::PointInRect({col, row}, work));
                        ++count;
                    }
                }
            }
            assert(count > 0);
            target.UnlockBits(&data);
        }
    }
}

int main() {
    ULONG_PTR token = 0;
    GdiplusStartupInput startup;
    assert(GdiplusStartup(&token, &startup, nullptr) == Ok);
    std::vector<uint32_t> pixels(560 * 600);
    for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = i % 2 ? 0xffffffffu : 0xff000000u;
    snap::ScreenCaptureData screen;
    screen.vw = 560;
    screen.vh = 600;
    screen.pixels = pixels.data();
    TestMasks(screen);
    TestMagnifier(screen);
    GdiplusShutdown(token);
}
