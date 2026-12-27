// MinGW-w64 x64，纯内存测试，不操作桌面和剪贴板。
// g++ -std=c++17 -Os tests/scroll_test.cpp "-Wl,--wrap=GdipBitmapLockBits" -lgdiplus -lgdi32 -o scroll_test.exe
#include "../src/pin_window.h"
#include <cassert>

static DWORD failAllocation;
static void* AllocateForTest(void* base, SIZE_T bytes, DWORD type, DWORD protect) {
    return type == failAllocation ? nullptr : VirtualAlloc(base, bytes, type, protect);
}
#define VirtualAlloc AllocateForTest
#include "../src/scroll_capture.h"
#undef VirtualAlloc

using namespace Gdiplus;
static bool failLock;
extern "C" GpStatus WINGDIPAPI __real_GdipBitmapLockBits(GpBitmap*, const GpRect*, UINT, PixelFormat, BitmapData*);
extern "C" GpStatus WINGDIPAPI __wrap_GdipBitmapLockBits(GpBitmap* bitmap, const GpRect* rect,
                                                        UINT mode, PixelFormat format, BitmapData* data) {
    return failLock ? OutOfMemory : __real_GdipBitmapLockBits(bitmap, rect, mode, format, data);
}

static void TestLayout() {
    RECT small{900, 400, 1000, 480}, work{0, 0, 1920, 1040}, overlap{};
    auto layout = snap::LayoutScrollWindows(small, work, 1);
    assert(!IsRectEmpty(&layout.preview) && !IntersectRect(&overlap, &layout.preview, &layout.bar));
    for (RECT area : {work, RECT{0, 0, 3120, 1984}, RECT{3120, 0, 5280, 3768},
                      RECT{-1080, -760, 0, 1120}, RECT{0, -800, 640, 0}}) {
        for (float dpi : {1.f, 1.5f, 2.f}) {
            for (RECT sel : {area, RECT{area.left, area.top, area.left + 80, area.top + 120},
                             RECT{area.right - 90, area.bottom - 200, area.right, area.bottom},
                             RECT{area.left - 200, area.top - 100, area.left + 400, area.bottom + 100}}) {
                auto p = snap::LayoutScrollWindows(sel, area, dpi);
                auto fits = [&](RECT r) {
                    return !IsRectEmpty(&r) && r.left >= area.left + 8 && r.top >= area.top + 8 &&
                           r.right <= area.right - 8 && r.bottom <= area.bottom - 8;
                };
                assert(fits(p.bar) && snap::RectWidth(p.bar) >= int(480 * p.scale));
                if (!IsRectEmpty(&p.preview)) {
                    assert(fits(p.preview) && !IntersectRect(&overlap, &p.bar, &p.preview));
                    assert(!IntersectRect(&overlap, &sel, &p.preview));
                }
            }
        }
    }
}

static void TestCanvas() {
    using snap::StitchResult;
    // 非页对齐高度。追加提交失败时必须可以完整导出上一帧，再次追加不改变已有像素。
    constexpr int w = 257, h = 137, dy = 43;
    std::vector<uint32_t> doc(w * (h + 8 * dy));
    uint32_t v = 1;
    for (auto& c : doc) {
        v = v * 1664525u + 1013904223u;
        c = 0xff000000u | (v >> 8);
    }
    snap::ScrollStitcher scroll;
    for (DWORD type : {MEM_RESERVE, MEM_COMMIT}) {
        failAllocation = type;
        assert(scroll.AppendFrame(doc.data(), w, h) == StitchResult::OutOfMemory);
        assert(scroll.Empty() && scroll.CapacityBytes() == 0 && !scroll.BuildBitmap());
    }
    failAllocation = 0;
    assert(scroll.AppendFrame(doc.data(), w, h) == StitchResult::FirstFrame);
    auto* base = scroll.Pixels();
    MEMORY_BASIC_INFORMATION mem{};
    assert(VirtualQuery(base, &mem, sizeof(mem)) && mem.State == MEM_COMMIT);
    assert(mem.RegionSize < size_t(w) * snap::ScrollStitcher::kMaxHeight * sizeof(uint32_t));
    failAllocation = MEM_COMMIT;
    assert(scroll.AppendFrame(doc.data() + w * dy, w, h) == StitchResult::OutOfMemory);
    assert(scroll.Height() == h && std::equal(base, base + w * h, doc.begin()));
    failLock = true;
    assert(!scroll.BuildBitmap());
    failLock = false;
    assert(scroll.BuildBitmap());
    failAllocation = 0;
    for (int i = 1; i <= 8; ++i) {
        assert(scroll.AppendFrame(doc.data() + w * dy * i, w, h) == StitchResult::Stitched);
        assert(scroll.Pixels() == base && scroll.Height() == h + i * dy);
        assert(std::equal(base, base + w * scroll.Height(), doc.begin()));
    }
    scroll.Reset(0, 0);
    assert(scroll.Empty() && !scroll.Pixels() && !scroll.CapacityBytes());

    // 既有 25,000 行上限保留，预留地址空间不会提前降低上限。
    constexpr int limit = snap::ScrollStitcher::kMaxHeight;
    std::vector<uint32_t> tall(32 * limit, 0xff102030u);
    assert(scroll.AppendFrame(tall.data(), 32, limit) == StitchResult::FirstFrame);
    assert(scroll.AppendFrame(tall.data(), 32, limit) == StitchResult::MaxHeightReached);
    assert(scroll.Height() == limit && scroll.Pixels()[tall.size() - 1] == tall.back());
}

int main() {
    bool waitForRelease = true; // Esc 取消另存为后仍按住，轮询和自动滚动共用状态。
    assert(!snap::ShouldCancelScroll(true, waitForRelease));
    assert(!snap::ShouldCancelScroll(true, waitForRelease));
    assert(!snap::ShouldCancelScroll(false, waitForRelease));
    assert(snap::ShouldCancelScroll(true, waitForRelease));
    TestLayout();
    assert(snap::EnsureGdiplusStarted());
    TestCanvas();
    snap::ShutdownGdiplus();
}
