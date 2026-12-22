// Time-of-day sky presets, Karl the Fog / rain atmospheric grading, and SkyLook / Grade construction.
#pragma once
#include "common.h"
#include "render.h"
#include "skybasis.h"
#include <algorithm>
#include <cmath>

struct Sky {
    Vector3 sunDir, sunCol, amb, top, horizon, fog;
    float night;
    Vector3 gain;             // color grade: tint, saturation, contrast, how much the lights bloom
    float sat, contrast, bloom;
    Vector3 lift;             // raises the shadows a little
    float roll;               // how early bright colors burn toward white (keeps sunlit pastels apart)
};

inline constexpr Sky SKY_PRESETS[3] = {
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

inline Sky lerpSky(const Sky& a, const Sky& b, float t) {
    return {Vector3Normalize(Vector3Lerp(a.sunDir, b.sunDir, t)), Vector3Lerp(a.sunCol, b.sunCol, t), Vector3Lerp(a.amb, b.amb, t),
            Vector3Lerp(a.top, b.top, t), Vector3Lerp(a.horizon, b.horizon, t), Vector3Lerp(a.fog, b.fog, t), lerpf(a.night, b.night, t),
            Vector3Lerp(a.gain, b.gain, t), lerpf(a.sat, b.sat, t), lerpf(a.contrast, b.contrast, t), lerpf(a.bloom, b.bloom, t),
            Vector3Lerp(a.lift, b.lift, t), lerpf(a.roll, b.roll, t)};
}

inline Color toColor(Vector3 v) {
    return {(unsigned char)clampf(v.x * 255, 0, 255), (unsigned char)clampf(v.y * 255, 0, 255),
            (unsigned char)clampf(v.z * 255, 0, 255), 255};
}

struct AtmosphereEval {
    Sky lit{};
    Vector3 fogC{};
    Vector3 horizonC{};
    float fogUse = 0.f;
    float rainK = 0.f;
    float marine = 0.f;
    float immersion = 0.f;

    Look buildLook(Vector3 camPos, const Sky& sky, float now, float wet) const {
        Look look{camPos, sky.sunDir, lit.sunCol, lit.amb, fogC, horizonC, fogUse, sky.night, now};
        look.clear = (1.f - marine) * (1.f - rainK);
        look.marine = marine;
        look.roll = sky.roll;
        look.fogH = 300.f - 120.f * rainK;
        look.wet = wet;
        look.skyTop = lit.top;
        return look;
    }

    SkyLook buildSkyLook(const Camera3D& cam, Vector3 camFwd, int sw, int sh, const Sky& sky, float now) const {
        SkyLook sl{};
        sl.fwd = camFwd;
        skyBasis(camFwd, cam.up, sl.right, sl.up);
        sl.tanHalf = tanf(cam.fovy * 0.5f * DEG2RAD);
        sl.aspect = (float)sw / sh;
        sl.sunDir = sky.sunDir;
        sl.sunCol = sky.sunCol;
        sl.top = lit.top;
        sl.horizon = horizonC;
        sl.fog = fogC;
        sl.night = sky.night;
        sl.time = now;
        sl.rain = rainK;
        sl.fogK = immersion;
        sl.marine = marine;
        return sl;
    }

    Grade buildGrade(const Sky& sky, const SkyLook& sl, float speedBlur) const {
        Grade g{};
        g.gain = lit.gain;
        g.sat = lit.sat;
        g.contrast = sky.contrast;
        g.lift = sky.lift;
        g.roll = sky.roll;
        g.bloom = sky.bloom * (1.f + .08f * immersion);
        g.vignette = 0.22f;
        float fz = Vector3DotProduct(sky.sunDir, sl.fwd);
        float gK = goldenFactor(sky.sunDir.y, sky.night);
        if (fz > 0.12f && sky.sunDir.y > 0.02f && gK > 0.02f) {
            float sx = Vector3DotProduct(sky.sunDir, sl.right) / (fz * sl.tanHalf * sl.aspect);
            float sy = Vector3DotProduct(sky.sunDir, sl.up) / (fz * sl.tanHalf);
            float onScr = 1.f - smooth01(1.05f, 2.15f, std::max(fabsf(sx), fabsf(sy)));
            float clearS = (1.f - rainK) * (1.f - 0.65f * sl.fogK);
            float dayVis = 1.f - smooth01(0.55f, 0.85f, sky.night);
            float shaftStr = smooth01(0.12f, 0.45f, fz) * onScr * (0.30f * gK + 0.045f) * clearS * dayVis;
            g.sunScreen = {sx * 0.5f + 0.5f, sy * 0.5f + 0.5f, shaftStr, 0.f};
            g.shaftCol = Vector3Lerp({1.0f, 0.92f, 0.78f}, {1.18f, 0.64f, 0.28f}, gK);
        }
        g.blur = speedBlur;
        return g;
    }
};

struct Atmosphere {
    // The shader calibrates full-strength marine banks at 20x daytime haze.
    // Stop partway through that blend so the hills and sunset stay visible.
    static constexpr float DAY_HAZE = 0.00011f;
    static constexpr float FOG_PRESET = 0.00095f;

    Sky sky = SKY_PRESETS[0];
    bool skySnap = true;
    bool heavyFog = false;
    float fogDen = DAY_HAZE;

    float fogTarget(int preset) const { return heavyFog ? FOG_PRESET : (preset == 2 ? 0.00009f : DAY_HAZE); }

    bool isTransitioning(int preset, bool raining, float rain) const {
        return fabsf(sky.night - SKY_PRESETS[preset].night) > 0.002f ||
               Vector3Distance(sky.sunDir, SKY_PRESETS[preset].sunDir) > 0.002f ||
               fabsf(fogDen - fogTarget(preset)) > 1e-5f ||
               (raining ? rain < 0.999f : rain > 0.001f);
    }

    AtmosphereEval stepBase(float dt, int preset, float rainK) {
        sky = lerpSky(sky, SKY_PRESETS[preset], skySnap ? 1.f : 1.f - expf(-dt * 2.0f));
        skySnap = false;
        fogDen = lerpf(fogDen, fogTarget(preset), 1.f - expf(-dt * 1.5f));
        AtmosphereEval ev{};
        ev.rainK = rainK;
        ev.marine = clampf((fogDen - DAY_HAZE) / (20.f * DAY_HAZE - DAY_HAZE), 0.f, 1.f);
        // In daylight the cloud deck scatters nearly white light. Keep
        // some of the sunset colour without turning the whole bay orange.
        float dusk = smooth01(0.f, .35f, sky.night);
        Vector3 mist = Vector3Lerp({.855f, .902f, .947f}, {.84f, .79f, .80f}, dusk);
        mist = Vector3Lerp(mist, {.105f, .145f, .205f}, smooth01(.35f, 1.f, sky.night));
        ev.fogC = Vector3Lerp(sky.fog, mist, ev.marine);
        ev.horizonC = Vector3Lerp(sky.horizon, ev.fogC, ev.marine);
        ev.lit = sky;
        if (rainK > 0.001f) {
            Vector3 grey = Vector3Scale({0.56f, 0.6f, 0.65f}, 1.f - sky.night * 0.82f);
            ev.fogC = Vector3Lerp(ev.fogC, grey, 0.65f * rainK);
            ev.horizonC = Vector3Lerp(ev.horizonC, grey, 0.7f * rainK);
            ev.lit.top = Vector3Lerp(sky.top, Vector3Scale(grey, 0.8f), 0.75f * rainK);
            ev.lit.sunCol = Vector3Scale(sky.sunCol, 1.f - 0.7f * rainK);
            ev.lit.amb = Vector3Scale(sky.amb, 1.f + 0.12f * rainK);
            ev.lit.sat = sky.sat * (1.f - 0.18f * rainK);
            ev.lit.gain = Vector3Lerp(sky.gain, {0.95f, 0.98f, 1.03f}, rainK);
        }
        ev.fogUse = fogDen * (1.f + 2.2f * rainK);
        return ev;
    }

    void applyCameraImmersion(AtmosphereEval& ev, float camY) const {
        // Diffuse skylight replaces direct sun below the marine layer.
        ev.immersion = ev.marine * (1.f - smooth01(30.f, 122.f, camY));
        ev.lit.sunCol = Vector3Scale(ev.lit.sunCol, 1.f - .32f * ev.immersion);
        ev.lit.amb = Vector3Scale(ev.lit.amb, 1.f + .19f * ev.immersion);
        ev.lit.top = Vector3Lerp(ev.lit.top, ev.fogC, .46f * ev.immersion);
        ev.lit.gain = Vector3Lerp(ev.lit.gain, {.985f, 1.f, 1.02f}, .65f * ev.immersion);
    }
};
