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
    assert(!layout.skipTop && !IntersectRect(&overlap, &small, &layout.bar));
    // 上下无空间，两侧能放窄条，仍应优先避开选区。
    RECT tall{320, 0, 1600, 1040};
    auto side = snap::LayoutScrollWindows(tall, work, 1);
    assert(side.vertical && !IsRectEmpty(&side.bar) && !side.skipTop);
    assert(!IntersectRect(&overlap, &tall, &side.bar));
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
                assert(fits(p.bar));
                if (!p.vertical) assert(snap::RectWidth(p.bar) >= int(480 * p.scale));
                if (EqualRect(&sel, &area)) {
                    assert(p.skipTop >= p.bar.bottom - sel.top && p.skipTop < snap::RectHeight(sel) / 3);
                } else {
                    assert(!p.skipTop && !IntersectRect(&overlap, &sel, &p.bar));
                }
                if (!IsRectEmpty(&p.preview)) {
                    assert(fits(p.preview) && !IntersectRect(&overlap, &p.bar, &p.preview));
                    assert(!IntersectRect(&overlap, &sel, &p.preview));
                }
            }
        }
    }
}

static std::vector<uint32_t> MakeDocument(int w, int h) {
    std::vector<uint32_t> doc(w * h);
    uint32_t v = 1;
    for (auto& c : doc) {
        v = v * 1664525u + 1013904223u;
        c = 0xff000000u | (v >> 8);
    }
    return doc;
}

static void TestMenuOverlap() {
    using snap::StitchResult;
    constexpr int w = 257, h = 288, skip = 49, step = 72;
    const auto doc = MakeDocument(w, h + 6 * step);
    for (bool sticky : {false, true}) {
        snap::ScrollStitcher plain, covered;
        std::vector<uint32_t> frame(w * h);
        uint32_t menuColor = 0xff202020u;
        auto append = [&](int offset, StitchResult expected) {
            std::copy_n(doc.data() + w * offset, w * h, frame.data());
            if (sticky) {
                // 页眉高于控制条，菜单下方仍有一段吸顶内容需要识别。
                std::copy_n(doc.begin(), w * 72, frame.begin());
                std::copy_n(doc.end() - w * 20, w * 20, frame.end() - w * 20);
            }
            int dy = 0, coveredDy = 0;
            assert(plain.AppendFrame(frame.data(), w, h, &dy) == expected);
            if (!covered.Empty()) {
                menuColor ^= 0x00ffffffu;
                std::fill_n(frame.begin(), w * skip, menuColor);
            }
            assert(covered.AppendFrame(frame.data(), w, h, &coveredDy, skip) == expected);
            assert(coveredDy == dy && covered.Height() == plain.Height());
            assert(std::equal(plain.Pixels(), plain.Pixels() + w * plain.Height(), covered.Pixels()));
        };
        for (int invalid : {-1, h}) {
            assert(covered.AppendFrame(doc.data(), w, h, nullptr, invalid) == StitchResult::MatchFailed);
            assert(covered.Empty());
        }
        append(0, StitchResult::FirstFrame);
        auto single = covered.BuildBitmap();
        assert(single && single->GetWidth() == w && single->GetHeight() == h);
        assert(covered.AppendFrame(frame.data(), w, h, nullptr, skip + 1) == StitchResult::MatchFailed);
        append(0, StitchResult::NoChange);
        append(0, StitchResult::NoChange);
        for (int i = 1; i <= 5; ++i) append(i * step, StitchResult::Stitched);
        append(step, StitchResult::ScrolledUp);  // 跨屏回滚，从长画布重新定位
        append(6 * step, StitchResult::Stitched);
        assert(covered.Height() == h + 6 * step);
        assert(std::equal(doc.begin(), doc.end(), covered.Pixels()));
    }
}

static void TestFastMenuScroll() {
    using snap::StitchResult;
    // 快速翻页后剩 150 行重叠，遮住菜单后仍有 100 行真实纹理。
    constexpr int w = 257, h = 1080, step = 930;
    const auto doc = MakeDocument(w, h + step);
    for (int skip : {0, 50}) {
        snap::ScrollStitcher scroll;
        std::vector<uint32_t> frame(w * h);
        auto append = [&](int offset) {
            std::copy_n(doc.data() + w * offset, w * h, frame.data());
            if (!scroll.Empty()) std::fill_n(frame.begin(), w * skip, 0xff2080e0u);
            return scroll.AppendFrame(frame.data(), w, h, nullptr, skip);
        };
        assert(append(0) == StitchResult::FirstFrame);
        assert(append(step) == StitchResult::Stitched);
        assert(append(0) == StitchResult::ScrolledUp);
        assert(scroll.Height() == h + step && std::equal(doc.begin(), doc.end(), scroll.Pixels()));
        // 首屏直接上滚，不能依赖已有长画布来重定位。
        scroll.Reset(0, 0);
        assert(append(step) == StitchResult::FirstFrame);
        assert(append(0) == StitchResult::ScrolledUp);
        assert(scroll.Height() == h);
    }

    // 两个无关页面，只有接缝附近的留白或重复纹理碰巧相同。
    auto reject = [&](int skip, int common, int period) {
        auto pages = MakeDocument(w, 2 * h);
        auto* second = pages.data() + w * h;
        for (int y = 0; y < common; ++y) {
            auto* row = second - w * (common - y);
            if (period) std::copy_n(pages.data() + w * (y % period), w, row);
            else std::fill_n(row, w, 0xffffffffu);
            std::copy_n(row, w, second + w * (skip + y));
        }
        snap::ScrollStitcher scroll;
        assert(scroll.AppendFrame(pages.data(), w, h, nullptr, skip) == StitchResult::FirstFrame);
        assert(scroll.AppendFrame(second, w, h, nullptr, skip) == StitchResult::MatchFailed);
        assert(scroll.Height() == h && std::equal(pages.data(), second, scroll.Pixels()));
    };
    reject(50, 100, 0);   // 连续空白
    reject(50, 100, 16);  // 84、100 行都能完全匹配
    reject(50, 100, 10);  // 重复纹理恰好与常规匹配的 120 行下界同相
    reject(92, 30, 10);   // 10、20 行也能完全匹配，但都小于补充搜索下界 28
}

static void TestCanvas() {
    using snap::StitchResult;
    // 非页对齐高度。追加提交失败时必须可以完整导出上一帧，再次追加不改变已有像素。
    constexpr int w = 257, h = 137, dy = 43;
    const auto doc = MakeDocument(w, h + 8 * dy);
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
    for (int skip : {0, 50}) {
        scroll.Reset(0, 0);
        assert(scroll.AppendFrame(tall.data(), 32, limit, nullptr, skip) == StitchResult::FirstFrame);
        assert(scroll.AppendFrame(tall.data(), 32, limit, nullptr, skip) == StitchResult::MaxHeightReached);
        assert(scroll.Height() == limit && scroll.Pixels()[tall.size() - 1] == tall.back());
    }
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
    TestMenuOverlap();
    TestFastMenuScroll();
    snap::ShutdownGdiplus();
}
