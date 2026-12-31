#pragma once
// Deterministic RGB565 framebuffer for exercising the real band renderer.
// Shape rasterization is approximate. No physical panel or DMA is needed.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <algorithm>
namespace lgfx {
enum class color_depth_t { rgb565_2Byte };
struct Screen {
    uint16_t img[135][240]{};
    unsigned transfers = 0, pixels = 0, contentPixels = 0;
    bool pending = false, writing = false;
    int x0 = 0, y0 = 0, x1 = 240, y1 = 135;
    void setClipRect(int x, int y, int w, int h) {
        assert(writing && x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= 240 && y + h <= 135);
        x0 = x;
        y0 = y;
        x1 = x + w;
        y1 = y + h;
    }
    void startWrite() {
        assert(!writing);
        writing = true;
    }
    void endWrite() {
        assert(!pending && writing);
        writing = false;
    }
    void waitDMA() {
        assert(pending);
        pending = false;
    }
    void clearClipRect() {
        x0 = y0 = 0;
        x1 = 240;
        y1 = 135;
    }
    void dump(FILE* f) {
        for (auto& line : img)
            for (auto c : line) {
                fputc(((c >> 11) & 31) * 255 / 31, f);
                fputc(((c >> 5) & 63) * 255 / 63, f);
                fputc((c & 31) * 255 / 31, f);
            }
    }
};
struct LGFX_Sprite {
    uint16_t* buf;
    int W, H;
    void setColorDepth(color_depth_t) {}
    void setRotation(int) {}
    void setTextWrap(bool) {}
    void setBuffer(uint16_t* b, int w, int h, int) {
        buf = b;
        W = w;
        H = h;
    }
    static uint16_t sw(uint16_t c) { return (c >> 8) | (c << 8); }
    void pushSprite(Screen* s, int x, int y) {
        assert(s->writing && !s->pending);
        ++s->transfers;
        const auto w = std::min(x + W, s->x1) - std::max(x, s->x0);
        const auto h = std::min(y + H, s->y1) - std::max(y, s->y0);
        assert(w > 0 && h > 0);
        s->pixels += w * h;
        if (std::min(y + H, s->y1) > 16 && std::max(y, s->y0) < 122) s->contentPixels += w * h;
        s->pending = true;
        for (int j = 0; j < H; j++)
            for (int i = 0; i < W; i++)
                if (i + x >= s->x0 && i + x < s->x1 && j + y >= s->y0 && j + y < s->y1)
                    s->img[j + y][i + x] = sw(buf[j * W + i]);
    }
    void drawPixel(int x, int y, int c) {
        if (x >= 0 && y >= 0 && x < W && y < H) buf[y * W + x] = sw(c);
    }
    void fillRect(int x, int y, int w, int h, int c) {
        for (int j = y; j < y + h; j++)
            for (int i = x; i < x + w; i++)
                drawPixel(i, j, c);
    }
    void drawRect(int x, int y, int w, int h, int c) {
        drawFastHLine(x, y, w, c);
        drawFastHLine(x, y + h - 1, w, c);
        drawFastVLine(x, y, h, c);
        drawFastVLine(x + w - 1, y, h, c);
    }
    void drawFastHLine(int x, int y, int w, int c) { fillRect(x, y, w, 1, c); }
    void drawFastVLine(int x, int y, int h, int c) { fillRect(x, y, 1, h, c); }
    void drawLine(int x, int y, int X, int Y, int c) {
        int n = std::max(std::abs(x - X), std::abs(y - Y));
        if (!n) n = 1;
        for (int i = 0; i <= n; ++i)
            drawPixel(x + (X - x) * i / n, y + (Y - y) * i / n, c);
    }
    void circle(int x, int y, int R, int ri, int c) {
        for (int i = -R; i <= R; i++)
            for (int j = -R; j <= R; j++) {
                const int d = i * i + j * j;
                if (d <= R * R && d >= ri * ri) drawPixel(x + i, y + j, c);
            }
    }
    void drawCircle(int x, int y, int r, int c) { circle(x, y, r, r - 1, c); }
    void fillCircle(int x, int y, int r, int c) { circle(x, y, r, 0, c); }
    void fillArc(int x, int y, int r, int rr, float start, float end, int c) {
        if (r < rr) std::swap(r, rr);
        for (int i = -r; i <= r; ++i)
            for (int j = -r; j <= r; ++j) {
                int d = i * i + j * j;
                if (d < rr * rr || d > r * r) continue;
                float angle = std::atan2(static_cast<float>(j), static_cast<float>(i)) * 57.29578f;
                if (angle < start) angle += 360.0f;
                if (angle > end) angle -= 360.0f;
                if (angle >= start && angle <= end) drawPixel(x + i, y + j, c);
            }
    }
    void fillTriangle(int x, int y, int a, int b, int u, int v, int c) {
        for (int i = 0; i <= 32; i++)
            drawLine(u, v, x + (a - x) * i / 32, y + (b - y) * i / 32, c);
    }
    void roundRect(int x, int y, int w, int h, int r, int c, bool fill) {
        r = std::min({r, w / 2, h / 2});
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++) {
                int dx = std::max(0, r - 1 - std::min(i, w - i - 1)),
                    dy = std::max(0, r - 1 - std::min(j, h - j - 1));
                int d = dx * dx + dy * dy;
                if (d <= r * (r - 1) &&
                    (fill || i == 0 || j == 0 || i == w - 1 || j == h - 1 || d > (r - 1) * (r - 1)))
                    drawPixel(x + i, y + j, c);
            }
    }
    void fillRoundRect(int x, int y, int w, int h, int r, int c) { roundRect(x, y, w, h, r, c, true); }
    void drawRoundRect(int x, int y, int w, int h, int r, int c) { roundRect(x, y, w, h, r, c, false); }
};
} // namespace lgfx
