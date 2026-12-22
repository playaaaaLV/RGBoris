#pragma once
// The colour of a LED: the mean of the pixels of the map's picture around it.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "devices/device.h"

// The picture the LEDs are read from: a captured one, or the screen's small picture spread over w x h (Ambient).
struct Picture {
    const uint8_t* px = nullptr;  // BGRA rows, w x h; null: `tiny` spread over w x h
    unsigned w = 0, h = 0;
    const uint8_t* tiny = nullptr;  // BGRA rows, tw x th
    int tw = 0, th = 0;
};

// One pixel (x, y) of a small w x h picture spread over W x H with blending between its pixels, as B, G, R in `o`.
// Only the pixels under the LEDs are worked out: the whole spread picture is never built.
inline void SpreadPixel(const uint8_t* tiny, int w, int h, int W, int H, int x, int y, uint8_t* o) {
    float fy = std::clamp((y + 0.5f) * h / H - 0.5f, 0.f, (float)(h - 1));
    int y0 = (int)fy, y1 = std::min(y0 + 1, h - 1);
    float ay = fy - y0;
    float fx = std::clamp((x + 0.5f) * w / W - 0.5f, 0.f, (float)(w - 1));
    int x0 = (int)fx, x1 = std::min(x0 + 1, w - 1);
    float ax = fx - x0;
    const uint8_t *a = &tiny[((size_t)y0 * w + x0) * 4], *b = &tiny[((size_t)y0 * w + x1) * 4],
                  *c = &tiny[((size_t)y1 * w + x0) * 4], *d = &tiny[((size_t)y1 * w + x1) * 4];
    for (int k = 0; k < 3; ++k)
        o[k] = (uint8_t)std::lround((a[k] * (1 - ax) + b[k] * ax) * (1 - ay) + (c[k] * (1 - ax) + d[k] * ax) * ay);
}

// The LED at (x, y) in map units; sx and sy are picture pixels a map unit, `rad` the pixels taken around the LED's
// own one on each side, `bright` the overall brightness 0..1.
inline Rgb SampleLed(const Picture& p, float x, float y, float sx, float sy, int rad, float bright) {
    int cx = (int)std::floor(x * sx), cy = (int)std::floor(y * sy);
    int r = 0, g = 0, b = 0, n = 0;
    uint8_t spread[4];
    for (int py = cy - rad; py <= cy + rad; ++py)
        for (int px = cx - rad; px <= cx + rad; ++px) {
            int xx = std::clamp(px, 0, (int)p.w - 1), yy = std::clamp(py, 0, (int)p.h - 1);
            const uint8_t* q = spread;
            if (p.px) q = &p.px[((size_t)yy * p.w + xx) * 4];
            else SpreadPixel(p.tiny, p.tw, p.th, (int)p.w, (int)p.h, xx, yy, spread);
            b += q[0];
            g += q[1];
            r += q[2];
            ++n;
        }
    return Rgb{(uint8_t)(r / n * bright), (uint8_t)(g / n * bright), (uint8_t)(b / n * bright)};
}
