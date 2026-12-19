#include "render.h"
#include "world.h"
#include "gfx_util.h"
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// ---------------------------------------------------------------- procedural multi-style SDF sign glyph atlas
// 256x240 single-channel GL_R8 texture (60.0 KB VRAM < 64 KB): 16x10 grid of 16x24 SDF cells.
// Rows 0..2: SIGN_SANS (0..42), Rows 3..5: SIGN_SERIF (0..42), Rows 6..8: SIGN_NEON (0..42),
// Row 9: 16 Chinese storefront glyphs (48..63 = 茶麵飯館餅藥金龍福記酒香玉堂店軒).
unsigned buildSignAtlas() {
    constexpr int AW = 256, AH = 240, CW = 16, CH = 24, COLS = 16;
    constexpr float AX = 0.75f;     // physical cell aspect (6*px / 8*px) for isotropic strokes & arcs
    constexpr float SPREAD = 0.22f; // SDF range around edge in normalized Y units

    struct Stroke { float x0, y0, x1, y1, r; };
    std::vector<Stroke> st;
    st.reserve(64);
    auto seg = [&](float x0, float y0, float x1, float y1, float r) {
        st.push_back({x0 * AX, y0, x1 * AX, y1, r});
    };
    auto dot = [&](float x, float y, float r) { seg(x, y, x, y, r); };
    auto arc = [&](float cx, float cy, float rx, float ry, float a0Deg, float a1Deg, float r, int steps = 10) {
        float px = cx + rx * cosf(a0Deg * DEG2RAD), py = cy + ry * sinf(a0Deg * DEG2RAD);
        for (int i = 1; i <= steps; i++) {
            float a = (a0Deg + (a1Deg - a0Deg) * (float)i / steps) * DEG2RAD;
            float nx = cx + rx * cosf(a), ny = cy + ry * sinf(a);
            seg(px, py, nx, ny, r);
            px = nx; py = ny;
        }
    };
    auto box4 = [&](float x0, float y0, float x1, float y1, float r) {
        seg(x0, y0, x1, y0, r); seg(x1, y0, x1, y1, r);
        seg(x1, y1, x0, y1, r); seg(x0, y1, x0, y0, r);
    };

    auto evalDist = [&](float px, float py) {
        float md = 1e9f;
        float ax = px * AX;
        for (const Stroke& s : st) {
            float vx = s.x1 - s.x0, vy = s.y1 - s.y0;
            float wx = ax - s.x0, wy = py - s.y0;
            float len2 = vx * vx + vy * vy;
            float t = len2 > 1e-8f ? clampf((wx * vx + wy * vy) / len2, 0.f, 1.f) : 0.f;
            float dx = wx - vx * t, dy = wy - vy * t;
            float d = sqrtf(dx * dx + dy * dy) - s.r;
            if (d < md) md = d;
        }
        return md;
    };

    std::vector<uint8_t> pix(AW * AH, 0);
    auto rasterCell = [&](int slot) {
        int gx = slot & (COLS - 1), gy = slot / COLS;
        for (int py = 0; py < CH; py++) {
            float fy = (py + 0.5f) / (float)CH;
            uint8_t* row = pix.data() + (gy * CH + py) * AW + gx * CW;
            for (int px = 0; px < CW; px++) {
                float fx = (px + 0.5f) / (float)CW;
                float v = clampf(0.5f - evalDist(fx, fy) / SPREAD, 0.f, 1.f);
                row[px] = (uint8_t)lroundf(v * 255.f);
            }
        }
    };

    // Build all 3 Latin styles (0 = Sans, 1 = Serif/Bistro, 2 = Bold/Neon Block)
    for (int style = 0; style < 3; style++) {
        bool serif = (style == 1);
        bool neon = (style == 2);
        float rv = serif ? 0.052f : (neon ? 0.064f : 0.045f);
        float rh = serif ? 0.032f : (neon ? 0.062f : 0.043f);
        float sr = 0.028f, sw = 0.092f;
        float L = serif ? 0.24f : 0.20f, R = serif ? 0.76f : 0.80f, CX = 0.50f;
        float B = 0.14f, T = 0.86f, MY = 0.50f;
        auto hSer = [&](float x, float y) { if (serif) seg(x - sw, y, x + sw, y, sr); };
        auto vSer = [&](float x, float y, float dir) { if (serif) seg(x, y, x, y + dir * 0.095f, sr); };

        for (int ch = 0; ch < 43; ch++) {
            st.clear();
            switch (ch) {
                case 0: // A
                    seg(L, B, CX, T, rv); seg(R, B, CX, T, rv); seg(0.31f, 0.37f, 0.69f, 0.37f, rh);
                    hSer(L, B); hSer(R, B);
                    break;
                case 1: // B
                    seg(L, B, L, T, rv); seg(L, T, 0.52f, T, rh); seg(L, MY + 0.01f, 0.53f, MY + 0.01f, rh); seg(L, B, 0.54f, B, rh);
                    arc(0.52f, 0.685f, 0.24f, 0.175f, -90, 90, rv);
                    arc(0.54f, 0.325f, 0.26f, 0.185f, -90, 90, rv);
                    hSer(L, T); hSer(L, B);
                    break;
                case 2: // C
                    arc(0.52f, MY, 0.30f, 0.36f, 42, 318, rv, 14);
                    vSer(0.75f, 0.74f, -0.7f);
                    break;
                case 3: // D
                    seg(L, B, L, T, rv); seg(L, T, 0.48f, T, rh); seg(L, B, 0.48f, B, rh);
                    arc(0.48f, MY, 0.31f, 0.36f, -90, 90, rv, 12);
                    hSer(L, T); hSer(L, B);
                    break;
                case 4: // E
                    seg(L, B, L, T, rv); seg(L, T, R, T, rh); seg(L, MY, R - 0.08f, MY, rh); seg(L, B, R, B, rh);
                    hSer(L, T); hSer(L, B); vSer(R, T, -1.f); vSer(R, B, 1.f);
                    break;
                case 5: // F
                    seg(L, B, L, T, rv); seg(L, T, R, T, rh); seg(L, MY, R - 0.08f, MY, rh);
                    hSer(L, T); hSer(L, B); vSer(R, T, -1.f);
                    break;
                case 6: // G
                    arc(0.51f, MY, 0.30f, 0.36f, 40, 342, rv, 14);
                    seg(0.52f, 0.47f, R, 0.47f, rh); seg(R, 0.47f, R, B + 0.03f, rv);
                    vSer(0.75f, 0.74f, -0.7f);
                    break;
                case 7: // H
                    seg(L, B, L, T, rv); seg(R, B, R, T, rv); seg(L, MY, R, MY, rh);
                    hSer(L, T); hSer(L, B); hSer(R, T); hSer(R, B);
                    break;
                case 8: // I
                    seg(CX, B, CX, T, rv);
                    if (serif || neon) {
                        seg(CX - (serif ? 0.18f : 0.14f), T, CX + (serif ? 0.18f : 0.14f), T, serif ? sr : rh);
                        seg(CX - (serif ? 0.18f : 0.14f), B, CX + (serif ? 0.18f : 0.14f), B, serif ? sr : rh);
                    }
                    break;
                case 9: // J
                    seg(R - 0.06f, T, R - 0.06f, B + 0.22f, rv);
                    arc(0.46f, B + 0.22f, 0.28f, 0.22f, 195, 360, rv, 10);
                    if (serif) seg(0.56f, T, R + 0.04f, T, sr); else if (neon) seg(0.46f, T, R - 0.02f, T, rh);
                    break;
                case 10: // K
                    seg(L, B, L, T, rv); seg(R, T, L + 0.04f, 0.46f, rh); seg(0.44f, 0.56f, R, B, rv);
                    hSer(L, T); hSer(L, B); hSer(R, B);
                    break;
                case 11: // L
                    seg(L, B, L, T, rv); seg(L, B, R, B, rh);
                    hSer(L, T); hSer(L, B); vSer(R, B, 1.f);
                    break;
                case 12: // M
                    seg(L - 0.02f, B, L - 0.02f, T, rv); seg(R + 0.02f, B, R + 0.02f, T, rv);
                    seg(L - 0.02f, T, CX, 0.34f, rh); seg(R + 0.02f, T, CX, 0.34f, rh);
                    hSer(L - 0.02f, T); hSer(R + 0.02f, T); hSer(L - 0.02f, B); hSer(R + 0.02f, B);
                    break;
                case 13: // N
                    seg(L, B, L, T, rv); seg(R, B, R, T, rv); seg(L, T, R, B, rv * 0.92f);
                    hSer(L, T); hSer(L, B); hSer(R, T);
                    break;
                case 14: // O
                    arc(CX, MY, 0.30f, 0.36f, 0, 360, rv, 16);
                    break;
                case 15: // P
                    seg(L, B, L, T, rv); seg(L, T, 0.53f, T, rh); seg(L, 0.48f, 0.53f, 0.48f, rh);
                    arc(0.53f, 0.67f, 0.25f, 0.19f, -90, 90, rv);
                    hSer(L, T); hSer(L, B);
                    break;
                case 16: // Q
                    arc(CX, MY, 0.30f, 0.36f, 0, 360, rv, 16);
                    seg(0.54f, 0.30f, 0.84f, 0.10f, rh);
                    break;
                case 17: // R
                    seg(L, B, L, T, rv); seg(L, T, 0.52f, T, rh); seg(L, 0.49f, 0.52f, 0.49f, rh);
                    arc(0.52f, 0.675f, 0.25f, 0.185f, -90, 90, rv);
                    seg(0.52f, 0.49f, R, B, rv);
                    hSer(L, T); hSer(L, B); hSer(R, B);
                    break;
                case 18: // S
                    arc(CX, 0.68f, 0.27f, 0.18f, 22, 268, rv, 12);
                    arc(CX, 0.32f, 0.28f, 0.18f, -158, 88, rv, 12);
                    break;
                case 19: // T
                    seg(L - 0.02f, T, R + 0.02f, T, rh); seg(CX, B, CX, T, rv);
                    hSer(CX, B); vSer(L - 0.02f, T, -1.f); vSer(R + 0.02f, T, -1.f);
                    break;
                case 20: // U
                    seg(L, T, L, B + 0.26f, rv); seg(R, T, R, B + 0.26f, rv);
                    arc(CX, B + 0.26f, (R - L) * 0.5f, 0.26f, 180, 360, rv, 10);
                    hSer(L, T); hSer(R, T);
                    break;
                case 21: // V
                    seg(L, T, CX, B, rv); seg(R, T, CX, B, rv);
                    hSer(L, T); hSer(R, T);
                    break;
                case 22: // W
                    seg(L - 0.03f, T, 0.33f, B, rv); seg(0.33f, B, CX, 0.56f, rh);
                    seg(CX, 0.56f, 0.67f, B, rh); seg(0.67f, B, R + 0.03f, T, rv);
                    break;
                case 23: // X
                    seg(L, B, R, T, rv); seg(L, T, R, B, rv);
                    hSer(L, T); hSer(R, T); hSer(L, B); hSer(R, B);
                    break;
                case 24: // Y
                    seg(L, T, CX, 0.48f, rv); seg(R, T, CX, 0.48f, rv); seg(CX, 0.48f, CX, B, rv);
                    hSer(L, T); hSer(R, T); hSer(CX, B);
                    break;
                case 25: // Z
                    seg(L, T, R, T, rh); seg(R, T, L, B, rv); seg(L, B, R, B, rh);
                    vSer(L, T, -1.f); vSer(R, B, 1.f);
                    break;
                case 26: // 0
                    arc(CX, MY, 0.27f, 0.36f, 0, 360, rv, 16);
                    break;
                case 27: // 1
                    seg(CX + 0.02f, B, CX + 0.02f, T, rv);
                    seg(0.31f, 0.72f, CX + 0.02f, T, rh);
                    seg(0.28f, B, 0.76f, B, serif ? sr : rh);
                    break;
                case 28: // 2
                    arc(CX, 0.67f, 0.27f, 0.19f, -18, 168, rv, 10);
                    seg(0.76f, 0.61f, L, B, rv); seg(L, B, R, B, rh);
                    break;
                case 29: // 3
                    arc(CX, 0.68f, 0.26f, 0.18f, -90, 155, rv, 10);
                    arc(CX, 0.32f, 0.28f, 0.18f, -155, 90, rv, 10);
                    break;
                case 30: // 4
                    seg(0.64f, B, 0.64f, T, rv); seg(0.64f, T, L, 0.38f, rh); seg(L, 0.38f, R, 0.38f, rh);
                    hSer(0.64f, B);
                    break;
                case 31: // 5
                    seg(L + 0.03f, T, R - 0.03f, T, rh); seg(L + 0.03f, T, L + 0.03f, 0.54f, rv);
                    seg(L + 0.03f, 0.54f, 0.50f, 0.54f, rh);
                    arc(0.49f, 0.34f, 0.29f, 0.20f, -155, 92, rv, 12);
                    break;
                case 32: // 6
                    arc(0.52f, MY, 0.30f, 0.36f, 45, 200, rv, 10);
                    arc(CX, 0.34f, 0.28f, 0.20f, 0, 360, rv, 14);
                    break;
                case 33: // 7
                    seg(L, T, R, T, rh); seg(R, T, 0.38f, B, rv);
                    vSer(L, T, -1.f);
                    break;
                case 34: // 8
                    arc(CX, 0.68f, 0.24f, 0.18f, 0, 360, rv, 12);
                    arc(CX, 0.32f, 0.27f, 0.18f, 0, 360, rv, 14);
                    break;
                case 35: // 9
                    arc(CX, 0.66f, 0.28f, 0.20f, 0, 360, rv, 14);
                    arc(0.48f, MY, 0.30f, 0.36f, -135, 20, rv, 10);
                    break;
                case 36: // &
                    arc(0.46f, 0.72f, 0.17f, 0.14f, 0, 360, rh * 0.95f, 12);
                    arc(0.42f, 0.32f, 0.23f, 0.18f, 115, 330, rv * 0.95f, 10);
                    seg(0.32f, 0.62f, 0.80f, B, rv * 0.92f);
                    seg(0.56f, 0.22f, 0.78f, 0.46f, rh * 0.92f);
                    break;
                case 37: // -
                    seg(0.24f, MY, 0.76f, MY, rh);
                    break;
                case 38: // '
                    seg(CX + 0.02f, T, CX - 0.04f, 0.64f, rv * 0.9f);
                    break;
                case 39: // .
                    dot(CX, B + 0.04f, rv * 1.15f);
                    break;
                case 40: // !
                    seg(CX, 0.34f, CX, T, rv); dot(CX, B + 0.04f, rv * 1.1f);
                    break;
                case 41: // /
                    seg(L, B, R, T, rh);
                    break;
                case 42: // :
                    dot(CX, 0.64f, rv * 1.1f); dot(CX, 0.28f, rv * 1.1f);
                    break;
            }
            rasterCell(style * 48 + ch);
        }
    }

    // Row 9 (slots 144..159, char codes 48..63): 16 authentic Chinese storefront glyphs
    // Order: 茶 麵 飯 館 餅 藥 金 龍 福 記 酒 香 玉 堂 店 軒
    const float cr = 0.034f, ct = 0.029f, cd = 0.036f;
    auto foodLeft = [&]() {
        seg(0.30f, 0.90f, 0.11f, 0.68f, cr); seg(0.30f, 0.90f, 0.44f, 0.74f, ct);
        seg(0.20f, 0.66f, 0.42f, 0.66f, ct); seg(0.20f, 0.50f, 0.42f, 0.50f, ct);
        seg(0.20f, 0.66f, 0.20f, 0.14f, cr); seg(0.42f, 0.66f, 0.42f, 0.48f, ct);
        seg(0.20f, 0.14f, 0.42f, 0.24f, ct);
    };
    for (int ci = 0; ci < 16; ci++) {
        st.clear();
        switch (ci) {
            case 0: // 48 茶 Tea
                seg(0.14f, 0.84f, 0.86f, 0.84f, cr); seg(0.34f, 0.92f, 0.34f, 0.76f, ct); seg(0.66f, 0.92f, 0.66f, 0.76f, ct);
                seg(0.50f, 0.73f, 0.12f, 0.48f, cr); seg(0.50f, 0.73f, 0.88f, 0.48f, cr);
                seg(0.22f, 0.43f, 0.78f, 0.43f, cr); seg(0.50f, 0.55f, 0.50f, 0.10f, cr);
                seg(0.32f, 0.33f, 0.16f, 0.13f, ct); seg(0.68f, 0.33f, 0.84f, 0.13f, ct);
                break;
            case 1: // 49 麵/面 Noodle
                seg(0.12f, 0.88f, 0.88f, 0.88f, cr); seg(0.50f, 0.88f, 0.44f, 0.72f, ct);
                box4(0.16f, 0.12f, 0.84f, 0.72f, cr);
                seg(0.39f, 0.72f, 0.39f, 0.12f, ct); seg(0.61f, 0.72f, 0.61f, 0.12f, ct);
                seg(0.39f, 0.52f, 0.61f, 0.52f, ct); seg(0.39f, 0.32f, 0.61f, 0.32f, ct);
                break;
            case 2: // 50 飯 Rice / Dining
                foodLeft();
                seg(0.52f, 0.82f, 0.88f, 0.88f, cr); seg(0.52f, 0.82f, 0.48f, 0.12f, cr);
                seg(0.52f, 0.58f, 0.84f, 0.58f, ct); seg(0.84f, 0.58f, 0.52f, 0.14f, cr);
                seg(0.58f, 0.52f, 0.88f, 0.12f, cr);
                break;
            case 3: // 51 館 Restaurant / Hall
                foodLeft();
                seg(0.68f, 0.91f, 0.72f, 0.84f, cd); seg(0.50f, 0.78f, 0.88f, 0.78f, cr);
                seg(0.50f, 0.78f, 0.50f, 0.68f, ct); seg(0.88f, 0.78f, 0.88f, 0.68f, ct);
                seg(0.56f, 0.66f, 0.56f, 0.12f, cr);
                box4(0.56f, 0.46f, 0.84f, 0.66f, ct); box4(0.56f, 0.14f, 0.86f, 0.35f, ct);
                break;
            case 4: // 52 餅 Bakery / Pastry
                foodLeft();
                seg(0.56f, 0.90f, 0.62f, 0.76f, ct); seg(0.84f, 0.90f, 0.78f, 0.76f, ct);
                seg(0.49f, 0.68f, 0.88f, 0.68f, cr); seg(0.48f, 0.42f, 0.90f, 0.42f, cr);
                seg(0.60f, 0.68f, 0.55f, 0.12f, cr); seg(0.78f, 0.68f, 0.78f, 0.12f, cr);
                break;
            case 5: // 53 藥 Pharmacy / Herbal
                seg(0.14f, 0.87f, 0.86f, 0.87f, cr); seg(0.34f, 0.93f, 0.34f, 0.78f, ct); seg(0.66f, 0.93f, 0.66f, 0.78f, ct);
                box4(0.37f, 0.47f, 0.63f, 0.72f, ct); seg(0.37f, 0.59f, 0.63f, 0.59f, ct);
                seg(0.24f, 0.71f, 0.14f, 0.56f, ct); seg(0.14f, 0.56f, 0.25f, 0.48f, ct);
                seg(0.76f, 0.71f, 0.86f, 0.56f, ct); seg(0.86f, 0.56f, 0.75f, 0.48f, ct);
                seg(0.14f, 0.35f, 0.86f, 0.35f, cr); seg(0.50f, 0.45f, 0.50f, 0.10f, cr);
                seg(0.50f, 0.35f, 0.14f, 0.12f, ct); seg(0.50f, 0.35f, 0.86f, 0.12f, ct);
                break;
            case 6: // 54 金 Gold
                seg(0.50f, 0.90f, 0.12f, 0.58f, cr); seg(0.50f, 0.90f, 0.88f, 0.58f, cr);
                seg(0.28f, 0.60f, 0.72f, 0.60f, cr); seg(0.22f, 0.40f, 0.78f, 0.40f, cr);
                seg(0.14f, 0.14f, 0.86f, 0.14f, cr); seg(0.50f, 0.60f, 0.50f, 0.14f, cr);
                seg(0.27f, 0.32f, 0.35f, 0.20f, ct); seg(0.73f, 0.32f, 0.65f, 0.20f, ct);
                break;
            case 7: // 55 龍 Dragon
                seg(0.26f, 0.92f, 0.30f, 0.85f, cd); seg(0.13f, 0.80f, 0.44f, 0.80f, ct);
                seg(0.20f, 0.78f, 0.24f, 0.66f, ct); seg(0.38f, 0.78f, 0.34f, 0.66f, ct);
                seg(0.12f, 0.64f, 0.45f, 0.64f, cr);
                box4(0.18f, 0.14f, 0.40f, 0.52f, ct); seg(0.18f, 0.39f, 0.40f, 0.39f, ct); seg(0.18f, 0.26f, 0.40f, 0.26f, ct);
                seg(0.56f, 0.90f, 0.56f, 0.14f, cr); seg(0.56f, 0.14f, 0.88f, 0.14f, cr); seg(0.88f, 0.14f, 0.88f, 0.28f, ct);
                seg(0.56f, 0.76f, 0.84f, 0.76f, ct); seg(0.56f, 0.54f, 0.84f, 0.54f, ct); seg(0.56f, 0.34f, 0.82f, 0.34f, ct);
                break;
            case 8: // 56 福 Fortune / Luck
                seg(0.24f, 0.89f, 0.29f, 0.81f, cd); seg(0.13f, 0.70f, 0.38f, 0.70f, ct); seg(0.38f, 0.70f, 0.13f, 0.38f, cr);
                seg(0.28f, 0.54f, 0.28f, 0.12f, cr); seg(0.30f, 0.54f, 0.40f, 0.42f, ct);
                seg(0.48f, 0.86f, 0.88f, 0.86f, cr); box4(0.52f, 0.54f, 0.84f, 0.72f, ct);
                box4(0.48f, 0.12f, 0.88f, 0.42f, cr); seg(0.68f, 0.42f, 0.68f, 0.12f, ct); seg(0.48f, 0.27f, 0.88f, 0.27f, ct);
                break;
            case 9: // 57 記 Shop / House (Kee)
                seg(0.26f, 0.91f, 0.31f, 0.83f, cd); seg(0.12f, 0.75f, 0.44f, 0.75f, cr);
                seg(0.18f, 0.61f, 0.38f, 0.61f, ct); seg(0.18f, 0.47f, 0.38f, 0.47f, ct);
                box4(0.18f, 0.14f, 0.38f, 0.34f, ct);
                seg(0.52f, 0.82f, 0.84f, 0.82f, cr); seg(0.84f, 0.82f, 0.84f, 0.52f, cr);
                seg(0.52f, 0.52f, 0.84f, 0.52f, cr); seg(0.52f, 0.52f, 0.52f, 0.14f, cr);
                seg(0.52f, 0.14f, 0.86f, 0.14f, cr); seg(0.86f, 0.14f, 0.88f, 0.26f, ct);
                break;
            case 10: // 58 酒 Wine / Liquor
                seg(0.14f, 0.86f, 0.24f, 0.78f, ct); seg(0.12f, 0.58f, 0.22f, 0.50f, ct); seg(0.14f, 0.16f, 0.24f, 0.34f, ct);
                seg(0.36f, 0.86f, 0.88f, 0.86f, cr); box4(0.40f, 0.14f, 0.86f, 0.68f, cr);
                seg(0.55f, 0.86f, 0.52f, 0.42f, ct); seg(0.70f, 0.86f, 0.70f, 0.44f, ct); seg(0.70f, 0.44f, 0.84f, 0.44f, ct);
                seg(0.40f, 0.29f, 0.86f, 0.29f, ct);
                break;
            case 11: // 59 香 Fragrant / Incense
                seg(0.72f, 0.90f, 0.26f, 0.82f, cr); seg(0.15f, 0.68f, 0.85f, 0.68f, cr);
                seg(0.50f, 0.84f, 0.50f, 0.46f, cr); seg(0.50f, 0.68f, 0.16f, 0.46f, ct); seg(0.50f, 0.68f, 0.84f, 0.46f, ct);
                box4(0.26f, 0.12f, 0.74f, 0.38f, cr); seg(0.26f, 0.25f, 0.74f, 0.25f, ct);
                break;
            case 12: // 60 玉 Jade
                seg(0.20f, 0.84f, 0.80f, 0.84f, cr); seg(0.24f, 0.50f, 0.76f, 0.50f, cr);
                seg(0.14f, 0.14f, 0.86f, 0.14f, cr); seg(0.50f, 0.84f, 0.50f, 0.14f, cr);
                seg(0.68f, 0.34f, 0.78f, 0.24f, cr);
                break;
            case 13: // 61 堂 Hall / Apothecary
                seg(0.50f, 0.92f, 0.50f, 0.76f, cr); seg(0.26f, 0.89f, 0.34f, 0.78f, ct); seg(0.74f, 0.89f, 0.66f, 0.78f, ct);
                seg(0.16f, 0.74f, 0.84f, 0.74f, cr); seg(0.16f, 0.74f, 0.16f, 0.62f, ct); seg(0.84f, 0.74f, 0.84f, 0.62f, ct);
                box4(0.30f, 0.42f, 0.70f, 0.62f, ct);
                seg(0.28f, 0.28f, 0.72f, 0.28f, cr); seg(0.50f, 0.38f, 0.50f, 0.12f, cr); seg(0.14f, 0.12f, 0.86f, 0.12f, cr);
                break;
            case 14: // 62 店 Shop
                seg(0.50f, 0.92f, 0.54f, 0.84f, cd); seg(0.22f, 0.79f, 0.86f, 0.79f, cr); seg(0.22f, 0.79f, 0.14f, 0.12f, cr);
                seg(0.56f, 0.73f, 0.56f, 0.44f, cr); seg(0.56f, 0.59f, 0.82f, 0.59f, ct);
                box4(0.38f, 0.14f, 0.82f, 0.44f, cr);
                break;
            case 15: // 63 軒 Pavilion / Bistro
                seg(0.13f, 0.82f, 0.47f, 0.82f, cr); box4(0.15f, 0.38f, 0.45f, 0.67f, ct);
                seg(0.15f, 0.52f, 0.45f, 0.52f, ct); seg(0.12f, 0.25f, 0.48f, 0.25f, cr); seg(0.30f, 0.90f, 0.30f, 0.12f, cr);
                seg(0.56f, 0.82f, 0.86f, 0.82f, cr); seg(0.52f, 0.52f, 0.90f, 0.52f, cr); seg(0.71f, 0.82f, 0.71f, 0.12f, cr);
                break;
        }
        rasterCell(144 + ci);
    }

    unsigned tex = 0;
    glGenTextures(1, &tex);
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, AW, AH, 0, GL_RED, GL_UNSIGNED_BYTE, pix.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    return tex;
}


void Renderer::uploadSigns(World& w) {
    if (signVao) { glDeleteVertexArrays(1, &signVao); signVao = 0; }
    if (signQuadVbo) { glDeleteBuffers(1, &signQuadVbo); signQuadVbo = 0; }
    if (signInstVbo) { glDeleteBuffers(1, &signInstVbo); signInstVbo = 0; }
    if (signCharTex) { glDeleteTextures(1, &signCharTex); signCharTex = 0; }
    if (signCharBuf) { glDeleteBuffers(1, &signCharBuf); signCharBuf = 0; }
    if (!signAtlasTex) signAtlasTex = buildSignAtlas();
    signCells.clear();
    if (!w.signs.empty() && !w.signChars.empty()) {
        signCells = w.signCells;

        glGenBuffers(1, &signCharBuf);
        glBindBuffer(GL_TEXTURE_BUFFER, signCharBuf);
        glBufferData(GL_TEXTURE_BUFFER, w.signChars.size(), w.signChars.data(), GL_STATIC_DRAW);
        glGenTextures(1, &signCharTex);
        glBindTexture(GL_TEXTURE_BUFFER, signCharTex);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_R8UI, signCharBuf);
        glBindTexture(GL_TEXTURE_BUFFER, 0);
        glBindBuffer(GL_TEXTURE_BUFFER, 0);

        static const float QUAD[12] = {0, 0,  1, 0,  1, 1,   0, 0,  1, 1,  0, 1};
        glGenVertexArrays(1, &signVao);
        glBindVertexArray(signVao);
        glGenBuffers(1, &signQuadVbo);
        glBindBuffer(GL_ARRAY_BUFFER, signQuadVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(QUAD), QUAD, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);

        glGenBuffers(1, &signInstVbo);
        glBindBuffer(GL_ARRAY_BUFFER, signInstVbo);
        glBufferData(GL_ARRAY_BUFFER, w.signs.size() * sizeof(FacadeSign), w.signs.data(), GL_STATIC_DRAW);
        for (int i = 1; i <= 5; i++) {
            glEnableVertexAttribArray(i);
            glVertexAttribDivisor(i, 1);
        }
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    // Release CPU-side sign buffers consistently with inst::uploadStatic()
    std::vector<FacadeSign>().swap(w.signs);
    std::vector<uint8_t>().swap(w.signChars);
}

void Renderer::drawSigns(const Camera3D& cam, float nearD, float farD, bool farPass) {
    if (!signVao || signCells.empty()) return;
    rlDrawRenderBatchActive();
    Matrix mvp = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    float16 mf = MatrixToFloatV(mvp);
    ViewFrustum fr = ViewFrustum::fromMVP(cam, mvp);

    const Shader& s = farPass ? citySignFar : citySign;
    glUseProgram(s.id);
    glUniformMatrix4fv(s.locs[SHADER_LOC_MATRIX_MVP], 1, GL_FALSE, mf.v);
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, signAtlasTex);
    glActiveTexture(GL_TEXTURE9);
    glBindTexture(GL_TEXTURE_BUFFER, signCharTex);
    glActiveTexture(GL_TEXTURE0);

    GLboolean wasBlend = glIsEnabled(GL_BLEND);
    float lon = smooth01(0.4f, 0.9f, lastNight);
    glEnable(GL_BLEND);
    glBlendColor(0.f, 0.f, 0.f, 1.f - lon * 0.88f);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_CONSTANT_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glBindVertexArray(signVao);
    glBindBuffer(GL_ARRAY_BUFFER, signInstVbo);

    for (const SignCell& c : signCells) {
        if (!c.count) continue;
        // The far sign pass also has a radial lettering limit, independent of clipping.
        float nearest = fr.testBox(c.mn, c.mx, nearD, farD);
        if (nearest < 0.f || (farPass && nearest > farD)) continue;
        size_t base = (size_t)c.first * sizeof(FacadeSign);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(FacadeSign), (const void*)(base + offsetof(FacadeSign, origin)));
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(FacadeSign), (const void*)(base + offsetof(FacadeSign, uAxis)));
        glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(FacadeSign), (const void*)(base + offsetof(FacadeSign, vAxis)));
        glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(FacadeSign), (const void*)(base + offsetof(FacadeSign, color)));
        glVertexAttribIPointer(5, 2, GL_UNSIGNED_INT, sizeof(FacadeSign), (const void*)(base + offsetof(FacadeSign, textOff)));
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)c.count);
    }

    glDepthMask(GL_TRUE);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    if (!wasBlend) glDisable(GL_BLEND);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
}
