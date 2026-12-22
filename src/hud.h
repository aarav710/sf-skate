// HUD, minimap, full map, landmark/time picker, and loading screen overlays.
#pragma once
#include "common.h"
#include "camera_rig.h"
#include "traffic.h"

struct World;
struct TagMode;
struct Player;
struct JetSkis;
struct Seaplanes;
struct Weather;
struct Renderer;

inline constexpr const char* PRESET_NAMES[3] = {"Day", "Golden Hour", "Night"};

struct HudParams {
    const World& w;
    const Player& p;
    const Traffic& t;
    const JetSkis& js;
    const Seaplanes& sp;
    const Weather& wx;
    const Renderer& r;
    const CaltrainRide& ride;
    Vector3 camTarget{};
    SkitchTarget skitchHint{};
    int tokensGot = 0;
    int preset = 0;
    int pickIdx = 0;
    int nearStation = -1;
    int nearSki = -1;
    int nearPlane = -1;
    int menloStation = 0;
    bool title = false;
    bool picker = false;
    bool showHelp = false;
    bool showMap = false;
    bool paused = false;
    bool running = false;
    bool cap60 = true;
    const TagMode* tag = nullptr;
};

struct PickerAction {
    int tagZone = -1;
    bool confirmed = false;
    bool closed = false;
};

#include <memory>

struct Hud {
    struct MapView { Texture2D tex{}; float x0 = 0, z0 = 0, res = 4; };
    struct MapAsync;
    struct MapAsyncDeleter { void operator()(MapAsync*) const; };
    MapView maps[2]{};
    int activeMap = -1;
    Vector3 mapFocus{};
    const char* lastDistrict = "";
    float districtT = 0;
    std::unique_ptr<MapAsync, MapAsyncDeleter> mapAsync;

    static void drawLoading(const char* msg, float frac);
    PickerAction updatePicker(int sw, int sh, int spotCount, bool title, int& pickIdx, int& preset) const;
    void updateActiveMap(World& w, Vector3 focus);
    void unload();
    void draw(float dt, int sw, int sh, const HudParams& hp);

private:
    struct HelpLayoutCache {
        int sw = -1, sh = -1, mode = -1, quality = -1, scale = -1, sharpen = -1;
        bool blur = false, cap60 = false;
        int fs = 18, hw = 0, hh = 0, kc = 0;
    };
    mutable HelpLayoutCache helpCache{};

    const MapView& curMap() const { return maps[activeMap < 0 ? 0 : activeMap]; }
    void drawMinimap(int x, int y, int size, const World& w, const Player& p, const Traffic& t, const TagMode* tag) const;
    void drawBigMap(int sw, int sh, const World& w, const Player& p) const;
    void drawPicker(int sw, int sh, const HudParams& hp) const;
    void drawControlsHelp(int sw, int sh, const HudParams& hp) const;
    void drawCaltrainBanner(int sw, const HudParams& hp) const;
};
