// Third-person chase, vehicle, and title camera rig with dynamic juice and speed blur.
#pragma once
#include "common.h"

struct World;
struct Player;
struct Seaplanes;
struct Input;

struct CaltrainRide {
    bool on = false;
    float s = 0, target = 0, v = 0;
    int dir = 1, dest = 0;
};

struct CameraRig {
    Camera3D cam{};
    Vector3 pos{};
    float yaw = 0, orbit = 0, orbitPitch = 0, orbitHold = 0;
    float zoom = 1.f, pZoom = 1.f, squeezeYaw = 0, wantSqueeze = 0, squeezeT = 0;
    int mode = 0;

    // dynamic camera juice (all cleared by resetJuice())
    float landKick = 0, stompDip = 0, launchKick = 0;
    float slideLat = 0, skitchK = 0, fovBase = 62.f;

    // seaplane attitude chase state
    bool planeCamWas = false;
    Vector3 planeF{1, 0, 0}, planeU{0, 1, 0};

    // motion-blur speed tracker
    Vector3 lastCam{};
    float camSpd = 0;

    void init(Vector3 p, float y);
    void resetJuice();
    void cycleMode();
    void snap(Vector3 p, float y);
    void update(float dt, float now, float titleT, bool title, bool running, bool autotest,
                const CaltrainRide& ride, const World& w, Player& p, const Seaplanes& sp, const Input& in);
    float updateSpeedBlur(float dt, bool title, bool paused, bool running, bool autotest,
                          const Player& p, const Input& in);
    Vector3 fwd() const { return Vector3Normalize(Vector3Subtract(cam.target, cam.position)); }
};
