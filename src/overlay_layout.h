#pragma once

#include <windows.h>
#include <algorithm>

namespace snap::layout {

// 选区和工作区必须在同一坐标系。不要用整个虚拟桌面去限制浮动控件。
constexpr int Fit(int pos, int size, int lo, int hi) {
    return (std::max)(lo, (std::min)(pos, hi - size));
}

struct Toolbar {
    RECT main{}, sub{};
    float scale{};
    int buttonW{}, buttonH{}, padX{}, padY{}, gap{}, separator{};
    bool wrap{};

    constexpr RECT Button(int i) const {
        const int row = wrap && i >= 8;
        const int col = i - row * 8;
        const int separators = (!wrap && i >= 8) + (i >= 10);
        const int x = main.left + padX + col * (buttonW + gap) + separators * (separator - gap);
        const int y = main.top + padY + row * (buttonH + gap);
        return {x, y, x + buttonW, y + buttonH};
    }
};

// 前八个按钮为绘图工具。窄屏先把操作按钮换到第二行，再按需缩小。
constexpr Toolbar PlaceToolbar(RECT selection, RECT work, float dpi, bool ocr, bool properties) {
    Toolbar bar{};
    const int width = work.right - work.left, height = work.bottom - work.top;
    // 100% 缩放下预留两侧边距。换行后最宽一行占 316，属性栏展开时总高为 131。
    bar.wrap = (ocr ? 603 : 568) * dpi > width;
    const float s = bar.scale = (std::min)({dpi, width / 316.f, height / (bar.wrap ? 131.f : 98.f)});
    const int margin = bar.padX = int(8*s);
    bar.padY = int(5*s);
    bar.buttonW = int(32*s);
    bar.buttonH = int(30*s);
    bar.gap = int(3*s);
    bar.separator = int(10*s);
    const int count = ocr ? 16 : 15;
    const int step = bar.buttonW + bar.gap;
    const int extra = bar.separator - bar.gap;
    const int w = margin * 2 - bar.gap + (bar.wrap
        ? (std::max)(8 * step, (count - 8) * step + extra)
        : count * step + 2 * extra);
    const int h = bar.buttonH + 2 * bar.padY + (bar.wrap ? bar.buttonH + bar.gap : 0);
    const int subH = properties ? int(36*s) : 0;
    const int gap = properties ? int(6*s) : 0;
    const int total = h + subH + gap;
    const int l = work.left + margin, r = work.right - margin;
    const int t = work.top + margin, b = work.bottom - margin;
    int x = Fit(selection.right - w, w, l, r);
    int y = selection.bottom + margin;
    bool above = false;
    if (y + total > b) {
        if (selection.top - margin - total >= t) {
            above = true;
            y = selection.top - margin - total;
        } else if (selection.right + margin + w <= r || selection.left - margin - w >= l) {
            x = selection.right + margin + w <= r ? selection.right + margin : selection.left - margin - w;
            y = selection.top;
        } else {
            above = true;
            y = selection.bottom - margin - total;
        }
    }
    x = Fit(x, w, l, r);
    y = Fit(y, total, t, b);
    const int my = above ? y + subH + gap : y;
    bar.main = {x, my, x + w, my + h};
    if (properties) {
        const int sy = above ? y : y + h + gap;
        bar.sub = {x, sy, x + w, sy + subH};
    }
    return bar;
}

} // namespace snap::layout
