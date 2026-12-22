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
#include "launch_config.h"
#include "frame_pacer.h"
#include "atmosphere.h"
#include "air_traffic.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#ifdef __APPLE__
#include <pthread.h>
#endif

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
enum class Activity { Skate, Tag, JetSki, Seaplane, Caltrain };
enum class Overlay  { Title, None, Picker, Map, Paused, TagResults };

struct RenderSnapshot {
    int sw = 0, sh = 0, rw = 0, rh = 0;
    int preset = -1, qual = -1, scale = -1, sharp = -1, camMode = -1;
    bool fog = false, raining = false, blur = false, title = true;
    Vector3 camPos{}, camTgt{};

    bool matches(const RenderSnapshot& o) const {
        return sw == o.sw && sh == o.sh && rw == o.rw && rh == o.rh &&
               preset == o.preset && fog == o.fog && raining == o.raining &&
               qual == o.qual && scale == o.scale && blur == o.blur && sharp == o.sharp &&
               title == o.title && camMode == o.camMode &&
               Vector3Distance(camPos, o.camPos) <= 0.005f &&
               Vector3Distance(camTgt, o.camTgt) <= 0.005f;
    }
};

struct App {
    LaunchConfig cfg;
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
    Atmosphere atmo;

    rlRenderBatch frameBatch{};
    Texture2D softShadowTex{};

    int preset = 0, pickIdx = 0, tokensGot = 0, menloStation = 0;
    float titleT = 0, airT = 0;
    bool showHelp = true, showMap = false, title = true, paused = false, picker = true;
    CaltrainRide ride{};
    Jet frameJets[2]{};

    struct VehiclePrompts { int nearStation = -1, nearSki = -1, nearPlane = -1; bool justMounted = false; };

    Activity activity() const {
        if (ride.on) return Activity::Caltrain;
        if (JS.riding) return Activity::JetSki;
        if (SP.riding) return Activity::Seaplane;
        if (tag.active()) return Activity::Tag;
        return Activity::Skate;
    }

    Overlay overlay() const {
        if (title) return Overlay::Title;
        if (picker) return Overlay::Picker;
        if (tag.finished()) return Overlay::TagResults;
        if (showMap) return Overlay::Map;
        if (paused) return Overlay::Paused;
        return Overlay::None;
    }

    bool skaterVisible() const { return !title && !ride.on && !JS.riding && !SP.riding; }
    bool simActive() const { return overlay() == Overlay::None; }
    bool skaterRunning() const {
        Activity a = activity();
        return simActive() && (a == Activity::Skate || a == Activity::Tag);
    }

    HudParams buildHudParams(const SkitchTarget& skitchHint, const VehiclePrompts& vp, bool running) const {
        return {W, P, T, JS, SP, WX, R, ride, CAM.cam.target, skitchHint, tokensGot, preset, pickIdx,
                vp.nearStation, vp.nearSki, vp.nearPlane, menloStation, title, picker, showHelp,
                showMap, paused, running, pacer.cap60, tag.active() ? &tag : nullptr};
    }

    RenderSnapshot captureSnapshot(int sw, int sh, int rw, int rh) const {
        return {sw, sh, rw, rh, preset, R.quality, R.scalePercent, R.sharpen, CAM.mode,
                atmo.heavyFog, WX.raining, R.motionBlur, title, CAM.cam.position, CAM.cam.target};
    }

    void snapCameraAndFx(Vector3 p, float y) {
        P.fx.hitstopT = 0.f;
        CAM.snap(p, y);
        FX.clear();
    }

    void leaveVehicles(bool parkSkiHere = false) {
        ride.on = false;
        JS.forceDismount(parkSkiHere, P.pos);
        SP.forceDismount();
    }

    void startTag(int zone) {
        leaveVehicles();
        paused = showMap = false;
        tag.start(W, P, GetRandomValue(1, 1000000000), zone);
        snapCameraAndFx(P.pos, P.yaw);
    }

    void teleportTo(int idx, const char* subtitle, bool unpause) {
        tag.reset();
        W.updateRegions(W.spots[idx].pos, W.spots[idx].pos.z > 2400.f);
        leaveVehicles();
        P.spawn(W.spots[idx].pos, W.spots[idx].yaw);
        snapCameraAndFx(P.pos, P.yaw);
        P.say(W.spots[idx].name, {200, 230, 255, 255}, subtitle);
        showMap = false;
        if (unpause) paused = false;
    }

    void startup() {
#ifdef __APPLE__
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
        cfg = LaunchConfig::fromEnv();
        unsigned wcfg = FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIGHDPI;
#ifndef __APPLE__
        if (!cfg.uncap) wcfg |= FLAG_VSYNC_HINT;
#endif
        SetConfigFlags(wcfg);
        InitWindow(1600, 900, "SF Skate");
        SetWindowFocused();
        if (GetRenderWidth() >= 2 * GetScreenWidth()) R.scalePercent = 75;
        if (cfg.scalePercent > 0) R.scalePercent = cfg.scalePercent;
        if (cfg.motionBlur >= 0) R.motionBlur = cfg.motionBlur != 0;
        if (cfg.sharpen >= 0) R.sharpen = cfg.sharpen;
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

        bool asyncFarSouth = cfg.bakeHashPath.empty();
        bool manyCores = std::thread::hardware_concurrency() >= 4;
        std::thread actorsTh;
        auto runActors = [&] { T.init(W); JS.place(W); SP.place(W); GO.init(W); BI.init(W); };
        if (manyCores) actorsTh = std::thread(runActors);

        W.upload([this] {
            if (cfg.quality >= 0) R.quality = cfg.quality;
            double rT0 = GetTime();
            R.init(W);
            inst::init();
            TraceLog(LOG_INFO, "SFSKATE: renderer init in %.3fs", GetTime() - rT0);
            WX.init();
        }, asyncFarSouth);
        inst::uploadStatic(W);
        R.uploadSigns(W);
        if (!cfg.bakeHashPath.empty()) writeBakeHash(W, cfg.bakeHashPath.c_str());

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
        if (cfg.uncap) pacer.cap60 = false;
#ifndef __APPLE__
        else SetWindowState(FLAG_VSYNC_HINT);
#endif
        pacer.updatePeriod();

        TraceLog(LOG_INFO, "SFSKATE: %d seaplanes moored", (int)SP.moored.size());
        if (cfg.logMoorings) for (auto& s : SP.moored) TraceLog(LOG_INFO, "SFSKATE: seaplane at %.0f,%.0f yaw %.2f", s.pos.x, s.pos.z, s.yaw);
        TraceLog(LOG_INFO, "SFSKATE: %d gondola lines, %d cabins", (int)W.gondolas.size(), (int)GO.cabins.size());
        if (cfg.logMoorings) for (auto& g : W.gondolas) TraceLog(LOG_INFO, "SFSKATE: gondola from %.0f,%.0f len %.0f", g.path[0].x, g.path[0].z, g.len);
        TraceLog(LOG_INFO, "SFSKATE: %d jet skis moored along the shore", (int)JS.skis.size());
        if (cfg.logMoorings) for (auto& s : JS.skis) TraceLog(LOG_INFO, "SFSKATE: ski at %.0f,%.0f yaw %.2f", s.pos.x, s.pos.z, s.yaw);

        if (cfg.rain) WX.raining = true, WX.rain = WX.wet = 1;
        if (cfg.preset >= 0) preset = cfg.preset;
        if (cfg.heavyFog) atmo.heavyFog = true, atmo.fogDen = Atmosphere::FOG_PRESET;
        if (cfg.noHelp) showHelp = false;
        rlDisableBackfaceCulling();

        menloStation = (int)W.stations.size() - 1;
        P.spawn(W.spots[0].pos, W.spots[0].yaw);
        CAM.init(P.pos, P.yaw);
        at.init(W, cfg);
        TraceLog(LOG_INFO, "SFSKATE: world ready in %.2fs. chunks=%d platforms=%d rails=%d cars=%d peds=%d",
                 GetTime() - startT0, (int)W.chunks.size(), (int)W.plats.size(), (int)W.rails.size(), (int)T.cars.size(), (int)T.peds.size());
    }

    Input handleInput(float dt, int sw, int sh) {
        bool justStarted = false;
        if (overlay() == Overlay::TagResults) {
            if (IsKeyPressed(KEY_ENTER)) startTag(tag.zone);
            else if (IsKeyPressed(KEY_TAB)) picker = true;
            else if (IsKeyPressed(KEY_Q)) {
                tag.reset();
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
        if (IsKeyPressed(KEY_F)) atmo.heavyFog = !atmo.heavyFog;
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
            if (!justStarted && IsKeyPressed(KEY_Q) && simActive() && (activity() == Activity::Skate || activity() == Activity::Tag)) {
                if (tag.active()) {
                    tag.reset();
                    P.say("Free Skate", WHITE);
                } else {
                    startTag(0);
                }
            }
            if (IsKeyPressed(KEY_R) && simActive() && activity() != Activity::Caltrain) {
                leaveVehicles(/*parkSkiHere=*/true);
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
            tag.reset();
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
        if (simActive() && JS.riding) {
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
        if (simActive() && SP.riding) {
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
        if (simActive() && ride.on) {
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
        switch (activity()) {
        case Activity::Caltrain:
            S.setLevels(0.25f + ride.v / 160.f, 0, ride.v / 200.f);
            S.setSlide(0.f, 0.f, WX.wet); S.setSkitch(0.f, 0.f);
            break;
        case Activity::Seaplane:
            S.setLevels(0.2f + 0.45f * SP.throttle, 0, fabsf(SP.speed) / 50.f);
            S.setSlide(0.f, 0.f, WX.wet); S.setSkitch(0.f, 0.f);
            break;
        case Activity::JetSki:
            S.setLevels(0.15f + 0.3f * JS.throttle, 0, fabsf(JS.speed) / 24.f);
            S.setSlide(0.f, 0.f, WX.wet); S.setSkitch(0.f, 0.f);
            break;
        default: {
            float rollLvl = running && (P.state == Player::RIDE || P.state == Player::SKITCH) ? (spd / 14.f) * (1.f - 0.55f * P.slide.amt) : 0.f;
            float grindLvl = running && P.state == Player::GRIND ? 0.8f : 0.f;
            float windLvl = running ? (spd - 6.f) / 22.f : 0.f;
            S.setLevels(rollLvl, grindLvl, windLvl, running && P.state == Player::GRIND ? spd : -1.f);
            S.setSlide(running && P.state == Player::RIDE ? P.slide.amt : 0.f, P.slide.speed, WX.wet);
            S.setSkitch(running && P.state == Player::SKITCH ? 1.f : 0.f, P.skitch.speed);
            break;
        }
        }
        ambDriver.update(dt, title, ride.on, ride.on ? CAM.cam.target : P.pos, atmo.sky.night, W, T, SP, BI, WX, S);
    }

    void drawTokens(Vector3 camPos, float now) const {
        for (const auto& t : W.tokens) {
            if (t.got || Vector3DistanceSqr(t.pos, camPos) > 260.f * 260.f) continue;
            inst::push();
            inst::translate(t.pos.x, t.pos.y + sinf(now * 2) * 0.25f, t.pos.z);
            inst::rotate(now * 120, 0, 1, 0);
            inst::rotate(90, 1, 0, 0);
            inst::cylinder({0, -0.12f, 0}, {0, 0.12f, 0}, 0.8f, 0.8f, 16, {255, 200, 40, M_EMISSIVE});
            inst::cylinder({0, -0.14f, 0}, {0, 0.14f, 0}, 0.55f, 0.55f, 16, {230, 150, 20, M_EMISSIVE});
            inst::pop();
            inst::cube({t.pos.x, t.pos.y - 1.5f + 30, t.pos.z}, 0.15f, 60, 0.15f, {255, 220, 80, M_EMISSIVE});
        }
    }

    void drawMovers(const Camera3D& cam, Vector3 camFwd, float now, bool nearPass) {
        BeginShaderMode(nearPass ? R.activeCity() : R.activeCityFar());
        T.draw(cam.position, camFwd, nearPass);
        if (nearPass) T.drawSignals(W, cam.position, camFwd);
        BI.draw(cam.position, camFwd, nearPass);
        GO.draw(W, cam.position, nearPass ? 0.f : 240.f, nearPass ? 285.f : 2600.f);
        SP.draw(now, cam.position, nearPass);
        T.drawTrains(W, cam.position, nearPass ? 0.f : 235.f, nearPass ? 295.f : 3000.f);
        if (ride.on) Traffic::drawTrain(W, ride.s, ride.dir, cam.position, nearPass ? 0.f : 235.f, nearPass ? 295.f : 3000.f);
        drawAirportMovers(frameJets, airT, cam.position, nearPass);
    }

    void renderFrame(float dt, float now, int sw, int sh, bool running, const Input& in,
                     const VehiclePrompts& vp, const SkitchTarget& skitchHint,
                     const AtmosphereEval& ae, bool captureCache = false) {
        const Camera3D& cam = CAM.cam;
        Vector3 camFwd = CAM.fwd();
        BeginDrawing();
        // shadow cascades
        {
            float strength = title ? 0.f : (1.f - .65f * ae.immersion) * (1.f - 0.75f * ae.rainK);
            int nc = R.planShadows(cam.position, camFwd, atmo.sky.sunDir, strength);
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
                    if (skaterVisible()) P.draw(W, {40, 110, 190, 255}, false);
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
        SkyLook sl = ae.buildSkyLook(cam, camFwd, sw, sh, atmo.sky, now);
        // Half-res cloud prepass into bloomA + aoA before beginScene so msFbo stays 1 unbroken render pass (0 B extra VRAM).
        R.prepareClouds(sl);
        R.beginScene(toColor(ae.fogC));
        // Single unbroken msFbo render pass using split depth ranges:
        // Near opaque writes [0.0, NEAR_SPLIT], Far opaque writes [NEAR_SPLIT, 1.0], Sky draws at 1.0.
        R.opaque(true);
        // 1. Near opaque pass
        const bool airborne = SP.riding && !SP.onLand;
        const Shader& nearSh = R.activeCity();
        R.beginNearPass(cam);
        R.staticNormals(true);
        W.drawPass(cam, 0, Renderer::NEAR_FAR_BOUND, nearSh, false, false, airborne);
        inst::drawStaticPass(W, cam, 0, Renderer::NEAR_FAR_BOUND, nearSh);
        R.staticNormals(false);
        drawMovers(cam, camFwd, now, true);
        if (skaterVisible()) P.draw(W);
        JS.draw(now, cam.position, 285.f);
        tag.draw(W, cam.position, camFwd, false, Renderer::NEAR_FAR_BOUND);
        drawTokens(cam.position, now);
        inst::flush(nearSh);
        EndShaderMode();
        R.endDepthPass();

        // 2. Far opaque pass (hardware early-Z rejected behind near opaque)
        const Shader& farSh = R.activeCityFar();
        R.beginFarOpaquePass(cam);
        R.staticNormals(true);
        W.drawPass(cam, Renderer::FAR_OVERLAP, Renderer::FAR_CLIP, farSh, true);
        inst::drawStaticPass(W, cam, Renderer::FAR_OVERLAP, Renderer::FAR_CLIP, farSh);
        R.staticNormals(false);
        drawMovers(cam, camFwd, now, false);
        JS.draw(now, cam.position, 450.f, 235.f);
        tag.draw(W, cam.position, camFwd, false, 520.f, 240.f);
        inst::flush(farSh);
        EndShaderMode();
        R.endDepthPass();

        // 3. Sky at depth 1.0 (hardware early-Z rejected behind both near and far opaque)
        R.drawSky(sl);

        // 4. Far translucent water & signs (meet near pass at NEAR_FAR_BOUND so nothing alpha-blends twice)
        R.beginFarTranslucentPass(cam);
        R.staticNormals(true);
        R.opaque(false); W.drawWater(cam, Renderer::NEAR_FAR_BOUND, Renderer::FAR_CLIP, R.seaFar, true);
        R.drawSigns(cam, Renderer::NEAR_FAR_BOUND, 330.f, true);
        R.endDepthPass();

        // 5. Near translucent water, signs, FX & contact shadows
        R.beginNearPass(cam);
        if (W.hasNearWater(cam.position, Renderer::NEAR_FAR_BOUND)) {
            R.staticNormals(true);
            R.opaque(false); W.drawWater(cam, Renderer::NEAR_CLIP, Renderer::NEAR_FAR_BOUND, R.sea, false);
        }
        R.drawSigns(cam, 0.f, Renderer::NEAR_FAR_BOUND, false);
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
        FX.draw(cam, atmo.sky.night, WX.puffTex(), R);
        WX.drawSteam(cam, W, now, atmo.sky.night);
        R.setFxMode(FxMode::Decal);
        if (skaterVisible()) P.drawContactShadow(W, softShadowTex, R.nCasc > 0);
        T.drawShadows(cam.position, softShadowTex, R.nCasc > 0);
        R.endFx();
        if (WX.rain >= 0.02f && W.ceiling(cam.position.x, cam.position.z, cam.position.y - 1.7f) >= 1e8f)
            R.drawRainGpu(cam, now, WX.rain);
        rlDrawRenderBatchActive();
        rlEnableDepthMask();
        R.endDepthPass();
        {
            Vector3 sunDirV = {Vector3DotProduct(atmo.sky.sunDir, sl.right),
                               Vector3DotProduct(atmo.sky.sunDir, sl.up),
                               -Vector3DotProduct(atmo.sky.sunDir, sl.fwd)};
            float sscsK = (R.nCasc > 0 && !title)
                              ? (1.f - smooth01(0.35f, 0.65f, atmo.sky.night)) * (1.f - sl.fogK) * (1.f - ae.rainK) : 0.f;
            R.setView(cam.fovy, Renderer::NEAR_CLIP, Renderer::NEAR_FAR_BOUND, sunDirV, sscsK);
        }
        float blur = CAM.updateSpeedBlur(dt, title, paused, running, at.enabled(), P, in);
        Grade g = ae.buildGrade(atmo.sky, sl, blur);
        R.endScene(&g);
        R.present(g, captureCache);
        HUD.draw(dt, sw, sh, buildHudParams(skitchHint, vp, running));
        if (running || (tag.active() && !picker && !showMap)) tag.drawStatus(cam, sw, sh, P);
        // Submit the frame before waiting, then pace presentation itself.
        // EndDrawing samples the clock and polls input after the swap.
        if (!pacer.nativeVSync()) R.flushAndSubmit();
        pacer.waitSlot();
        EndDrawing();
        pacer.afterSwap();
    }

    void run() {
        bool firstFrame = true;
        // In benchmarks only, replay identical motion regardless of GPU speed.
        // Autotest measures the real frame intervals separately with GetFrameTime.
        const bool replay = at.enabled() && cfg.fixedStep;
        int replayFrame = 0;
        RenderSnapshot lastSnap{};
        auto snapFn = [this](Vector3 p, float y) { snapCameraAndFx(p, y); };
        while (!WindowShouldClose()) {
            float dt = replay ? 1.f / 60.f : std::min(GetFrameTime(), 1.f / 30.f);
            float now = replay ? replayFrame++ / 60.f : (float)GetTime();
            int sw = GetScreenWidth(), sh = GetScreenHeight();
            int rw = GetRenderWidth(), rh = GetRenderHeight();
            if (at.beforeFrame(W, P, tag, T, JS, SP, WX, CAM, ride, menloStation, title, picker, showHelp, preset, snapFn)) break;
            Input in = handleInput(dt, sw, sh);

            bool focused = at.enabled() || IsWindowFocused();
            Overlay ov = overlay();
            bool wantFreeze = !at.enabled() && !firstFrame &&
                              (ov == Overlay::Paused || ov == Overlay::Map || ov == Overlay::Picker || !focused);
            bool transitioning = atmo.isTransitioning(preset, WX.raining, WX.rain);
            RenderSnapshot curSnap = captureSnapshot(sw, sh, rw, rh);
            bool stateChanged = !curSnap.matches(lastSnap);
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
                HUD.draw(dt, sw, sh, buildHudParams({}, {}, false));
                if (tag.active() && !picker && !showMap) tag.drawStatus(CAM.cam, sw, sh, P);
                EndDrawing();
                std::this_thread::sleep_for(std::chrono::milliseconds(focused ? 33 : 66));
                pacer.next = GetTime();
                continue;
            }

            bool running = skaterRunning();
            bool hitstopFrozen = running && !at.enabled() && P.fx.hitstopT > 0.f;
            if (!paused && !showMap && (!picker || title) && !hitstopFrozen) airT = fmodf(airT + dt, 75.f * 76.f);
            evalAirTraffic(airT, frameJets);

            VehiclePrompts vp = updateVehicles(dt, in, running, hitstopFrozen);
            // Tick HUD toast timer whenever simulation is unpaused outside Player::update() (vehicles / tag results).
            if (!running && simActive() && P.popupT > 0.f) P.popupT -= dt;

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
                    for (const auto& j : frameJets) {
                        if (!j.visible || j.pos.y > P.pos.y + 5) continue;
                        if (fabsf(P.pos.x - j.pos.x) < 19 && fabsf(P.pos.z - j.pos.z) < 17 && P.pos.y > j.pos.y - 1) {
                            if (P.state != Player::BAIL) S.play(S.bail);
                            P.bail("Hit by a plane!");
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
            AtmosphereEval ae = atmo.stepBase(dt, preset, WX.rain);
            if (!paused) {
                WX.update(dt);
                FX.update(hitstopFrozen ? dt * 0.25f : dt);
                if (!hitstopFrozen) {
                    BI.update(dt, W, P.pos, running ? P.hspeed() : 0.f);
                    if (BI.evScatter) S.play(S.flutter, 0.8f, 1.f + GetRandomValue(-10, 10) / 100.f);
                }
            }

            CAM.update(dt, now, titleT, title, running, at.enabled(), ride, W, P, SP, in);
            at.afterCamera(W, P, T, CAM.cam);
            atmo.applyCameraImmersion(ae, CAM.cam.position.y);
            Vector3 camFwd = CAM.fwd();
            T.view = CAM.cam.position;
            if (!title) {
                double start = GetTime();
                HUD.updateActiveMap(W, ride.on ? CAM.cam.target : P.pos);
                if (at.enabled() && GetTime() - start > .001)
                    TraceLog(LOG_INFO, "SFSKATE: map load %.2f ms", (GetTime() - start) * 1000.);
            }

            R.setLook(ae.buildLook(CAM.cam.position, atmo.sky, now, WX.wet));
            R.uploadNightLights(CAM.cam, camFwd, atmo.sky.night, title, W, T);
            W.pumpBackgroundUpload(title ? 0.02 : 0.002);
            W.updateRegions(CAM.cam.position, ride.on);
            // Skip streaming uploads on Cascade 2 refresh frames to prevent stacked hitches,
            // and skip closed townhouse interior meshing while airborne in the seaplane.
            double roomBudget = R.farDirty ? 0.0 : 1.0e-3;
            InteriorStats rooms{};
            if (!(SP.riding && !SP.onLand))
                rooms = W.updateInteriors(CAM.cam.position, roomBudget);
            double leafBudget = R.farDirty ? 0.0 : std::clamp(.002 - rooms.ms * .001, .0005, .0015);
            at.onStreamStats(rooms, W.updateFoliage(CAM.cam.position, P.pos, leafBudget));

            renderFrame(dt, now, sw, sh, running, in, vp, skitchHint, ae, wantFreeze);
            lastSnap = captureSnapshot(sw, sh, rw, rh);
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
        inst::shutdown();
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
