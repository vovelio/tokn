#pragma once
#include <stdint.h>
#include <math.h>

namespace pen {
struct Point {
    int16_t x, y;
};
constexpr Point targets[] = {{32, 32}, {448, 32}, {448, 288}, {32, 288}, {240, 160}};
struct Samples {
    Point p[5];
};

inline bool contact(Point p, int z1, int z2, bool irqLow) {
    return p.x > 0 && p.x < 4095 && p.y > 0 && p.y < 4095 && z1 + 4095 - z2 > (irqLow ? 40 : 90);
}

inline bool near(Point a, Point b, int limit) {
    return abs(a.x - b.x) <= limit && abs(a.y - b.y) <= limit;
}

// Invert the horizontal and vertical ADC vectors measured across opposite
// edges. No assumption about swaps or polarity. Use the center as a check.
struct Mapping {
    float x0, y0, a, b, c, d;
    bool convert(Point raw, Point &pixel) const {
        float u = raw.x - x0, v = raw.y - y0;
        int x = lroundf(240 + a * u + b * v);
        int y = lroundf(160 + c * u + d * v);
        if (x < -8 || x > 487 || y < -8 || y > 327)
            return false;
        pixel.x = x < 0 ? 0 : x > 479 ? 479 : x;
        pixel.y = y < 0 ? 0 : y > 319 ? 319 : y;
        return true;
    }
    bool fit(const Samples &s) {
        const Point *p = s.p;
        for (auto pt : s.p)
            if (pt.x <= 0 || pt.x >= 4095 || pt.y <= 0 || pt.y >= 4095)
                return false;
        float hx = (p[1].x + p[2].x - p[0].x - p[3].x) * 0.5f;
        float hy = (p[1].y + p[2].y - p[0].y - p[3].y) * 0.5f;
        float vx = (p[2].x + p[3].x - p[0].x - p[1].x) * 0.5f;
        float vy = (p[2].y + p[3].y - p[0].y - p[1].y) * 0.5f;
        float det = hx * vy - hy * vx;
        if (fabsf(det) < 1000000)
            return false;
        Mapping m{(p[0].x + p[1].x + p[2].x + p[3].x) * 0.25f,
                  (p[0].y + p[1].y + p[2].y + p[3].y) * 0.25f,
                  416 * vy / det,
                  -416 * vx / det,
                  -256 * hy / det,
                  256 * hx / det};
        for (int i = 0; i < 5; i++) {
            Point mapped;
            if (!m.convert(p[i], mapped) || !near(mapped, targets[i], 14))
                return false;
        }
        *this = m;
        return true;
    }
};
} // namespace pen
