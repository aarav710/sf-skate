// SF Skate - skate through a stylized San Francisco.
#include "common.h"
#include "world.h"
#include "player.h"
#include "tag_mode.h"
#include "skybasis.h"
#include "gfx_util.h"
#include "traffic.h"
#include "audio.h"
#include "models.h"
#include "jetski.h"
#include "gondola.h"
#include "seaplane.h"
#include "render.h"
#include "weather.h"
#include "fx.h"
#include "autotest.h"
#include "birds.h"
#include "instance.h"
#include "camera_rig.h"
#include "hud.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

// ---------------------------------------------------------------- frame pacing
struct FramePacer {
    bool cap60 = true;
    int hz = 60;
    double period = 1 / 60.0;
    double next = 0.0;
    double wakeMargin = .00018;

    void updatePeriod() {
        hz = GetMonitorRefreshRate(GetCurrentMonitor());
        if (hz <= 0) hz = 60;
        period = std::max(1L, lround(hz / 60.0)) / (double)hz;
    }
    bool nativeVSync() const { return !cap60 || (hz <= 65 && IsWindowState(FLAG_VSYNC_HINT)); }
    void waitSlot() {
        if (IsWindowResized()) updatePeriod();
        double now = GetTime();
        // On a 60 Hz display with VSync enabled, swap presentation already paces natively
        // at 60 fps without burning a CPU core in a software spin loop.
        if (nativeVSync()) { next = now; return; }
        next += period;
        // Keep the display cadence through small overruns. Reset after a
        // stall so the next frame never has to catch up a whole refresh.
        if (now >= next + period * .5) { next = now; return; }
        if (now >= next) return;
        if (next - now > wakeMargin) {
            double wake = next - wakeMargin;
            std::this_thread::sleep_for(std::chrono::duration<double>(wake - now));
            // Respond to scheduler jitter quickly, then taper the short spin window (<= 350 us).
            wakeMargin = std::clamp(std::max(wakeMargin * .95, GetTime() - wake + .00004), .00005, .00035);
        }
        while (GetTime() < next) {
#if defined(__x86_64__) || defined(_M_X64)
            __builtin_ia32_pause();
#elif defined(__aarch64__)
            asm volatile("yield");
#else
            std::this_thread::yield();
#endif
        }
    }
    void afterSwap() {
        if (nativeVSync()) return;
        // Gently phase-lock next to post-swap vblank so 120 Hz ProMotion VSync never beats into 25 ms stutters.
        double post = GetTime();
        double drift = post - next;
        if (fabs(drift) > period * 0.45) next = post;
        else next += drift * 0.25;
    }
};

// ---------------------------------------------------------------- lighting presets
struct Sky {
    Vector3 sunDir, sunCol, amb, top, horizon, fog;
    float night;
    Vector3 gain;             // color grade: tint, saturation, contrast, how much the lights bloom
    float sat, contrast, bloom;
    Vector3 lift;             // raises the shadows a little
    float roll;               // how early bright colors burn toward white (keeps sunlit pastels apart)
};
static constexpr Sky PRESETS[3] = {
    // day: crisp and a little cool in the shade
    {{-0.3547f, 0.8108f, 0.4561f}, {0.84f, 0.8f, 0.72f}, {0.38f, 0.42f, 0.5f},
     {0.32f, 0.55f, 0.88f}, {0.76f, 0.85f, 0.94f}, {0.76f, 0.84f, 0.92f}, 0.0f,
     {1.0f, 1.0f, 1.0f}, 1.04f, 1.05f, 0.35f, {0, 0, 0}, 0.0f},
    // golden hour: sun setting over the Pacific, ~16 degrees up
    {{-0.9285f, 0.2682f, 0.2579f}, {1.4f, 0.9f, 0.5f}, {0.42f, 0.36f, 0.38f},
     {0.22f, 0.3f, 0.56f}, {0.98f, 0.66f, 0.44f}, {0.88f, 0.66f, 0.55f}, 0.35f,
     {1.1f, 1.0f, 0.86f}, 1.05f, 1.03f, 0.7f, {0.016f, 0.012f, 0.01f}, 1.0f},
    // night: moonlit blue, lights bloom
    {{0.3841f, 0.7682f, -0.5121f}, {0.22f, 0.26f, 0.4f}, {0.1f, 0.11f, 0.17f},
     {0.01f, 0.02f, 0.06f}, {0.07f, 0.09f, 0.16f}, {0.07f, 0.09f, 0.15f}, 1.0f,
     {0.96f, 0.99f, 1.06f}, 0.96f, 1.06f, 1.1f, {0, 0, 0}, 0.0f},
};

static Sky lerpSky(const Sky& a, const Sky& b, float t) {
    return {Vector3Normalize(Vector3Lerp(a.sunDir, b.sunDir, t)), Vector3Lerp(a.sunCol, b.sunCol, t), Vector3Lerp(a.amb, b.amb, t),
            Vector3Lerp(a.top, b.top, t), Vector3Lerp(a.horizon, b.horizon, t), Vector3Lerp(a.fog, b.fog, t), lerpf(a.night, b.night, t),
            Vector3Lerp(a.gain, b.gain, t), lerpf(a.sat, b.sat, t), lerpf(a.contrast, b.contrast, t), lerpf(a.bloom, b.bloom, t),
            Vector3Lerp(a.lift, b.lift, t), lerpf(a.roll, b.roll, t)};
}
static Color toColor(Vector3 v) {
    return {(unsigned char)clampf(v.x * 255, 0, 255), (unsigned char)clampf(v.y * 255, 0, 255),
            (unsigned char)clampf(v.z * 255, 0, 255), 255};
}

// ---------------------------------------------------------------- SFO air traffic
// One jet takes off west on runway 28R and one lands on 28L, on a 75 second loop.
struct Jet { Vector3 pos; float yaw, pitch; bool visible; Color livery; };
static void airTraffic(float t, Jet out[2]) {
    const float Y = AIRPORT_Y;
    float a = fmodf(t, 75.f);
    {
        Jet& j = out[0];
        j.livery = {30, 60, 140, 255};
        j.yaw = PI;
        float x, alt = 0, pitch = 0;
        if (a < 28) {
            x = 2600 - 0.5f * 2.2f * a * a;
            if (a > 22) { alt = sq(a - 22) * 0.45f; pitch = 0.1f * (a - 22) / 6; }
        } else {
            x = 2600 - 0.5f * 2.2f * 28 * 28 - 62 * (a - 28);
            alt = sq(6) * 0.45f + 13 * (a - 28);
            pitch = 0.2f;
        }
        j.pos = {x, Y + alt, 2262};
        j.pitch = pitch;
        j.visible = true;
    }
    {
        Jet& j = out[1];
        j.livery = {190, 30, 40, 255};
        j.yaw = PI;
        float b = fmodf(t + 30, 75.f);
        float x, alt;
        if (b < 30) { x = 2560 + 70 * (30 - b); alt = (x - 2560) * 0.052f; j.pitch = 0.04f; }
        else { float tau = std::min(b - 30, 27.f); x = 2560 - (70 * tau - 0.5f * 2.6f * tau * tau); alt = 0; j.pitch = 0; }
        j.pos = {x, Y + alt, 2182};
        j.visible = b < 62;
    }
}

static Texture2D buildSoftShadowTex() {
    Image img = GenImageColor(32, 32, {0, 0, 0, 0});
    Color* px = (Color*)img.data;
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            float dx = (x + 0.5f) / 16.f - 1.f, dy = (y + 0.5f) / 16.f - 1.f;
            float r2 = dx * dx + dy * dy;
            float a = r2 < 1.f ? expf(-r2 * 4.5f) * (1.f - r2) : 0.f;
            px[y * 32 + x] = {255, 255, 255, (unsigned char)clampf(a * 255.f, 0.f, 255.f)};
        }
    Texture2D tex = LoadTextureFromImage(img);
    UnloadImage(img);
    SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
    return tex;
}

// ---------------------------------------------------------------- application state
struct App {
    World W;
    Player P;
    TagMode tag;
    Traffic T;
    Sfx S;
    JetSkis JS;
    Seaplanes SP;
    Gondolas GO;
    Renderer R;
    Weather WX;
    SkateFx FX;
    Birds BI;
    CameraRig CAM;
    Hud HUD;
    AmbienceDriver ambDriver;
    AutotestRunner at;
    FramePacer pacer;

    rlRenderBatch frameBatch{};
    Texture2D softShadowTex{};

    int preset = 0, pickIdx = 0, tokensGot = 0, menloStation = 0;
    Sky sky = PRESETS[0];
    // The shader calibrates full-strength marine banks at 20x daytime haze.
    // Stop partway through that blend so the hills and sunset stay visible.
    static constexpr float dayHaze = 0.00011f;
    static constexpr float fogPreset = 0.00095f;
    bool skySnap = true, heavyFog = false;
    float fogDen = dayHaze, titleT = 0, airT = 0;
    float marine = 0, immersion = 0;
    bool showHelp = true, showMap = false, title = true, paused = false, picker = true;
    CaltrainRide ride{};

    struct VehiclePrompts { int nearStation = -1, nearSki = -1, nearPlane = -1; bool justMounted = false; };

    void snapCameraAndFx(Vector3 p, float y) {
        P.fx.hitstopT = 0.f;
        CAM.snap(p, y);
        FX.clear();
    }

    void leaveVehicles() {
        ride.on = false;
        JS.forceDismount();
        SP.forceDismount();
    }

    void startTag(int zone) {
        leaveVehicles();
        paused = showMap = false;
        tag.start(W, P, GetRandomValue(1, 1000000000), zone);
        snapCameraAndFx(P.pos, P.yaw);
    }

    void teleportTo(int idx, const char* subtitle, bool unpause) {
        tag.it = -1;
        W.updateRegions(W.spots[idx].pos, W.spots[idx].pos.z > 2400.f);
        leaveVehicles();
        P.spawn(W.spots[idx].pos, W.spots[idx].yaw);
        snapCameraAndFx(P.pos, P.yaw);
        P.say(W.spots[idx].name, {200, 230, 255, 255}, subtitle);
        showMap = false;
        if (unpause) paused = false;
    }

    void startup() {
        SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIGHDPI);
        InitWindow(1600, 900, "SF Skate");
        SetWindowFocused();
        if (GetRenderWidth() >= 2 * GetScreenWidth()) R.scalePercent = 75;
        if (const char* value = getenv("SFSKATE_SCALE")) {
            int scale = atoi(value);
            if (scale == 50 || scale == 75 || scale == 100) R.scalePercent = scale;
        }
        if (const char* value = getenv("SFSKATE_BLUR")) R.motionBlur = atoi(value) != 0;
        if (const char* value = getenv("SFSKATE_SHARPEN")) R.sharpen = std::max(0, std::min(2, atoi(value)));
        SetTargetFPS(0);
        pacer.updatePeriod();
        double startT0 = GetTime();
        S.startAsyncInit();

        Hud::drawLoading("Starting up", 0);
        double genT0 = GetTime();
        W.earlyBake = true;
        W.generate(Hud::drawLoading);
        releaseMallocPages();
        TraceLog(LOG_INFO, "SFSKATE: generated in %.2fs", GetTime() - genT0);

        bool asyncFarSouth = getenv("SFSKATE_BAKEHASH") == nullptr;
        bool manyCores = std::thread::hardware_concurrency() >= 4;
        std::thread actorsTh;
        auto runActors = [&] { T.init(W); JS.place(W); SP.place(W); GO.init(W); BI.init(W); };
        if (manyCores) actorsTh = std::thread(runActors);

        W.upload([this] {
            if (getenv("SFSKATE_QUALITY")) R.quality = clampf((float)atoi(getenv("SFSKATE_QUALITY")), 0, 2);
            double rT0 = GetTime();
            R.init(W);
            inst::init();
            TraceLog(LOG_INFO, "SFSKATE: renderer init in %.3fs", GetTime() - rT0);
            WX.init();
        }, asyncFarSouth);
        inst::uploadStatic(W);
        R.uploadSigns(W);
        if (getenv("SFSKATE_BAKEHASH")) writeBakeHash(W, getenv("SFSKATE_BAKEHASH"));

        if (!manyCores) runActors();
        frameBatch = rlLoadRenderBatch(8, 1024);
        rlSetRenderBatchActive(&frameBatch);
        inst::setFrameBatch(&frameBatch);
        softShadowTex = buildSoftShadowTex();

        if (actorsTh.joinable()) actorsTh.join();
        W.pumpBackgroundUpload(0.02);
        if (!W.hasPendingBake()) W.compactHeightfields();
        releaseMallocPages();
        S.finishInit();
        if (getenv("SFSKATE_UNCAP")) pacer.cap60 = false;
        else SetWindowState(FLAG_VSYNC_HINT);
        pacer.updatePeriod();

        TraceLog(LOG_INFO, "SFSKATE: %d seaplanes moored", (int)SP.moored.size());
        if (getenv("SFSKATE_SKI")) for (auto& s : SP.moored) TraceLog(LOG_INFO, "SFSKATE: seaplane at %.0f,%.0f yaw %.2f", s.pos.x, s.pos.z, s.yaw);
        TraceLog(LOG_INFO, "SFSKATE: %d gondola lines, %d cabins", (int)W.gondolas.size(), (int)GO.cabins.size());
        if (getenv("SFSKATE_SKI")) for (auto& g : W.gondolas) TraceLog(LOG_INFO, "SFSKATE: gondola from %.0f,%.0f len %.0f", g.path[0].x, g.path[0].z, g.len);
        TraceLog(LOG_INFO, "SFSKATE: %d jet skis moored along the shore", (int)JS.skis.size());
        if (getenv("SFSKATE_SKI")) for (auto& s : JS.skis) TraceLog(LOG_INFO, "SFSKATE: ski at %.0f,%.0f yaw %.2f", s.pos.x, s.pos.z, s.yaw);

        if (getenv("SFSKATE_RAIN")) WX.raining = true, WX.rain = WX.wet = 1;
        if (getenv("SFSKATE_NIGHT")) preset = 2;
        if (getenv("SFSKATE_TOD")) preset = atoi(getenv("SFSKATE_TOD")) % 3;
        if (getenv("SFSKATE_FOG")) heavyFog = true, fogDen = fogPreset;
        if (getenv("SFSKATE_NOHELP")) showHelp = false;
        rlDisableBackfaceCulling();

        menloStation = (int)W.stations.size() - 1;
        P.spawn(W.spots[0].pos, W.spots[0].yaw);
        CAM.init(P.pos, P.yaw);
        at.init(W);
        TraceLog(LOG_INFO, "SFSKATE: world ready in %.2fs. chunks=%d platforms=%d rails=%d cars=%d peds=%d",
                 GetTime() - startT0, (int)W.chunks.size(), (int)W.plats.size(), (int)W.rails.size(), (int)T.cars.size(), (int)T.peds.size());
    }

    Input handleInput(float dt, int sw, int sh) {
        bool justStarted = false;
        if (tag.finished() && !picker) {
            if (IsKeyPressed(KEY_ENTER)) startTag(tag.zone);
            else if (IsKeyPressed(KEY_TAB)) picker = true;
            else if (IsKeyPressed(KEY_Q)) {
                tag.it = -1;
                P.say("Free Skate", WHITE);
            }
            return {};
        }
        if (title) titleT += dt;
        if (picker && !at.enabled()) {
            PickerAction pa = HUD.updatePicker(sw, sh, (int)W.spots.size(), title, pickIdx, preset);
            if (pa.confirmed) {
                title = false; picker = false; justStarted = true;
                if (pa.tagZone >= 0) startTag(pa.tagZone);
                else teleportTo(pickIdx, PRESET_NAMES[preset], true);
            } else if (pa.closed) {
                picker = false;
            }
        } else if (!title) {
            if (IsKeyPressed(KEY_TAB)) { picker = true; showMap = false; }
            if (IsKeyPressed(KEY_H)) showHelp = !showHelp;
            if (IsKeyPressed(KEY_M)) showMap = !showMap;
            if (IsKeyPressed(KEY_P)) paused = !paused;
        }
        if (IsKeyPressed(KEY_T)) {
            preset = (preset + 1) % 3;
            if (!title && !picker) P.say(PRESET_NAMES[preset], {255, 225, 160, 255}, "Time of day");
        }
        if (!title && !picker) {
            if (IsKeyPressed(KEY_F1)) { preset = 0; P.say(PRESET_NAMES[0], {255, 225, 160, 255}, "Time of day"); }
            if (IsKeyPressed(KEY_F2)) { preset = 1; P.say(PRESET_NAMES[1], {255, 225, 160, 255}, "Time of day"); }
            if (IsKeyPressed(KEY_F3)) { preset = 2; P.say(PRESET_NAMES[2], {255, 225, 160, 255}, "Time of day"); }
        }
        if (IsKeyPressed(KEY_F)) heavyFog = !heavyFog;
        if (IsKeyPressed(KEY_G) && !title) {
            WX.raining = !WX.raining;
            P.say(WX.raining ? "Rain" : "Clearing up", {190, 210, 235, 255},
                  WX.raining ? "Streets get wet and shiny (G)" : "The streets will dry out");
        }
        if (IsKeyPressed(KEY_V) && !title) {
            R.setQuality((R.quality + 2) % 3);
            P.say(TextFormat("Graphics: %s", Renderer::QUALITY_NAMES[R.quality]), WHITE,
                  R.quality == 2 ? "Sharp + distant shadows, soft occlusion, HDR, bloom"
                : R.quality == 1 ? "Softer + distant shadows, bloom" : "No sun shadows or bloom (fastest)");
        }
        if (IsKeyPressed(KEY_U) && !title) {
            R.scalePercent = R.scalePercent == 50 ? 100 : R.scalePercent - 25;
            P.say(TextFormat("Render scale: %d%%", R.scalePercent), WHITE, "U cycles 100%, 75%, 50%");
        }
        if (IsKeyPressed(KEY_B) && !title) {
            R.motionBlur = !R.motionBlur;
            P.say(R.motionBlur ? "Speed blur on" : "Speed blur off", WHITE);
        }
        if (IsKeyPressed(KEY_N) && !title) {
            R.sharpen = (R.sharpen + 1) % 3;
            P.say(TextFormat("Sharpening: %s", Renderer::SHARP_NAMES[R.sharpen]), WHITE);
        }
        if (IsKeyPressed(KEY_Y) && !title) {
            pacer.cap60 = !pacer.cap60;
            pacer.updatePeriod();
            P.say(pacer.cap60 ? "Frame rate: 60" : "Frame rate: Max", WHITE,
                  pacer.cap60 ? "Capped at 60 fps" : "Matches the display's refresh rate");
        }
        if (IsKeyPressed(KEY_C)) CAM.cycleMode();
        if (!title && !picker) {
            int n = std::min(10, (int)W.spots.size());
            for (int k = 0; k < n; k++)
                if (IsKeyPressed(k == 9 ? KEY_ZERO : KEY_ONE + k))
                    teleportTo(k, "Teleported", false);
            if (!justStarted && IsKeyPressed(KEY_Q) && !paused && !showMap && !ride.on && !JS.riding && !SP.riding) {
                if (tag.active()) {
                    tag.it = -1;
                    P.say("Free Skate", WHITE);
                } else {
                    startTag(0);
                }
            }
            if (IsKeyPressed(KEY_R) && !paused && !showMap && !ride.on) {
                JS.forceDismount(true, P.pos);
                SP.forceDismount();
                P.respawnSafe(W);
                snapCameraAndFx(P.pos, P.yaw);
                P.say("Reset", WHITE);
            }
        }
        Input in;
        in.steer = (IsKeyDown(KEY_D) || IsKeyDown(KEY_RIGHT) ? 1.f : 0.f) - (IsKeyDown(KEY_A) || IsKeyDown(KEY_LEFT) ? 1.f : 0.f);
        in.push = IsKeyDown(KEY_W) || IsKeyDown(KEY_UP);
        in.brake = IsKeyDown(KEY_S) || IsKeyDown(KEY_DOWN);
        in.tuck = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
        in.slide = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL) || IsKeyDown(KEY_X);
        in.ollie = IsKeyPressed(KEY_SPACE) && !justStarted;
        in.ollieHeld = IsKeyDown(KEY_SPACE);
        in.kickflip = IsKeyPressed(KEY_J);
        in.heelflip = IsKeyPressed(KEY_K);
        in.shove = IsKeyPressed(KEY_L);
        in.grab = IsKeyDown(KEY_I);
        at.applyInput(P, in);
        return in;
    }

    VehiclePrompts updateVehicles(float dt, Input& in, bool& running, bool& hitstopFrozen) {
        VehiclePrompts vp{};
        auto enterVehicle = [&]() {
            tag.it = -1;
            P.ev = {};
            P.fx.hitstopT = 0.f;
            running = false;
            hitstopFrozen = false;
        };
        // Priority 1: Caltrain boarding
        if (running && P.state != Player::BAIL && P.state != Player::SKITCH) {
            float s;
            float d = W.railDistance(P.pos.x, P.pos.z, &s);
            for (int i = 0; i < (int)W.stations.size(); i++)
                if (d < 14 && fabsf(s - W.stations[i].s) < 80) vp.nearStation = i;
        }
        if (vp.nearStation >= 0 && IsKeyPressed(KEY_E)) {
            int dest = vp.nearStation == menloStation ? 0 : menloStation;
            float s0 = W.stations[vp.nearStation].s, s1 = W.stations[dest].s;
            ride = {true, s0, s1, 0.f, s1 > s0 ? 1 : -1, dest};
            enterVehicle();
        }
        // Priority 2: Jet ski mount/dismount
        if (running && P.state != Player::BAIL && P.state != Player::SKITCH) vp.nearSki = JS.nearest(P.pos, 10.f);
        if (vp.nearSki >= 0 && IsKeyPressed(KEY_E)) {
            vp.justMounted = true;
            JS.mount(vp.nearSki, P);
            CAM.yaw = P.yaw;
            enterVehicle();
        }
        if (JS.riding && !paused && !picker && !showMap && !title) {
            if (IsKeyPressed(KEY_E) && !vp.justMounted) {
                if (JS.dismount(P, W)) { CAM.yaw = P.yaw; P.say("Back on land", WHITE); }
                else P.say("Get closer to the shore to hop off", WHITE);
            }
            if (JS.riding) { JS.update(dt, in, in.tuck, P, W); T.update(dt, W, P); }
            if (JS.evMount) S.play(S.splash, 0.5f, 1.3f);
            if (JS.evCrash) S.play(S.splash, 0.9f, 0.7f);
            JS.evMount = JS.evCrash = false;
        }
        // Priority 3: Seaplane mount/dismount
        if (running && P.state != Player::BAIL && P.state != Player::SKITCH && vp.nearSki < 0)
            vp.nearPlane = SP.nearest(P.pos, 16.f);
        if (vp.nearPlane >= 0 && IsKeyPressed(KEY_E) && !vp.justMounted) {
            vp.justMounted = true;
            SP.mount(vp.nearPlane, P);
            CAM.yaw = P.yaw;
            enterVehicle();
        }
        if (SP.riding && !paused && !picker && !showMap && !title) {
            // The skater's usual popup timer doesn't run while piloting.
            if (P.popupT > 0) P.popupT -= dt;
            if (IsKeyPressed(KEY_E) && !vp.justMounted) {
                if (SP.dismount(P, W)) { CAM.yaw = P.yaw; P.say("Back on land", WHITE); }
                else P.say(SP.refusalMsg(), WHITE);
            }
            if (SP.riding) {
                bool climb = IsKeyDown(KEY_SPACE), dive = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
                at.applyFlyInput(W, SP, in, climb, dive);
                SP.update(dt, in, climb, dive, P, W);
                T.update(dt, W, P);
                if (!SP.riding) {
                    if (SP.evCrash) snapCameraAndFx(P.pos, P.yaw);
                    else CAM.yaw = P.yaw;
                }
            }
            if (SP.evMount && SP.onWater) S.play(S.splash, 0.4f, 1.5f);
            if (SP.evSplash) { S.play(S.splash, 1.0f, 0.8f); if (!SP.evBanked) P.say("Touchdown", {200, 235, 255, 255}); }
            if (SP.evLand && !SP.evBanked) P.say("Touchdown", {255, 225, 140, 255}, "Hold S to brake, then E to climb out");
            if (SP.evCrash) S.play(S.bail, 1.0f, 0.6f);
            SP.evMount = SP.evSplash = SP.evLand = SP.evCrash = false;
        }
        // Active Caltrain ride
        if (ride.on && !paused && !picker && !showMap) {
            float remain = (ride.target - ride.s) * ride.dir;
            float vt = std::min(120.f, sqrtf(2 * 5.f * std::max(remain, 0.f)));
            ride.v += clampf(vt - ride.v, -6 * dt, 4 * dt);
            ride.v = std::max(ride.v, remain > 1 ? 2.f : 0.f);
            ride.s += ride.dir * ride.v * dt;
            T.update(dt, W, P);
            if (remain < 0.5f || IsKeyPressed(KEY_SPACE)) {
                float yaw;
                Vector3 p = W.caltrainDropoff(ride.dest, &yaw);
                P.spawn(p, yaw);
                snapCameraAndFx(p, yaw);
                P.say(W.stations[ride.dest].name, {255, 225, 160, 255}, "Arrived by Caltrain");
                ride.on = false;
            }
        }
        // Priority 4: Skitch E key
        if (running && !vp.justMounted) {
            bool canSkitchKey = (P.state == Player::SKITCH) || (vp.nearStation < 0 && vp.nearSki < 0 && vp.nearPlane < 0);
            if (canSkitchKey) {
                if (IsKeyDown(KEY_E)) in.skitch = true;
                if (IsKeyPressed(KEY_E)) in.skitchPressed = true;
            }
        }
        return vp;
    }

    void updateAudioAndFx(float dt, bool running, bool hitstopFrozen, const Input& in) {
        float spd = P.hspeed();
        if (running && !hitstopFrozen) {
            if (P.ev.pop) S.play(S.pop, 0.8f, 1.0f + GetRandomValue(-10, 10) / 100.f);
            if (P.ev.bigStomp) {
                S.playStomp(clampf(P.fx.stompAmt, 0.35f, 1.f));
                CAM.stompDip = std::max(CAM.stompDip, 0.45f + 0.55f * P.fx.stompAmt);
                CAM.landKick = std::max(CAM.landKick, 0.55f + 0.45f * P.fx.stompAmt);
            } else if (P.ev.land) {
                S.play(S.land, 0.9f);
            }
            if (P.ev.land && P.fx.landImpact > 0.15f)
                FX.emitLanding(P.pos, P.ev.bigStomp ? std::max(P.fx.landImpact, 0.6f + 0.4f * P.fx.stompAmt) : P.fx.landImpact, WX.wet);
            if (P.ev.splash) S.play(S.splash, 1.0f);
            else if (P.ev.bail) {
                S.play(S.bail, 0.9f);
                FX.emitLanding(P.pos, 0.75f, WX.wet);
                CAM.landKick = std::max(CAM.landKick, 0.65f);
            }
            if (P.ev.grindStart) S.play(S.clack, 1.0f, 0.7f);
            if (P.ev.skitchGrab) S.playSkitchGrab();
            if (P.ev.skitchRelease) {
                S.playSkitchRelease();
                if (spd > 9.f) CAM.launchKick = std::max(CAM.launchKick, 0.85f);
            }
            if (T.evHonk) S.play(S.honk, 0.6f, 1.0f + GetRandomValue(-15, 15) / 100.f);
            if (P.state == Player::GRIND && P.grindIntensity > 0.02f)
                FX.emitSparks(P.grindTruckPos, Vector3Scale(P.grindDir, spd), P.grindIntensity, dt);
            if (P.state == Player::RIDE && P.slide.amt > 0.05f && P.slide.speed > 2.5f) {
                Vector3 sVel = {cosf(P.yaw) * P.speed, 0.f, sinf(P.yaw) * P.speed};
                FX.emitSlide(P.slide.wheelRear, P.slide.wheelFront, sVel, P.slide.amt, WX.wet, dt);
            } else if (P.state == Player::RIDE && WX.wet > 0.85f && spd > 10.f && fabsf(in.steer) > 0.65f) {
                Vector3 sVel = {cosf(P.yaw) * P.speed, 0.f, sinf(P.yaw) * P.speed};
                FX.emitSlide(P.slide.wheelRear, P.slide.wheelFront, sVel, 0.35f * smooth01(10.f, 22.f, spd), WX.wet, dt);
            }
        }
        if (ride.on) {
            S.setLevels(0.25f + ride.v / 160.f, 0, ride.v / 200.f);
            S.setSlide(0.f, 0.f, WX.wet); S.setSkitch(0.f, 0.f);
        } else if (SP.riding) {
            S.setLevels(0.2f + 0.45f * SP.throttle, 0, fabsf(SP.speed) / 50.f);
            S.setSlide(0.f, 0.f, WX.wet); S.setSkitch(0.f, 0.f);
        } else if (JS.riding) {
            S.setLevels(0.15f + 0.3f * JS.throttle, 0, fabsf(JS.speed) / 24.f);
            S.setSlide(0.f, 0.f, WX.wet); S.setSkitch(0.f, 0.f);
        } else {
            float rollLvl = running && (P.state == Player::RIDE || P.state == Player::SKITCH) ? (spd / 14.f) * (1.f - 0.55f * P.slide.amt) : 0.f;
            float grindLvl = running && P.state == Player::GRIND ? 0.8f : 0.f;
            float windLvl = running ? (spd - 6.f) / 22.f : 0.f;
            S.setLevels(rollLvl, grindLvl, windLvl, running && P.state == Player::GRIND ? spd : -1.f);
            S.setSlide(running && P.state == Player::RIDE ? P.slide.amt : 0.f, P.slide.speed, WX.wet);
            S.setSkitch(running && P.state == Player::SKITCH ? 1.f : 0.f, P.skitch.speed);
        }
        ambDriver.update(dt, title, ride.on, ride.on ? CAM.cam.target : P.pos, sky.night, W, T, SP, BI, WX, S);
    }

    void drawMovers(const Camera3D& cam, Vector3 camFwd, float now, bool nearPass) {
        BeginShaderMode(nearPass ? R.city : R.cityFar);
        T.draw(cam.position, camFwd, nearPass);
        if (nearPass) T.drawSignals(W, cam.position);
        BI.draw(cam.position, camFwd, nearPass);
        GO.draw(W, cam.position, nearPass ? 0.f : 240.f, nearPass ? 285.f : 2600.f);
        SP.draw(now, cam.position, nearPass);
        T.drawTrains(W, cam.position, nearPass ? 0.f : 235.f, nearPass ? 295.f : 3000.f);
        if (ride.on) Traffic::drawTrain(W, ride.s, ride.dir, cam.position, nearPass ? 0.f : 235.f, nearPass ? 295.f : 3000.f);
        Jet jets[2];
        airTraffic(airT, jets);
        for (const auto& j : jets) {
            if (!j.visible) continue;
            float d2 = Vector3DistanceSqr(j.pos, cam.position);
            if (nearPass ? d2 > 310.f * 310.f : d2 < 230.f * 230.f) continue;
            drawCarModel(CT_PLANE, j.livery, j.pos, j.yaw, j.pitch, false);
        }
        for (int k = 0; k < 2; k++) {
            float ph = fmodf(airT + k * 38.f, 76.f);
            const float stops[4] = {1460, 1640, 2000, 2165};
            int leg = (int)(ph / 19.f);
            float u = clampf((fmodf(ph, 19.f) - 5.f) / 14.f, 0, 1);
            u = u * u * (3 - 2 * u);
            const int order[4][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}};
            float x = lerpf(stops[order[leg][0]], stops[order[leg][1]], u);
            Vector3 ap = {x, AIRPORT_Y + 10, 1785};
            float d2 = Vector3DistanceSqr(ap, cam.position);
            if (nearPass ? d2 > 295.f * 295.f : d2 < 230.f * 230.f) continue;
            drawCarModel(CT_AIRTRAIN, WHITE, ap, 0, 0, false);
        }
    }

    void renderFrame(float dt, float now, int sw, int sh, bool running, const Input& in,
                     const VehiclePrompts& vp, const SkitchTarget& skitchHint,
                     const Sky& lit, Vector3 fogC, Vector3 horizonC, float rainK, bool captureCache = false) {
        const Camera3D& cam = CAM.cam;
        Vector3 camFwd = CAM.fwd();
        BeginDrawing();
        // shadow cascades
        {
            float strength = title ? 0.f : (1.f - .65f * immersion) * (1.f - 0.75f * rainK);
            int nc = R.planShadows(cam.position, camFwd, sky.sunDir, strength);
            for (int k = 0; k < nc; k++) {
                if (k == 1 && !R.casc1Dirty) continue;
                R.beginCascade(k);
                bool farCasc = (k > 0), coarseFoliage = (k > 0 || nc == 1);
                float zFar = (k == 0) ? 1000.f : 2600.f;
                W.drawCasters(R.lightView[k], R.half[k], zFar, R.depth, farCasc, coarseFoliage);
                inst::drawStaticCasters(W, R.lightView[k], R.half[k], zFar, R.depth, farCasc, coarseFoliage);
                BeginShaderMode(R.depth);
                float ahead = k == 0 ? (nc == 1 ? 70.f : 38.f) : 150.f;
                Vector3 c = Vector3Add(cam.position, Vector3Scale(Vector3Normalize({camFwd.x, 0, camFwd.z}), ahead));
                T.drawCasters(c, k == 0 ? (nc == 1 ? 115.f : 75.f) : 230.f, k == 0 ? 60.f : 0.f);
                T.drawTrains(W, c, 0.f, R.half[k] + 50.f);
                GO.draw(W, c, 0.f, R.half[k] + 40.f);
                if (k == 0) {
                    if (!ride.on && !JS.riding && !SP.riding) P.draw(W, {40, 110, 190, 255}, false);
                    tag.draw(W, c, camFwd, true, R.half[0] + 6.f);
                    JS.draw(now, c, R.half[0] + 15.f);
                }
                inst::flush(R.depth);
                EndShaderMode();
                R.endCascade();
                if (k == 1) R.casc1Dirty = false;
            }
            if (R.farCasc && R.farDirty) {
                R.beginCascade(2);
                W.drawCasters(R.lightView[2], R.half[2], 4400.f, R.depth, true);
                inst::drawStaticCasters(W, R.lightView[2], R.half[2], 4400.f, R.depth, true);
                R.endCascade();
                R.farDirty = false;
            }
        }
        SkyLook sl;
        {
            sl.fwd = camFwd;
            skyBasis(camFwd, cam.up, sl.right, sl.up);
            sl.tanHalf = tanf(cam.fovy * 0.5f * DEG2RAD);
            sl.aspect = (float)sw / sh;
            sl.sunDir = sky.sunDir; sl.sunCol = sky.sunCol;
            sl.top = lit.top;
            sl.horizon = horizonC; sl.fog = fogC;
            sl.night = sky.night; sl.time = now; sl.rain = rainK;
            sl.fogK = immersion;
            sl.marine = marine;
        }
        // Half-res cloud prepass into bloomA + aoA before beginScene so msFbo stays 1 unbroken render pass (0 B extra VRAM).
        R.prepareClouds(sl);
        R.beginScene(toColor(fogC));
        // Single unbroken msFbo render pass using split depth ranges:
        // Near opaque writes [0.0, 0.85], Far opaque writes [0.85, 1.0], Sky draws at 1.0.
        // Hardware early-Z rejects 100% of far geometry & sky behind near geometry with zero
        // cover prepass and zero mid-pass glClear(GL_DEPTH_BUFFER_BIT) MSAA color store+load.
        R.opaque(true);
        // 1. Near opaque pass [0.0, 0.85]
        rlSetClipPlanes(0.3, 270.0);
        glDepthRange(0.0, 0.85);
        BeginMode3D(cam);
        R.staticNormals(true);
        W.drawPass(cam, 0, 270, R.city, false);
        inst::drawStaticPass(W, cam, 0, 270, R.city);
        R.staticNormals(false);
        drawMovers(cam, camFwd, now, true);
        if (!title && !ride.on && !JS.riding && !SP.riding) P.draw(W);
        JS.draw(now, cam.position, 285.f);
        tag.draw(W, cam.position, camFwd, false, 270.f);
        for (const auto& t : W.tokens) {
            if (t.got || Vector3DistanceSqr(t.pos, cam.position) > 260.f * 260.f) continue;
            inst::push();
            inst::translate(t.pos.x, t.pos.y + sinf(now * 2) * 0.25f, t.pos.z);
            inst::rotate(now * 120, 0, 1, 0);
            inst::rotate(90, 1, 0, 0);
            inst::cylinder({0, -0.12f, 0}, {0, 0.12f, 0}, 0.8f, 0.8f, 16, {255, 200, 40, M_EMISSIVE});
            inst::cylinder({0, -0.14f, 0}, {0, 0.14f, 0}, 0.55f, 0.55f, 16, {230, 150, 20, M_EMISSIVE});
            inst::pop();
            inst::cube({t.pos.x, t.pos.y - 1.5f + 30, t.pos.z}, 0.15f, 60, 0.15f, {255, 220, 80, M_EMISSIVE});
        }
        inst::flush(R.city);
        EndShaderMode();
        EndMode3D();

        // 2. Far opaque pass [0.85, 1.0] (hardware early-Z rejected behind near opaque)
        rlSetClipPlanes(250.0, 40000.0);
        glDepthRange(0.85, 1.0);
        BeginMode3D(cam);
        R.staticNormals(true);
        W.drawPass(cam, 250, 40000, R.cityFar, true);
        inst::drawStaticPass(W, cam, 250, 40000, R.cityFar);
        R.staticNormals(false);
        drawMovers(cam, camFwd, now, false);
        JS.draw(now, cam.position, 450.f, 235.f);
        tag.draw(W, cam.position, camFwd, false, 520.f, 240.f);
        inst::flush(R.cityFar);
        EndShaderMode();
        EndMode3D();

        // 3. Sky at depth 1.0 (hardware early-Z rejected behind both near and far opaque)
        glDepthRange(0.0, 1.0);
        R.drawSky(sl);

        // 4. Far translucent water & signs [0.85, 1.0] (meet near pass at 270 m so nothing alpha-blends twice)
        rlSetClipPlanes(270.0, 40000.0);
        glDepthRange(0.85, 1.0);
        BeginMode3D(cam);
        R.staticNormals(true);
        R.opaque(false); W.drawWater(cam, 270.f, 40000.f, R.seaFar, true);
        R.drawSigns(cam, 270.f, 480.f, true);
        EndMode3D();

        // 5. Near translucent water, signs, FX & contact shadows [0.0, 0.85]
        rlSetClipPlanes(0.3, 270.0);
        glDepthRange(0.0, 0.85);
        BeginMode3D(cam);
        if (W.hasNearWater(cam.position, 270.f)) {
            R.staticNormals(true);
            R.opaque(false); W.drawWater(cam, 0.3f, 270.f, R.sea, false);
        }
        R.drawSigns(cam, 0.f, 270.f, false);
        R.opaque(false);
        rlDisableDepthMask();
        R.beginFx(FxMode::Lit);
        if (JS.riding || SP.riding) {
            rlSetTexture(softShadowTex.id);
            if (JS.riding) JS.wake.draw(.35f);
            if (SP.riding) SP.wake.draw(1.4f);
            rlSetTexture(0);
        }
        JS.drawFx(cam.position);
        SP.drawFx();
        FX.draw(cam, sky.night, WX.puffTex(), R);
        WX.drawSteam(cam, W, now, sky.night);
        R.setFxMode(FxMode::Decal);
        if (!title && !ride.on && !JS.riding && !SP.riding) P.drawContactShadow(W, softShadowTex, R.nCasc > 0);
        T.drawShadows(cam.position, softShadowTex, R.nCasc > 0);
        R.endFx();
        if (WX.rain >= 0.02f && W.ceiling(cam.position.x, cam.position.z, cam.position.y - 1.7f) >= 1e8f)
            R.drawRainGpu(cam, now, WX.rain);
        rlDrawRenderBatchActive();
        rlEnableDepthMask();
        EndMode3D();
        glDepthRange(0.0, 1.0);
        {
            Vector3 sunDirV = {Vector3DotProduct(sky.sunDir, sl.right),
                               Vector3DotProduct(sky.sunDir, sl.up),
                               -Vector3DotProduct(sky.sunDir, sl.fwd)};
            float sscsK = (R.nCasc > 0 && !title)
                              ? (1.f - smooth01(0.35f, 0.65f, sky.night)) * (1.f - sl.fogK) * (1.f - rainK) : 0.f;
            R.setView(cam.fovy, 0.3f, 270.f, sunDirV, sscsK);
        }
        // post-process & present
        Grade g;
        g.gain = lit.gain; g.sat = lit.sat; g.contrast = sky.contrast;
        g.lift = sky.lift; g.roll = sky.roll;
        g.bloom = sky.bloom * (1.f + .08f * immersion);
        g.vignette = 0.22f;
        float fz = Vector3DotProduct(sky.sunDir, sl.fwd);
        if (fz > 0.12f && sky.sunDir.y > 0.02f) {
            float sx = Vector3DotProduct(sky.sunDir, sl.right) / (fz * sl.tanHalf * sl.aspect);
            float sy = Vector3DotProduct(sky.sunDir, sl.up) / (fz * sl.tanHalf);
            float onScr = 1.f - smooth01(1.05f, 2.15f, std::max(fabsf(sx), fabsf(sy)));
            float gK = (1.f - smooth01(0.32f, 0.6f, sky.sunDir.y)) * (1.f - smooth01(0.6f, 0.9f, sky.night));
            float clearS = (1.f - rainK) * (1.f - 0.65f * sl.fogK);
            float dayVis = 1.f - smooth01(0.55f, 0.85f, sky.night);
            float shaftStr = smooth01(0.12f, 0.45f, fz) * onScr * (0.30f * gK + 0.045f) * clearS * dayVis;
            g.sunScreen = {sx * 0.5f + 0.5f, sy * 0.5f + 0.5f, shaftStr, 0.f};
            g.shaftCol = Vector3Lerp({1.0f, 0.92f, 0.78f}, {1.18f, 0.64f, 0.28f}, gK);
        }
        g.blur = CAM.updateSpeedBlur(dt, title, paused, running, at.enabled(), P, in);
        R.endScene(g.sunScreen.z > .005f);
        R.present(g, captureCache);
        HUD.draw(dt, sw, sh, {W, P, T, JS, SP, WX, R, ride, cam.target, skitchHint, tokensGot, preset, pickIdx,
                              vp.nearStation, vp.nearSki, vp.nearPlane, menloStation, title, picker, showHelp,
                              showMap, paused, running, pacer.cap60, tag.active() ? &tag : nullptr});
        if (running || (tag.finished() && !picker)) tag.drawStatus(cam, sw, sh, P);
        // Submit the frame before waiting, then pace presentation itself.
        // EndDrawing samples the clock and polls input after the swap.
        if (!pacer.nativeVSync()) {
            rlDrawRenderBatchActive();
            glFlush();
        }
        pacer.waitSlot();
        EndDrawing();
        pacer.afterSwap();
    }

    void run() {
        bool firstFrame = true;
        // In benchmarks only, replay identical motion regardless of GPU speed.
        // Autotest measures the real frame intervals separately with GetFrameTime.
        const bool replay = at.enabled() && getenv("SFSKATE_FIXED_STEP");
        int replayFrame = 0;
        // Cached-frame state snapshot for zero-3D-cost pause / map / picker / unfocused frames.
        int cSw = 0, cSh = 0, cRw = 0, cRh = 0, cPreset = -1, cQual = -1, cScale = -1, cSharp = -1, cCamMode = -1;
        bool cFog = false, cRaining = false, cBlur = false, cTitle = true;
        Vector3 cCamPos{}, cCamTgt{};
        auto snapFn = [this](Vector3 p, float y) { snapCameraAndFx(p, y); };
        while (!WindowShouldClose()) {
            float dt = replay ? 1.f / 60.f : std::min(GetFrameTime(), 1.f / 30.f);
            float now = replay ? replayFrame++ / 60.f : (float)GetTime();
            int sw = GetScreenWidth(), sh = GetScreenHeight();
            int rw = GetRenderWidth(), rh = GetRenderHeight();
            if (at.beforeFrame(W, P, T, JS, SP, WX, CAM, ride, menloStation, title, picker, preset, snapFn)) break;
            if (at.enabled() && getenv("SFSKATE_TAG")) {
                // Short deterministic rendering smoke test. Exercise real contact and expiry.
                if (at.frame == 1) {
                    title = picker = showHelp = false;
                    tag.start(W, P, 42, atoi(getenv("SFSKATE_TAG")) == 1, false);
                    tag.it = 1;
                    snapCameraAndFx(P.pos, P.yaw);
                }
                if (at.frame == 3) tag.bots[0].rider.pos = P.pos;
                if (at.frame == 6) tag.remaining = .001;
            }
            Input in = handleInput(dt, sw, sh);

            bool focused = at.enabled() || IsWindowFocused();
            bool wantFreeze = !at.enabled() && !firstFrame && (paused || showMap || (picker && !title) || !focused);
            float fogTarget = heavyFog ? fogPreset : (preset == 2 ? 0.00009f : dayHaze);
            bool transitioning = fabsf(sky.night - PRESETS[preset].night) > 0.002f ||
                                 Vector3Distance(sky.sunDir, PRESETS[preset].sunDir) > 0.002f ||
                                 fabsf(fogDen - fogTarget) > 1e-5f ||
                                 (WX.raining ? WX.rain < 0.999f : WX.rain > 0.001f);
            bool stateChanged = sw != cSw || sh != cSh || rw != cRw || rh != cRh ||
                                preset != cPreset || heavyFog != cFog || WX.raining != cRaining ||
                                R.quality != cQual || R.scalePercent != cScale ||
                                R.motionBlur != cBlur || R.sharpen != cSharp ||
                                title != cTitle || CAM.mode != cCamMode ||
                                Vector3Distance(CAM.cam.position, cCamPos) > 0.005f ||
                                Vector3Distance(CAM.cam.target, cCamTgt) > 0.005f;
            if (stateChanged) R.invalidateCachedFrame();

            if (wantFreeze && !transitioning && !stateChanged && R.hasCachedFrame() && W.backgroundUploadDone()) {
                if (paused || !focused) {
                    S.setLevels(0.f, 0.f, 0.f);
                    S.setSlide(0.f, 0.f, 0.f);
                    S.setSkitch(0.f, 0.f);
                    S.setAmbience({});
                }
                if (!title) HUD.updateActiveMap(W, ride.on ? CAM.cam.target : P.pos);
                BeginDrawing();
                R.presentCached();
                HUD.draw(dt, sw, sh, {W, P, T, JS, SP, WX, R, ride, CAM.cam.target, {}, tokensGot, preset, pickIdx,
                                      -1, -1, -1, menloStation, title, picker, showHelp,
                                      showMap, paused, false, pacer.cap60, tag.active() ? &tag : nullptr});
                if (tag.finished() && !picker) tag.drawStatus(CAM.cam, sw, sh, P);
                EndDrawing();
                std::this_thread::sleep_for(std::chrono::milliseconds(focused ? 33 : 66));
                pacer.next = GetTime();
                continue;
            }

            bool running = !tag.finished() && !title && !paused && !showMap && !picker && !ride.on && !JS.riding && !SP.riding;
            bool hitstopFrozen = running && !at.enabled() && P.fx.hitstopT > 0.f;
            if (!paused && !showMap && (!picker || title) && !hitstopFrozen) airT = fmodf(airT + dt, 75.f * 76.f);

            VehiclePrompts vp = updateVehicles(dt, in, running, hitstopFrozen);
            SkitchTarget skitchHint{};
            if (running) {
                if (hitstopFrozen) {
                    P.fx.hitstopT = std::max(0.f, P.fx.hitstopT - dt);
                } else {
                    P.update(dt, in, W, WX.wet);
                    T.trySkitch(in, W, P);
                    T.update(dt, W, P);
                    T.interact(P);
                    bool returning = tag.active() && tag.outside[0] > 0;
                    int previousIt = tag.it;
                    int clock = (int)ceil(tag.remaining);
                    tag.update(dt, W, P, WX.wet, &T);
                    if (tag.finished()) S.play(S.finish);
                    else if (previousIt != tag.it) {
                        if (tag.it == 0) S.play(S.tagged);
                        else if (previousIt == 0) S.play(S.passed);
                        else if (Vector3Distance(P.pos, tag.contact) < 45) S.play(S.clack, .35f, 1.3f);
                    } else if (tag.active() && clock <= 6 && ceil(tag.remaining) < clock)
                        S.play(S.clack, .6f, 1.5f);
                    if (returning && tag.outside[0] == 0 && Vector3Distance(P.pos, CAM.cam.position) > 100)
                        snapCameraAndFx(P.pos, P.yaw);
                    Jet jets[2];
                    airTraffic(airT, jets);
                    for (const auto& j : jets) {
                        if (!j.visible || j.pos.y > P.pos.y + 5) continue;
                        if (fabsf(P.pos.x - j.pos.x) < 19 && fabsf(P.pos.z - j.pos.z) < 17 && P.pos.y > j.pos.y - 1) {
                            P.bail("Hit by a plane!");
                            S.play(S.bail);
                        }
                    }
                    for (auto& t : W.tokens) {
                        if (t.got || Vector3Distance(t.pos, {P.pos.x, P.pos.y + 1.0f, P.pos.z}) >= 3.0f) continue;
                        t.got = true;
                        tokensGot++;
                        P.score += 1000;
                        P.say(TextFormat("TOKEN %d/%d", tokensGot, (int)W.tokens.size()), {255, 210, 60, 255}, t.name);
                        S.play(S.token);
                        if (tokensGot == (int)W.tokens.size())
                            P.say("ALL TOKENS!", {255, 210, 60, 255}, "You've skated all of San Francisco");
                    }
                }
                if (P.state == Player::RIDE && vp.nearStation < 0 && vp.nearSki < 0 && vp.nearPlane < 0)
                    skitchHint = T.findSkitchTarget(P.pos, P.yaw, P.skitch.graceT > 0.f ? P.skitch.lastCar : -1);
            } else if (title) {
                T.update(dt, W, P);
            }
            updateAudioAndFx(dt, running, hitstopFrozen, in);

            if (!paused && !hitstopFrozen) GO.update(dt, W);
            sky = lerpSky(sky, PRESETS[preset], skySnap ? 1.f : 1.f - expf(-dt * 2.0f));
            skySnap = false;
            if (!paused) {
                WX.update(dt);
                FX.update(hitstopFrozen ? dt * 0.25f : dt);
                if (!hitstopFrozen) {
                    BI.update(dt, W, P.pos, running ? P.hspeed() : 0.f);
                    if (BI.evScatter) S.play(S.flutter, 0.8f, 1.f + GetRandomValue(-10, 10) / 100.f);
                }
            }
            fogDen = lerpf(fogDen, fogTarget, 1.f - expf(-dt * 1.5f));
            marine = clampf((fogDen - dayHaze) / (20.f * dayHaze - dayHaze), 0.f, 1.f);
            // In daylight the cloud deck scatters nearly white light. Keep
            // some of the sunset colour without turning the whole bay orange.
            float dusk = smooth01(0.f, .35f, sky.night);
            Vector3 mist = Vector3Lerp({.855f, .902f, .947f}, {.84f, .79f, .80f}, dusk);
            mist = Vector3Lerp(mist, {.105f, .145f, .205f}, smooth01(.35f, 1.f, sky.night));
            Vector3 fogC = Vector3Lerp(sky.fog, mist, marine);
            Vector3 horizonC = Vector3Lerp(sky.horizon, fogC, marine);
            Sky lit = sky;
            float rainK = WX.rain;
            if (rainK > 0.001f) {
                Vector3 grey = Vector3Scale({0.56f, 0.6f, 0.65f}, 1.f - sky.night * 0.82f);
                fogC = Vector3Lerp(fogC, grey, 0.65f * rainK);
                horizonC = Vector3Lerp(horizonC, grey, 0.7f * rainK);
                lit.top = Vector3Lerp(sky.top, Vector3Scale(grey, 0.8f), 0.75f * rainK);
                lit.sunCol = Vector3Scale(sky.sunCol, 1.f - 0.7f * rainK);
                lit.amb = Vector3Scale(sky.amb, 1.f + 0.12f * rainK);
                lit.sat = sky.sat * (1.f - 0.18f * rainK);
                lit.gain = Vector3Lerp(sky.gain, {0.95f, 0.98f, 1.03f}, rainK);
            }
            float fogUse = fogDen * (1.f + 2.2f * rainK);

            CAM.update(dt, now, titleT, title, running, at.enabled(), ride, W, P, SP, in);
            at.afterCamera(W, P, T, CAM.cam);
            // Diffuse skylight replaces direct sun below the marine layer.
            immersion = marine * (1.f - smooth01(30.f, 122.f, CAM.cam.position.y));
            lit.sunCol = Vector3Scale(lit.sunCol, 1.f - .32f * immersion);
            lit.amb = Vector3Scale(lit.amb, 1.f + .19f * immersion);
            lit.top = Vector3Lerp(lit.top, fogC, .46f * immersion);
            lit.gain = Vector3Lerp(lit.gain, {.985f, 1.f, 1.02f}, .65f * immersion);
            Vector3 camFwd = CAM.fwd();
            T.view = CAM.cam.position;
            if (!title) {
                double start = GetTime();
                HUD.updateActiveMap(W, ride.on ? CAM.cam.target : P.pos);
                if (at.enabled() && GetTime() - start > .001)
                    TraceLog(LOG_INFO, "SFSKATE: map load %.2f ms", (GetTime() - start) * 1000.);
            }

            Look look{CAM.cam.position, sky.sunDir, lit.sunCol, lit.amb, fogC, horizonC, fogUse, sky.night, now};
            look.clear = (1.f - marine) * (1.f - rainK);
            look.marine = marine;
            look.roll = sky.roll;
            look.fogH = 300.f - 120.f * rainK;
            look.wet = WX.wet;
            look.skyTop = lit.top;
            R.setLook(look);
            R.uploadNightLights(CAM.cam, camFwd, sky.night, title, W, T);
            W.pumpBackgroundUpload(title ? 0.02 : 0.002);
            W.updateRegions(CAM.cam.position, ride.on);
            // Skip streaming uploads on Cascade 2 refresh frames to prevent stacked hitches.
            double roomBudget = R.farDirty ? 0.0 : 1.0e-3;
            auto rooms = W.updateInteriors(CAM.cam.position, roomBudget);
            double leafBudget = R.farDirty ? 0.0 : std::clamp(.002 - rooms.ms * .001, .0005, .0015);
            at.onStreamStats(rooms, W.updateFoliage(CAM.cam.position, P.pos, leafBudget));

            renderFrame(dt, now, sw, sh, running, in, vp, skitchHint, lit, fogC, horizonC, rainK, wantFreeze);
            cSw = sw; cSh = sh; cRw = rw; cRh = rh;
            cPreset = preset; cFog = heavyFog; cRaining = WX.raining;
            cQual = R.quality; cScale = R.scalePercent; cBlur = R.motionBlur; cSharp = R.sharpen;
            cTitle = title; cCamMode = CAM.mode;
            cCamPos = CAM.cam.position; cCamTgt = CAM.cam.target;
            if (firstFrame) {
                firstFrame = false;
                TraceLog(LOG_INFO, "SFSKATE: first frame done %.2fs after InitWindow", GetTime());
                if (!at.enabled()) SetWindowFocused();
            }
        }
    }

    void shutdown() {
        at.logSummary();
        S.shutdown();
        W.shutdown();
        inst::freeStatic();
        R.shutdown();
        HUD.unload();
        if (softShadowTex.id) UnloadTexture(softShadowTex);
        inst::setFrameBatch(nullptr);
        rlSetRenderBatchActive(nullptr);
        rlUnloadRenderBatch(frameBatch);
        CloseWindow();
    }
};

int main() {
    auto app = std::make_unique<App>();
    app->startup();
    app->run();
    app->shutdown();
    return 0;
}
