// Cars, buses, cable cars and pedestrians.
#pragma once
#include "common.h"
#include "world.h"
#include "player.h"
#include <unordered_map>

struct Car {
    int type = 0;
    Color body{};
    int mode = 0;               // 0 = street grid, 1 = path (bridges, Market St), 2 = cable car, 3 = Muni Metro
    const Grid* g = nullptr;
    int i = 0, j = 0, d = 0;
    int pd = -1, nd = -1;       // grid: direction of the previous / next block, so corners can be rounded
    float t = 0;
    float uturn = -1;           // path cars: distance into a U-turn at the end of the road (-1 = not turning)
    float xover = 1e9f;         // rail cars: distance since reversing (crossing over to the other track)
    int path = 0;
    float s = 0;
    int pdir = 1;
    float lane = 2.4f;
    float speed = 0, maxSpeed = 12, stopT = 0, honkCD = 0;
    Vector3 pos{};
    float yaw = 0, pitch = 0, roll = 0;
    float fwdX = 1.f, fwdZ = 0.f;  // cached cos(yaw), sin(yaw)
    bool braking = false, placed = false;
    float steering = 0, bodyPitch = 0, brakeLight = 0; // visual only
    float pedal = 0;            // crank angle (pedal buses)
    float acrossT = -1;         // grid cars: when a car on a main road last stopped for this one (Traffic::clock)
    int box = -1, wantBox = -1; // grid cars: the intersection (node j * ni + i) this one is cleared through / waiting at
    float boxSince = 0;         // (Traffic::clock) waiting: since when (the longest wait goes first; 1e9 while it's only
                                // waiting for room in the road out); cleared: when it last got anywhere
    bool queued = false;        // grid cars: held up behind the car ahead (or for room past a main road), so not about
                                // to pull out across a main road whatever its traffic does
    float still = 0;            // how long it's been stood still (s)
    bool passing = false;       // main-road cars: given up waiting for grid cars stood in the way, easing past them
    float lag = 0;              // far away: accumulated time between time-sliced updates
    Vector3 lastPos{};          // where it was at the start of the last update (to carry a skater riding on its roof)
    float lastYaw = 0, lastPitch = 0, lastRoll = 0;
    bool lastPlaced = false;
};

struct Ped {
    int mode = 0;               // 0 = sidewalks, 1 = path, 2 = standing around, 3 = sitting (bench or lawn)
    const Grid* g = nullptr;
    int i = 0, j = 0, qx = 1, qz = 1;
    Vector2 from{}, to{};
    float t = 0, len = 1;
    int path = 0;
    float s = 0;
    int pdir = 1;
    float lane = 0;
    Vector3 pos{};
    float yaw = 0, phase = 0, speed = 1.3f, scale = 1;
    Color shirt{}, pants{}, skin{}, hair{};
    float knock = 0, idleTurn = 0;
    Vector2 dodge{};            // how far they've stepped off their route to let the skater by
    // getting out of the skater's way: a brisk sidestep, backing off facing the skater, a hop aside, or a dive
    uint8_t evade = 0;          // EV_NONE .. EV_DIVE
    float evT = 0, evDur = 0;   // time into the move, and how long the whole move (landing, getting up) takes
    float evMove = 0;           // the part of it spent travelling
    Vector2 evFrom{}, evTo{};   // dodge offset at the start and the end of the move
    float evY = 0, evTilt = 0;  // off the ground (hop, dive), and how far over toward lying flat (0..1)
    float gait = 0;             // how fast they're actually moving (m/s, smoothed): drives the legs and the facing
    uint8_t pet = 0;            // 0 none, 1 a dog on a leash
    Color petC{}, petC2{};      // coat and the darker ears / patches
    float petS = 1;             // dog size
    Vector3 dog{};              // where the dog stands: on the ground there and clear of walls (see dogSpot in traffic.cpp)
    Vector2 dogOff{};           // its offset from the walker, eased so it trots over rather than jumping when the spot moves
    float dogSide = 1;          // which side of the walker it keeps to (+1 / -1); it only switches when that side is blocked
    // looks: hair style, what they carry, what they do while standing, build, and the bag / hat color
    uint8_t hairStyle = 0, carry = 0, idle = 0;
    float build = 1;
    Color extra{};
    float wait = 0;             // waiting at a corner to cross
    bool grass = false;         // sitting on a blanket on the lawn rather than on a bench
    float lag = 0;              // far away: time not simulated yet (they're updated a few at a time, see Traffic::update)
};
enum { EV_NONE, EV_STEP, EV_BACK, EV_HOP, EV_DIVE };
enum { HAIR_SHORT, HAIR_LONG, HAIR_BUN, HAIR_BALD, HAIR_CAP, HAIR_CURLY };
enum { CARRY_NONE, CARRY_BACKPACK, CARRY_SHOULDER, CARRY_SHOPPING, CARRY_PHONE, CARRY_LAPTOP };
enum { IDLE_WAIT, IDLE_CHAT, IDLE_CALL, IDLE_ARMS };

// Cats on front steps and sidewalks: sitting, loafing or grooming, and bolting if you skate at them.
struct Cat {
    Vector3 pos{};
    float yaw = 0, t = 0, flee = 0;
    int pose = 0;               // 0 sitting, 1 loafing, 2 running
    Color c{}, patch{};
};

struct Train { float s; int dir; float v; float dwell; };
// Where a grid street's lane crosses the Caltrain tracks at grade, in m along the block from its node: the line a car's
// front stops at short of them, and where the lane is clear of them on the far side; s: along the line, at the crossing
struct RailCrossing { float stop = 1e9f, clear = 0, s = 0; };   // stop 1e9: no crossing

// A moving vehicle whose rear bumper is in range for skitching.
struct SkitchTarget {
    int carIdx = -1;
    Vector3 bumperPos{};
    float yaw = 0, pitch = 0, speed = 0, halfWid = 1.f;
    const char* label = "";
    bool valid() const { return carIdx >= 0; }
};

struct Traffic {
    std::vector<Car> cars;
    std::vector<Ped> peds;
    std::vector<Cat> cats;
    std::vector<Train> trains; // Caltrain
    bool evHonk = false, evCrash = false;
    float clock = 0;            // drives the traffic signals
    Vector3 view = {1e6f, 0, 1e6f};   // the camera, as of last frame: people near it get the full update too
    int farTurn = 0;            // which slice of the far-away people gets its catch-up update this frame
    int carFarTurn = 0;         // which slice of far-away cars gets its catch-up update this frame
    std::unordered_map<int, std::vector<int>> boxUsers;   // grid intersection -> cars cleared through or waiting there
    std::vector<uint8_t> nearMain[3];   // per node of the SF, Oakland and Menlo Park grids: 1 close to a main road
    std::vector<float> exitTail[3];     // per node and heading on those grids: the back of the last car stopped (or all
                                        // but) in the road leaving it, in m from the node; rebuilt every frame
    std::vector<Vector2> mainBand[3];   // per node and heading on those grids: where the lane leaving it crosses a main
                                        // road (from, to: m from the node, wide enough for both cars; from 1e9: none)
    std::vector<RailCrossing> railX[3]; // per node and heading on those grids: the lane leaving it over the Caltrain tracks
    std::vector<std::vector<Vector2>> pathCross;   // per car path and way along it (path * 2 + (pdir > 0)): where its
                                                   // lanes cross a grid street (from, to: s), in order
    static constexpr float CAR_HASH_CELL = 40.f;
    static constexpr float PED_HASH_CELL = 16.f;
    static constexpr int CAR_HASH_BITS = 12;
    static constexpr int CAR_HASH_SIZE = 1 << CAR_HASH_BITS;
    static constexpr int PED_HASH_BITS = 10;
    static constexpr int PED_HASH_SIZE = 1 << PED_HASH_BITS;
    std::vector<int> carHead;         // O(1) spatial hash bucket heads (CAR_HASH_SIZE)
    std::vector<int> carNext;         // intrusive next index per car
    std::vector<uint32_t> carCellKey; // packed (cx, cz) cell key per car for exact hash collision check
    bool carHashReady = false;
    std::vector<int> pedHead;         // O(1) spatial hash bucket heads (PED_HASH_SIZE, 16 m cells)
    std::vector<int> pedNext;         // intrusive next index per ped
    std::vector<uint32_t> pedCellKey; // packed (cx, cz) cell key per ped
    Vector3 pedHashCenter{1e9f, 0, 1e9f};
    bool pedHashReady = false;
    std::vector<int> dogPedIdx;       // static index list of dog-walking peds (avoids scanning 7,090 peds)
    bool dogListBuilt = false;
    RNG rng{20240};
    const World* trainWorld = nullptr;

    static inline uint32_t cellKey(int cx, int cz) { return ((uint32_t)(cx + 2048) << 12) | (uint32_t)(cz + 2048); }
    static inline uint32_t carBucket(int cx, int cz) {
        return (((uint32_t)cx * 73856093u) ^ ((uint32_t)cz * 19349663u)) & (CAR_HASH_SIZE - 1);
    }
    static inline uint32_t pedBucket(int cx, int cz) {
        return (((uint32_t)cx * 73856093u) ^ ((uint32_t)cz * 19349663u)) & (PED_HASH_SIZE - 1);
    }

    template <class Fn>
    void forEachCarNear(Vector3 p, int cellRad, Fn&& fn) const {
        if (carHashReady && (int)carHead.size() == CAR_HASH_SIZE && carNext.size() == cars.size()) {
            int cx0 = (int)floorf(p.x / CAR_HASH_CELL), cz0 = (int)floorf(p.z / CAR_HASH_CELL);
            for (int dz = -cellRad; dz <= cellRad; dz++)
                for (int dx = -cellRad; dx <= cellRad; dx++) {
                    uint32_t key = cellKey(cx0 + dx, cz0 + dz);
                    for (int k = carHead[carBucket(cx0 + dx, cz0 + dz)]; k >= 0; k = carNext[k])
                        if (carCellKey[k] == key) fn(k);
                }
        } else {
            for (int k = 0; k < (int)cars.size(); k++) fn(k);
        }
    }

    template <class Fn>
    bool forEachCarNearUntil(Vector3 p, int cellRad, Fn&& fn) const {
        if (carHashReady && (int)carHead.size() == CAR_HASH_SIZE && carNext.size() == cars.size()) {
            int cx0 = (int)floorf(p.x / CAR_HASH_CELL), cz0 = (int)floorf(p.z / CAR_HASH_CELL);
            for (int dz = -cellRad; dz <= cellRad; dz++)
                for (int dx = -cellRad; dx <= cellRad; dx++) {
                    uint32_t key = cellKey(cx0 + dx, cz0 + dz);
                    for (int k = carHead[carBucket(cx0 + dx, cz0 + dz)]; k >= 0; k = carNext[k])
                        if (carCellKey[k] == key && fn(k)) return true;
                }
        } else {
            for (int k = 0; k < (int)cars.size(); k++)
                if (fn(k)) return true;
        }
        return false;
    }

    template <class Fn>
    bool forEachPedNearUntil(Vector3 p, int cellRad, Fn&& fn) {
        if (pedHashReady && (int)pedHead.size() == PED_HASH_SIZE && pedNext.size() == peds.size() &&
            sq(p.x - pedHashCenter.x) + sq(p.z - pedHashCenter.z) < 440.f * 440.f) {
            int cx0 = (int)floorf(p.x / PED_HASH_CELL), cz0 = (int)floorf(p.z / PED_HASH_CELL);
            for (int dz = -cellRad; dz <= cellRad; dz++)
                for (int dx = -cellRad; dx <= cellRad; dx++) {
                    uint32_t key = cellKey(cx0 + dx, cz0 + dz);
                    for (int k = pedHead[pedBucket(cx0 + dx, cz0 + dz)]; k >= 0; k = pedNext[k])
                        if (pedCellKey[k] == key && fn(peds[k])) return true;
                }
        } else {
            for (auto& ped : peds)
                if (fn(ped)) return true;
        }
        return false;
    }

    void init(World& w);
    void update(float dt, World& w, Player& p);   // (also carries a skater riding on a car's roof or skitching its bumper)
    int rideCar = -1;                  // the car (index) the skater was last carried on, -1 if none
    void interact(Player& p);
    // skitching: rear-bumper detection, pose lock, and attach helper
    static const char* vehicleLabel(int type);
    SkitchTarget findSkitchTarget(Vector3 pos, float yaw, int ignoreCar = -1) const;
    bool skitchPose(int carIdx, float latFrac, World& w, Vector3& outPos, Vector3& outHandPos, float& outYaw, float& outPitch, float& outSpeed) const;
    bool trySkitch(const Input& in, World& w, Player& pl);
    void carrySkitch(Player& pl, World& w);
    // put the roofs of the vehicles near `at` into w.vehicleTops, for the skater to land on (update does this each frame)
    void publishRoofs(World& w, Vector3 at) const;
    void carryRider(Player& pl, float dt);
    // nearPass: everything within reach of the near clip range; otherwise only cars far enough to need the far pass
    void draw(Vector3 cam, Vector3 camFwd, bool nearPass) const;
    // sun shadow casters: cars within rCars of c, people (and their dogs) within rPeds
    void drawCasters(Vector3 c, float rCars, float rPeds) const;
    void drawShadows(Vector3 cam, Texture2D soft, bool cascades) const;
    void drawTrains(const World& w, Vector3 cam, float minDist = 0.f, float maxDist = 3000.f) const;
    void drawSignals(const World& w, Vector3 cam, Vector3 camFwd) const;   // the lamps of the traffic lights, cycling
    static void drawTrain(const World& w, float s, int dir, Vector3 cam, float minDist = 0.f, float maxDist = 3000.f);
    static void startEvade(Ped& p, int kind, Vector2 dir, float dist);   // set a person off on a dodge: dir unit, dist metres

private:
    void placeGridPed(Ped& p, RNG& r);
    void nextPedMove(Ped& p, RNG& r);
    bool stepPedRoute(Ped& p, float dt, World& w, RNG& r, bool hold, bool canIdleTurn, Vector2& outBase, Vector2& outRouteDir);
    void farPedUpdate(Ped& p, float dt, World& w, RNG& r);
    void updateCats(float dt, const World& w, const Player& pl);
    void rebuildCarSpatialIndex(const World& w);
    void setCarBox(Car& k, int box, int want, const World& w);
    bool trainNearRail(float s) const;
    void updateCars(float dt, World& w, const Player& pl);
    void advanceCarPose(Car& c, float dt, float backOff, const World& w, RNG& r, bool nearPose);
    void updateNearPed(size_t pi, Ped& p, float dt, World& w, const Player& pl, Vector2 skDir, float skSp, RNG& r);
    void updatePedsAndDogs(float dt, World& w, const Player& pl);
    void updateTrains(float dt, const World& w);
};
