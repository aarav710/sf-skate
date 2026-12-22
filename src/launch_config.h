// Centralized startup environment configuration (parsed once at launch; zero per-frame getenv calls).
#pragma once
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

struct LaunchConfig {
    // Rendering & window options
    int scalePercent = -1;       // 50, 75, or 100 (-1 = auto)
    int motionBlur = -1;         // 0 or 1 (-1 = default)
    int sharpen = -1;            // 0..2 (-1 = default)
    int quality = -1;            // 0..2 (-1 = default)
    bool uncap = false;
    bool noHelp = false;
    bool logMoorings = false;
    std::string bakeHashPath;

    // Initial weather / time-of-day overrides
    bool rain = false;
    bool heavyFog = false;
    int preset = -1;             // 0..2 (-1 = default)

    // Autotest / benchmark / capture options
    bool autotest = false;
    bool fixedStep = false;
    bool noCapture = false;
    int maxSpots = 1000;
    std::string viewSpec;
    std::string action;
    int tagZone = -1;            // >= 0 when SFSKATE_TAG is set
    bool ride = false;
    char flyMode = 0;            // '1', '2', '3', '4', or 0 if unset
    bool hasFlyHeight = false;
    float flyHeight = 106.f;
    bool skiRide = false;
    bool push = false;
    bool land = false;
    bool grab = false;
    std::string camSpec;
    bool sideCam = false;
    char petMode = 0;            // 'c' for cat, other non-zero for dog
    char dodgeMode = 0;          // 'd', 'b', or other non-zero for hop
    int sitIdx = -1;
    int pedIdx = -1;
    bool steamCam = false;
    bool pedalCam = false;

    static LaunchConfig fromEnv() {
        LaunchConfig c;
        auto env = [](const char* k) -> const char* { return std::getenv(k); };
        if (const char* v = env("SFSKATE_SCALE")) {
            int s = std::atoi(v);
            if (s == 50 || s == 75 || s == 100) c.scalePercent = s;
        }
        if (const char* v = env("SFSKATE_BLUR")) c.motionBlur = std::atoi(v) != 0 ? 1 : 0;
        if (const char* v = env("SFSKATE_SHARPEN")) c.sharpen = std::clamp(std::atoi(v), 0, 2);
        if (const char* v = env("SFSKATE_QUALITY")) c.quality = std::clamp(std::atoi(v), 0, 2);
        if (const char* v = env("SFSKATE_BAKEHASH")) c.bakeHashPath = v;
        c.uncap = env("SFSKATE_UNCAP") != nullptr;
        c.logMoorings = env("SFSKATE_SKI") != nullptr;
        c.rain = env("SFSKATE_RAIN") != nullptr;
        c.heavyFog = env("SFSKATE_FOG") != nullptr;
        c.noHelp = env("SFSKATE_NOHELP") != nullptr;
        if (env("SFSKATE_NIGHT")) c.preset = 2;
        if (const char* v = env("SFSKATE_TOD")) c.preset = ((std::atoi(v) % 3) + 3) % 3;

        c.autotest = env("SFSKATE_AUTOTEST") != nullptr;
        c.fixedStep = env("SFSKATE_FIXED_STEP") != nullptr;
        c.noCapture = env("SFSKATE_NO_CAPTURE") != nullptr;
        if (const char* v = env("SFSKATE_SHOTS")) c.maxSpots = std::atoi(v);
        if (const char* v = env("SFSKATE_VIEW")) c.viewSpec = v;
        if (const char* v = env("SFSKATE_ACTION")) c.action = v;
        if (const char* v = env("SFSKATE_TAG")) c.tagZone = std::atoi(v) == 1 ? 1 : 0;
        c.ride = env("SFSKATE_RIDE") != nullptr;
        if (const char* v = env("SFSKATE_FLY")) c.flyMode = v[0] ? v[0] : '1';
        if (const char* v = env("SFSKATE_FLY_HEIGHT")) { c.hasFlyHeight = true; c.flyHeight = (float)std::atof(v); }
        c.skiRide = env("SFSKATE_SKIRIDE") != nullptr;
        c.push = env("SFSKATE_PUSH") != nullptr;
        c.land = env("SFSKATE_LAND") != nullptr;
        c.grab = env("SFSKATE_GRAB") != nullptr;
        if (const char* v = env("SFSKATE_CAM")) c.camSpec = v;
        c.sideCam = env("SFSKATE_SIDE") != nullptr;
        if (const char* v = env("SFSKATE_PET")) c.petMode = v[0] ? v[0] : 'd';
        if (const char* v = env("SFSKATE_DODGE")) c.dodgeMode = v[0] ? v[0] : 'h';
        if (const char* v = env("SFSKATE_SIT")) c.sitIdx = std::atoi(v);
        if (const char* v = env("SFSKATE_PED")) c.pedIdx = std::atoi(v);
        c.steamCam = env("SFSKATE_STEAM") != nullptr;
        c.pedalCam = env("SFSKATE_PEDAL") != nullptr;
        return c;
    }
};
