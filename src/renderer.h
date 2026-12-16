#pragma once

#include "common.h"

namespace snap {

// ============================================================
// 标注渲染（同时支持全屏实时预览 offset=(0,0) 与裁剪导出 offset=(sel.left, sel.top)）
// ============================================================
inline void DrawMosaicBlock(Gdiplus::Graphics& g, const ScreenCaptureData& screen,
                            int bx, int by, int blockSize, int ox, int oy) {
    if (!screen.HasPixels()) return;
    int x0 = bx * blockSize;
    int y0 = by * blockSize;
    int x1 = (std::min)(x0 + blockSize, screen.vw);
    int y1 = (std::min)(y0 + blockSize, screen.vh);
    if (x0 >= screen.vw || y0 >= screen.vh || x1 <= x0 || y1 <= y0) return;

    uint64_t sumR = 0, sumG = 0, sumB = 0, cnt = 0;
    for (int y = y0; y < y1; ++y) {
        const uint32_t* row = screen.pixels + static_cast<size_t>(y) * screen.vw;
        for (int x = x0; x < x1; ++x) {
            uint32_t px = row[x];
            sumB += (px & 0xFF);
            sumG += ((px >> 8) & 0xFF);
            sumR += ((px >> 16) & 0xFF);
            ++cnt;
        }
    }
    if (cnt == 0) return;
    Gdiplus::SolidBrush br(Gdiplus::Color(255,
                                          static_cast<BYTE>(sumR / cnt),
                                          static_cast<BYTE>(sumG / cnt),
                                          static_cast<BYTE>(sumB / cnt)));
    g.FillRectangle(&br, x0 - ox, y0 - oy, x1 - x0, y1 - y0);
}

inline void DrawAnnotation(Gdiplus::Graphics& g, const Annotation& a,
                           const ScreenCaptureData& screen, int ox, int oy) {
    switch (a.type) {
        case ToolType::Rect: {
            RECT r = NormalizeRect(a.start, a.end);
            if (RectWidth(r) < 1 && RectHeight(r) < 1) break;
            Gdiplus::Pen pen(ToGdipColor(a.color), static_cast<Gdiplus::REAL>(a.strokeWidth));
            pen.SetLineJoin(Gdiplus::LineJoinMiter);
            g.DrawRectangle(&pen, r.left - ox, r.top - oy, RectWidth(r), RectHeight(r));
            break;
        }
        case ToolType::Ellipse: {
            RECT r = NormalizeRect(a.start, a.end);
            if (RectWidth(r) < 1 && RectHeight(r) < 1) break;
            Gdiplus::Pen pen(ToGdipColor(a.color), static_cast<Gdiplus::REAL>(a.strokeWidth));
            g.DrawEllipse(&pen, r.left - ox, r.top - oy, RectWidth(r), RectHeight(r));
            break;
        }
        case ToolType::Arrow: {
            float x1 = static_cast<float>(a.start.x - ox);
            float y1 = static_cast<float>(a.start.y - oy);
            float x2 = static_cast<float>(a.end.x - ox);
            float y2 = static_cast<float>(a.end.y - oy);
            float dx = x2 - x1, dy = y2 - y1;
            float len = std::sqrt(dx * dx + dy * dy);
            if (len < 3.0f) break;

            float ux = dx / len, uy = dy / len;
            float px = -uy, py = ux;

            float headLen = (std::min)(len * 0.55f, static_cast<float>(a.strokeWidth) * 3.8f + 9.0f);
            float headHalfW = headLen * 0.44f;
            float tailHalfW = (std::max)(1.0f, static_cast<float>(a.strokeWidth) * 0.28f);
            float neckHalfW = static_cast<float>(a.strokeWidth) * 0.65f + 1.2f;
            float neckDist = len - headLen * 0.78f;

            Gdiplus::PointF pts[7] = {
                { x1 + px * tailHalfW, y1 + py * tailHalfW },
                { x1 + ux * neckDist + px * neckHalfW, y1 + uy * neckDist + py * neckHalfW },
                { x1 + ux * (len - headLen) + px * headHalfW, y1 + uy * (len - headLen) + py * headHalfW },
                { x2, y2 },
                { x1 + ux * (len - headLen) - px * headHalfW, y1 + uy * (len - headLen) - py * headHalfW },
                { x1 + ux * neckDist - px * neckHalfW, y1 + uy * neckDist - py * neckHalfW },
                { x1 - px * tailHalfW, y1 - py * tailHalfW },
            };
            Gdiplus::SolidBrush br(ToGdipColor(a.color));
            g.FillPolygon(&br, pts, 7);
            break;
        }
        case ToolType::Pen:
        case ToolType::Highlight: {
            if (a.points.empty()) break;
            bool hi = (a.type == ToolType::Highlight);
            BYTE alpha = hi ? 105 : 255;
            float width = hi ? static_cast<float>(a.strokeWidth * 3 + 6) : static_cast<float>(a.strokeWidth);
            if (a.points.size() == 1) {
                Gdiplus::SolidBrush br(ToGdipColor(a.color, alpha));
                float r = width * 0.5f;
                g.FillEllipse(&br, a.points[0].x - ox - r, a.points[0].y - oy - r, width, width);
            } else {
                std::vector<Gdiplus::PointF> pts;
                pts.reserve(a.points.size());
                for (const auto& pt : a.points) {
                    pts.push_back(Gdiplus::PointF(static_cast<float>(pt.x - ox),
                                                  static_cast<float>(pt.y - oy)));
                }
                Gdiplus::Pen pen(ToGdipColor(a.color, alpha), width);
                pen.SetStartCap(Gdiplus::LineCapRound);
                pen.SetEndCap(Gdiplus::LineCapRound);
                pen.SetLineJoin(Gdiplus::LineJoinRound);
                g.DrawLines(&pen, pts.data(), static_cast<INT>(pts.size()));
            }
            break;
        }
        case ToolType::Mosaic: {
            if (a.points.empty()) break;
            int blockSize = (std::max)(6, a.strokeWidth);
            int radiusBlocks = 1; // 每次覆盖约 (2*r+1) 块宽度
            auto prevMode = g.GetSmoothingMode();
            g.SetSmoothingMode(Gdiplus::SmoothingModeNone);

            // 去重已绘制的网格块，大幅提升性能
            std::vector<uint64_t> drawn;
            drawn.reserve(a.points.size() * 6);
            auto tryPaint = [&](int bx, int by) {
                if (bx < 0 || by < 0) return;
                uint64_t key = (static_cast<uint64_t>(bx) << 32) | static_cast<uint32_t>(by);
                for (uint64_t k : drawn) {
                    if (k == key) return;
                }
                drawn.push_back(key);
                DrawMosaicBlock(g, screen, bx, by, blockSize, ox, oy);
            };

            for (size_t i = 0; i < a.points.size(); ++i) {
                POINT p0 = a.points[i];
                POINT p1 = (i + 1 < a.points.size()) ? a.points[i + 1] : p0;
                int dist = (std::max)(std::abs(p1.x - p0.x), std::abs(p1.y - p0.y));
                int steps = (std::max)(1, dist / (std::max)(1, blockSize / 2));
                for (int s = 0; s <= steps; ++s) {
                    int px = p0.x + (p1.x - p0.x) * s / steps;
                    int py = p0.y + (p1.y - p0.y) * s / steps;
                    int cx = px / blockSize;
                    int cy = py / blockSize;
                    for (int dy = -radiusBlocks; dy <= radiusBlocks; ++dy) {
                        for (int dx = -radiusBlocks; dx <= radiusBlocks; ++dx) {
                            tryPaint(cx + dx, cy + dy);
                        }
                    }
                }
            }
            g.SetSmoothingMode(prevMode);
            break;
        }
        case ToolType::Step: {
            float radius = static_cast<float>(a.strokeWidth * 2 + 10);
            float cx = static_cast<float>(a.start.x - ox);
            float cy = static_cast<float>(a.start.y - oy);

            // 轻微投影
            Gdiplus::SolidBrush shadow(Gdiplus::Color(80, 0, 0, 0));
            g.FillEllipse(&shadow, cx - radius + 1.5f, cy - radius + 2.0f, radius * 2, radius * 2);

            // 主圆形 + 白色描边
            Gdiplus::SolidBrush fill(ToGdipColor(a.color));
            Gdiplus::Pen border(Gdiplus::Color(255, 255, 255, 255), 2.0f);
            g.FillEllipse(&fill, cx - radius, cy - radius, radius * 2, radius * 2);
            g.DrawEllipse(&border, cx - radius, cy - radius, radius * 2, radius * 2);

            // 居中数字
            wchar_t numBuf[16] = {};
            swprintf_s(numBuf, L"%d", a.stepNumber);
            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font font(&ff, radius * 0.95f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::SolidBrush txtBr(Gdiplus::Color(255, 255, 255, 255));
            Gdiplus::RectF rf(cx - radius, cy - radius + 0.5f, radius * 2, radius * 2);
            g.DrawString(numBuf, -1, &font, rf, &sf, &txtBr);
            break;
        }
        case ToolType::Text: {
            if (a.text.empty()) break;
            Gdiplus::FontFamily ff(L"Microsoft YaHei UI");
            Gdiplus::Font font(&ff, static_cast<Gdiplus::REAL>(a.fontSize),
                               Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            auto prevHint = g.GetTextRenderingHint();
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

            // 极淡阴影提高浅色/深色背景下的可读性
            Gdiplus::SolidBrush shadow(Gdiplus::Color(110, 0, 0, 0));
            Gdiplus::SolidBrush br(ToGdipColor(a.color));
            float tx = static_cast<float>(a.start.x - ox);
            float ty = static_cast<float>(a.start.y - oy);
            g.DrawString(a.text.c_str(), -1, &font, Gdiplus::PointF(tx + 1.0f, ty + 1.0f), &shadow);
            g.DrawString(a.text.c_str(), -1, &font, Gdiplus::PointF(tx, ty), &br);
            g.SetTextRenderingHint(prevHint);
            break;
        }
        default:
            break;
    }
}

// 将选区 + 所有标注合成为独立的 Gdiplus::Bitmap
inline std::unique_ptr<Gdiplus::Bitmap> RenderFinalBitmap(
    const ScreenCaptureData& screen,
    const RECT& selRect,
    const std::vector<Annotation>& annotations) {
    int w = RectWidth(selRect);
    int h = RectHeight(selRect);
    if (w <= 0 || h <= 0 || !screen.HasPixels()) return nullptr;

    auto bmp = std::make_unique<Gdiplus::Bitmap>(w, h, PixelFormat32bppARGB);
    if (bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;

    // 直接拷贝选区原图像素（比 GDI BitBlt 更快更精准）
    Gdiplus::Rect lockRc(0, 0, w, h);
    Gdiplus::BitmapData bd = {};
    if (bmp->LockBits(&lockRc, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
        auto* dstBase = static_cast<uint8_t*>(bd.Scan0);
        for (int y = 0; y < h; ++y) {
            int sy = (std::max)(0, (std::min)(static_cast<int>(selRect.top) + y, screen.vh - 1));
            auto* dstRow = reinterpret_cast<uint32_t*>(dstBase + static_cast<size_t>(y) * bd.Stride);
            const uint32_t* srcRow = screen.pixels + static_cast<size_t>(sy) * screen.vw;
            for (int x = 0; x < w; ++x) {
                int sx = (std::max)(0, (std::min)(static_cast<int>(selRect.left) + x, screen.vw - 1));
                dstRow[x] = srcRow[sx] | 0xFF000000u;
            }
        }
        bmp->UnlockBits(&bd);
    }

    // 叠加全部标注（自动裁剪在选区范围内）
    Gdiplus::Graphics g(bmp.get());
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetClip(Gdiplus::Rect(0, 0, w, h));
    for (const auto& a : annotations) {
        DrawAnnotation(g, a, screen, selRect.left, selRect.top);
    }
    return bmp;
}

// ============================================================
// 标注二次编辑：几何边界、命中检测、手柄与平移
// ============================================================
enum class AnnHandle {
    None = 0,
    Move,
    Start,
    End,
    TL, T, TR, R, BR, B, BL, L
};

inline float PointToSegmentDistSq(POINT p, POINT a, POINT b) {
    float vx = static_cast<float>(b.x - a.x);
    float vy = static_cast<float>(b.y - a.y);
    float wx = static_cast<float>(p.x - a.x);
    float wy = static_cast<float>(p.y - a.y);
    float lenSq = vx * vx + vy * vy;
    if (lenSq < 1e-4f) {
        return wx * wx + wy * wy;
    }
    float t = (wx * vx + wy * vy) / lenSq;
    if (t < 0.0f) t = 0.0f;
    else if (t > 1.0f) t = 1.0f;
    float px = static_cast<float>(a.x) + t * vx - static_cast<float>(p.x);
    float py = static_cast<float>(a.y) + t * vy - static_cast<float>(p.y);
    return px * px + py * py;
}

inline RECT MeasureTextAnnotationRect(const Annotation& a, Gdiplus::Graphics* existingG = nullptr) {
    if (a.text.empty()) {
        return { a.start.x, a.start.y, a.start.x, a.start.y };
    }
    Gdiplus::FontFamily ff(L"Microsoft YaHei UI");
    Gdiplus::Font font(ff.IsAvailable() ? &ff : Gdiplus::FontFamily::GenericSansSerif(),
                       static_cast<Gdiplus::REAL>((std::max)(8, a.fontSize)),
                       Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::RectF bounds(0, 0, 0, 0);
    if (existingG) {
        existingG->MeasureString(a.text.c_str(), -1, &font, Gdiplus::PointF(0, 0), &bounds);
    } else {
        Gdiplus::Bitmap probe(1, 1, PixelFormat32bppARGB);
        Gdiplus::Graphics pg(&probe);
        pg.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        pg.MeasureString(a.text.c_str(), -1, &font, Gdiplus::PointF(0, 0), &bounds);
    }
    int w = (std::max)(16, static_cast<int>(std::ceil(bounds.Width)));
    int h = (std::max)((std::max)(16, a.fontSize), static_cast<int>(std::ceil(bounds.Height)));
    return { a.start.x, a.start.y, a.start.x + w, a.start.y + h };
}

inline RECT GetAnnotationBounds(const Annotation& a, Gdiplus::Graphics* existingG = nullptr) {
    switch (a.type) {
        case ToolType::Rect:
        case ToolType::Ellipse:
        case ToolType::Arrow:
            return NormalizeRect(a.start, a.end);
        case ToolType::Step: {
            int rad = a.strokeWidth * 2 + 10;
            return { a.start.x - rad, a.start.y - rad, a.start.x + rad, a.start.y + rad };
        }
        case ToolType::Text:
            return MeasureTextAnnotationRect(a, existingG);
        case ToolType::Pen:
        case ToolType::Highlight:
        case ToolType::Mosaic: {
            if (a.points.empty()) return { a.start.x, a.start.y, a.start.x, a.start.y };
            LONG minX = a.points[0].x, maxX = a.points[0].x;
            LONG minY = a.points[0].y, maxY = a.points[0].y;
            for (const auto& pt : a.points) {
                if (pt.x < minX) minX = pt.x;
                if (pt.x > maxX) maxX = pt.x;
                if (pt.y < minY) minY = pt.y;
                if (pt.y > maxY) maxY = pt.y;
            }
            int pad = 0;
            if (a.type == ToolType::Highlight) {
                pad = (a.strokeWidth * 3 + 6) / 2;
            } else if (a.type == ToolType::Mosaic) {
                pad = (std::max)(6, a.strokeWidth) * 3 / 2;
            } else {
                pad = (std::max)(2, a.strokeWidth / 2);
            }
            return { minX - pad, minY - pad, maxX + pad, maxY + pad };
        }
        default:
            return { 0, 0, 0, 0 };
    }
}

inline void GetAnnotationHandles(const Annotation& a, std::vector<std::pair<AnnHandle, POINT>>& out) {
    out.clear();
    if (a.type == ToolType::Arrow) {
        out.push_back({ AnnHandle::Start, a.start });
        out.push_back({ AnnHandle::End, a.end });
    } else if (a.type == ToolType::Rect || a.type == ToolType::Ellipse) {
        RECT r = NormalizeRect(a.start, a.end);
        int l = r.left, t = r.top, ri = r.right, b = r.bottom;
        int mx = (l + ri) / 2, my = (t + b) / 2;
        out.push_back({ AnnHandle::TL, { l, t } });
        out.push_back({ AnnHandle::T,  { mx, t } });
        out.push_back({ AnnHandle::TR, { ri, t } });
        out.push_back({ AnnHandle::R,  { ri, my } });
        out.push_back({ AnnHandle::BR, { ri, b } });
        out.push_back({ AnnHandle::B,  { mx, b } });
        out.push_back({ AnnHandle::BL, { l, b } });
        out.push_back({ AnnHandle::L,  { l, my } });
    }
}

inline AnnHandle HitTestAnnotationHandle(const Annotation& a, POINT pt, float scale) {
    std::vector<std::pair<AnnHandle, POINT>> handles;
    GetAnnotationHandles(a, handles);
    if (handles.empty()) return AnnHandle::None;
    int tol = (std::max)(7, static_cast<int>(std::lround(7.5f * scale)));
    for (const auto& kv : handles) {
        if (std::abs(pt.x - kv.second.x) <= tol && std::abs(pt.y - kv.second.y) <= tol) {
            return kv.first;
        }
    }
    return AnnHandle::None;
}

inline bool HitTestAnnotationBody(const Annotation& a, POINT pt, float scale) {
    switch (a.type) {
        case ToolType::Rect: {
            RECT r = NormalizeRect(a.start, a.end);
            int tol = (std::max)(static_cast<int>(std::lround(6.0f * scale)), a.strokeWidth / 2 + 4);
            RECT outer = { r.left - tol, r.top - tol, r.right + tol, r.bottom + tol };
            if (!PointInRect(pt, outer)) return false;
            if (RectWidth(r) <= tol * 2 || RectHeight(r) <= tol * 2) return true;
            RECT inner = { r.left + tol, r.top + tol, r.right - tol, r.bottom - tol };
            return !PointInRect(pt, inner);
        }
        case ToolType::Ellipse: {
            RECT r = NormalizeRect(a.start, a.end);
            float tol = (std::max)(6.0f * scale, a.strokeWidth * 0.5f + 4.0f);
            float rx = RectWidth(r) * 0.5f;
            float ry = RectHeight(r) * 0.5f;
            float cx = (r.left + r.right) * 0.5f;
            float cy = (r.top + r.bottom) * 0.5f;
            float dx = static_cast<float>(pt.x) - cx;
            float dy = static_cast<float>(pt.y) - cy;
            if (rx < 1.0f || ry < 1.0f) {
                return PointToSegmentDistSq(pt, { r.left, r.top }, { r.right, r.bottom }) <= tol * tol;
            }
            float ox = rx + tol, oy = ry + tol;
            float outVal = (dx * dx) / (ox * ox) + (dy * dy) / (oy * oy);
            if (outVal > 1.0f) return false;
            if (rx <= tol || ry <= tol) return true;
            float ix = rx - tol, iy = ry - tol;
            float inVal = (dx * dx) / (ix * ix) + (dy * dy) / (iy * iy);
            return inVal >= 1.0f;
        }
        case ToolType::Arrow: {
            float dx = static_cast<float>(a.end.x - a.start.x);
            float dy = static_cast<float>(a.end.y - a.start.y);
            float len = std::sqrt(dx * dx + dy * dy);
            float shaftTol = (std::max)(7.0f * scale, static_cast<float>(a.strokeWidth) * 1.2f + 4.0f);
            if (PointToSegmentDistSq(pt, a.start, a.end) <= shaftTol * shaftTol) {
                return true;
            }
            if (len >= 3.0f) {
                float headLen = (std::min)(len * 0.55f, static_cast<float>(a.strokeWidth) * 3.8f + 9.0f);
                float headHalfW = headLen * 0.44f;
                float ux = dx / len, uy = dy / len;
                POINT headBase = {
                    static_cast<LONG>(std::lround(a.end.x - ux * headLen * 0.65f)),
                    static_cast<LONG>(std::lround(a.end.y - uy * headLen * 0.65f))
                };
                float headTol = headHalfW + 4.0f * scale;
                if (PointToSegmentDistSq(pt, headBase, a.end) <= headTol * headTol) {
                    return true;
                }
            }
            return false;
        }
        case ToolType::Step: {
            float radius = static_cast<float>(a.strokeWidth * 2 + 10) + 3.0f * scale;
            float dx = static_cast<float>(pt.x - a.start.x);
            float dy = static_cast<float>(pt.y - a.start.y);
            return (dx * dx + dy * dy) <= radius * radius;
        }
        case ToolType::Text: {
            if (a.text.empty()) return false;
            RECT r = MeasureTextAnnotationRect(a);
            int pad = (std::max)(4, static_cast<int>(std::lround(4.0f * scale)));
            RECT hit = { r.left - pad, r.top - pad, r.right + pad, r.bottom + pad };
            return PointInRect(pt, hit);
        }
        case ToolType::Pen:
        case ToolType::Highlight:
        case ToolType::Mosaic: {
            if (a.points.empty()) return false;
            float tol = 0.0f;
            if (a.type == ToolType::Highlight) {
                float w = static_cast<float>(a.strokeWidth * 3 + 6);
                tol = (std::max)(8.0f * scale, w * 0.5f + 4.0f * scale);
            } else if (a.type == ToolType::Mosaic) {
                tol = static_cast<float>((std::max)(6, a.strokeWidth)) * 1.5f;
            } else {
                tol = (std::max)(6.0f * scale, a.strokeWidth * 0.5f + 4.0f * scale);
            }
            float tolSq = tol * tol;
            if (a.points.size() == 1) {
                float dx = static_cast<float>(pt.x - a.points[0].x);
                float dy = static_cast<float>(pt.y - a.points[0].y);
                return (dx * dx + dy * dy) <= tolSq;
            }
            for (size_t i = 0; i + 1 < a.points.size(); ++i) {
                if (PointToSegmentDistSq(pt, a.points[i], a.points[i + 1]) <= tolSq) {
                    return true;
                }
            }
            return false;
        }
        default:
            return false;
    }
}

inline void TranslateAnnotation(Annotation& a, int dx, int dy) {
    a.start.x += dx;
    a.start.y += dy;
    a.end.x += dx;
    a.end.y += dy;
    for (auto& pt : a.points) {
        pt.x += dx;
        pt.y += dy;
    }
}

inline void DrawAnnotationSelection(Gdiplus::Graphics& g, const Annotation& a, bool isSelected, float scale) {
    Gdiplus::Color accent = isSelected
        ? Gdiplus::Color(255, 34, 158, 255)
        : Gdiplus::Color(185, 56, 189, 248);

    if (a.type == ToolType::Step) {
        float rad = static_cast<float>(a.strokeWidth * 2 + 10) + 3.5f * scale;
        float cx = static_cast<float>(a.start.x);
        float cy = static_cast<float>(a.start.y);
        Gdiplus::Pen ringPen(accent, (isSelected ? 2.2f : 1.6f) * scale);
        if (!isSelected) ringPen.SetDashStyle(Gdiplus::DashStyleDash);
        g.DrawEllipse(&ringPen, cx - rad, cy - rad, rad * 2.0f, rad * 2.0f);
        return;
    }

    if (a.type == ToolType::Arrow) {
        Gdiplus::Pen guidePen(Gdiplus::Color(isSelected ? 210 : 140, 255, 255, 255), 1.2f * scale);
        guidePen.SetDashStyle(Gdiplus::DashStyleDash);
        g.DrawLine(&guidePen,
                   static_cast<float>(a.start.x), static_cast<float>(a.start.y),
                   static_cast<float>(a.end.x), static_cast<float>(a.end.y));
        if (isSelected) {
            float hr = 4.8f * scale;
            Gdiplus::SolidBrush hFill(Gdiplus::Color(255, 255, 255, 255));
            Gdiplus::Pen hBorder(accent, 2.0f * scale);
            POINT pts[2] = { a.start, a.end };
            for (const auto& hp : pts) {
                g.FillEllipse(&hFill, hp.x - hr, hp.y - hr, hr * 2.0f, hr * 2.0f);
                g.DrawEllipse(&hBorder, hp.x - hr, hp.y - hr, hr * 2.0f, hr * 2.0f);
            }
        } else {
            float hr = 3.5f * scale;
            Gdiplus::Pen hBorder(accent, 1.5f * scale);
            g.DrawEllipse(&hBorder, a.start.x - hr, a.start.y - hr, hr * 2.0f, hr * 2.0f);
            g.DrawEllipse(&hBorder, a.end.x - hr, a.end.y - hr, hr * 2.0f, hr * 2.0f);
        }
        return;
    }

    RECT r = GetAnnotationBounds(a, &g);
    float pad = (a.type == ToolType::Rect || a.type == ToolType::Ellipse)
        ? 0.0f
        : 3.0f * scale;
    float x = static_cast<float>(r.left) - pad;
    float y = static_cast<float>(r.top) - pad;
    float w = static_cast<float>(RectWidth(r)) + pad * 2.0f;
    float h = static_cast<float>(RectHeight(r)) + pad * 2.0f;

    Gdiplus::Pen boxPen(accent, (isSelected ? 1.5f : 1.2f) * scale);
    boxPen.SetDashStyle(Gdiplus::DashStyleDash);
    g.DrawRectangle(&boxPen, x, y, w, h);

    if (isSelected) {
        std::vector<std::pair<AnnHandle, POINT>> handles;
        GetAnnotationHandles(a, handles);
        if (!handles.empty()) {
            float hr = 4.2f * scale;
            Gdiplus::SolidBrush hFill(Gdiplus::Color(255, 255, 255, 255));
            Gdiplus::Pen hBorder(accent, 1.8f * scale);
            for (const auto& kv : handles) {
                g.FillEllipse(&hFill, kv.second.x - hr, kv.second.y - hr, hr * 2.0f, hr * 2.0f);
                g.DrawEllipse(&hBorder, kv.second.x - hr, kv.second.y - hr, hr * 2.0f, hr * 2.0f);
            }
        }
    }
}

// ============================================================
// 圆角矩形路径辅助
// ============================================================
inline void AddRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

// ============================================================
// 绘制像素级放大镜与取色器
// ============================================================
inline void DrawMagnifier(Gdiplus::Graphics& g, const ScreenCaptureData& screen,
                          POINT cursorLocal, float scale, bool rgbFormat = false) {
    const int gridCount = 11; // 11x11 采样
    const int cellPx = (std::max)(8, static_cast<int>(std::lround(12.0f * scale)));
    const int viewW = gridCount * cellPx;
    const int viewH = gridCount * cellPx;
    const int infoH = static_cast<int>(std::lround(58.0f * scale));
    const int boxW = viewW;
    const int boxH = viewH + infoH;
    const int offset = static_cast<int>(20 * scale);

    int bx = cursorLocal.x + offset;
    int by = cursorLocal.y + offset;
    if (bx + boxW + 8 > screen.vw) bx = cursorLocal.x - boxW - offset;
    if (by + boxH + 8 > screen.vh) by = cursorLocal.y - boxH - offset;
    bx = (std::max)(8, (std::min)(bx, screen.vw - boxW - 8));
    by = (std::max)(8, (std::min)(by, screen.vh - boxH - 8));

    // 外框阴影
    Gdiplus::SolidBrush shadowBr(Gdiplus::Color(110, 0, 0, 0));
    g.FillRectangle(&shadowBr, bx + 2, by + 3, boxW, boxH);

    // 放大格绘制（关闭平滑保证像素锐利）
    auto prevMode = g.GetSmoothingMode();
    g.SetSmoothingMode(Gdiplus::SmoothingModeNone);
    int half = gridCount / 2;
    for (int gy = 0; gy < gridCount; ++gy) {
        for (int gx = 0; gx < gridCount; ++gx) {
            uint32_t px = screen.GetPixelSafe(cursorLocal.x + gx - half, cursorLocal.y + gy - half);
            Gdiplus::SolidBrush cellBr(Gdiplus::Color(255,
                                                      static_cast<BYTE>((px >> 16) & 0xFF),
                                                      static_cast<BYTE>((px >> 8) & 0xFF),
                                                      static_cast<BYTE>(px & 0xFF)));
            g.FillRectangle(&cellBr, bx + gx * cellPx, by + gy * cellPx, cellPx, cellPx);
        }
    }

    // 细网格线
    Gdiplus::Pen gridPen(Gdiplus::Color(60, 128, 128, 128), 1.0f);
    for (int i = 1; i < gridCount; ++i) {
        g.DrawLine(&gridPen, bx + i * cellPx, by, bx + i * cellPx, by + viewH);
        g.DrawLine(&gridPen, bx, by + i * cellPx, bx + viewW, by + i * cellPx);
    }

    // 中心十字与中心像素高亮框
    int midX = bx + half * cellPx;
    int midY = by + half * cellPx;
    Gdiplus::Pen crossPen(Gdiplus::Color(220, 0, 174, 255), 1.5f);
    g.DrawRectangle(&crossPen, midX, midY, cellPx, cellPx);

    // 信息区背景
    Gdiplus::SolidBrush infoBg(Gdiplus::Color(235, 24, 28, 36));
    g.FillRectangle(&infoBg, bx, by + viewH, boxW, infoH);

    // 边框
    Gdiplus::Pen borderPen(Gdiplus::Color(200, 255, 255, 255), 1.0f);
    g.DrawRectangle(&borderPen, bx, by, boxW, boxH);

    g.SetSmoothingMode(prevMode);

    // 文本信息：坐标 + 色值 + 独立提示行（严格限制在信息区宽度内，绝不溢出）
    uint32_t cpx = screen.GetPixelSafe(cursorLocal.x, cursorLocal.y);
    int r = (cpx >> 16) & 0xFF;
    int gr = (cpx >> 8) & 0xFF;
    int b = cpx & 0xFF;

    wchar_t line1[64] = {}, line2[64] = {};
    swprintf_s(line1, L"POS (%d, %d)", cursorLocal.x, cursorLocal.y);
    if (rgbFormat) {
        swprintf_s(line2, L"rgb(%d,%d,%d)", r, gr, b);
    } else {
        swprintf_s(line2, L"#%02X%02X%02X", r, gr, b);
    }

    Gdiplus::FontFamily monoFF(L"Consolas");
    Gdiplus::Font monoFont(&monoFF, 11.0f * scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::FontFamily uiFF(L"Microsoft YaHei UI");
    Gdiplus::Font hintFont(&uiFF, 10.5f * scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

    Gdiplus::SolidBrush txtBr(Gdiplus::Color(240, 235, 240, 248));
    Gdiplus::SolidBrush hintBr(Gdiplus::Color(200, 156, 163, 175));
    Gdiplus::SolidBrush swatchBr(Gdiplus::Color(255, static_cast<BYTE>(r), static_cast<BYTE>(gr), static_cast<BYTE>(b)));

    Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    const float pad = 7.0f * scale;
    const float innerW = static_cast<float>(boxW) - pad * 2.0f;
    const float infoTop = static_cast<float>(by + viewH);

    // 第 1 行：坐标
    g.DrawString(line1, -1, &monoFont,
                 Gdiplus::RectF(bx + pad, infoTop + 4.0f * scale, innerW, 16.0f * scale), &sf, &txtBr);

    // 第 2 行：色块 + HEX 色值
    const int swSz = static_cast<int>(std::lround(10.0f * scale));
    const float row2Y = infoTop + 21.0f * scale;
    const int swY = static_cast<int>(std::lround(row2Y + (16.0f * scale - swSz) * 0.5f));
    g.FillRectangle(&swatchBr, static_cast<int>(std::lround(bx + pad)), swY, swSz, swSz);
    g.DrawRectangle(&borderPen, static_cast<int>(std::lround(bx + pad)), swY, swSz, swSz);

    const float hexX = bx + pad + swSz + 6.0f * scale;
    g.DrawString(line2, -1, &monoFont,
                 Gdiplus::RectF(hexX, row2Y, (std::max)(0.0f, bx + boxW - pad - hexX), 16.0f * scale), &sf, &txtBr);

    // 第 3 行：按 C 复制 / Shift 切换格式
    g.DrawString(rgbFormat ? L"C 复制 · Shift 切HEX" : L"C 复制 · Shift 切RGB", -1, &hintFont,
                 Gdiplus::RectF(bx + pad, infoTop + 38.0f * scale, innerW, 16.0f * scale), &sf, &hintBr);
}

// ============================================================
// 高清矢量工具栏图标绘制
// ============================================================
enum class ToolbarAction {
    ToolRect,
    ToolEllipse,
    ToolArrow,
    ToolPen,
    ToolHighlight,
    ToolMosaic,
    ToolStep,
    ToolText,
    Undo,
    Redo,
    ScrollCapture,
    Ocr,
    Pin,
    Save,
    Cancel,
    CopyDone
};

inline void DrawToolbarIcon(Gdiplus::Graphics& g, ToolbarAction act,
                            float cx, float cy, float s, Gdiplus::Color col) {
    Gdiplus::Pen pen(col, (std::max)(1.5f, 1.8f * s));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::SolidBrush br(col);

    switch (act) {
        case ToolbarAction::ToolRect:
            g.DrawRectangle(&pen, cx - 7 * s, cy - 5.5f * s, 14 * s, 11 * s);
            break;
        case ToolbarAction::ToolEllipse:
            g.DrawEllipse(&pen, cx - 7 * s, cy - 5.5f * s, 14 * s, 11 * s);
            break;
        case ToolbarAction::ToolArrow: {
            g.DrawLine(&pen, cx - 6.5f * s, cy + 6.5f * s, cx + 5.5f * s, cy - 5.5f * s);
            g.DrawLine(&pen, cx + 6 * s, cy - 6 * s, cx + 0.5f * s, cy - 5.5f * s);
            g.DrawLine(&pen, cx + 6 * s, cy - 6 * s, cx + 5.5f * s, cy - 0.5f * s);
            break;
        }
        case ToolbarAction::ToolPen: {
            Gdiplus::PointF pts[4] = {
                { cx - 7 * s, cy + 5 * s },
                { cx - 2 * s, cy - 5 * s },
                { cx + 2 * s, cy + 4 * s },
                { cx + 7 * s, cy - 4 * s },
            };
            g.DrawCurve(&pen, pts, 4, 0.5f);
            break;
        }
        case ToolbarAction::ToolHighlight: {
            Gdiplus::Pen thickPen(col, 3.6f * s);
            thickPen.SetStartCap(Gdiplus::LineCapFlat);
            thickPen.SetEndCap(Gdiplus::LineCapFlat);
            g.DrawLine(&thickPen, cx - 6 * s, cy + 3 * s, cx + 4 * s, cy - 5 * s);
            g.DrawLine(&pen, cx - 7 * s, cy + 6.5f * s, cx + 7 * s, cy + 6.5f * s);
            break;
        }
        case ToolbarAction::ToolMosaic: {
            float b = 4.2f * s;
            float ox = cx - 1.5f * b, oy = cy - 1.5f * b;
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    if ((r + c) % 2 == 0) {
                        g.FillRectangle(&br, ox + c * b, oy + r * b, b - 0.6f, b - 0.6f);
                    } else {
                        Gdiplus::SolidBrush dim(Gdiplus::Color(90, col.GetR(), col.GetG(), col.GetB()));
                        g.FillRectangle(&dim, ox + c * b, oy + r * b, b - 0.6f, b - 0.6f);
                    }
                }
            }
            break;
        }
        case ToolbarAction::ToolStep: {
            g.DrawEllipse(&pen, cx - 7 * s, cy - 7 * s, 14 * s, 14 * s);
            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font font(&ff, 10.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            g.DrawString(L"1", -1, &font, Gdiplus::RectF(cx - 7 * s, cy - 6.5f * s, 14 * s, 14 * s), &sf, &br);
            break;
        }
        case ToolbarAction::ToolText: {
            Gdiplus::FontFamily ff(L"Georgia");
            Gdiplus::Font font(&ff, 15.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            g.DrawString(L"A", -1, &font, Gdiplus::RectF(cx - 8 * s, cy - 8 * s, 16 * s, 16 * s), &sf, &br);
            break;
        }
        case ToolbarAction::Undo: {
            g.DrawArc(&pen, cx - 5 * s, cy - 3 * s, 11 * s, 10 * s, 210, 180);
            g.DrawLine(&pen, cx - 5.5f * s, cy - 2 * s, cx - 1.5f * s, cy - 5.5f * s);
            g.DrawLine(&pen, cx - 5.5f * s, cy - 2 * s, cx - 1.5f * s, cy + 1.5f * s);
            break;
        }
        case ToolbarAction::Redo: {
            g.DrawArc(&pen, cx - 6 * s, cy - 3 * s, 11 * s, 10 * s, 150, 180);
            g.DrawLine(&pen, cx + 5.5f * s, cy - 2 * s, cx + 1.5f * s, cy - 5.5f * s);
            g.DrawLine(&pen, cx + 5.5f * s, cy - 2 * s, cx + 1.5f * s, cy + 1.5f * s);
            break;
        }
        case ToolbarAction::ScrollCapture: {
            // 长截图图标：长条框 + 向下滚动箭头
            g.DrawRectangle(&pen, cx - 5.5f * s, cy - 7 * s, 11 * s, 14 * s);
            g.DrawLine(&pen, cx, cy - 3.5f * s, cx, cy + 3.8f * s);
            g.DrawLine(&pen, cx, cy + 3.8f * s, cx - 3.0f * s, cy + 0.8f * s);
            g.DrawLine(&pen, cx, cy + 3.8f * s, cx + 3.0f * s, cy + 0.8f * s);
            break;
        }
        case ToolbarAction::Ocr: {
            // OCR 图标：四角取景框 + 居中横线文本
            float d = 6.5f * s;
            float arm = 3.2f * s;
            g.DrawLine(&pen, cx - d, cy - d + arm, cx - d, cy - d);
            g.DrawLine(&pen, cx - d, cy - d, cx - d + arm, cy - d);
            g.DrawLine(&pen, cx + d - arm, cy - d, cx + d, cy - d);
            g.DrawLine(&pen, cx + d, cy - d, cx + d, cy - d + arm);
            g.DrawLine(&pen, cx - d, cy + d - arm, cx - d, cy + d);
            g.DrawLine(&pen, cx - d, cy + d, cx - d + arm, cy + d);
            g.DrawLine(&pen, cx + d - arm, cy + d, cx + d, cy + d);
            g.DrawLine(&pen, cx + d, cy + d, cx + d, cy + d - arm);
            g.DrawLine(&pen, cx - 3.2f * s, cy - 2.0f * s, cx + 3.2f * s, cy - 2.0f * s);
            g.DrawLine(&pen, cx - 3.2f * s, cy + 2.0f * s, cx + 1.8f * s, cy + 2.0f * s);
            break;
        }
        case ToolbarAction::Pin: {
            // 图钉图标
            g.DrawLine(&pen, cx - 4 * s, cy - 5 * s, cx + 4 * s, cy - 5 * s);
            g.DrawLine(&pen, cx - 2.5f * s, cy - 5 * s, cx - 3.5f * s, cy + 1 * s);
            g.DrawLine(&pen, cx + 2.5f * s, cy - 5 * s, cx + 3.5f * s, cy + 1 * s);
            g.DrawLine(&pen, cx - 5.5f * s, cy + 1 * s, cx + 5.5f * s, cy + 1 * s);
            g.DrawLine(&pen, cx, cy + 1 * s, cx, cy + 7 * s);
            break;
        }
        case ToolbarAction::Save: {
            // 下载/保存图标
            g.DrawLine(&pen, cx, cy - 6.5f * s, cx, cy + 2.5f * s);
            g.DrawLine(&pen, cx, cy + 2.5f * s, cx - 3.8f * s, cy - 1.2f * s);
            g.DrawLine(&pen, cx, cy + 2.5f * s, cx + 3.8f * s, cy - 1.2f * s);
            g.DrawLine(&pen, cx - 6.5f * s, cy + 3.5f * s, cx - 6.5f * s, cy + 6.5f * s);
            g.DrawLine(&pen, cx - 6.5f * s, cy + 6.5f * s, cx + 6.5f * s, cy + 6.5f * s);
            g.DrawLine(&pen, cx + 6.5f * s, cy + 6.5f * s, cx + 6.5f * s, cy + 3.5f * s);
            break;
        }
        case ToolbarAction::Cancel: {
            g.DrawLine(&pen, cx - 5.5f * s, cy - 5.5f * s, cx + 5.5f * s, cy + 5.5f * s);
            g.DrawLine(&pen, cx + 5.5f * s, cy - 5.5f * s, cx - 5.5f * s, cy + 5.5f * s);
            break;
        }
        case ToolbarAction::CopyDone: {
            Gdiplus::Pen okPen(col, (std::max)(2.0f, 2.2f * s));
            okPen.SetStartCap(Gdiplus::LineCapRound);
            okPen.SetEndCap(Gdiplus::LineCapRound);
            okPen.SetLineJoin(Gdiplus::LineJoinRound);
            g.DrawLine(&okPen, cx - 6.5f * s, cy + 0.5f * s, cx - 1.5f * s, cy + 5.5f * s);
            g.DrawLine(&okPen, cx - 1.5f * s, cy + 5.5f * s, cx + 7.0f * s, cy - 5.0f * s);
            break;
        }
    }
}

} // namespace snap
