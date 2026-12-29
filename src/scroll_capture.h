#pragma once

#include "common.h"
#include "renderer.h"
#include "pin_window.h"

namespace snap {

// ============================================================
// 纯 C++ 零依赖垂直长图拼接引擎
// 支持：自动识别并剔除吸顶/吸底固定栏 + 行特征粗定位 + RGB 截断误差精匹配
// ============================================================
enum class StitchResult {
    FirstFrame,
    Stitched,
    NoChange,
    ScrolledUp,
    MatchFailed,
    MaxHeightReached,
    OutOfMemory,
    CaptureWaiting,
    CaptureUnavailable
};

enum class FinishDisposition { Wait, NoFrame, Finish };
inline FinishDisposition FinishAfterCapture(StitchResult result,bool empty) {
    if (result==StitchResult::CaptureWaiting) return FinishDisposition::Wait;
    return empty ? FinishDisposition::NoFrame : FinishDisposition::Finish;
}

// Esc 取消另存为后，等本次按键释放再允许它结束长截图。
inline bool ShouldCancelScroll(bool escapeDown, bool& waitForRelease) {
    if (!escapeDown) waitForRelease = false;
    return escapeDown && !waitForRelease;
}

class ScrollStitcher {
public:
    static constexpr int kMaxHeight = 25000;

    void Reset(int width, int height) {
        m_width = width;
        m_frameH = height;
        m_skipTop = 0;
        m_height = 0;
        m_frameCount = 0;
        m_stickyTop = 0;
        m_stickyBottom = 0;
        m_stickyInitialized = false;
        m_liveY = 0;
        m_failStreak = 0;
        m_pixels.reset();
        m_prevFrame.reset();
        m_liveFrame.reset();
        m_lastFailedFrame.reset();
    }

    int Width() const { return m_width; }
    int Height() const { return m_height; }
    int FrameCount() const { return m_frameCount; }
    int FailStreak() const { return m_failStreak; }
    bool Empty() const { return !m_pixels || m_height <= 0; }
    size_t CapacityBytes() const {
        if (Empty()) return 0;
        return static_cast<size_t>(m_width) * (m_height + (m_lastFailedFrame ? 3 : 2) * (m_frameH - m_skipTop)) * sizeof(uint32_t);
    }
    const uint32_t* Pixels() const { return m_pixels.get(); }

    // 首帧必须完整、无遮挡。画布保留整张首帧，匹配缓冲区只保存控制条下方的有效区域。
    StitchResult AppendFrame(const uint32_t* framePixels, int w, int h, int* outDy = nullptr, int skipTop = 0) {
        if (outDy) *outDy = 0;
        if (!framePixels || w <= 0 || h <= 0 || skipTop < 0 || skipTop >= h) return StitchResult::MatchFailed;

        if (m_frameCount == 0) {
            Reset(w, h);
            if (h > kMaxHeight) return StitchResult::MaxHeightReached;
            if (static_cast<size_t>(w) > SIZE_MAX / sizeof(uint32_t) / kMaxHeight)
                return StitchResult::OutOfMemory;
            // 只预留长图地址空间，随拼接按行提交，避免向量倍增时同时持有两份画布。
            m_pixels.reset(static_cast<uint32_t*>(VirtualAlloc(nullptr,
                static_cast<size_t>(w) * kMaxHeight * sizeof(uint32_t), MEM_RESERVE, PAGE_READWRITE)));
            if (!m_pixels || !CommitRows(h)) {
                Reset(w, h);
                return StitchResult::OutOfMemory;
            }
            const size_t cnt = static_cast<size_t>(w) * (h - skipTop);
            m_prevFrame.reset(new(std::nothrow) uint32_t[cnt]);
            m_liveFrame.reset(new(std::nothrow) uint32_t[cnt]);
            if (!m_prevFrame || !m_liveFrame) {
                Reset(w, h);
                return StitchResult::OutOfMemory;
            }
            std::copy_n(framePixels, static_cast<size_t>(w) * h, m_pixels.get());
            m_skipTop = skipTop;
            framePixels += static_cast<size_t>(w) * skipTop;
            std::copy_n(framePixels, cnt, m_prevFrame.get());
            std::copy_n(framePixels, cnt, m_liveFrame.get());
            m_liveY = 0;
            m_height = h;
            m_frameCount = 1;
            return StitchResult::FirstFrame;
        }

        if (w != m_width || h != m_frameH || skipTop != m_skipTop) return StitchResult::MatchFailed;
        if (m_height >= kMaxHeight) return StitchResult::MaxHeightReached;

        // 以下帧内坐标均从有效区域起算，画布高度和滚动位移仍按完整选区计算。
        framePixels += static_cast<size_t>(w) * skipTop;
        h -= skipTop;

        // 水平有效匹配区间（避开左右边缘与右侧滚动条）
        int x0 = (std::min)(12, w / 12);
        int x1 = (std::max)(x0 + 1, w - (std::min)(36, w / 8));
        if (x1 - x0 < 16) {
            x0 = 0;
            x1 = w;
        }

        const size_t cnt = static_cast<size_t>(w) * h;
        const int maxY = m_height - m_frameH;

        auto clearFailState = [&]() {
            m_failStreak = 0;
            m_lastFailedFrame.reset();
        };

        // 1. 快速检查当前画面是否与最近跟踪帧（或高水位底帧）基本无变化
        if (ComputeFrameDiff(m_liveFrame.get(), framePixels, w, h, x0, x1) < 1.2) {
            clearFailState();
            return StitchResult::NoChange;
        }
        if (m_liveY != maxY && ComputeFrameDiff(m_prevFrame.get(), framePixels, w, h, x0, x1) < 1.2) {
            m_liveY = maxY;
            std::copy_n(framePixels, cnt, m_liveFrame.get());
            clearFailState();
            return StitchResult::NoChange;
        }
        // 若正处于失配状态且画面几乎静止未动，避免反复全图搜索阻塞 UI 线程
        if (m_failStreak > 0 && m_lastFailedFrame &&
            ComputeFrameDiff(m_lastFailedFrame.get(), framePixels, w, h, x0, x1) < 1.2) {
            return StitchResult::MatchFailed;
        }

        // 2. 优先与高水位底帧（m_prevFrame）做双向垂直匹配（支持动态出现的吸顶/吸底栏回退）
        int useTop = 0;
        int useBot = 0;
        MatchOutcome mBot = MatchFramesWithSticky(m_prevFrame.get(), framePixels, w, h, x0, x1, &useTop, &useBot);

        if (mBot.status == MatchStatus::SamePos) {
            m_liveY = maxY;
            std::copy_n(framePixels, cnt, m_liveFrame.get());
            clearFailState();
            return StitchResult::NoChange;
        }

        if (mBot.status == MatchStatus::Shifted && mBot.dy > 0) {
            int bestDy = mBot.dy;
            int yTop = useTop;
            int yBot = h - useBot;
            int scrollH = yBot - yTop;

            // 在重叠区中部寻找像素差异最小的接缝行，避免将上一帧底部的淡出阴影/分隔线带入长图中间
            int maxAdd = kMaxHeight - m_height;
            if (maxAdd <= 0) {
                clearFailState();
                return StitchResult::MaxHeightReached;
            }

            int overlap = scrollH - bestDy;
            int bestR = overlap / 2;
            if (overlap >= 4) {
                int rMin = overlap / 4;
                int rMax = (overlap * 3) / 4;
                double minRowErr = 1e9;
                int midR = overlap / 2;
                for (int r = rMin; r <= rMax; ++r) {
                    double e = ComputeRowDiff(
                        m_prevFrame.get() + static_cast<size_t>(yTop + r + bestDy) * m_width,
                        framePixels + static_cast<size_t>(yTop + r) * m_width,
                        x0, x1);
                    if (e + 0.15 < minRowErr ||
                        (std::fabs(e - minRowErr) <= 0.15 && std::abs(r - midR) < std::abs(bestR - midR))) {
                        minRowErr = e;
                        bestR = r;
                    }
                }
            }

            int currSeamY = yTop + bestR;
            int prevSeamY = yTop + bestR + bestDy;
            int canvasSeamY = (m_height - h) + prevSeamY;
            if (canvasSeamY < 0) canvasSeamY = 0;
            if (canvasSeamY > m_height) canvasSeamY = m_height;

            int addRows = (std::min)(bestDy, maxAdd);
            int newHeight = m_height + addRows;
            if (!CommitRows(addRows)) return StitchResult::OutOfMemory;
            m_stickyTop = useTop;
            m_stickyBottom = useBot;
            m_stickyInitialized = true;

            // 从接缝行开始，用当前帧更清晰的内容覆盖旧帧底部区域并一直拷贝到帧底
            int copyRows = (std::min)(h - currSeamY, newHeight - canvasSeamY);
            for (int r = 0; r < copyRows; ++r) {
                const uint32_t* srcRow = framePixels + static_cast<size_t>(currSeamY + r) * m_width;
                uint32_t* dstRow = m_pixels.get() + static_cast<size_t>(canvasSeamY + r) * m_width;
                memcpy(dstRow, srcRow, static_cast<size_t>(m_width) * sizeof(uint32_t));
            }

            m_height = newHeight;
            std::copy_n(framePixels, cnt, m_prevFrame.get());
            std::copy_n(framePixels, cnt, m_liveFrame.get());
            m_liveY = m_height - m_frameH;
            ++m_frameCount;
            clearFailState();
            if (outDy) *outDy = addRows;

            return (m_height >= kMaxHeight) ? StitchResult::MaxHeightReached : StitchResult::Stitched;
        }

        if (mBot.status == MatchStatus::Shifted && mBot.dy < 0) {
            // 用户向上回滚：仅更新实时跟踪位置，不拼接且不破坏高水位底帧与固定栏状态
            m_liveY = maxY + mBot.dy;
            std::copy_n(framePixels, cnt, m_liveFrame.get());
            clearFailState();
            return StitchResult::ScrolledUp;
        }

        // 3. 若已处于回滚区间，尝试与最近实时跟踪帧（m_liveFrame）匹配连续上下滚动
        if (m_liveY != maxY) {
            int lTop = 0;
            int lBot = 0;
            MatchOutcome mLive = MatchFramesWithSticky(m_liveFrame.get(), framePixels, w, h, x0, x1, &lTop, &lBot);
            if (mLive.status == MatchStatus::SamePos) {
                std::copy_n(framePixels, cnt, m_liveFrame.get());
                clearFailState();
                return StitchResult::NoChange;
            }
            if (mLive.status == MatchStatus::Shifted) {
                int estY = m_liveY + mLive.dy;
                if (estY <= maxY) {
                    m_liveY = estY;
                    std::copy_n(framePixels, cnt, m_liveFrame.get());
                    clearFailState();
                    return StitchResult::ScrolledUp;
                }
            }
        }

        // 4. 大幅向上跳跃（超过一屏）时，在已拼接长画布中重定位当前视口
        if (maxY > 0) {
            int foundOffset = 0;
            if (FindFrameInCanvas(framePixels, x0, x1, &foundOffset)) {
                m_liveY = foundOffset;
                std::copy_n(framePixels, cnt, m_liveFrame.get());
                clearFailState();
                return StitchResult::ScrolledUp;
            }
        }

        ++m_failStreak;
        // 仅用于静止重试去重，分配失败不影响拼接结果。
        if (!m_lastFailedFrame) m_lastFailedFrame.reset(new(std::nothrow) uint32_t[cnt]);
        if (m_lastFailedFrame) std::copy_n(framePixels, cnt, m_lastFailedFrame.get());
        return StitchResult::MatchFailed;
    }

    std::unique_ptr<Gdiplus::Bitmap> BuildBitmap() const {
        if (Empty()) return nullptr;
        auto bmp = std::make_unique<Gdiplus::Bitmap>(m_width, m_height, PixelFormat32bppARGB);
        if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;

        Gdiplus::Rect rc(0, 0, m_width, m_height);
        Gdiplus::BitmapData bd = {};
        if (bmp->LockBits(&rc, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &bd) != Gdiplus::Ok)
            return nullptr;
        auto* dstBase = static_cast<uint8_t*>(bd.Scan0);
        for (int y = 0; y < m_height; ++y) {
            auto* dstRow = reinterpret_cast<uint32_t*>(dstBase + static_cast<ptrdiff_t>(y) * bd.Stride);
            const uint32_t* srcRow = Pixels() + static_cast<size_t>(y) * m_width;
            for (int x = 0; x < m_width; ++x) dstRow[x] = srcRow[x] | 0xFF000000u;
        }
        if (bmp->UnlockBits(&bd) != Gdiplus::Ok) return nullptr;
        return bmp;
    }

private:
    struct FreeCanvas {
        void operator()(uint32_t* ptr) const { VirtualFree(ptr, 0, MEM_RELEASE); }
    };

    bool CommitRows(int rows) {
        return VirtualAlloc(m_pixels.get() + static_cast<size_t>(m_height) * m_width,
                            static_cast<size_t>(rows) * m_width * sizeof(uint32_t),
                            MEM_COMMIT, PAGE_READWRITE) != nullptr;
    }

    static inline int PixelDiffRGB(uint32_t a, uint32_t b) {
        int db = static_cast<int>(a & 0xFF) - static_cast<int>(b & 0xFF);
        int dg = static_cast<int>((a >> 8) & 0xFF) - static_cast<int>((b >> 8) & 0xFF);
        int dr = static_cast<int>((a >> 16) & 0xFF) - static_cast<int>((b >> 16) & 0xFF);
        return std::abs(dr) + std::abs(dg) + std::abs(db);
    }

    static inline uint8_t PixelLuma(uint32_t px) {
        int b = px & 0xFF;
        int g = (px >> 8) & 0xFF;
        int r = (px >> 16) & 0xFF;
        return static_cast<uint8_t>((r * 77 + g * 150 + b * 29) >> 8);
    }

    static double ComputeFrameDiff(const uint32_t* a, const uint32_t* b, int w, int h, int x0, int x1) {
        int yStep = (std::max)(1, h / 64);
        int xStep = (std::max)(1, (x1 - x0) / 64);
        uint64_t sum = 0, cnt = 0;
        for (int y = 0; y < h; y += yStep) {
            const uint32_t* ra = a + static_cast<size_t>(y) * w;
            const uint32_t* rb = b + static_cast<size_t>(y) * w;
            for (int x = x0; x < x1; x += xStep) {
                sum += static_cast<uint64_t>(PixelDiffRGB(ra[x], rb[x]));
                ++cnt;
            }
        }
        return cnt > 0 ? static_cast<double>(sum) / static_cast<double>(cnt) : 0.0;
    }

    static double ComputeRowDiff(const uint32_t* ra, const uint32_t* rb, int x0, int x1) {
        int xStep = (std::max)(1, (x1 - x0) / 96);
        uint64_t sum = 0, cnt = 0;
        for (int x = x0; x < x1; x += xStep) {
            sum += static_cast<uint64_t>(PixelDiffRGB(ra[x], rb[x]));
            ++cnt;
        }
        return cnt > 0 ? static_cast<double>(sum) / static_cast<double>(cnt) : 0.0;
    }

    static int DetectStickyTop(const uint32_t* prev, const uint32_t* curr, int w, int h, int x0, int x1) {
        int y = 0;
        while (y < h) {
            double d = ComputeRowDiff(prev + static_cast<size_t>(y) * w,
                                      curr + static_cast<size_t>(y) * w, x0, x1);
            if (d > 2.5) break;
            ++y;
        }
        // 只有顶部静止带具备一定高度且不是偶发 1~2 像素边框时才判定为吸顶栏
        return (y >= 8) ? y : 0;
    }

    static int DetectStickyBottom(const uint32_t* prev, const uint32_t* curr, int w, int h, int x0, int x1) {
        int cnt = 0;
        while (cnt < h) {
            int y = h - 1 - cnt;
            double d = ComputeRowDiff(prev + static_cast<size_t>(y) * w,
                                      curr + static_cast<size_t>(y) * w, x0, x1);
            if (d > 2.5) break;
            ++cnt;
        }
        return (cnt >= 8) ? cnt : 0;
    }

    static bool HasBandTexture(const uint32_t* img, int w, int y0, int y1, int x0, int x1) {
        if (y1 <= y0 || x1 <= x0 + 2) return false;
        int yStep = (std::max)(1, (y1 - y0) / 16);
        int xStep = (std::max)(2, (x1 - x0) / 48);
        uint64_t gradSum = 0, cnt = 0;
        for (int y = y0; y < y1; y += yStep) {
            const uint32_t* row = img + static_cast<size_t>(y) * w;
            const uint32_t* prevRow = (y > y0) ? (img + static_cast<size_t>(y - 1) * w) : row;
            for (int x = x0 + xStep; x < x1; x += xStep) {
                gradSum += static_cast<uint64_t>(PixelDiffRGB(row[x], row[x - xStep]));
                gradSum += static_cast<uint64_t>(PixelDiffRGB(row[x], prevRow[x]));
                ++cnt;
            }
        }
        return cnt > 0 && (static_cast<double>(gradSum) / static_cast<double>(cnt)) > 4.0;
    }

    struct FineScore {
        double err = 1e9;
        double ncc = 0.0;
        double stdRef = 0.0;
        double stdCurr = 0.0;
    };

    enum class MatchStatus { SamePos, Shifted, NoMatch };

    struct MatchOutcome {
        MatchStatus status = MatchStatus::NoMatch;
        int dy = 0; // >0: 向下滚动, <0: 向上回滚
        double err = 1e9;
    };

    void ComputeScrollBand(const uint32_t* refFrame, const uint32_t* currFrame,
                           int w, int h, int x0, int x1,
                           int* outTop, int* outBot,
                           int* outCurTop = nullptr, int* outCurBot = nullptr) const {
        int curTop = DetectStickyTop(refFrame, currFrame, w, h, x0, x1);
        int curBot = DetectStickyBottom(refFrame, currFrame, w, h, x0, x1);

        int maxSticky = h / 3;
        curTop = (std::min)(curTop, maxSticky);
        curBot = (std::min)(curBot, maxSticky);

        if (curTop > 0 && !HasBandTexture(currFrame, w, 0, curTop, x0, x1)) {
            curTop = 0;
        }
        if (curBot > 0 && !HasBandTexture(currFrame, w, h - curBot, h, x0, x1)) {
            curBot = 0;
        }

        int useTop = curTop;
        int useBot = curBot;
        if (m_stickyInitialized) {
            useTop = (std::min)(m_stickyTop, curTop);
            useBot = (std::min)(m_stickyBottom, curBot);
        }

        if ((h - useBot) - useTop < 40) {
            useTop = 0;
            useBot = 0;
        }
        if ((h - curBot) - curTop < 40) {
            curTop = 0;
            curBot = 0;
        }
        *outTop = useTop;
        *outBot = useBot;
        if (outCurTop) *outCurTop = curTop;
        if (outCurBot) *outCurBot = curBot;
    }

    MatchOutcome MatchFramesWithSticky(const uint32_t* ref, const uint32_t* curr,
                                       int w, int h, int x0, int x1,
                                       int* outTop, int* outBot) const {
        auto result = MatchVisibleFrames(ref, curr, w, h, x0, x1, outTop, outBot);
        if (!m_skipTop || *outTop || result.status == MatchStatus::SamePos) return result;

        // 快速翻页时，控制条可能恰好挡住原本足够的重叠区。只补查因此丢失的位移，
        // 常规匹配已找到充分重叠时不做额外搜索。
        const int bandH = h - *outBot;
        const int normal = MinOverlap(bandH);
        if (result.status == MatchStatus::Shifted && bandH - std::abs(result.dy) > normal + m_skipTop)
            return result;
        const int minRows = (std::max)(24, MinOverlap(bandH + m_skipTop) - m_skipTop);
        if (minRows >= normal) return result;

        // 只接受有纹理且逐行一致的唯一位移。再短一半的重叠只用于排除重复图案，
        // 包括常规匹配刚好在搜索边界命中同一图案的情形。
        bool found = false;
        for (int rows = minRows / 2; rows < normal; ++rows) {
            const int dy = bandH - rows;
            for (int sign : {1, -1}) {
                const auto* a = sign > 0 ? curr : ref;
                const auto* b = (sign > 0 ? ref : curr) + static_cast<size_t>(dy) * w;
                int r = 0;
                for (; r < rows; ++r) {
                    const size_t off = static_cast<size_t>(r) * w;
                    if (!std::equal(a + off + x0, a + off + x1, b + off + x0)) break;
                }
                if (r != rows || !HasBandTexture(a, w, 0, rows, x0, x1)) continue;
                if (found || result.status == MatchStatus::Shifted) return {};
                found = true;
                if (rows >= minRows) result = {MatchStatus::Shifted, sign * dy, 0.0};
            }
        }
        return result;
    }

    MatchOutcome MatchVisibleFrames(const uint32_t* ref, const uint32_t* curr,
                                    int w, int h, int x0, int x1,
                                    int* outTop, int* outBot) const {
        int useTop = 0, useBot = 0;
        int curTop = 0, curBot = 0;
        ComputeScrollBand(ref, curr, w, h, x0, x1, &useTop, &useBot, &curTop, &curBot);

        MatchOutcome res = MatchFrames(ref, curr, w, x0, x1, useTop, h - useBot);
        if (res.status != MatchStatus::NoMatch) {
            *outTop = useTop;
            *outBot = useBot;
            return res;
        }

        // 回退 A：滚动过程中新出现了悬浮吸顶/吸底栏时，采用当前帧实时检测到的固定栏重匹配
        if ((curTop != useTop || curBot != useBot) && (h - curBot) - curTop >= 40) {
            MatchOutcome retryCur = MatchFrames(ref, curr, w, x0, x1, curTop, h - curBot);
            if (retryCur.status != MatchStatus::NoMatch) {
                *outTop = curTop;
                *outBot = curBot;
                return retryCur;
            }
        }

        // 回退 B：固定栏内部数字/角标局部闪烁导致 curTop/curBot 临时归零时，沿用已稳态固定栏重匹配
        if (m_stickyInitialized &&
            (m_stickyTop != useTop || m_stickyBottom != useBot) &&
            (m_stickyTop != curTop || m_stickyBottom != curBot) &&
            (h - m_stickyBottom) - m_stickyTop >= 40) {
            MatchOutcome retryHist = MatchFrames(ref, curr, w, x0, x1, m_stickyTop, h - m_stickyBottom);
            if (retryHist.status != MatchStatus::NoMatch) {
                *outTop = m_stickyTop;
                *outBot = m_stickyBottom;
                return retryHist;
            }
        }

        // 回退 C：极端纯色/极简边框吸顶栏未触发纹理阈值，直接使用原始静止带高度兜底
        int rawTop = (std::min)(DetectStickyTop(ref, curr, w, h, x0, x1), h / 3);
        int rawBot = (std::min)(DetectStickyBottom(ref, curr, w, h, x0, x1), h / 3);
        if ((rawTop != curTop || rawBot != curBot) && (h - rawBot) - rawTop >= 40) {
            MatchOutcome retryRaw = MatchFrames(ref, curr, w, x0, x1, rawTop, h - rawBot);
            if (retryRaw.status != MatchStatus::NoMatch) {
                *outTop = rawTop;
                *outBot = rawBot;
                return retryRaw;
            }
        }

        *outTop = useTop;
        *outBot = useBot;
        return res;
    }

    static int MinOverlap(int height) {
        return std::clamp(height / 6, 24, 120);
    }

    static MatchOutcome MatchFrames(const uint32_t* ref, const uint32_t* curr,
                                    int w, int x0, int x1, int yTop, int yBot) {
        MatchOutcome out;
        int scrollH = yBot - yTop;
        int maxDy = scrollH - MinOverlap(scrollH);
        if (maxDy < 1) return out;

        // 阶段 1：预计算每行 96 点灰度签名，做高速双向粗搜索 (dy in [-maxDy, +maxDy])
        static constexpr int kSigCols = 96;
        int spanX = x1 - x0;
        int sampleX[kSigCols];
        for (int i = 0; i < kSigCols; ++i) {
            sampleX[i] = x0 + (i * spanX) / kSigCols;
        }

        std::vector<uint8_t> refSig(static_cast<size_t>(scrollH) * kSigCols);
        std::vector<uint8_t> currSig(static_cast<size_t>(scrollH) * kSigCols);
        for (int r = 0; r < scrollH; ++r) {
            const uint32_t* rr = ref + static_cast<size_t>(yTop + r) * w;
            const uint32_t* cr = curr + static_cast<size_t>(yTop + r) * w;
            uint8_t* rs = refSig.data() + static_cast<size_t>(r) * kSigCols;
            uint8_t* cs = currSig.data() + static_cast<size_t>(r) * kSigCols;
            for (int i = 0; i < kSigCols; ++i) {
                rs[i] = PixelLuma(rr[sampleX[i]]);
                cs[i] = PixelLuma(cr[sampleX[i]]);
            }
        }

        int coarseStep = (maxDy > 320) ? 2 : 1;
        if (coarseStep == 2 && scrollH >= 2) {
            // 步长为 2 时对签名做 2 行纵向平滑，避免 1px 细文字/细线在偶数偏移处漏检
            for (int r = 0; r < scrollH - 1; ++r) {
                uint8_t* rs0 = refSig.data() + static_cast<size_t>(r) * kSigCols;
                const uint8_t* rs1 = refSig.data() + static_cast<size_t>(r + 1) * kSigCols;
                uint8_t* cs0 = currSig.data() + static_cast<size_t>(r) * kSigCols;
                const uint8_t* cs1 = currSig.data() + static_cast<size_t>(r + 1) * kSigCols;
                for (int i = 0; i < kSigCols; ++i) {
                    rs0[i] = static_cast<uint8_t>((static_cast<int>(rs0[i]) + static_cast<int>(rs1[i])) >> 1);
                    cs0[i] = static_cast<uint8_t>((static_cast<int>(cs0[i]) + static_cast<int>(cs1[i])) >> 1);
                }
            }
        }

        auto evalCoarse = [&](int dy) -> double {
            int absDy = std::abs(dy);
            int overlap = scrollH - absDy;
            int margin = (overlap >= 48) ? (std::min)(12, overlap / 6) : 0;
            int rStart = margin;
            int rSpan = overlap - margin * 2;
            int rowsToCheck = (std::min)(rSpan, 72);
            if (rowsToCheck <= 0) return 1e9;
            uint64_t errSum = 0;
            uint64_t cnt = 0;
            for (int k = 0; k < rowsToCheck; ++k) {
                int r = rStart + ((rowsToCheck == 1) ? 0 : (k * (rSpan - 1)) / (rowsToCheck - 1));
                int cRow = (dy >= 0) ? r : (r + absDy);
                int pRow = (dy >= 0) ? (r + absDy) : r;
                const uint8_t* cs = currSig.data() + static_cast<size_t>(cRow) * kSigCols;
                const uint8_t* rs = refSig.data() + static_cast<size_t>(pRow) * kSigCols;
                for (int i = 0; i < kSigCols; ++i) {
                    int d = std::abs(static_cast<int>(cs[i]) - static_cast<int>(rs[i]));
                    errSum += static_cast<uint64_t>(d < 25 ? d : 25); // 截断抗噪
                }
                cnt += kSigCols;
            }
            return cnt > 0 ? static_cast<double>(errSum) / static_cast<double>(cnt) : 1e9;
        };

        struct Cand { int dy; double err; };
        std::vector<Cand> cands;
        cands.reserve(static_cast<size_t>(maxDy + 3));
        cands.push_back({ 0, evalCoarse(0) });

        for (int absDy = 1; absDy <= maxDy; absDy += coarseStep) {
            cands.push_back({ absDy, evalCoarse(absDy) });
            cands.push_back({ -absDy, evalCoarse(-absDy) });
        }

        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
            if (a.err != b.err) return a.err < b.err;
            return std::abs(a.dy) < std::abs(b.dy);
        });

        // 选取最多 16 个相距 >= 4px 的粗搜候选点做逐像素 RGB 精匹配（并保证正向至少保留 8 个候选）
        std::vector<int> topDys;
        int posCount = 0;
        for (const auto& c : cands) {
            bool tooClose = false;
            for (int d : topDys) {
                if (std::abs(d - c.dy) < 4) {
                    tooClose = true;
                    break;
                }
            }
            if (!tooClose) {
                topDys.push_back(c.dy);
                if (c.dy > 0) ++posCount;
                if (topDys.size() >= 16) break;
            }
        }
        if (posCount < 8) {
            for (const auto& c : cands) {
                if (c.dy <= 0) continue;
                bool tooClose = false;
                for (int d : topDys) {
                    if (std::abs(d - c.dy) < 4) {
                        tooClose = true;
                        break;
                    }
                }
                if (!tooClose) {
                    topDys.push_back(c.dy);
                    ++posCount;
                    if (posCount >= 8 || topDys.size() >= 20) break;
                }
            }
        }

        // 阶段 2：全 RGB 精匹配 + 归一化互相关 (NCC) 校验
        int xStep = (spanX > 900) ? 3 : 2;
        auto evalFine = [&](int dy) -> FineScore {
            int absDy = std::abs(dy);
            int overlap = scrollH - absDy;
            int margin = (overlap >= 48) ? (std::min)(12, overlap / 6) : 0;
            int rStart = margin;
            int rSpan = overlap - margin * 2;
            int rowsToCheck = (std::min)(rSpan, 72);
            if (rowsToCheck <= 0) return {};

            uint64_t errSum = 0;
            uint64_t cnt = 0;
            double sumC = 0.0, sumP = 0.0, sumCC = 0.0, sumPP = 0.0, sumCP = 0.0;
            for (int k = 0; k < rowsToCheck; ++k) {
                int r = rStart + ((rowsToCheck == 1) ? 0 : (k * (rSpan - 1)) / (rowsToCheck - 1));
                int cRow = (dy >= 0) ? r : (r + absDy);
                int pRow = (dy >= 0) ? (r + absDy) : r;
                const uint32_t* cr = curr + static_cast<size_t>(yTop + cRow) * w;
                const uint32_t* rr = ref + static_cast<size_t>(yTop + pRow) * w;
                for (int x = x0; x < x1; x += xStep) {
                    int d = PixelDiffRGB(cr[x], rr[x]);
                    errSum += static_cast<uint64_t>(d < 60 ? d : 60);
                    double lc = static_cast<double>(PixelLuma(cr[x]));
                    double lp = static_cast<double>(PixelLuma(rr[x]));
                    sumC += lc;
                    sumP += lp;
                    sumCC += lc * lc;
                    sumPP += lp * lp;
                    sumCP += lc * lp;
                    ++cnt;
                }
            }
            if (cnt == 0) return {};
            double n = static_cast<double>(cnt);
            FineScore fs;
            fs.err = static_cast<double>(errSum) / n;
            double meanC = sumC / n;
            double meanP = sumP / n;
            double varC = (std::max)(0.0, sumCC / n - meanC * meanC);
            double varP = (std::max)(0.0, sumPP / n - meanP * meanP);
            fs.stdCurr = std::sqrt(varC);
            fs.stdRef = std::sqrt(varP);
            if (fs.stdCurr > 1.0 && fs.stdRef > 1.0) {
                double cov = sumCP / n - meanC * meanP;
                fs.ncc = cov / (fs.stdCurr * fs.stdRef);
            }
            return fs;
        };

        FineScore score0 = evalFine(0);
        int bestDy = 0;
        FineScore bestScore = score0;
        std::vector<uint8_t> visited(static_cast<size_t>(2 * maxDy + 1), 0);
        visited[static_cast<size_t>(maxDy)] = 1;

        for (int centerDy : topDys) {
            int lo = (std::max)(-maxDy, centerDy - 3);
            int hi = (std::min)(maxDy, centerDy + 3);
            for (int dy = lo; dy <= hi; ++dy) {
                size_t vIdx = static_cast<size_t>(dy + maxDy);
                if (visited[vIdx]) continue;
                visited[vIdx] = 1;
                FineScore sc = evalFine(dy);
                if (sc.err + 0.05 < bestScore.err ||
                    (std::fabs(sc.err - bestScore.err) <= 0.05 && std::abs(dy) < std::abs(bestDy))) {
                    bestScore = sc;
                    bestDy = dy;
                }
            }
        }

        if (bestDy == 0) {
            if (score0.err <= 4.0) {
                out.status = MatchStatus::SamePos;
                out.dy = 0;
                out.err = score0.err;
            }
            return out;
        }

        // 严格防误匹配门限：误差需达标且显著优于 dy==0，并校验局部结构相关性（NCC）
        if (bestScore.err > 18.0) return out;
        bool hasTexture = (bestScore.stdRef >= 3.0 && bestScore.stdCurr >= 3.0);
        if (hasTexture) {
            if (bestScore.ncc < 0.55) return out;
            bool beatsZero = (bestScore.err <= score0.err * 0.72) ||
                             (bestScore.err <= 0.8 && score0.err >= 1.2) ||
                             (bestScore.ncc >= 0.82 && bestScore.err <= 6.0 && bestScore.err + 0.8 <= score0.err);
            if (!beatsZero) return out;
        } else {
            if (bestScore.err > 3.0 || bestScore.err > score0.err * 0.50) return out;
        }

        out.status = MatchStatus::Shifted;
        out.dy = bestDy;
        out.err = bestScore.err;
        return out;
    }

    bool FindFrameInCanvas(const uint32_t* curr, int x0, int x1, int* outOffset) const {
        if (!curr || Empty() || m_frameH <= 0) return false;
        int maxY = m_height - m_frameH;
        if (maxY <= 0) return false;

        int yTop = m_stickyInitialized ? m_stickyTop : 0;
        const int visibleH = m_frameH - m_skipTop;
        const auto* canvas = Pixels() + static_cast<size_t>(m_skipTop) * m_width;
        int yBot = visibleH - (m_stickyInitialized ? m_stickyBottom : 0);
        if (yBot - yTop < 40) {
            yTop = 0;
            yBot = visibleH;
        }
        int scrollH = yBot - yTop;
        int margin = (scrollH >= 48) ? (std::min)(16, scrollH / 6) : 0;
        int rStart = margin;
        int rSpan = scrollH - margin * 2;
        if (rSpan < 1) return false;

        static constexpr int kCoarseCols = 24;
        int spanX = x1 - x0;
        int sampleX[kCoarseCols];
        for (int i = 0; i < kCoarseCols; ++i) {
            sampleX[i] = x0 + (i * spanX) / kCoarseCols;
        }

        int kCoarseRows = (std::min)(rSpan, 10);
        auto evalCoarse = [&](int s) -> double {
            uint64_t errSum = 0;
            uint64_t cnt = 0;
            for (int k = 0; k < kCoarseRows; ++k) {
                int r = rStart + ((kCoarseRows == 1) ? 0 : (k * (rSpan - 1)) / (kCoarseRows - 1));
                const uint32_t* cr = curr + static_cast<size_t>(yTop + r) * m_width;
                const uint32_t* mr = canvas + static_cast<size_t>(yTop + s + r) * m_width;
                for (int i = 0; i < kCoarseCols; ++i) {
                    int x = sampleX[i];
                    int d = std::abs(static_cast<int>(PixelLuma(cr[x])) - static_cast<int>(PixelLuma(mr[x])));
                    errSum += static_cast<uint64_t>(d < 25 ? d : 25);
                    ++cnt;
                }
            }
            return cnt > 0 ? static_cast<double>(errSum) / static_cast<double>(cnt) : 1e9;
        };

        int coarseStep = (maxY <= 2000) ? 4 : (std::min)(12, (std::max)(4, maxY / 500));
        struct Cand { int s; double err; };
        std::vector<Cand> cands;
        cands.reserve(static_cast<size_t>(maxY / coarseStep + 3));
        for (int s = 0; s <= maxY; s += coarseStep) {
            cands.push_back({ s, evalCoarse(s) });
        }
        if (cands.empty() || cands.back().s != maxY) {
            cands.push_back({ maxY, evalCoarse(maxY) });
        }

        double medianCoarseErr = 0.0;
        if (cands.size() >= 8) {
            std::vector<double> errs;
            errs.reserve(cands.size());
            for (const auto& c : cands) errs.push_back(c.err);
            size_t mid = errs.size() / 2;
            std::nth_element(errs.begin(), errs.begin() + static_cast<std::ptrdiff_t>(mid), errs.end());
            medianCoarseErr = errs[mid];
        }

        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
            if (a.err != b.err) return a.err < b.err;
            return a.s < b.s;
        });

        int minDist = (std::max)(8, coarseStep);
        std::vector<int> topOffsets;
        for (const auto& c : cands) {
            bool tooClose = false;
            for (int prevS : topOffsets) {
                if (std::abs(prevS - c.s) < minDist) {
                    tooClose = true;
                    break;
                }
            }
            if (!tooClose) {
                topOffsets.push_back(c.s);
                if (topOffsets.size() >= 6) break;
            }
        }

        int xStep = (spanX > 900) ? 3 : 2;
        int rowsToCheck = (std::min)(rSpan, 64);
        auto evalFine = [&](int s) -> FineScore {
            uint64_t errSum = 0;
            uint64_t cnt = 0;
            double sumC = 0.0, sumP = 0.0, sumCC = 0.0, sumPP = 0.0, sumCP = 0.0;
            for (int k = 0; k < rowsToCheck; ++k) {
                int r = rStart + ((rowsToCheck == 1) ? 0 : (k * (rSpan - 1)) / (rowsToCheck - 1));
                const uint32_t* cr = curr + static_cast<size_t>(yTop + r) * m_width;
                const uint32_t* mr = canvas + static_cast<size_t>(yTop + s + r) * m_width;
                for (int x = x0; x < x1; x += xStep) {
                    int d = PixelDiffRGB(cr[x], mr[x]);
                    errSum += static_cast<uint64_t>(d < 60 ? d : 60);
                    double lc = static_cast<double>(PixelLuma(cr[x]));
                    double lp = static_cast<double>(PixelLuma(mr[x]));
                    sumC += lc;
                    sumP += lp;
                    sumCC += lc * lc;
                    sumPP += lp * lp;
                    sumCP += lc * lp;
                    ++cnt;
                }
            }
            if (cnt == 0) return {};
            double n = static_cast<double>(cnt);
            FineScore fs;
            fs.err = static_cast<double>(errSum) / n;
            double meanC = sumC / n;
            double meanP = sumP / n;
            double varC = (std::max)(0.0, sumCC / n - meanC * meanC);
            double varP = (std::max)(0.0, sumPP / n - meanP * meanP);
            fs.stdCurr = std::sqrt(varC);
            fs.stdRef = std::sqrt(varP);
            if (fs.stdCurr > 1.0 && fs.stdRef > 1.0) {
                double cov = sumCP / n - meanC * meanP;
                fs.ncc = cov / (fs.stdCurr * fs.stdRef);
            }
            return fs;
        };

        int bestS = -1;
        FineScore bestScore;
        std::vector<uint8_t> visited(static_cast<size_t>(maxY + 1), 0);
        for (int centerS : topOffsets) {
            int lo = (std::max)(0, centerS - coarseStep);
            int hi = (std::min)(maxY, centerS + coarseStep);
            for (int s = lo; s <= hi; ++s) {
                if (visited[static_cast<size_t>(s)]) continue;
                visited[static_cast<size_t>(s)] = 1;
                FineScore sc = evalFine(s);
                if (bestS < 0 || sc.err + 0.25 < bestScore.err) {
                    bestScore = sc;
                    bestS = s;
                }
            }
        }

        if (bestS < 0 || bestScore.err > 12.0) return false;
        if (bestScore.stdRef >= 3.0 && bestScore.stdCurr >= 3.0) {
            if (bestScore.ncc < 0.72) return false;
        } else {
            if (bestScore.err > 2.5) return false;
        }
        if (cands.size() >= 8 && medianCoarseErr >= 8.0) {
            if (evalCoarse(bestS) > medianCoarseErr * 0.72) return false;
        }

        if (outOffset) *outOffset = bestS;
        return true;
    }

    int m_width = 0;
    int m_frameH = 0;
    int m_skipTop = 0;
    int m_height = 0;
    int m_frameCount = 0;
    int m_stickyTop = 0;
    int m_stickyBottom = 0;
    bool m_stickyInitialized = false;
    int m_liveY = 0;
    int m_failStreak = 0;
    std::unique_ptr<uint32_t[], FreeCanvas> m_pixels;
    std::unique_ptr<uint32_t[]> m_prevFrame, m_liveFrame, m_lastFailedFrame;
};

struct ScrollLayout {
    RECT bar{};
    RECT preview{};
    float scale = 1.0f;
    bool vertical = false;
    int skipTop = 0;
};

// 选区、工作区及返回值统一使用屏幕坐标，允许副屏位于主屏左侧或上方。
inline ScrollLayout LayoutScrollWindows(RECT sel, RECT work, float dpiScale) {
    ScrollLayout layout;
    InflateRect(&work, -8, -8);
    if (IsRectEmpty(&work)) return layout;
    // 先压缩左侧状态区，五个按钮和状态提示仍放不下时才一起等比缩小。
    const float scale = (std::min)({dpiScale, RectWidth(work) / 480.f, RectHeight(work) / 42.f});
    layout.scale = scale;
    LONG w = (std::min)(RectWidth(work), static_cast<int>(640 * scale));
    LONG h = static_cast<LONG>(42 * scale);
    const LONG margin = static_cast<LONG>(10 * scale);
    const LONG border = (std::max)(2L, static_cast<LONG>(std::round(3 * scale)));
    LONG x = (sel.left + sel.right - w) / 2;
    LONG y = sel.bottom + margin;
    if (sel.bottom + border + h > work.bottom) {
        y = sel.top - margin - h;
        if (sel.top - border - h < work.top) {
            // 侧边优先保留横排，窄位改为竖排。只有四边都放不下才覆盖选区顶部。
            const LONG right = work.right - sel.right;
            const LONG left = sel.left - work.left;
            const LONG side = (std::max)(left, right) - border;
            const LONG narrowW = static_cast<LONG>(160 * scale);
            const LONG narrowH = static_cast<LONG>(224 * scale);
            if (side >= static_cast<LONG>(480 * scale) ||
                (side >= narrowW && narrowH <= RectHeight(work))) {
                layout.vertical = side < static_cast<LONG>(480 * scale);
                w = layout.vertical ? narrowW : (std::min)(w, side);
                if (layout.vertical) h = narrowH;
                x = right >= left ? sel.right + margin : sel.left - margin - w;
                y = work.bottom - h;
            } else {
                y = work.top;
            }
        }
    }
    x = std::clamp(x, work.left, work.right - w);
    y = std::clamp(y, work.top, work.bottom - h);
    layout.bar = {x, y, x + w, y + h};
    RECT covered{};
    if (IntersectRect(&covered, &layout.bar, &sel)) {
        layout.skipTop = covered.bottom - sel.top;
    }

    // 预览先换边，再尝试上下避开操作栏。位置都不够时只保留操作栏。
    const LONG gap = static_cast<LONG>(12 * scale);
    const LONG pw = static_cast<LONG>(160 * scale);
    const LONG ph = (std::max)(pw, (std::min)(sel.bottom - sel.top, static_cast<LONG>(RectHeight(work) * .72f)));
    if (ph > RectHeight(work)) return layout;
    const LONG top = std::clamp(sel.top, work.top, work.bottom - ph);
    for (LONG py : {top, y - gap - ph, y + h + gap}) {
        if (py < work.top || py + ph > work.bottom) continue;
        for (LONG px : {sel.right + gap, sel.left - gap - pw}) {
            if (px < work.left || px + pw > work.right) continue;
            RECT preview{px, py, px + pw, py + ph}, overlap{};
            if (!IntersectRect(&overlap, &preview, &layout.bar)) {
                layout.preview = preview;
                return layout;
            }
        }
    }
    return layout;
}

// ============================================================
// 长截图实时采集会话：
//   - 4 条外部细边框窗（严格在选区外侧，零遮挡、零鼠标拦截）
//   - 悬浮控制条（显示尺寸/状态 + 自动滚动 / 贴图 / 保存 / 完成复制 / 取消）
//   - 侧边实时拼接缩略图预览窗
// ============================================================
class ScrollCaptureSession {
public:
    static constexpr const wchar_t* kBorderClass  = L"SnapTool_ScrollBorder";
    static constexpr const wchar_t* kBarClass     = L"SnapTool_ScrollBar";
    static constexpr const wchar_t* kPreviewClass = L"SnapTool_ScrollPreview";

    explicit ScrollCaptureSession(HINSTANCE hInst) : m_hInst(hInst) {
        RegisterClassesIfNeeded(hInst);
    }

    ~ScrollCaptureSession() {
        Close();
    }

    bool IsActive() const {
        return m_barWnd != nullptr && IsWindow(m_barWnd);
    }

    bool Start(RECT screenRect, float scale) {
        Close();
        if (!EnsureGdiplusStarted()) return false;
        int w = RectWidth(screenRect);
        int h = RectHeight(screenRect);
        if (w < 32 || h < 32 || h > ScrollStitcher::kMaxHeight) return false;

        HMONITOR monitor = MonitorFromRect(&screenRect, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(monitor, &mi)) return false;
        float dpi = GetDpiScaleForMonitor(monitor);
        auto layout = LayoutScrollWindows(screenRect, mi.rcWork, dpi > 0 ? dpi : scale);
        // 跨上下排列的显示器时，最大相交屏不一定包含选区顶部。
        if (layout.skipTop && screenRect.top < mi.rcMonitor.top) {
            RECT edge = screenRect;
            edge.bottom = edge.top + 1;
            HMONITOR upper = MonitorFromRect(&edge, MONITOR_DEFAULTTONULL);
            if (upper && GetMonitorInfoW(upper, &mi)) {
                auto alt = LayoutScrollWindows(screenRect, mi.rcWork, GetDpiScaleForMonitor(upper));
                if (!IsRectEmpty(&alt.bar) && alt.skipTop < layout.skipTop) layout = alt;
            }
        }
        if (IsRectEmpty(&layout.bar)) return false;

        m_rect = screenRect;
        m_scale = layout.scale;
        m_vertical = layout.vertical;
        m_skipTop = layout.skipTop;
        if (h - m_skipTop < 32) return false;
        m_autoScroll = false;
        m_noChangeCount = 0;
        m_autoFailCount = 0;
        m_autoWheelNotches = (h - m_skipTop < 420) ? 1 : 2;
        m_lastStitchDy = 0;
        m_flashTicks = 0;
        m_hoverBtn = -1;
        m_pressedBtn = -1;
        m_statusNote = L"滚轮下滑或点自动";
        m_stitcher.Reset(w, h);

        if (!InitCaptureBuffer(w, h)) {
            return false;
        }

        CreateBorderWindows();
        CreateControlBar(layout.bar);
        if (!m_barWnd) {
            Close();
            return false;
        }
        if (!IsRectEmpty(&layout.preview)) CreatePreviewWindow(layout.preview);

        // 延迟 80ms 抓首帧，确保原截图遮罩窗口已完全消失
        if (!SetTimer(m_barWnd, TIMER_INIT_CAPTURE, 80, nullptr)) {
            Close();
            return false;
        }
        return true;
    }

    void Close() {
        bool hadResources = (m_barWnd != nullptr || m_previewWnd != nullptr || m_capDC != nullptr ||
                             !m_stitcher.Empty() || m_stitcher.CapacityBytes() > 0);
        m_pressedBtn = -1;
        m_hoverBtn = -1;
        m_trackingMouse = false;
        if (m_barWnd && IsWindow(m_barWnd)) {
            KillTimer(m_barWnd, TIMER_INIT_CAPTURE);
            KillTimer(m_barWnd, TIMER_POLL_CAPTURE);
            KillTimer(m_barWnd, TIMER_AUTO_SCROLL);
            KillTimer(m_barWnd, TIMER_FLASH);
            HWND h = m_barWnd;
            m_barWnd = nullptr;
            DestroyWindow(h);
        }
        if (m_previewWnd && IsWindow(m_previewWnd)) {
            HWND h = m_previewWnd;
            m_previewWnd = nullptr;
            DestroyWindow(h);
        }
        for (int i = 0; i < 4; ++i) {
            if (m_borderWnds[i] && IsWindow(m_borderWnds[i])) {
                DestroyWindow(m_borderWnds[i]);
            }
            m_borderWnds[i] = nullptr;
        }
        FreeCaptureBuffer();
        m_hdrSession.Reset();
        m_hdrPolicy = {};
        m_hdrDeadline = 0;
        m_finishPending = false;
        m_finishing = false;
        m_waitForEscapeRelease = false;
        m_stitcher.Reset(0, 0);
        std::vector<BarButton>().swap(m_barBtns);
        std::wstring().swap(m_statusNote);
        m_autoScroll = false;
        if (hadResources) {
            RequestIdleMemoryTrim();
        }
    }

private:
    enum : UINT_PTR {
        TIMER_INIT_CAPTURE = 1,
        TIMER_POLL_CAPTURE = 2,
        TIMER_AUTO_SCROLL  = 3,
        TIMER_FLASH        = 4,
    };

    enum class BarAction {
        ToggleAuto,
        Pin,
        Save,
        CopyDone,
        Cancel
    };

    struct BarButton {
        BarAction action;
        RECT rect;
        const wchar_t* label;
    };

    static void RegisterClassesIfNeeded(HINSTANCE hInst) {
        static bool registered = false;
        if (registered) return;

        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.hInstance = hInst;
        wc.hIcon = LoadAppIcon(hInst, false);
        wc.hIconSm = LoadAppIcon(hInst, true);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);

        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = BorderWndProc;
        wc.lpszClassName = kBorderClass;
        RegisterClassExW(&wc);

        wc.lpfnWndProc = BarWndProc;
        wc.lpszClassName = kBarClass;
        RegisterClassExW(&wc);

        wc.lpfnWndProc = PreviewWndProc;
        wc.lpszClassName = kPreviewClass;
        RegisterClassExW(&wc);

        registered = true;
    }

    static void ExcludeWindowFromCapture(HWND hwnd) {
        if (!hwnd) return;
        // WDA_EXCLUDEFROMCAPTURE = 0x00000011 (Windows 10 2004+)
        SetWindowDisplayAffinity(hwnd, 0x00000011);
    }

    bool InitCaptureBuffer(int w, int h) {
        FreeCaptureBuffer();
        HDC hScreen = GetDC(nullptr);
        if (!hScreen) return false;
        m_capDC = CreateCompatibleDC(hScreen);
        if (!m_capDC) {
            ReleaseDC(nullptr, hScreen);
            return false;
        }

        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // 自顶向下
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        m_capBits = nullptr;
        m_capBmp = CreateDIBSection(hScreen, &bmi, DIB_RGB_COLORS, &m_capBits, nullptr, 0);
        ReleaseDC(nullptr, hScreen);
        if (m_capBmp && m_capBits) m_capOld = SelectObject(m_capDC, m_capBmp);
        if (!m_capOld) {
            FreeCaptureBuffer();
            return false;
        }
        return true;
    }

    void FreeCaptureBuffer() {
        if (m_capDC) {
            if (m_capOld) SelectObject(m_capDC, m_capOld);
            if (m_capBmp) DeleteObject(m_capBmp);
            DeleteDC(m_capDC);
            m_capDC = nullptr;
            m_capBmp = nullptr;
            m_capOld = nullptr;
            m_capBits = nullptr;
        }
    }

    void CreateBorderWindows() {
        const int t = (std::max)(2, static_cast<int>(std::round(3.0f * m_scale)));
        RECT rects[4] = {
            { m_rect.left - t, m_rect.top - t, m_rect.right + t, m_rect.top },      // Top
            { m_rect.left - t, m_rect.bottom,  m_rect.right + t, m_rect.bottom + t }, // Bottom
            { m_rect.left - t, m_rect.top,     m_rect.left,      m_rect.bottom },   // Left
            { m_rect.right,    m_rect.top,     m_rect.right + t, m_rect.bottom },   // Right
        };
        for (int i = 0; i < 4; ++i) {
            m_borderWnds[i] = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
                kBorderClass, L"",
                WS_POPUP | WS_VISIBLE,
                rects[i].left, rects[i].top, RectWidth(rects[i]), RectHeight(rects[i]),
                nullptr, nullptr, m_hInst, this);
            ExcludeWindowFromCapture(m_borderWnds[i]);
        }
    }

    void InvalidateBorders() {
        for (int i = 0; i < 4; ++i) {
            if (m_borderWnds[i]) InvalidateRect(m_borderWnds[i], nullptr, FALSE);
        }
    }

    void CreateControlBar(const RECT& bar) {
        m_barW = RectWidth(bar);
        m_barH = RectHeight(bar);
        LayoutBarButtons();
        // 窗口可被远程桌面采集。压住选区时，先用隐藏窗口接收定时器，首帧完成再显示。
        m_barWnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kBarClass, L"SnapToolScrollBar",
            WS_POPUP | (m_skipTop ? 0 : WS_VISIBLE),
            bar.left, bar.top, m_barW, m_barH,
            nullptr, nullptr, m_hInst, this);
    }

    void CreatePreviewWindow(const RECT& preview) {
        m_previewW = RectWidth(preview);
        m_previewH = RectHeight(preview);
        m_previewWnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kPreviewClass, L"SnapToolScrollPreview",
            WS_POPUP | WS_VISIBLE,
            preview.left, preview.top, m_previewW, m_previewH,
            nullptr, nullptr, m_hInst, this);
        ExcludeWindowFromCapture(m_previewWnd);
    }

    void LayoutBarButtons() {
        m_barBtns.clear();
        int padX = static_cast<int>(8 * m_scale);
        int btnH = static_cast<int>(26 * m_scale);
        int by = (m_barH - btnH) / 2;
        int gap = static_cast<int>(6 * m_scale);

        struct Spec { BarAction act; const wchar_t* label; int w; };
        Spec specs[] = {
            { BarAction::Cancel,     L"取消",       static_cast<int>(48 * m_scale) },
            { BarAction::CopyDone,   L"完成复制",   static_cast<int>(76 * m_scale) },
            { BarAction::Save,       L"保存",       static_cast<int>(50 * m_scale) },
            { BarAction::Pin,        L"贴图",       static_cast<int>(50 * m_scale) },
            { BarAction::ToggleAuto, m_autoScroll ? L"暂停滚动" : L"自动滚动", static_cast<int>(76 * m_scale) },
        };

        int rx = m_barW - padX;
        if (m_vertical) by = m_barH - padX - btnH;
        for (const auto& sp : specs) {
            BarButton b;
            b.action = sp.act;
            b.label = sp.label;
            b.rect = { m_vertical ? padX : rx - sp.w, by, rx, by + btnH };
            m_barBtns.push_back(b);
            if (m_vertical) by -= btnH + gap;
            else rx -= sp.w + gap;
        }
        m_statusAreaRight = rx - static_cast<int>(4 * m_scale);
    }

    void StopCapture(const wchar_t* reason = nullptr) {
        StopAutoScroll();
        m_hdrPolicy.mode = hdr::ScrollPolicy::Mode::Failed;
        m_hdrSession.Reset();
        FreeCaptureBuffer();
        m_statusNote = reason ? reason : (m_stitcher.Empty() ? L"捕获失败，请重新开始" : L"捕获已中断，请保存或重新开始");
        if (m_barWnd) {
            if (!IsWindowVisible(m_barWnd)) ShowWindow(m_barWnd, SW_SHOWNA);
            InvalidateRect(m_barWnd, nullptr, FALSE);
        }
        // Leave polling alive so Escape and a pending finish remain usable.
    }

    StitchResult CaptureAndStitchOnce() {
        if (m_hdrPolicy.mode == hdr::ScrollPolicy::Mode::Failed) return StitchResult::CaptureUnavailable;
        if (!m_capDC || !m_capBits) return StitchResult::MatchFailed;
        int w = RectWidth(m_rect);
        int h = RectHeight(m_rect);

        m_hdrSession.Prepare(m_rect);
        if (!m_hdrDeadline) m_hdrDeadline = GetTickCount64() + 1000;
        // Do not overwrite the SDR part of a batch while HDR data from that
        // same batch is queued for GPU readback.
        if (m_hdrSession.NeedsBaseFrame()) {
            HDC hScreen = GetDC(nullptr);
            const BOOL copied = hScreen && BitBlt(m_capDC, 0, 0, w, h, hScreen, m_rect.left, m_rect.top, SRCCOPY);
            const BOOL flushed = hScreen && GdiFlush();
            if (hScreen) ReleaseDC(nullptr, hScreen);
            if (!copied || !flushed) {
                if (!m_skipTop || !m_stitcher.Empty()) return StitchResult::MatchFailed;
                StopCapture();
                return StitchResult::CaptureUnavailable;
            }
        }

        size_t cnt = static_cast<size_t>(w) * h;
        auto* raw = static_cast<uint32_t*>(m_capBits);
        const bool finishFirst = GetTickCount64() >= m_hdrDeadline;
        const auto previous = m_hdrPolicy.mode;
        const auto result = m_hdrSession.Correct(raw, m_rect, finishFirst);
        const auto accepted = m_hdrPolicy.Accept(result, m_hdrSession.HasHdr());
        if (accepted == hdr::FrameResult::Waiting) return StitchResult::CaptureWaiting;
        if (accepted == hdr::FrameResult::Failed) {
            StopCapture();
            return StitchResult::CaptureUnavailable;
        }
        if (previous == hdr::ScrollPolicy::Mode::Starting) {
            if (m_hdrPolicy.mode == hdr::ScrollPolicy::Mode::Hdr)
                OutputDebugStringW(m_hdrSession.Partial() ? L"SnapTool: HDR scroll capture partially corrected with DXGI\n"
                                                          : L"SnapTool: HDR scroll capture using DXGI\n");
            else if (m_hdrSession.Partial())
                OutputDebugStringW(L"SnapTool: HDR scroll unavailable, using GDI for session\n");
        }
        for (size_t i = 0; i < cnt; ++i) {
            raw[i] |= 0xFF000000u;
        }

        int dy = 0;
        StitchResult res = m_stitcher.AppendFrame(raw, w, h, &dy, m_skipTop);
        if (res == StitchResult::FirstFrame || res == StitchResult::Stitched) {
            if (res == StitchResult::FirstFrame && m_skipTop) ShowWindow(m_barWnd, SW_SHOWNA);
            m_noChangeCount = 0;
            m_autoFailCount = 0;
            m_lastStitchDy = dy;
            if (res == StitchResult::Stitched) {
                m_flashTicks = 1;
                SetTimer(m_barWnd, TIMER_FLASH, 200, nullptr);
                InvalidateBorders();
                m_statusNote = m_autoScroll ? L"自动滚动中..." : L"拼接成功，继续下滑";
            }
            if (m_previewWnd) InvalidateRect(m_previewWnd, nullptr, FALSE);
            if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
        } else if (res == StitchResult::ScrolledUp) {
            m_autoFailCount = 0;
            m_statusNote = m_autoScroll ? L"自动滚动中..." : L"请向下滚动继续拼接";
            if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
        } else if (res == StitchResult::OutOfMemory) {
            StopCapture(m_stitcher.Empty() ? L"内存不足，请缩小选区" : L"内存不足，请保存已有长图");
            return StitchResult::CaptureUnavailable;
        } else if (res == StitchResult::MaxHeightReached) {
            StopAutoScroll();
            m_statusNote = L"已达上限，请保存/复制";
            if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
        } else if (res == StitchResult::MatchFailed) {
            if (!m_autoScroll) {
                m_statusNote = (m_stitcher.FailStreak() >= 3)
                    ? L"滚动过快，请向上微调接续"
                    : L"滚动过快，请慢一点";
                if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
            }
        }
        return res;
    }

    void StartAutoScroll() {
        if (m_autoScroll || m_finishPending || m_finishing ||
            m_hdrPolicy.mode == hdr::ScrollPolicy::Mode::Failed) return;
        m_autoScroll = true;
        m_noChangeCount = 0;
        m_autoFailCount = 0;
        m_autoWheelNotches = (RectHeight(m_rect) - m_skipTop < 420) ? 1 : 2;
        m_lastStitchDy = 0;
        m_statusNote = L"自动滚动中...";
        LayoutBarButtons();
        if (m_barWnd) {
            // 只在点击启动时移开指针。之后用户回到控制条时必须能随时暂停或完成。
            CenterScrollCursor();
            SetTimer(m_barWnd, TIMER_AUTO_SCROLL, 240, nullptr);
            InvalidateRect(m_barWnd, nullptr, FALSE);
        }
    }

    void StopAutoScroll() {
        if (!m_autoScroll) return;
        m_autoScroll = false;
        if (m_barWnd) {
            KillTimer(m_barWnd, TIMER_AUTO_SCROLL);
            LayoutBarButtons();
            InvalidateRect(m_barWnd, nullptr, FALSE);
        }
    }

    void CenterScrollCursor() const {
        SetCursorPos((m_rect.left + m_rect.right) / 2, (m_rect.top + m_skipTop + m_rect.bottom) / 2);
    }

    void SendWheelNotches(int notches) {
        POINT cur = {};
        GetCursorPos(&cur);
        if (!PointInRect(cur, m_rect)) CenterScrollCursor();

        INPUT inp = {};
        inp.type = INPUT_MOUSE;
        inp.mi.dwFlags = MOUSEEVENTF_WHEEL;
        inp.mi.mouseData = static_cast<DWORD>(notches * WHEEL_DELTA);
        SendInput(1, &inp, sizeof(INPUT));
    }

    void PerformAutoScrollStep() {
        // 先抓取当前画面（承接上一次滚轮后的稳定帧）
        StitchResult res = CaptureAndStitchOnce();
        if (res == StitchResult::MaxHeightReached ||
            res == StitchResult::CaptureWaiting || res == StitchResult::CaptureUnavailable) {
            return;
        }
        // 收下刚刚滚动的帧，但不要在用户操作菜单时发送滚轮或累计到底次数。
        POINT cursor{};
        RECT bar{};
        if (m_pressedBtn >= 0 || (GetCursorPos(&cursor) && GetWindowRect(m_barWnd, &bar) && PtInRect(&bar, cursor))) {
            return;
        }
        if (res == StitchResult::MatchFailed) {
            ++m_autoFailCount;
            m_autoWheelNotches = 1;
            if (m_autoFailCount == 1) {
                // 第 1 次失配先等待平滑滚动/动态渲染稳定，不继续向下滚
                m_statusNote = L"等待画面稳定...";
                if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
                return;
            }
            if (m_autoFailCount <= 3) {
                // 小步向上回滚尝试找回重叠区
                m_statusNote = L"尝试自动回退找回...";
                if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
                SendWheelNotches(1);
                return;
            }
            StopAutoScroll();
            m_statusNote = L"滚动过快已暂停，请上滑接续";
            if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
            return;
        }

        m_autoFailCount = 0;
        if (res == StitchResult::NoChange) {
            ++m_noChangeCount;
            if (m_noChangeCount >= 3) {
                StopAutoScroll();
                m_statusNote = L"已到底部，请点完成";
                if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
                return;
            }
        } else if (res == StitchResult::Stitched) {
            m_noChangeCount = 0;
            int h = RectHeight(m_rect) - m_skipTop;
            if (m_lastStitchDy > (h * 55) / 100) {
                m_autoWheelNotches = 1;
            } else if (m_lastStitchDy > 0 && m_lastStitchDy < (h * 15) / 100 && m_autoWheelNotches < 3) {
                ++m_autoWheelNotches;
            }
        } else if (res == StitchResult::ScrolledUp) {
            m_noChangeCount = 0;
        }

        SendWheelNotches(-m_autoWheelNotches);
    }

    bool SaveImage(Gdiplus::Bitmap* bmp) {
        // 隐藏边框与预览避免干扰保存对话框
        for (int i = 0; i < 4; ++i) {
            if (m_borderWnds[i]) ShowWindow(m_borderWnds[i], SW_HIDE);
        }
        if (m_previewWnd) ShowWindow(m_previewWnd, SW_HIDE);
        SetWindowPos(m_barWnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);

        bool saved = SaveGdipBitmapWithDialog(m_barWnd, bmp);
        if (!saved && IsActive()) {
            m_waitForEscapeRelease = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
            for (int i = 0; i < 4; ++i) {
                if (m_borderWnds[i]) ShowWindow(m_borderWnds[i], SW_SHOWNA);
            }
            if (m_previewWnd) ShowWindow(m_previewWnd, SW_SHOWNA);
            SetWindowPos(m_barWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        return saved;
    }

    void RequestFinish(BarAction act) {
        if (m_finishing || IsSaveDialogOpen()) return;
        StopAutoScroll();
        m_finishAction=act;
        m_finishPending=true;
        AdvanceFinish();
    }

    void AdvanceFinish() {
        if (!m_finishPending || m_finishing) return;
        // Drain an outstanding batch even with an existing stitched image.
        // If no first frame exists, keep the action pending until one arrives.
        auto result=StitchResult::NoChange;
        if (m_stitcher.Empty() || !m_hdrSession.NeedsBaseFrame())
            result=CaptureAndStitchOnce();
        const auto disposition=FinishAfterCapture(result,m_stitcher.Empty());
        if (disposition==FinishDisposition::Wait) {
            m_statusNote=L"等待最后一帧...";
            if (m_barWnd) InvalidateRect(m_barWnd,nullptr,FALSE);
            return;
        }
        m_finishPending=false;
        if (disposition==FinishDisposition::NoFrame) {
            if (result == StitchResult::CaptureUnavailable) return;
            m_statusNote=L"暂无可用画面，请重试";
            if (m_barWnd) InvalidateRect(m_barWnd,nullptr,FALSE);
            return;
        }
        m_finishing = true;
        auto bmp = m_stitcher.BuildBitmap();
        const wchar_t* error = nullptr;
        if (!bmp) {
            error = L"生成图片失败，请重试";
        } else if (m_finishAction == BarAction::Pin) {
            if (!PinWindow::Create(m_hInst, std::move(bmp), m_rect.left, m_rect.top))
                error = L"贴图失败，请重试";
        } else if (m_finishAction == BarAction::Save || !CopyGdipBitmapToClipboard(m_barWnd, bmp.get())) {
            // 复制失败复用另存为流程。取消或写入失败仍保留整张长图。
            if (!SaveImage(bmp.get()))
                error = m_finishAction == BarAction::Save ? L"未保存，可重试" : L"复制失败，可重试或保存";
        }
        m_finishing = false;
        if (!error) {
            Close();
        } else if (IsActive() && m_hdrPolicy.mode != hdr::ScrollPolicy::Mode::Failed) {
            // 如果另存期间显示布局变化，保留 StopCapture 给出的中断原因。
            m_statusNote = error;
            InvalidateRect(m_barWnd, nullptr, FALSE);
        }
    }

    void HandleBarClick(BarAction act) {
        if (m_finishing) return;
        switch (act) {
            case BarAction::ToggleAuto:
                if (m_autoScroll) {
                    StopAutoScroll();
                    m_statusNote = L"已暂停，可手动下滑";
                    if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
                } else {
                    StartAutoScroll();
                }
                break;
            case BarAction::Pin:
            case BarAction::Save:
            case BarAction::CopyDone: RequestFinish(act); break;
            case BarAction::Cancel:   Close(); break;
        }
    }

    void PaintBuffered(HDC hdc, int w, int h, bool preview) {
        HDC memDC = CreateCompatibleDC(hdc);
        HBITMAP memBmp = memDC ? CreateCompatibleBitmap(hdc, w, h) : nullptr;
        HGDIOBJ old = memBmp ? SelectObject(memDC, memBmp) : nullptr;
        HDC target = old ? memDC : hdc;
        if (preview) PaintPreview(target);
        else PaintControlBar(target);
        if (old) {
            BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
            SelectObject(memDC, old);
        }
        if (memBmp) DeleteObject(memBmp);
        if (memDC) DeleteDC(memDC);
    }

    void PaintControlBar(HDC memDC) {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        // 背景与描边
        Gdiplus::SolidBrush bgBr(Gdiplus::Color(255, 24, 29, 40));
        Gdiplus::Pen bdPen(Gdiplus::Color(255, 56, 189, 248), 1.2f);
        g.FillRectangle(&bgBr, 0, 0, m_barW, m_barH);
        g.DrawRectangle(&bdPen, 0.5f, 0.5f, static_cast<float>(m_barW - 1), static_cast<float>(m_barH - 1));

        // 左侧状态指示点 + 尺寸 + 提示文字
        float dotR = 4.0f * m_scale;
        float dotX = 12.0f * m_scale;
        float statusH = m_vertical ? static_cast<float>(m_barBtns.back().rect.top) : static_cast<float>(m_barH);
        float dotY = statusH * 0.5f;
        Gdiplus::SolidBrush dotBr(m_autoScroll
            ? Gdiplus::Color(255, 52, 211, 153)
            : (m_flashTicks > 0 ? Gdiplus::Color(255, 52, 211, 153) : Gdiplus::Color(255, 56, 189, 248)));
        g.FillEllipse(&dotBr, dotX - dotR, dotY - dotR, dotR * 2, dotR * 2);

        wchar_t infoBuf[128] = {};
        if (m_stitcher.Height() > 0 && (m_vertical || m_statusAreaRight >= 210 * m_scale)) {
            swprintf_s(infoBuf, m_vertical ? L"%d×%d\n%s" : L"%d×%d · %s",
                       m_stitcher.Width(), m_stitcher.Height(), m_statusNote.c_str());
        } else {
            swprintf_s(infoBuf, L"%s", m_statusNote.c_str());
        }

        Gdiplus::FontFamily ff(L"Microsoft YaHei UI");
        Gdiplus::Font infoFont(&ff, 12.0f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush txtBr(Gdiplus::Color(245, 235, 242, 250));
        Gdiplus::StringFormat sfLeft;
        sfLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        sfLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sfLeft.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        sfLeft.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        float textX = dotX + dotR + 8.0f * m_scale;
        float textW = (std::max)(20.0f, static_cast<float>(m_statusAreaRight) - textX);
        g.DrawString(infoBuf, -1, &infoFont, Gdiplus::RectF(textX, 0.5f, textW, statusH), &sfLeft, &txtBr);

        // 右侧按钮
        Gdiplus::Font btnFont(&ff, 11.5f * m_scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        for (int i = 0; i < static_cast<int>(m_barBtns.size()); ++i) {
            const auto& b = m_barBtns[i];
            bool hov = (i == m_hoverBtn);
            Gdiplus::Color fillCol(255, 45, 55, 72);
            Gdiplus::Color textCol(255, 240, 245, 255);

            if (b.action == BarAction::CopyDone) {
                fillCol = hov ? Gdiplus::Color(255, 16, 185, 129) : Gdiplus::Color(255, 5, 150, 105);
            } else if (b.action == BarAction::Cancel) {
                fillCol = hov ? Gdiplus::Color(255, 220, 38, 38) : Gdiplus::Color(255, 75, 40, 48);
                textCol = hov ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 252, 165, 165);
            } else if (b.action == BarAction::ToggleAuto && m_autoScroll) {
                fillCol = hov ? Gdiplus::Color(255, 37, 99, 235) : Gdiplus::Color(255, 29, 78, 216);
            } else if (hov) {
                fillCol = Gdiplus::Color(255, 68, 82, 106);
            }

            Gdiplus::GraphicsPath p;
            AddRoundedRectPath(p, static_cast<float>(b.rect.left), static_cast<float>(b.rect.top),
                               static_cast<float>(RectWidth(b.rect)), static_cast<float>(RectHeight(b.rect)),
                               4.0f * m_scale);
            Gdiplus::SolidBrush br(fillCol);
            Gdiplus::SolidBrush tbr(textCol);
            g.FillPath(&br, &p);
            g.DrawString(b.label, -1, &btnFont,
                         Gdiplus::RectF(static_cast<float>(b.rect.left), static_cast<float>(b.rect.top),
                                        static_cast<float>(RectWidth(b.rect)), static_cast<float>(RectHeight(b.rect))),
                         &sfCenter, &tbr);
        }
    }

    void PaintPreview(HDC memDC) {
        Gdiplus::Graphics g(memDC);
        g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 20, 24, 34));
        g.FillRectangle(&bg, 0, 0, m_previewW, m_previewH);

        int headerH = static_cast<int>(22 * m_scale);
        Gdiplus::FontFamily ff(L"Microsoft YaHei UI");
        Gdiplus::Font hdrFont(&ff, 10.5f * m_scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush hdrTxt(Gdiplus::Color(220, 186, 204, 224));
        Gdiplus::StringFormat sf;
        sf.SetAlignment(Gdiplus::StringAlignmentCenter);
        sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(L"长图预览", -1, &hdrFont,
                     Gdiplus::RectF(0, 0, static_cast<float>(m_previewW), static_cast<float>(headerH)),
                     &sf, &hdrTxt);

        int pad = 4;
        int availW = m_previewW - pad * 2;
        int availH = m_previewH - headerH - pad * 2;

        if (!m_stitcher.Empty() && availW > 8 && availH > 8) {
            int sw = m_stitcher.Width();
            int sh = m_stitcher.Height();

            // 按宽度等比缩放；若缩放后高于预览框，则始终展示最新拼接的底部区域
            float scaleW = static_cast<float>(availW) / static_cast<float>(sw);
            int scaledH = static_cast<int>(std::round(sh * scaleW));
            int drawW = availW;
            int drawH = (std::min)(availH, scaledH);

            int srcY = 0;
            int srcH = sh;
            if (scaledH > availH) {
                srcH = (std::max)(1, static_cast<int>(std::round(availH / scaleW)));
                srcY = (std::max)(0, sh - srcH);
            }

            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = sw;
            bmi.bmiHeader.biHeight = -srcH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            SetStretchBltMode(memDC, HALFTONE);
            StretchDIBits(memDC,
                          pad, headerH + pad, drawW, drawH,
                          0, 0, sw, srcH,
                          m_stitcher.Pixels() + static_cast<size_t>(srcY) * sw,
                          &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        Gdiplus::Pen bd(Gdiplus::Color(255, 56, 189, 248), 1.2f);
        g.DrawRectangle(&bd, 0.5f, 0.5f, static_cast<float>(m_previewW - 1), static_cast<float>(m_previewH - 1));
    }

    static LRESULT CALLBACK BorderWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        ScrollCaptureSession* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<ScrollCaptureSession*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<ScrollCaptureSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (msg == WM_ERASEBKGND) return 1;
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            COLORREF col = (self && self->m_flashTicks > 0) ? RGB(52, 211, 153) : RGB(34, 158, 255);
            HBRUSH br = CreateSolidBrush(col);
            FillRect(hdc, &rc, br);
            DeleteObject(br);
            EndPaint(hwnd, &ps);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    static LRESULT CALLBACK PreviewWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        ScrollCaptureSession* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<ScrollCaptureSession*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<ScrollCaptureSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (msg == WM_ERASEBKGND) return 1;
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (msg == WM_PAINT && self) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            self->PaintBuffered(hdc, self->m_previewW, self->m_previewH, true);
            EndPaint(hwnd, &ps);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    static LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        ScrollCaptureSession* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<ScrollCaptureSession*>(cs->lpCreateParams);
            self->m_barWnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<ScrollCaptureSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->HandleBarMessage(msg, wParam, lParam)
                    : DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT HandleBarMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;

            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;

            case WM_PAINT: {
                PAINTSTRUCT ps;
                HDC hdc = BeginPaint(m_barWnd, &ps);
                PaintBuffered(hdc, m_barW, m_barH, false);
                EndPaint(m_barWnd, &ps);
                return 0;
            }

            case WM_SETCURSOR:
                if (LOWORD(lParam) == HTCLIENT) {
                    SetCursor(LoadCursorW(nullptr, m_hoverBtn >= 0 ? IDC_HAND : IDC_ARROW));
                    return TRUE;
                }
                break;

            case WM_MOUSEMOVE: {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                int prev = m_hoverBtn;
                m_hoverBtn = -1;
                for (int i = 0; i < static_cast<int>(m_barBtns.size()); ++i) {
                    if (PointInRect(pt, m_barBtns[i].rect)) {
                        m_hoverBtn = i;
                        break;
                    }
                }
                if (!m_trackingMouse) {
                    m_trackingMouse = true;
                    TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_barWnd, 0 };
                    TrackMouseEvent(&tme);
                }
                if (prev != m_hoverBtn) {
                    InvalidateRect(m_barWnd, nullptr, FALSE);
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                m_trackingMouse = false;
                m_pressedBtn = -1;
                if (m_hoverBtn != -1) {
                    m_hoverBtn = -1;
                    InvalidateRect(m_barWnd, nullptr, FALSE);
                }
                return 0;

            case WM_LBUTTONDOWN: {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                m_pressedBtn = -1;
                for (int i = 0; i < static_cast<int>(m_barBtns.size()); ++i) {
                    if (PointInRect(pt, m_barBtns[i].rect)) {
                        m_pressedBtn = i;
                        break;
                    }
                }
                return 0;
            }

            case WM_LBUTTONUP: {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                int pressed = m_pressedBtn;
                m_pressedBtn = -1;
                if (pressed >= 0 && pressed < static_cast<int>(m_barBtns.size()) &&
                    PointInRect(pt, m_barBtns[pressed].rect)) {
                    HandleBarClick(m_barBtns[pressed].action);
                }
                return 0;
            }

            case WM_CLOSE:
                if (!m_finishing) Close();
                return 0;
            case WM_DISPLAYCHANGE:
                StopCapture();
                return 0;
            case WM_TIMER: {
                if (IsSaveDialogOpen()) return 0;
                if (wParam == TIMER_INIT_CAPTURE) {
                    KillTimer(m_barWnd, TIMER_INIT_CAPTURE);
                    // Start polling before executing a possible finish action.
                    if (!SetTimer(m_barWnd, TIMER_POLL_CAPTURE, 80, nullptr)) {
                        StopCapture();
                        return 0;
                    }
                    if (m_finishPending) AdvanceFinish();
                    else if (!m_finishing) CaptureAndStitchOnce();
                    return 0;
                }
                if (wParam == TIMER_POLL_CAPTURE || wParam == TIMER_AUTO_SCROLL) {
                    if (m_finishing) return 0;
                    // KillTimer 不会撤回已有的自动滚动消息。
                    if (wParam == TIMER_AUTO_SCROLL && (!m_autoScroll || m_finishPending)) return 0;
                    if (ShouldCancelScroll((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0, m_waitForEscapeRelease)) {
                        Close();
                        return 0;
                    }
                    if (wParam == TIMER_AUTO_SCROLL) {
                        PerformAutoScrollStep();
                    } else if (m_finishPending) {
                        AdvanceFinish();
                    } else if (!m_autoScroll && m_hdrPolicy.mode != hdr::ScrollPolicy::Mode::Failed) {
                        CaptureAndStitchOnce();
                    }
                    return 0;
                }
                if (wParam == TIMER_FLASH) {
                    KillTimer(m_barWnd, TIMER_FLASH);
                    m_flashTicks = 0;
                    InvalidateBorders();
                    if (m_barWnd) InvalidateRect(m_barWnd, nullptr, FALSE);
                    return 0;
                }
                return 0;
            }
        }
        return DefWindowProcW(m_barWnd, msg, wParam, lParam);
    }

    HINSTANCE m_hInst = nullptr;
    HWND m_borderWnds[4] = {};
    HWND m_barWnd = nullptr;
    HWND m_previewWnd = nullptr;

    RECT m_rect = {};
    float m_scale = 1.0f;
    bool m_vertical = false;
    int m_skipTop = 0;
    int m_barW = 0;
    int m_barH = 0;
    int m_statusAreaRight = 0;
    int m_previewW = 0;
    int m_previewH = 0;

    HDC m_capDC = nullptr;
    HBITMAP m_capBmp = nullptr;
    HGDIOBJ m_capOld = nullptr;
    void* m_capBits = nullptr;

    hdr::Session m_hdrSession;
    hdr::ScrollPolicy m_hdrPolicy;
    ULONGLONG m_hdrDeadline = 0;
    bool m_finishPending = false;
    bool m_finishing = false;
    bool m_waitForEscapeRelease = false;
    BarAction m_finishAction = BarAction::CopyDone;
    ScrollStitcher m_stitcher;
    std::vector<BarButton> m_barBtns;
    int m_hoverBtn = -1;
    int m_pressedBtn = -1;
    bool m_trackingMouse = false;
    bool m_autoScroll = false;
    int m_noChangeCount = 0;
    int m_autoFailCount = 0;
    int m_autoWheelNotches = 2;
    int m_lastStitchDy = 0;
    int m_flashTicks = 0;
    std::wstring m_statusNote;
};

} // namespace snap
