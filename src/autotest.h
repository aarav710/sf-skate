// Automated test hooks: GPU bake fingerprinting (SFSKATE_BAKEHASH) and full SFSKATE_AUTOTEST runner.
#pragma once
#include "common.h"
#include "launch_config.h"
#include <functional>

struct World;
struct Player;
struct TagMode;
struct Traffic;
struct Weather;
struct JetSkis;
struct Seaplanes;
struct CameraRig;
struct CaltrainRide;
struct InteriorStats;
struct FoliageStats;
struct Input;

void writeBakeHash(const World& w, const char* path);

struct AutotestAction {
    enum Mode { None, Slide, WetSlide, Grind, Skitch, Other };
    Mode mode = None;
    std::string name;
    int rail = -1;
    int car = -1;
    int grindStartFr = -1;
    int skitchStartFr = -1;

    void init(const std::string& actionName);
    bool active() const { return mode != None; }
    bool step(int fr, World& w, Player& p, Traffic& t, Weather& wx, bool noCapture,
              const std::function<void(Vector3, float)>& snapCameraAndFx);
    void applyInput(int fr, const Player& p, Input& in) const;
};

struct AutotestRunner {
    LaunchConfig cfg;
    bool on = false;
    int maxSpots = 1000;
    int frame = 0, spot = -1, rideFrame = 0;
    double spotMs = 0, elapsedSeconds = 0;
    int spotMsN = 0, fpsN = 0;
    std::vector<float> frameTimesMs;
    AutotestAction act;

    // streaming telemetry counters (used during autotest spot tours)
    int intBuilt = 0, intFrames = 0, intSinceTp = -1;
    double intSum = 0, intMax = 0;
    int folSinceTp = -1, folFrames = 0, folUploaded = 0, folTotalFrames = 0, folBareFrames = 0;
    double folWorstMs = 0, folWorstBake = 0, folSumMs = 0;

    // SFSKATE_DODGE camera state
    int dodgeIdx = -1;
    Vector3 dodgeCamAt{};
    Vector2 dodgeAway{};

    void init(World& w, const LaunchConfig& config);
    bool enabled() const { return on; }
    // Returns true when the autotest run has completed and the main loop should exit.
    bool beforeFrame(World& w, Player& p, TagMode& tag, Traffic& t, JetSkis& js, Seaplanes& sp, Weather& wx,
                     CameraRig& cam, CaltrainRide& ride, int menloStation, bool& title, bool& picker,
                     bool& showHelp, int& preset, const std::function<void(Vector3, float)>& snapCameraAndFx);
    void applyInput(Player& p, Input& in) const;
    void applyFlyInput(const World& w, const Seaplanes& sp, Input& in, bool& climb, bool& dive) const;
    void afterCamera(const World& w, const Player& p, Traffic& t, Camera3D& cam);
    void onStreamStats(const InteriorStats& is, const FoliageStats& fs);
    void logSummary() const;
};
