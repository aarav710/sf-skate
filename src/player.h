// The skater: riding physics, ollies, flip tricks, grinds and bails.
#pragma once
#include "common.h"
#include "world.h"

struct Input {
    float steer = 0;       // -1 left .. +1 right
    bool push = false, brake = false, tuck = false;
    bool ollie = false;    // pressed this frame
    bool ollieHeld = false;
    bool kickflip = false, heelflip = false, shove = false; // pressed this frame
    bool grab = false;     // held
    bool slide = false;    // optional dedicated powerslide (held)
    bool skitch = false;   // skitch held (E)
    bool skitchPressed = false; // skitch pressed this frame (E edge, enables tap-to-toggle)
};

struct Player {
    enum State { RIDE, AIR, GRIND, BAIL, SKITCH };
    State state = RIDE;
    Vector3 pos{0, 0, 0};
    float yaw = 0;            // direction the board points
    float speed = 0;          // along the board while riding / grinding
    Vector3 vel{0, 0, 0};     // horizontal velocity while airborne
    float vy = 0;             // vertical velocity
    float rideVy = 0;         // vertical speed implied by the slope while riding
    bool parked = false;      // just (re)spawned: held still, even on a hill, until the rider pushes, tucks or pops

    // animation
    float brakePose = 0, crouch = 0, lean = 0, pushPhase = 0, pushAmt = 0;
    float pitch = 0;   // board tilt along the ground or rail (radians, + = nose up), so it sits on hills instead of in them
    float flipT = -1, flipDur = 0.42f, flipDir = 1; // board roll
    float shoveT = -1, shoveDur = 0.4f;           // board spin
    float flipAngle = 0, shoveAngle = 0;
    float grabT = 0;
    float bailT = 0;
    bool splashed = false;
    bool airClip = false;      // brushed a wall or pole this jump: the landing can't be a stomp
    Vector3 boardPos{}, boardVel{};
    float boardYaw = 0;

    // tricks & score
    float spinAccum = 0, airTime = 0;
    std::vector<std::string> combo;
    float comboPts = 0;
    long long score = 0;
    int bestCombo = 0;
    bool grabbed = false;     // Indy Grab already scored this jump
    bool grabbing = false;    // holding the board right now (the pose follows this)
    std::string popup; float popupT = 0; Color popupCol = WHITE;
    std::string subPopup;
    std::string landNote;     // how the last landing went, shown with the banked combo
    float landShake = 0;      // 0..1 camera kick from a hard landing, decays in the camera
    bool bouncing = false;    // AIR is just the hop after a landing: no spins, flips or grabs (steer carves the hop instead)
    float bounceY = 0, bounceRate = 0; // ground height and its rise/fall rate along the hop at its start; ground well below that line = rolled off into real air
    bool ollieQueued = false; // Space pressed during the hop: pop as the wheels come back down

    // grind
    int rail = -1; float railT = 0; int railDir = 1; float balance = 0, balanceVel = 0;
    bool boardslide = false;
    bool railFakie = false;   // 50-50 riding backwards along the rail
    Vector2 railTravel{1, 0}; // unit xz direction the grind is moving along the rail
    float grindIntensity = 0; // 0..1 speed-scaled grind spark intensity while grinding
    Vector3 grindTruckPos{};  // world contact point on rail for sparks
    Vector3 grindDir{1, 0, 0}; // unit 3D rail travel direction

    // powerslide / speed-check drift
    struct SlideState {
        bool active = false, scored = false;
        float amt = 0;         // 0..1 active slide intensity
        float dir = 0;         // -1..+1 sideways kick direction
        float angle = 0;       // radians, signed board yaw offset during slide
        float speed = 0;       // m/s effective lateral scrub speed
        float t = 0;           // duration of current slide (s)
        float peakSpeed = 0;   // peak speed reached during current slide
        Vector3 wheelFront{};  // world coordinates of front/rear trucks (skid marks & dust/spray)
        Vector3 wheelRear{};
        void clear() { active = false; amt = 0; angle = 0; speed = 0; }
    } slide{};

    // skitching (holding onto a moving vehicle's rear bumper)
    enum class SkitchReleaseMode : uint8_t { HoldOnly, ToggleArmed, ToggleLatched };
    struct SkitchState {
        int car = -1;          // index in Traffic::cars while SKITCH, else -1
        int lastCar = -1;      // last skitched car index (protected by graceT)
        float graceT = 0;      // post-release collision & re-grab grace window (s)
        float cooldown = 0;    // brief cooldown after release so one key press cannot re-latch another car
        float t = 0;           // duration of current skitch (s)
        float weave = 0;       // -1..+1 lateral weave behind rear bumper
        float speed = 0;       // vehicle speed while skitching (m/s)
        Vector3 handPos{};     // world position on rear bumper where hand grabs
        const char* label = "";
        SkitchReleaseMode release = SkitchReleaseMode::HoldOnly;
    } skitch{};

    // tactile feedback telemetry (read by main / audio / VFX)
    struct TactileTelemetry {
        float hitstopT = 0;    // s of impact freeze requested (big stomps, hard bails, skitch launches)
        float stompAmt = 0;    // 0..1 on clean stomp landing frame
        float landImpact = 0;  // 0..1 on any non-hop landing frame (for landing burst VFX)
    } fx{};

    // events for sound effects & VFX, read each frame and cleared via ev = {}
    struct Events {
        bool pop = false, land = false, bail = false, splash = false, grindStart = false;
        bool skitchGrab = false, skitchRelease = false, bigStomp = false, slideStart = false;
    } ev{};

    // respawn
    Vector3 safePos{}; float safeYaw = 0; float safeT = 0;

    void spawn(Vector3 p, float yaw);
    void spawnAshore(World& w, Vector3 shore, float inland);   // off a jet ski/seaplane: a few metres inland, board at rest
    void respawnSafe(World& w);   // back to safePos, turned so the board stays at rest there
    void update(float dt, const Input& in, World& w, float wetness = 0.f, bool trackSafe = true);
    void bail(const char* why);
    void beginSkitch(int carIdx, Vector3 p, Vector3 handPos, float y, float pt, float carSpeed, const char* label, bool fromPress);
    void syncSkitchPose(Vector3 p, Vector3 handPos, float y, float pt, float carSpeed, bool carValid, World& w);
    void endSkitch(World& w, bool boost, bool jump);
    Vector3 fwd() const { return {cosf(yaw), 0, sinf(yaw)}; }
    float activeBoardYaw() const { return state == BAIL ? boardYaw : yaw + (state == RIDE ? slide.angle : 0.f); }
    float hspeed() const { return state == AIR ? sqrtf(vel.x * vel.x + vel.z * vel.z) : fabsf(speed); }
    void draw(const World& w, Color shirt = {40, 110, 190, 255}, bool detail = true) const;
    void drawContactShadow(const World& w, Texture2D shadowTex, bool hasCascades) const;
    void say(const std::string& s, Color c, const std::string& sub = "") { popup = s; subPopup = sub; popupT = 2.2f; popupCol = c; }
    void addTrick(const std::string& n, float pts);   // chain a trick into the combo (the seaplane's stunts use these too)
    void bankCombo();                                  // score the combo (x the number of tricks) and show it

private:
    void ride(float dt, const Input& in, World& w, float wetness);
    void air(float dt, const Input& in, World& w);
    void grind(float dt, const Input& in, World& w);
    void skitchUpdate(float dt, const Input& in, World& w);
    void bailUpdate(float dt, World& w);
    void updateTelemetry(const World& w);
    void ollie(float strength);
    void land(World& w, float g, bool brake, bool hop);   // brake: absorb, no bounce; hop: touching down from a landing bounce
};
