// HUD, minimap, full map, landmark/time picker, and loading screen overlays.
#include "hud.h"
#include "tag_mode.h"
#include "world.h"
#include "player.h"
#include "jetski.h"
#include "seaplane.h"
#include "weather.h"
#include "render.h"
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#endif
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

struct Hud::MapAsync {
    std::thread th;
    std::atomic<bool> ready{false};
    int want = -1;
    int w = 0, h = 0;
    int nextRow = 0;
    unsigned texId = 0;
    BigVec<uint16_t> px565;

    void cancel(bool releaseGL = true) {
        if (th.joinable()) th.join();
        if (releaseGL && texId) { glDeleteTextures(1, &texId); texId = 0; }
        else texId = 0;
        BigVec<uint16_t>().swap(px565);
        ready.store(false, std::memory_order_relaxed);
        want = -1; w = h = nextRow = 0;
    }
    ~MapAsync() { cancel(false); }
};

void Hud::MapAsyncDeleter::operator()(MapAsync* p) const { delete p; }

static void textShadow(const char* t, int x, int y, int size, Color c) {
    DrawText(t, x + 2, y + 2, size, {0, 0, 0, (unsigned char)(c.a * 0.6f)});
    DrawText(t, x, y, size, c);
}

static void textCenter(const char* t, int cx, int y, int size, Color c) {
    textShadow(t, cx - MeasureText(t, size) / 2, y, size, c);
}

// centred 44 px prompt bar sized from the measured text (20 px padding each side); in narrow windows the
// font shrinks until the bar fits with an 8 px margin, down to size 10
static void promptBar(const char* t, int sw, int y, int size, Color bg, Color fg) {
    while (size > 10 && MeasureText(t, size) + 40 > sw - 16) size--;
    int w = MeasureText(t, size) + 40;
    DrawRectangle(sw / 2 - w / 2, y, w, 44, bg);
    textCenter(t, sw / 2, y + 22 - size / 2, size, fg);
}

static void drawPlayerArrow(Vector2 c, float yaw, float s, Color col) {
    Vector2 f = {cosf(yaw), sinf(yaw)}, r = {-f.y, f.x};
    Vector2 a = {c.x + f.x * s, c.y + f.y * s};
    Vector2 b = {c.x - f.x * s * 0.6f + r.x * s * 0.6f, c.y - f.y * s * 0.6f + r.y * s * 0.6f};
    Vector2 d = {c.x - f.x * s * 0.6f - r.x * s * 0.6f, c.y - f.y * s * 0.6f - r.y * s * 0.6f};
    DrawTriangle(a, d, b, col);
    DrawTriangle(a, b, d, col);
}

void Hud::drawLoading(const char* msg, float frac) {
    static double lastDraw = -1.0;
    double now = GetTime();
    if (frac > 0.f && frac < 0.98f && lastDraw >= 0.0 && now - lastDraw < 0.05) return;
    lastDraw = now;
    BeginDrawing();
    ClearBackground({18, 22, 30, 255});
    int w = GetScreenWidth(), h = GetScreenHeight();
    const char* title = "SF SKATE";
    DrawText(title, w / 2 - MeasureText(title, 80) / 2, h / 2 - 120, 80, {240, 90, 60, 255});
    DrawText(msg, w / 2 - MeasureText(msg, 24) / 2, h / 2 + 10, 24, {220, 220, 230, 255});
    DrawRectangle(w / 2 - 250, h / 2 + 60, 500, 10, {50, 55, 70, 255});
    DrawRectangle(w / 2 - 250, h / 2 + 60, (int)(500 * frac), 10, {240, 90, 60, 255});
    EndDrawing();
}

void Hud::updateActiveMap(World& w, Vector3 focus) {
    mapFocus = focus;
    int want = activeMap;
    if (want < 0) want = focus.z > 3400.f ? 1 : 0;
    else if (want == 0 && focus.z > 3600.f) want = 1;
    else if (want == 1 && focus.z < 3200.f) want = 0;
    if (want == activeMap && maps[want].tex.id) {
        if (mapAsync && mapAsync->want >= 0) mapAsync->cancel();
        return;
    }
    if (!mapAsync) mapAsync.reset(new MapAsync());
    MapAsync& ma = *mapAsync;
    if (ma.want != want) {
        ma.cancel();
        ma.want = want;
        ma.ready.store(false, std::memory_order_relaxed);
        bool pen = (want == 1);
        ma.th = std::thread([&w, &ma, pen] {
            w.buildMapPixels565(pen, ma.px565, ma.w, ma.h);
            ma.ready.store(true, std::memory_order_release);
        });
        return;
    }
    if (!ma.ready.load(std::memory_order_acquire)) return;
    if (ma.th.joinable()) ma.th.join();
    if (!ma.texId) {
        ma.texId = rlLoadTexture(nullptr, ma.w, ma.h, PIXELFORMAT_UNCOMPRESSED_R5G6B5, 1);
        ma.nextRow = 0;
    }
    constexpr int STRIP_ROWS = 256;
    int rows = std::min(STRIP_ROWS, ma.h - ma.nextRow);
    if (rows > 0) {
        glBindTexture(GL_TEXTURE_2D, ma.texId);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, ma.nextRow, ma.w, rows, GL_RGB, GL_UNSIGNED_SHORT_5_6_5,
                        ma.px565.data() + (size_t)ma.nextRow * ma.w);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glBindTexture(GL_TEXTURE_2D, 0);
        ma.nextRow += rows;
    }
    if (ma.nextRow >= ma.h) {
        int other = 1 - want;
        if (maps[other].tex.id) { UnloadTexture(maps[other].tex); maps[other].tex = {}; }
        Texture2D tex{ma.texId, ma.w, ma.h, 1, PIXELFORMAT_UNCOMPRESSED_R5G6B5};
        SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
        maps[want] = want == 1
            ? MapView{tex, 1000, 8500, 4}
            : MapView{tex, -1700, -3300, 4};
        activeMap = want;
        ma.texId = 0; // ownership transferred to maps[want].tex
        ma.cancel(false);
    }
}

void Hud::unload() {
    if (mapAsync) mapAsync->cancel();
    for (auto& m : maps) if (m.tex.id) { UnloadTexture(m.tex); m.tex = {}; }
    activeMap = -1;
}

void Hud::drawMinimap(int x, int y, int size, const World& w, const Player& p, const Traffic& t, const TagMode* tag) const {
    float span = tag ? TagMode::radius * 2.52f : 900.f; // meters across
    const MapView& mv = curMap();
    Vector3 c = mapFocus;
    if (tag) c = {tag->center.x, 0, tag->center.y};
    float srcW = span / mv.res;
    float px = (c.x - mv.x0) / mv.res, pz = (c.z - mv.z0) / mv.res;
    DrawRectangle(x - 4, y - 4, size + 8, size + 8, {0, 0, 0, 140});
    BeginScissorMode(x, y, size, size);
    if (mv.tex.id)
        DrawTexturePro(mv.tex, {px - srcW / 2, pz - srcW / 2, srcW, srcW}, {(float)x, (float)y, (float)size, (float)size}, {0, 0}, 0, WHITE);
    else
        DrawRectangle(x, y, size, size, {38, 68, 96, 255});
    float k = size / span;
    if (tag) {
        Vector2 mid{float(x + size / 2), float(y + size / 2)};
        DrawRectangle(x, y, size, size, {8, 18, 30, 94});
        float r = TagMode::radius * k;
        DrawRing(mid, r - 2, r, 0, 360, 96, SKYBLUE);
        auto project = [&](Vector3 pos) {
            return Vector2Add(mid, Vector2ClampValue({(pos.x - c.x)*k, (pos.z - c.z)*k}, 0, size / 2.f - 6));
        };
        for (int i = 1; i < TagMode::count; ++i) {
            Vector2 pt = project(tag->bots[i - 1].rider.pos);
            DrawCircleV(pt, 4, BLACK);
            DrawCircleV(pt, 3, tag->immunity[i] > 0 ? SKYBLUE : GOLD);
        }
        Vector2 marker = project(tag->it ? tag->bots[tag->it - 1].rider.pos : p.pos);
        DrawCircleV(marker, 8, MAROON);
        DrawCircleV(marker, 6, RED);
        DrawRing(marker, 8, 9, 0, 360, 32, WHITE);
        drawPlayerArrow(project(p.pos), p.yaw, 10, BLACK);
        drawPlayerArrow(project(p.pos), p.yaw, 8, WHITE);
        EndScissorMode();
    } else {
        for (const auto& tk : w.tokens) {
            if (tk.got) continue;
            float sx = x + size / 2 + (tk.pos.x - c.x) * k, sy = y + size / 2 + (tk.pos.z - c.z) * k;
            DrawCircle((int)sx, (int)sy, 5, {255, 200, 40, 255});
            DrawCircleLines((int)sx, (int)sy, 5, {120, 80, 0, 255});
        }
        for (const auto& car : t.cars) {
            float sx = x + size / 2 + (car.pos.x - c.x) * k, sy = y + size / 2 + (car.pos.z - c.z) * k;
            if (sx > x && sx < x + size && sy > y && sy < y + size) DrawRectangle((int)sx - 1, (int)sy - 1, 3, 3, {60, 60, 70, 255});
        }
        EndScissorMode();
        drawPlayerArrow({(float)x + size / 2, (float)y + size / 2},
                        p.state == Player::AIR ? atan2f(p.vel.z, p.vel.x) : p.yaw, 9, {230, 40, 40, 255});
    }
    DrawRectangleLines(x - 1, y - 1, size + 2, size + 2, {255, 255, 255, 120});
    textShadow("N", x + size / 2 - MeasureText("N", 16) / 2, y + 3, 16, WHITE);
}

void Hud::drawBigMap(int sw, int sh, const World& w, const Player& p) const {
    DrawRectangle(0, 0, sw, sh, {0, 0, 0, 170});
    const MapView& mv = curMap();
    if (!mv.tex.id) {
        textCenter("Loading map...", sw / 2, sh / 2 - 12, 24, WHITE);
        return;
    }
    float scale = std::min((sw - 80.f) / mv.tex.width, (sh - 120.f) / mv.tex.height);
    float mw = mv.tex.width * scale, mh = mv.tex.height * scale;
    float x0 = (sw - mw) / 2, y0 = (sh - mh) / 2 + 20;
    DrawTexturePro(mv.tex, {0, 0, (float)mv.tex.width, (float)mv.tex.height}, {x0, y0, mw, mh}, {0, 0}, 0, WHITE);
    BeginScissorMode((int)x0, (int)y0, (int)mw, (int)mh);
    auto S2 = [&](float wx, float wz) { return Vector2{x0 + (wx - mv.x0) / mv.res * scale, y0 + (wz - mv.z0) / mv.res * scale}; };
    for (const auto& l : w.labels) {
        Vector2 lp = S2(l.x, l.z);
        int fs = l.size == 2 ? 22 : (l.size == 1 ? 18 : 13);
        Color c = l.size == 2 ? Color{220, 235, 255, 230} : Color{40, 40, 50, 255};
        if (l.size >= 1) c = {255, 255, 255, 235};
        int tw = MeasureText(l.name, fs);
        if (l.size == 0) DrawText(l.name, (int)lp.x - tw / 2 + 1, (int)lp.y + 1, fs, {255, 255, 255, 140});
        DrawText(l.name, (int)lp.x - tw / 2, (int)lp.y, fs, c);
    }
    for (size_t i = 0; i < w.spots.size(); i++) {
        Vector2 sp = S2(w.spots[i].pos.x, w.spots[i].pos.z);
        DrawCircleV(sp, 11, {30, 30, 40, 230});
        if (i >= 10) { DrawCircleV(sp, 3, WHITE); continue; }
        char b[4];
        snprintf(b, sizeof b, "%d", (int)((i + 1) % 10));
        DrawText(b, (int)sp.x - MeasureText(b, 16) / 2, (int)sp.y - 8, 16, WHITE);
    }
    for (const auto& tk : w.tokens)
        if (!tk.got) DrawCircleV(S2(tk.pos.x, tk.pos.z), 5, {255, 200, 40, 255});
    drawPlayerArrow(S2(p.pos.x, p.pos.z), p.yaw, 11, {230, 40, 40, 255});
    EndScissorMode();
    textCenter("MAP  -  press a number key to travel there,  M to close", sw / 2, 20, 22, WHITE);
}

struct PickerLayout {
    int px, py;
    Camera2D camera{};
    PickerLayout(int sw, int sh, int spots, bool title) : px(sw / 2 - 330), py(title ? 120 : 16) {
        // Fit the entire list and the confirmation hint in one virtual canvas.
        float height = py + 174.f + spots * 34;
        camera.zoom = std::min({1.f, sw / 692.f, sh / height});
        camera.target = {sw * .5f, height * .5f};
        camera.offset = {sw * .5f, sh * .5f};
    }
    Vector2 mouse() const { return GetScreenToWorld2D(GetMousePosition(), camera); }
    Rectangle spotRect(int i) const { return {(float)px + 20, (float)py + 90 + i * 34, 380, 30}; }
    Rectangle tagRect(int zone) const { return {(float)px + 430, (float)py + 306 + zone * 42, 210, 36}; }
    Rectangle todRect(int t) const { return {(float)px + 430, (float)py + 120 + t * 50, 210, 40}; }
};

PickerAction Hud::updatePicker(int sw, int sh, int spotCount, bool title, int& pickIdx, int& preset) const {
    PickerAction act{};
    if (spotCount <= 0) return act;
    if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S)) pickIdx = (pickIdx + 1) % spotCount;
    if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W)) pickIdx = (pickIdx + spotCount - 1) % spotCount;
    if (IsKeyPressed(KEY_RIGHT) || IsKeyPressed(KEY_D)) preset = (preset + 1) % 3;
    if (IsKeyPressed(KEY_LEFT) || IsKeyPressed(KEY_A)) preset = (preset + 2) % 3;
    for (int k = 0; k < 10 && k < spotCount; k++)
        if (IsKeyPressed(k == 9 ? KEY_ZERO : KEY_ONE + k)) pickIdx = k;
    PickerLayout lay(sw, sh, spotCount, title);
    Vector2 m = lay.mouse();
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        for (int i = 0; i < spotCount; i++) {
            if (CheckCollisionPointRec(m, lay.spotRect(i))) {
                if (pickIdx == i) act.confirmed = true;
                pickIdx = i;
            }
        }
        for (int t = 0; t < 3; t++)
            if (CheckCollisionPointRec(m, lay.todRect(t))) preset = t;
    }
    for (int zone = 0; zone < 2; ++zone) {
        if (IsKeyPressed(zone ? KEY_Z : KEY_Q) ||
            (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(m, lay.tagRect(zone)))) {
            act.tagZone = zone;
            act.confirmed = true;
        }
    }
    if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE)) act.confirmed = true;
    else if (!title && IsKeyPressed(KEY_TAB)) act.closed = true;
    return act;
}

void Hud::drawPicker(int sw, int sh, const HudParams& hp) const {
    int n = (int)hp.w.spots.size();
    PickerLayout lay(sw, sh, n, hp.title);
    BeginMode2D(lay.camera);
    if (hp.title) textCenter("SF SKATE", sw / 2, 20, 80, {245, 95, 60, 255});
    int px = lay.px, py = lay.py;
    DrawRectangle(px, py, 660, 120 + n * 34, {10, 14, 22, 215});
    DrawRectangleLines(px, py, 660, 120 + n * 34, {255, 255, 255, 60});
    textShadow(hp.title ? "WHERE DO YOU WANT TO START?" : "CHANGE LOCATION / TIME", px + 20, py + 18, 28, WHITE);
    textShadow("FREE SKATE   /   LANDMARK", px + 20, py + 60, 18, {255, 210, 60, 255});
    textShadow("TIME OF DAY", px + 430, py + 60, 18, {255, 210, 60, 255});
    for (int i = 0; i < n; i++) {
        Rectangle r = lay.spotRect(i);
        int y = (int)r.y;
        bool sel = i == hp.pickIdx;
        if (sel) DrawRectangle(px + 16, y - 2, 388, 32, {245, 95, 60, 220});
        if (i < 10) DrawText(TextFormat("%d", (i + 1) % 10), px + 28, y + 4, 20, sel ? WHITE : Color{150, 160, 180, 255});
        DrawText(hp.w.spots[i].name, px + 60, y + 4, 22, WHITE);
    }
    const Color TOD[3] = {{120, 180, 240, 255}, {240, 150, 80, 255}, {60, 70, 130, 255}};
    for (int t = 0; t < 3; t++) {
        Rectangle r = lay.todRect(t);
        bool sel = t == hp.preset;
        DrawRectangle((int)r.x, (int)r.y, (int)r.width, (int)r.height, sel ? TOD[t] : Color{40, 45, 60, 255});
        if (sel) DrawRectangleLines((int)r.x, (int)r.y, (int)r.width, (int)r.height, WHITE);
        DrawText(PRESET_NAMES[t], (int)r.x + 15, (int)r.y + 10, 22, WHITE);
    }
    textShadow("STREET TAG   /   5 MIN", px + 430, py + 278, 17, GOLD);
    for (int zone = 0; zone < 2; ++zone) {
        Rectangle r = lay.tagRect(zone);
        DrawRectangleRec(r, CheckCollisionPointRec(lay.mouse(), r) ? Color{190, 73, 46, 255} : Color{47, 66, 88, 255});
        DrawText(zone ? "Z   The Mission" : "Q   Financial District", r.x + 10, r.y + 9, 17, WHITE);
    }
    DrawText(hp.title ? "Arrows to select" : "Tab to resume", px + 430, py + 396, 16, LIGHTGRAY);
    float a = 0.6f + 0.4f * sinf((float)GetTime() * 4.f);
    textCenter(hp.title ? "Press ENTER to drop in" : "Press ENTER to go there", sw / 2, py + 130 + n * 34, 28,
               {255, 230, 120, (unsigned char)(255 * a)});
    EndMode2D();
}

void Hud::drawControlsHelp(int sw, int sh, const HudParams& hp) const {
    const char* skateLines[] = {
        "CONTROLS", "W / Up|push", "S / Down|brake (+ A/D powerslide)", "Ctrl / X|powerslide / speed-check",
        "A / D|steer / spin / balance", "Shift|tuck (go faster)", "Space|ollie / jump / skitch launch",
        "J / K / L|kickflip, heelflip, shove-it", "I (hold)|grab", "E|skitch / train / jetski / plane",
        "Land on rails & ledges to grind", "Right mouse|look around", "Wheel / C|zoom / camera",
        "Tab / Q|landmark / street tag", "M / 1-0|map / teleport", "T / F1-F3|time of day",
        "F / G / R / P|fog / rain / reset / pause",
        TextFormat("V / U|graphics: %s / %d%%", Renderer::QUALITY_NAMES[hp.r.quality], hp.r.scalePercent),
        TextFormat("B / N|blur: %s / sharp: %s", hp.r.motionBlur ? "On" : "Off", Renderer::SHARP_NAMES[hp.r.sharpen]),
        TextFormat("Y / H|fps cap: %s / hide help", hp.cap60 ? "60" : "Max")};
    const char* skiLines[] = {"JET SKI", "W|go", "S|brake", "A D|steer", "Shift|boost", "E|hop off at the shore",
                              "Right mouse|look around", "H|hide controls"};
    const char* planeLines[] = {"SEAPLANE", "W / S|throttle (S also brakes on land)", "A D|steer or roll in flight",
                                "Space|nose up (take off at 55 mph)", "Shift|nose down", "Shift + S|back up on land",
                                "Hold|loops, rolls, upside down",
                                "Landing|slow, level approach to water or clear land", "E|exit on land or near shore",
                                "Wheel|zoom", "H|hide controls"};
    const char* tagLines[] = {"STREET TAG", "W / S|push / brake", "A / D|steer", "Space|ollie", "P|pause",
                              "Tab|choose zone", "Q|leave tag", "H|hide controls"};
    if (hp.tag && sh < 450) return;
    const char** lines = hp.tag ? tagLines : hp.js.riding ? skiLines : hp.sp.riding ? planeLines : skateLines;
    const int n = hp.tag ? (int)(sizeof(tagLines) / sizeof(*tagLines)) : hp.js.riding ? (int)(sizeof(skiLines) / sizeof(*skiLines))
                : hp.sp.riding ? (int)(sizeof(planeLines) / sizeof(*planeLines)) : (int)(sizeof(skateLines) / sizeof(*skateLines));
    Color head = hp.js.riding ? Color{120, 220, 255, 255} : hp.sp.riding ? Color{255, 225, 140, 255} : Color{255, 210, 60, 255};
    auto split = [](const char* l, std::string& key) {
        const char* bar = strchr(l, '|');
        if (bar) key.assign(l, bar - l);
        return bar ? bar + 1 : nullptr;
    };
    const int headGap = 6;
    int mode = hp.tag ? 3 : hp.js.riding ? 1 : hp.sp.riding ? 2 : 0;
    struct HelpLayoutCache {
        int sw = -1, sh = -1, mode = -1, quality = -1, scale = -1, sharpen = -1;
        bool blur = false, cap60 = false;
        int fs = 18, hw = 0, hh = 0, kc = 0;
    };
    static HelpLayoutCache cache;
    if (cache.sw != sw || cache.sh != sh || cache.mode != mode || cache.quality != hp.r.quality ||
        cache.scale != hp.r.scalePercent || cache.blur != hp.r.motionBlur ||
        cache.sharpen != hp.r.sharpen || cache.cap60 != hp.cap60) {
        auto keyCol = [&](int fs) {
            int w = 0; std::string k;
            for (int i = 1; i < n; i++) if (split(lines[i], k)) w = std::max(w, MeasureText(k.c_str(), fs) + 14);
            return w;
        };
        auto panelW = [&](int fs, int kc) {
            int w = 0; std::string k;
            for (int i = 0; i < n; i++) {
                const char* act = i ? split(lines[i], k) : nullptr;
                w = std::max(w, act ? kc + MeasureText(act, fs) : MeasureText(lines[i], i == 0 ? fs + 4 : fs));
            }
            return w + 28;
        };
        auto panelH = [&](int fs) { return 10 + n * (fs + 4) + headGap + 8; };
        int fs = 18, kc = keyCol(fs), hw = panelW(fs, kc);
        while (fs > 10 && (panelH(fs) > sh - 40 - 270 || hw > sw - 32)) {
            fs--; kc = keyCol(fs); hw = panelW(fs, kc);
        }
        while (fs > 10 && panelH(fs) > sh - 32) {
            fs--; kc = keyCol(fs); hw = panelW(fs, kc);
        }
        cache = {sw, sh, mode, hp.r.quality, hp.r.scalePercent, hp.r.sharpen, hp.r.motionBlur, hp.cap60,
                 fs, hw, panelH(fs), kc};
    }
    int fs = cache.fs, hw = cache.hw, hh = cache.hh, kc = cache.kc;
    int hx = std::max(16, sw - hw - 16), hy = std::max(16, std::min(270, sh - 40 - hh));
    DrawRectangle(hx, hy, hw, hh, {0, 0, 0, 140});
    std::string k;
    for (int i = 0; i < n; i++) {
        int y = hy + 10 + i * (fs + 4) + (i > 0 ? headGap : 0);
        const char* act = i ? split(lines[i], k) : nullptr;
        if (act) {
            DrawText(k.c_str(), hx + 14, y, fs, {200, 210, 225, 255});
            DrawText(act, hx + 14 + kc, y, fs, WHITE);
        } else DrawText(lines[i], hx + 14, y, i == 0 ? fs + 4 : fs, i == 0 ? head : WHITE);
    }
}

void Hud::drawCaltrainBanner(int sw, const HudParams& hp) const {
    static const struct { float z; const char* n; } towns[] = {
        {1850, "San Francisco"}, {2400, "South San Francisco"}, {2950, "San Bruno / Millbrae"}, {4000, "Burlingame"},
        {5600, "San Mateo"}, {7000, "Belmont / San Carlos"}, {8400, "Redwood City"}, {8900, "Atherton"}, {1e9f, "Menlo Park"}};
    const char* town = "";
    for (const auto& t : towns) if (hp.camTarget.z < t.z) { town = t.n; break; }
    DrawRectangle(0, 0, sw, 96, {150, 20, 30, 225});
    textShadow("CALTRAIN", 24, 14, 36, WHITE);
    textShadow(TextFormat("%s to %s", hp.ride.dir > 0 ? "Southbound" : "Northbound", hp.w.stations[hp.ride.dest].name),
               24, 56, 22, {255, 225, 200, 255});
    textCenter(town, sw / 2, 20, 34, WHITE);
    textShadow(TextFormat("%.1f km to go", fabsf(hp.ride.target - hp.ride.s) / 1000.f), sw - 300, 18, 30, WHITE);
    textShadow("Space: skip to arrival", sw - 300, 58, 18, {255, 225, 200, 255});
    int bx = sw / 2 - 300, by = 64;
    DrawRectangle(bx, by, 600, 6, {255, 255, 255, 90});
    float L = hp.w.railLen();
    for (const auto& st : hp.w.stations) DrawCircle(bx + (int)(600 * st.s / L), by + 3, 6, WHITE);
    DrawCircle(bx + (int)(600 * hp.ride.s / L), by + 3, 8, {255, 210, 60, 255});
}

void Hud::draw(float dt, int sw, int sh, const HudParams& hp) {
    if (hp.picker) { drawPicker(sw, sh, hp); return; }
    if (hp.title) return;
    if (hp.tag && hp.tag->finished()) return;

    const Player& p = hp.p;
    float spd = p.hspeed();
    if (!hp.ride.on) {
        if (!hp.tag) {
            // score panel
            DrawRectangle(16, 16, 300, 108, {0, 0, 0, 120});
            textShadow(TextFormat("SCORE  %lld", p.score), 28, 26, 30, WHITE);
            textShadow(TextFormat("Tokens  %d / %d", hp.tokensGot, (int)hp.w.tokens.size()), 28, 64, 22, {255, 210, 60, 255});
            textShadow(TextFormat("Best combo  %d", p.bestCombo), 28, 92, 20, {200, 210, 230, 255});
        }
        // speed + district
        const char* dist = hp.w.district(p.pos.x, p.pos.z);
        if (strcmp(dist, lastDistrict) != 0) { lastDistrict = dist; districtT = 3.0f; }
        districtT -= dt;
        DrawRectangle(16, sh - 92, 330, 76, {0, 0, 0, 120});
        textShadow(TextFormat("%d mph", (int)(spd * 2.237f)), 28, sh - 86, 40, WHITE);
        textShadow(dist, 28, sh - 42, 22, {190, 220, 255, 255});
        textShadow(TextFormat("%s (T)", PRESET_NAMES[hp.preset]), 200, sh - 80, 18, {220, 220, 220, 200});
        if (p.state == Player::RIDE && p.slide.amt > 0.2f) {
            unsigned char al = (unsigned char)(clampf((p.slide.amt - 0.2f) / 0.45f, 0.f, 1.f) * 235.f);
            textShadow(hp.wx.wet > 0.25f ? "WET DRIFT" : "POWERSLIDE", 28, sh - 118, 20, {255, 210, 90, al});
        } else if (p.state == Player::SKITCH) {
            textShadow("SKITCH", 28, sh - 118, 20, {255, 190, 80, 240});
        }
        if (!hp.tag && districtT > 0.f) {
            unsigned char al = (unsigned char)(255 * clampf(districtT, 0.f, 1.f));
            textCenter(dist, sw / 2, 40, 40, {255, 255, 255, al});
        }
        // current combo
        if (!p.combo.empty() && (p.state == Player::AIR || p.state == Player::GRIND || p.state == Player::SKITCH || (hp.sp.riding && !hp.sp.grounded()))) {
            std::string s;
            for (size_t i = 0; i < p.combo.size(); i++) { if (i) s += " + "; s += p.combo[i]; }
            textCenter(s.c_str(), sw / 2, sh - 150, 26, {255, 255, 255, 255});
            textCenter(TextFormat("%d  x%d", (int)p.comboPts, (int)p.combo.size()), sw / 2, sh - 118, 30, {255, 210, 60, 255});
        }
        if (p.state == Player::GRIND || p.state == Player::SKITCH) {
            int bx = sw / 2 - 120, by = sh - 190;
            DrawRectangle(bx, by, 240, 12, {0, 0, 0, 150});
            DrawRectangle(sw / 2 - 2, by - 3, 4, 18, WHITE);
            int mx = (int)(sw / 2 + clampf(p.balance, -1.f, 1.f) * 115);
            Color bc = fabsf(p.balance) > 0.7f ? Color{255, 70, 60, 255}
                     : (p.state == Player::SKITCH ? Color{255, 190, 65, 255} : Color{120, 230, 120, 255});
            DrawRectangle(mx - 6, by, 12, 12, bc);
            if (p.state == Player::SKITCH) {
                const char* lbl = (p.skitch.label && p.skitch.label[0]) ? p.skitch.label : "Vehicle";
                textCenter(TextFormat("SKITCHING %s: A / D weave, E or Space to launch", lbl), sw / 2, by - 24, 18, {255, 230, 165, 235});
            } else {
                textCenter("A / D to balance", sw / 2, by - 24, 18, {230, 230, 230, 220});
            }
        }
        if (p.popupT > 0.f) {
            float a = clampf(p.popupT, 0.f, 1.f);
            Color c = p.popupCol;
            c.a = (unsigned char)(255 * a);
            textCenter(p.popup.c_str(), sw / 2, sh / 2 - 140, 48, c);
            if (!p.subPopup.empty()) textCenter(p.subPopup.c_str(), sw / 2, sh / 2 - 86, 22, {255, 255, 255, c.a});
        }
        drawMinimap(sw - 250, 20, 230, hp.w, p, hp.t, hp.tag);
        if (hp.showHelp) drawControlsHelp(sw, sh, hp);
        else if (hp.js.riding || hp.sp.riding)
            textShadow("H  show controls", sw - MeasureText("H  show controls", 18) - 24, 270, 18, {220, 225, 235, 220});
    }
    if (hp.sp.riding) {
        int bx = 16, by = sh - 200;
        DrawRectangle(bx, by, 300, 96, {0, 0, 0, 130});
        const char* mode = hp.sp.onLand ? "ON LAND" : hp.sp.onWater ? "ON WATER"
                         : TextFormat("ALT  %d ft", (int)(hp.sp.altitude(hp.w) * 3.281f));
        textShadow(mode, bx + 14, by + 10, 24, WHITE);
        textShadow("THROTTLE", bx + 14, by + 50, 18, {220, 220, 220, 255});
        DrawRectangle(bx + 120, by + 52, 160, 14, {255, 255, 255, 40});
        DrawRectangle(bx + 120, by + 52, (int)(160 * hp.sp.throttle), 14, {255, 200, 80, 255});
        if (!hp.sp.grounded() && hp.sp.speed < 19.f) textCenter("STALL", sw / 2, 200, 40, {255, 80, 60, 255});
    }
    if (hp.nearStation >= 0 && !hp.ride.on) {
        const char* to = hp.nearStation == hp.menloStation ? "San Francisco (4th & King)" : "Menlo Park";
        promptBar(TextFormat("Press E to ride Caltrain to %s", to), sw, sh - 230, 22, {200, 30, 40, 220}, WHITE);
    } else if (hp.nearSki >= 0) {
        promptBar("Press E to ride the jet ski", sw, sh - 230, 22, {20, 110, 170, 220}, WHITE);
    } else if (hp.nearPlane >= 0) {
        promptBar("Press E to fly the seaplane", sw, sh - 230, 22, {200, 140, 30, 230}, WHITE);
    } else if (hp.running && p.state == Player::RIDE && hp.skitchHint.valid()) {
        const char* lbl = (hp.skitchHint.label && hp.skitchHint.label[0]) ? hp.skitchHint.label : "Vehicle";
        promptBar(TextFormat("Press E to skitch %s", lbl), sw, sh - 230, 22, {215, 95, 35, 225}, WHITE);
    }
    if (hp.ride.on) drawCaltrainBanner(sw, hp);
    if (hp.paused) textCenter("PAUSED", sw / 2, sh / 2 - 30, 60, WHITE);
    if (hp.showMap) drawBigMap(sw, sh, hp.w, p);
    DrawFPS(sw - 100, sh - 30);
}
