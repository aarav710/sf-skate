// The San Francisco world: terrain, streets, buildings, landmarks, bridges and collision.
#pragma once
#include "common.h"
#include "mesh.h"
#include "spatial.h"
#include <unordered_map>
#include <functional>
#include <memory>

// Terrain extent (includes background hills) and the area the skater can reach.
constexpr float WX0 = -2900, WX1 = 6500, WZ0 = -3900, WZ1 = 3400;
constexpr float PX0 = -1530, PX1 = 4690, PZ0 = -3150, PZ1 = 1840;
// SFO airport sits south-east of the city, outside the main box
constexpr float AIRPORT_Y = 6.0f; // SFO sits on a raised plateau above the bay
constexpr float AX0 = 1300, AX1 = 2720, AZ0 = 1550, AZ1 = 2540;
// Menlo Park, at the south end of the Caltrain line down the Peninsula
constexpr float MX0 = 1350, MX1 = 3700, MZ0 = 8750, MZ1 = 10450;
constexpr float STEP_UP = 0.5f;   // tallest step you can walk up (or land on and skim onto) without jumping
constexpr float ROLL_UP = 0.15f;  // tallest lip a rolling board rides up (a curb): stair risers and ledges take an ollie
constexpr float ROAD_HALF = 7.0f;
constexpr float BLOCK_INSET = 11.0f; // road half width + sidewalk

// North is -Z, east is +X.
// SF street grid lines: x = -1375 + 110*i, z = -1095 + 110*j
inline float gx(int i) { return -1375.f + 110.f * i; }
inline float gz(int j) { return -1095.f + 110.f * j; }

// Lombard Street ("the crookedest street"): smooth 8-hairpin red-brick S-curve between Hyde (gx(16)) and Leavenworth (gx(17)).
constexpr float LOMBARD_X0 = -1375.f + 110.f * 16 + 10.5f;   // 395.5: east edge of Hyde St crosswalk
constexpr float LOMBARD_X1 = -1375.f + 110.f * 17 - 10.5f;   // 484.5: west edge of Leavenworth St crosswalk
constexpr float LOMBARD_ZC = -1095.f + 110.f * 3;            // -765.0
constexpr float LOMBARD_AMP = 4.60f;                         // centerline hairpin lateral amplitude
constexpr float LOMBARD_ROAD_HALF = 1.95f;                   // 3.90 m wide single-lane red-brick roadway
constexpr float LOMBARD_GUTTER_W = 0.12f;                    // pale stone gutter width beside brick roadway
constexpr float LOMBARD_CURB_T = 0.28f;                      // curved red-brick retaining wall thickness
constexpr float LOMBARD_WALL_Z = 7.45f;                      // inner brick parapet separating terraced gardens from side stairs
constexpr float LOMBARD_STAIR_OUT = 9.15f;                   // outer edge of pedestrian stairs (clear of house stoops at ~9.6..11)
constexpr int LOMBARD_CURVE_N = 160;

// Smooth C2 phase-eased 8-hairpin S-curve centerline z(x): all 8 hairpins reach full amplitude with
// generous rounded inner curb radii (~0.96 m, zero cusps) and square entry/exit (dz/dx = 0) at both crosswalks.
inline float lombardPhaseU(float u) {
    constexpr float ew = 0.07f;
    constexpr float tot = 1.f - ew;
    auto rampInt = [](float t) { return t * t * t - 0.5f * t * t * t * t; }; // integral of 3t^2 - 2t^3
    if (u <= 0.f) return 0.f;
    if (u >= 1.f) return 1.f;
    if (u < ew) return (ew * rampInt(u / ew)) / tot;
    if (u <= 1.f - ew) return (0.5f * ew + (u - ew)) / tot;
    float r = (1.f - u) / ew;
    return (tot - ew * rampInt(r)) / tot;
}
inline float lombardCenterZ(float x) {
    float u = (x - LOMBARD_X0) / (LOMBARD_X1 - LOMBARD_X0);
    if (u <= 0.f || u >= 1.f) return LOMBARD_ZC;
    float ph = 8.f * PI * lombardPhaseU(u);
    constexpr float c3 = 0.035f;
    float wave = (sinf(ph) + c3 * sinf(3.f * ph)) * (1.f / (1.f - c3));
    return LOMBARD_ZC + LOMBARD_AMP * wave;
}

enum PlatKind : uint8_t { PK_BUILDING, PK_DECK, PK_RAILING, PK_PROP, PK_POLE, PK_CAR, PK_PIER };

// An axis-aligned solid whose top may slope along one axis. Used for buildings,
// bridge decks, ramps, ledges, poles... Low ones are ground, tall ones are walls.
struct Platform {
    float x0, x1, z0, z1;
    float h0, h1;   // top height at the low/high end of `axis`
    float base;     // bottom
    uint8_t axis;   // 0 = slope along x, 1 = along z
    uint8_t kind;
    float top(float x, float z) const {
        float t = axis == 0 ? (x - x0) / (x1 - x0) : (z - z0) / (z1 - z0);
        return lerpf(h0, h1, clampf(t, 0.f, 1.f));
    }
    bool contains(float x, float z, float pad = 0) const {
        return x >= x0 - pad && x <= x1 + pad && z >= z0 - pad && z <= z1 + pad;
    }
};

struct Rail {
    Vector3 a, b;
    const char* name = nullptr;
    int nextA = -1, nextB = -1;
    int8_t nextADir = 1, nextBDir = 1;
};

// The roof of a vehicle out in traffic, for the skater to land and ride on (Traffic publishes the ones near the
// skater every frame; parked cars are plain PK_CAR platforms instead). The footprint is a box around (x, z) facing
// (fx, fz), and the roof rises `slope` per m forward from height y over the center (cars pitch on SF's hills).
struct VehicleTop {
    float x, z, fx, fz, halfLen, halfWid, y, slope, rSlope = 0.f;
    // roof height over (px, pz), or -1e9 outside the footprint
    float at(float px, float pz) const {
        float dx = px - x, dz = pz - z, lx = dx * fx + dz * fz, lz = -dx * fz + dz * fx;
        return fabsf(lx) <= halfLen && fabsf(lz) <= halfWid ? y + lx * slope + lz * rSlope : -1e9f;
    }
};

// An aerial gondola: stations on summits joined by cables on lattice towers. path is the sagging centerline
// (stations at stationS along it), and the cabins ride a loop up one cable and back down the other.
struct GondolaLine {
    std::vector<Vector3> path;
    std::vector<float> cum;          // distance along path at each point
    std::vector<float> stationS;     // distance along path of each station
    float len = 0;
    Color accent{};
};

struct Grid {
    float x0 = 0, z0 = 0, sp = 110;
    int ni = 0, nj = 0;
    float roadHalf = 7.0f, walkOff = 9.0f; // street half-width, sidewalk offset
    std::vector<uint8_t> ok, ex, ez; // node valid, edge to +x, edge to +z
    Vector2 node(int i, int j) const { return {x0 + i * sp, z0 + j * sp}; }
    bool in(int i, int j) const { return i >= 0 && j >= 0 && i < ni && j < nj; }
    bool nodeOk(int i, int j) const { return in(i, j) && ok[j * ni + i]; }
    // d: 0 = +x, 1 = -x, 2 = +z, 3 = -z
    bool edge(int i, int j, int d) const;
    void setEdge(int i, int j, int d, bool v);
};
static const int DI[4] = {1, -1, 0, 0};
static const int DJ[4] = {0, 0, 1, -1};

struct Path {
    std::vector<Vector2> p;
    std::vector<float> cum;
    float len = 0;
    float spacing = 11.f;      // metres per walker along the path
    float laneHalf = 1.0f;     // lateral spread (+/- from centerline)
    bool onDeck = false;
    bool keepRight = false;    // narrow/stair paths: walkers keep to their right (positive lane)
    bool stairs = false;       // steep stairways: slower pace, no dogs on narrow treads
    void finish();
    Vector2 at(float s, Vector2* dir = nullptr) const;
};

struct Token { Vector3 pos; const char* name; bool got = false; };
// A traffic signal head over (or beside) the lane it controls: lamps face `face` (toward oncoming traffic).
struct SignalHead { Vector3 pos; Vector2 face; int node; uint8_t axis; };
// Every signalized intersection runs the same 26 s cycle (offset per intersection): traffic along z gets green,
// then yellow, then a moment of all-red, then traffic along x. 0 green, 1 yellow, 2 red.
inline int signalState(int node, int axis, float t) {
    float c = fmodf(t + hash01(node, 3, 11) * 26.f, 26.f);
    if (axis == 1) return c < 10.f ? 0 : c < 13.f ? 1 : 2;
    return c < 13.5f ? 2 : c < 23.5f ? 0 : c < 26.f - 0.5f ? 1 : 2;
}
struct Spot { const char* name; Vector3 pos; float yaw; };
struct Seat { Vector3 pos; float yaw; bool grass; };   // where someone can sit: the seat surface (or lawn) and the way they face
struct MapLabel { const char* name; float x, z; int size; };
struct Pond { float x0, z0, x1, z1; const char* kind = "pond"; float y = NAN; };   // kind names it in the splash message; y is the drawn water surface (NaN: not recorded)
// The Palace of Fine Arts lagoon. Its edges lie on both the 10 m ground-mesh grid and the 4 m heightfield grid, so
// the basin dug under it (rawHeight) keeps every drawn ground triangle inside it below the water surface.
constexpr float LAGOON_X0 = -800, LAGOON_X1 = -740, LAGOON_Z0 = -1040, LAGOON_Z1 = -980, LAGOON_Y = 3.6f;
// Other ponds drawn over sloping ground: a basin is dug under each (rawHeight) so the whole splash rectangle sits below
// its water surface y, banked up just outside. Edges are on the 10 m ground-mesh grid; the dig reaches a few metres
// past them (the 4 m heightfield grid is not aligned with it). The water sheet is laid out to POND_SHEET past the edge.
struct Basin { float x0, z0, x1, z1, y; };
constexpr float POND_PAD = 4.f, POND_SHEET = 5.f;
constexpr Basin STOW_LAKE = {-840, 370, -760, 410, 5.0f};
// Menlo Park salt ponds, two columns on the marsh between the rising bank and the bay shore (the west one sits on the
// bank). Only land ones: a pond over the open bay would float its water sheet above the sea.
constexpr Basin SALT_PONDS[] = {
    {3630, 9330, 3740, 9530, 3.0f},  {3630, 9560, 3740, 9790, 3.0f},   {3630, 9820, 3740, 10050, 3.0f}, {3770, 9820, 3850, 10050, 2.4f},
    {3630, 10080, 3740, 10310, 3.0f}, {3770, 10080, 3850, 10310, 2.4f}, {3630, 10340, 3740, 10570, 3.0f}, {3770, 10340, 3850, 10570, 2.4f}};

// Static geometry is split into layers per 400 m cell: the main layer is always drawn; foliage detail (every leaf)
// only up close, swapped for low-poly canopy blobs further out; static close-range detail (Lombard shrubs/florets)
// only in the near pass (and tiny florets cast no shadow); house interiors only near the camera.
enum : int { LAYER_MAIN, LAYER_DETAIL, LAYER_INTERIOR, LAYER_DETAIL_STATIC, LAYER_DETAIL_NOSHADOW };
constexpr int LAYER_STRIDE = 10000000;
constexpr float DETAIL_DIST = 200.f, DETAIL_STATIC_DIST = 200.f, INTERIOR_DIST = 75.f;
// tree leaves are meshed per piece of a cell once the camera (or the skater) comes within FOLIAGE_LOAD of the cell,
// and freed past FOLIAGE_DROP; until all of a cell's pieces are in, the cell keeps its low-poly canopies
constexpr float FOLIAGE_LOAD = 230.f, FOLIAGE_DROP = 280.f;
constexpr size_t FOLIAGE_PIECE = 65536;   // most vertices in one piece: 16-bit indices, and a millisecond or two to mesh
// house rooms are meshed one house at a time once the camera comes within INTERIOR_LOAD, and freed past INTERIOR_DROP
constexpr float INTERIOR_LOAD = 80.f, INTERIOR_DROP = 95.f;
// count is the index count; packed chunks store u16x3 steps of org.w (1/128 m = 7.8 mm) from org.xyz
constexpr int PACKED_LOC = 10;
struct Chunk {
    static constexpr size_t PACKED_QA_BYTES = 8;
    static constexpr size_t PACKED_QB_BYTES = 4;
    static constexpr size_t PACKED_H_BYTES = 1;
    unsigned vao = 0, vaoFar = 0, vboA = 0, vboB = 0, vboH = 0, hTex = 0, ebo = 0;
    int count = 0;
    int vertCount = 0;           // number of unique vertices in this chunk's slice
    int baseVertex = 0;          // base vertex for glDrawElementsBaseVertex inside shared arena
    uint32_t idxByteOff = 0;     // byte offset into shared EBO
    int arena = -1;              // >= 0: owned by a StaticArena (do not individually delete GL buffers)
    int poolSlot = -1;           // >= 0: slot in dynamic foliage/interior buffer pool
    bool packed = false, idx32 = false;
    Vector4 org{0, 0, 0, 0};
    Vector3 mn{}, mx{};
    int layer = 0;
    Vector2 c0{}, c1{};
};

// Shader-decoded bitmap/SDF text sign (replaces ~4.49M pixel-quad vertices with 1 instanced quad per sign).
// Horizontal (!(flags & SIGN_VERTICAL)): uAxis has length (textLen*6 - 1)*px, vAxis has length 7*px.
// Vertical (flags & SIGN_VERTICAL): chars stacked top-to-bottom along +vAxis, origin = bottom-left,
// uAxis has length 5*px, vAxis has length (textLen*8 - 1)*px.
// Glyph indices in World::signChars: 0..38 = A-Z0-9&-', 39..42 = .!/:, 48..63 = 16 Chinese storefront glyphs, 255 = space.
enum SignFlags : uint16_t {
    SIGN_SANS       = 0,
    SIGN_SERIF      = 1,
    SIGN_NEON       = 2,
    SIGN_STYLE_MASK = 3,
    SIGN_VERTICAL   = 4,
};
struct FacadeSign {
    Vector3 origin;
    Vector3 uAxis;
    Vector3 vAxis;
    Color color;
    uint32_t textOff;
    uint16_t textLen;
    uint16_t flags;
};
static_assert(sizeof(FacadeSign) == 48, "compact FacadeSign");

// Static GPU-instanced prop (replaces baked static triangles for repeated lamps, parked cars, palms, flowers, clutter, signals, manholes).
struct StaticPropInst {
    inst::StaticPropKind kind; // prop category enum (defined in common.h)
    uint8_t variant;           // sub-variant / CarType / clutter kind / seed variant
    int16_t rollQ;             // fixed-point roll (rollQ * 1e-4 rad, 0 for upright props)
    float x, y, z;
    float yaw, pitch, scale;
    Color tint;       // RGBA tint (alpha = 255 for tinted body/cap/petal, 0 = unused)
};
static_assert(sizeof(StaticPropInst) == 32, "compact StaticPropInst");
inline int16_t packPropRoll(float rad) { return (int16_t)lroundf(clampf(rad, -3.2f, 3.2f) * 10000.f); }
inline float unpackPropRoll(int16_t q) { return q * 1e-4f; }

using PlatGrid = CellCSR;

// Flat mmap-backed hash multimap for generation-only door approach segments (avoids 131K Malloc Small nodes).
struct DoorMap {
    struct Node { int key; uint32_t next; Vector4 val; };
    BigVec<uint32_t> head;
    BigVec<Node> nodes;

    bool empty() const { return nodes.empty(); }
    void reserve(size_t n) {
        nodes.reserve(n);
        size_t cap = 1024;
        while (cap < n * 2) cap <<= 1;
        if (head.size() < cap) rehash(cap);
    }
    void rehash(size_t newCap) {
        head.assign(newCap, UINT32_MAX);
        size_t mask = newCap - 1;
        for (uint32_t i = 0; i < (uint32_t)nodes.size(); i++) {
            size_t b = ((uint32_t)nodes[i].key * 2654435761u) & mask;
            nodes[i].next = head[b];
            head[b] = i;
        }
    }
    void emplace(int key, Vector4 val) {
        if (head.empty()) head.assign(4096, UINT32_MAX);
        else if (nodes.size() * 2 >= head.size()) rehash(head.size() * 2);
        size_t b = ((uint32_t)key * 2654435761u) & (head.size() - 1);
        uint32_t ni = (uint32_t)nodes.size();
        nodes.push_back({key, head[b], val});
        head[b] = ni;
    }
    void release() {
        BigVec<uint32_t>().swap(head);
        BigVec<Node>().swap(nodes);
    }
};

// A house you can walk into: its ground floor is a real room behind an open door.
struct House {
    float x0, z0, x1, z1;      // outer footprint
    float floorY;              // interior floor height (the entry level)
    int facing;                // which side the street is on: 0 = -z, 1 = +z, 2 = -x, 3 = +x
    Vector2 doorOut, doorIn;   // points just outside the front steps and just inside the door
    // the way in from the street, for anyone on foot: waypoints ending just inside the door. A front stair that
    // runs along the facade (steep streets) adds waypoints at its foot and along it.
    bool sideStair = false;
    ShopKind shopKind = SHOP_NONE; // SHOP_NONE = residential house, SHOP_CAFE..SHOP_SKATE = enterable shop
    Vector2 route[4]{};
    int nRoute = 0;
};

// What it takes to build a house's room (and lazy interior collision) again: index into World::houses + shell/RNG.
struct InteriorSrc { int houseIdx; float base, top, doorU; RNG hr; };
// The leaves of one 400 m cell, as leafCloud() sources (World::leafSrcs[s0, s1)), meshed in pieces of
// up to FOLIAGE_PIECE vertices: pieces [p0, p0 + np) of World::folPieces. ready: every piece is on the GPU.
struct FoliageCell { int key; Vector2 c0, c1; int p0, np, loaded = 0; int s0 = 0, s1 = 0; bool ready() const { return loaded == np; } };
struct FoliagePiece {
    int cell, s0, s1;      // its sources
    Vector3 mn, mx;        // bounds of the leaves (from the sources: a little generous)
    size_t verts, gpuBytes = 0;
    int state = 0;         // 0 not meshed, 1 queued, being meshed or waiting for the GPU, 3 on the GPU
    Chunk ch;
};
struct FoliageStats { double ms = 0, worstBake = 0, gpuMB = 0, reservedMB = 0; int uploaded = 0, freed = 0, loaded = 0, wanted = 0, cellsReady = 0, cellsNear = 0; };
struct InteriorStats { double ms = 0; int built = 0, cached = 0, missingNear = 0; };   // missingNear: within 30 m, not yet built

struct World {
    World();    // out of line, with the destructor: BakeJobs is only known in world_terrain.cpp
    ~World();
    // ---- generation ----
    void generate(void (*progress)(const char*, float));
    // runs meanwhile() on this thread during the bake; asyncFarSouth spills far-south Peninsula/Menlo chunks for on-demand streaming
    void upload(const std::function<void()>& meanwhile = {}, bool asyncFarSouth = false);
    void pumpBackgroundUpload(double budgetSec);
    void finishBackgroundUpload();
    bool backgroundUploadDone() const { return !bake; }
    // On-demand streaming/unloading of off-core region GPU arenas (Far-South, Menlo, Oakland, SFO, Marin)
    void updateRegions(Vector3 camPos, bool forceLoad = false);
    // Upload minimap texture directly from an mmap-backed BigVec<Color> (avoids 9.14 MB Malloc Large retention)
    Texture2D loadMapTexture(bool peninsula);
    void buildMapPixels565(bool peninsula, BigVec<uint16_t>& out, int& outW, int& outH);
    // Release generation-only CPU caches (doorWays) and compact spatial/heightfield tables
    void finalizeCollision();
    void compactHeightfields();
    bool hasPendingBake() const;
    // slim: position and color only (the far pass)
    void drawPass(const Camera3D& cam, float nearD, float farD, const Shader& sh, bool slim, bool coverOnly = false, bool airborne = false);
    void drawWater(const Camera3D& cam, float nearD, float farD, const Shader& sh, bool slim);
    void drawWater(const Shader& sh, bool slim);
    bool hasNearWater(Vector3 cam, float rad) const;
    // shadow maps: draw every chunk inside the light's box (lightView space: |x|,|y| < half, -zFar < z < 0).
    // far: skip far-culled detail layers (Cascade 1/2); coarseFoliage: use low-poly canopies in place of every leaf
    int drawCasters(Matrix lightView, float half, float zFar, const Shader& sh, bool far = false, bool coarseFoliage = false);
    // build the rooms near the camera (nearest first, for about budget seconds) and free the far ones
    InteriorStats updateInteriors(Vector3 cam, double budget);
    void freeInteriors();
    // mesh the leaves of the cells near the camera and the skater (on worker threads; up to about budget seconds a
    // frame handing them to the GPU, more while the camera's own surroundings are still bare) and free the far ones
    FoliageStats updateFoliage(Vector3 cam, Vector3 player, double budget);
    void freeFoliage();   // stops the workers too
    void shutdown();      // stop workers and release all GPU resources while GL context is still alive
    // which pieces should be meshed for these two viewpoints, nearest cell first (load), and which may go (drop)
    void foliagePlan(Vector3 cam, Vector3 player, std::vector<int>& load, std::vector<int>& drop) const;
    void meshFoliage(const FoliagePiece& p, MeshBuilder& out) const;   // the piece's leaves, exactly as generated

    // ---- queries ----
    float terrain(float x, float z) const;                    // bare ground height, exactly as the ground mesh draws it
    float terrainRaw(float x, float z) const;                 // the 4 m heightfield itself (what the mesh is built from)
    // highest walkable surface <= yRef+stepUp. lipAt (a rolling board: where it is now): each surface's step is
    // measured there instead, so a ramp or sloped deck the board is on (or enters at its low edge) never reads as a
    // step however far it rises in one frame, while a box's lip, or a ramp's side, still does
    float ground(float x, float z, float yRef, float stepUp = STEP_UP, const Vector2* lipAt = nullptr) const;
    // ground for the skater: the same, plus the roofs of the vehicles in vehicleTops (the cars' own placement and
    // everyone else keep to ground(), or a car on a bridge deck would climb onto its own roof)
    float skaterGround(float x, float z, float yRef, float stepUp = STEP_UP, const Vector2* lipAt = nullptr) const;
    // push out of walls: anything standing over feetY+stepUp (measured at lipAt if given, as for ground); size = widest box hit
    bool collide(Vector3& p, float r, float feetY, float height, Vector2* nrm, float* size = nullptr,
                 float stepUp = STEP_UP, const Vector2* lipAt = nullptr) const;
    // collide() along the move from `from` to p in short steps, so a fast mover can't skip through a thin wall or pole;
    // after a hit the rest of the move slides along the wall. p ends at the resolved position.
    // lipAtFrom: measure each surface's step at `from` (a rolling board, as for ground's lipAt)
    bool collideSwept(Vector3 from, Vector3& p, float r, float feetY, float height, Vector2* nrm, float* size = nullptr,
                      float stepUp = STEP_UP, bool lipAtFrom = false) const;
    // fast 2D DDA line-of-sight / circle-swept blocking test over pgrid (exact boolean equivalent to collideSwept)
    bool rayBlocked2D(Vector3 from, Vector3 to, float r, float feetY, float height, float stepUp = STEP_UP) const;
    bool solidAt(Vector3 p, bool bigProps = false, bool piers = false) const;   // buildings/decks (+ big prop boxes: the camera; + piers: boats)
    float ceiling(float x, float z, float feetY) const;        // lowest underside above the feet (1e9 if open sky)
    int houseAt(float x, float z, float y) const;              // index into houses if inside one, else -1
    bool doorBlocked(float x, float z, float pad) const;       // is (x,z) on the way from the sidewalk to a front door?
    // is (x,z) within walkOff + pad of the centreline of a street that has a drivable edge (any grid), i.e. on the
    // lanes or the sidewalk walking line (or pad past it)? Keeps solid trunks off both
    bool nearGridStreet(float x, float z, float pad) const;
    bool nearPedPath(float x, float z, float reach) const;     // within `reach` of a promenade / walkway centreline (walkers keep +-1 m of it)
    // how far to step a sidewalk walker at (x,z), out toward the street, to keep them clear of the front steps
    // of a house (routeDir: the way their route runs, or zero); zero when no stoop is near
    Vector2 stoopDetour(float x, float z, Vector2 routeDir) const;
    bool buildingAt(float x, float z, float pad, float y0, float y1) const; // does a building box overlap x/z +-pad between heights y0..y1?
    bool isWater(float x, float z, float y) const;
    const char* waterKind(float x, float z, float y) const;   // what isWater found there: "bay", "ocean", or the pond's kind
    const Pond* pondAt(float x, float z, float y) const;      // the pond (lake, pool, ...) whose water is at this spot, if any
    bool onBridge(float x, float z) const;
    bool inPlay(float x, float z) const {
        return (x >= PX0 && x <= PX1 && z >= PZ0 && z <= PZ1) || (x >= AX0 && x <= AX1 && z >= AZ0 && z <= AZ1) ||
               (x >= MX0 && x <= MX1 && z >= MZ0 && z <= MZ1);
    }
    const char* district(float x, float z) const;
    bool overPier(float x, float z) const;                  // is (x,z) on a pier deck (Embarcadero, Pier 39, Hyde St, Alcatraz)?
    int zoneFlags(float x, float z, bool strict) const;

    // ---- data ----
    static constexpr float PG_CELL = 24.f;
    static constexpr float PG_X0 = PX0 - 100, PG_Z0 = PZ0 - 100;
    struct HeightPatch {
        BigVec<float> data;
        int w = 0, h = 0;
        float x0 = 0, z0 = 0, res = 1.f, invRes = 1.f;

        bool empty() const { return data.empty(); }
        void alloc(float ox, float oz, float step, int W, int H) {
            x0 = ox; z0 = oz; res = step; invRes = 1.f / step; w = W; h = H;
            data.assign((size_t)w * h, 0.f);
        }
        void clear() { BigVec<float>().swap(data); w = h = 0; }
        bool sampleBilinear(float x, float z, float& out) const {
            if (data.empty()) return false;
            float fx = (x - x0) * invRes, fz = (z - z0) * invRes;
            if (fx < 0.f || fz < 0.f || fx >= (float)(w - 1) || fz >= (float)(h - 1)) return false;
            int i = (int)fx, j = (int)fz;
            float tx = fx - i, tz = fz - j;
            const float* r0 = &data[(size_t)j * w + i];
            const float* r1 = r0 + w;
            out = lerpf(lerpf(r0[0], r0[1], tx), lerpf(r1[0], r1[1], tx), tz);
            return true;
        }
        static float meshTri(float h00, float h10, float h01, float h11, float tx, float tz) {
            return tx >= tz ? h00 + (h10 - h00) * tx + (h11 - h10) * tz
                            : h00 + (h11 - h01) * tx + (h01 - h00) * tz;
        }
        float sampleMeshTri(float x, float z) const {
            float gx = (x - x0) * invRes, gz = (z - z0) * invRes;
            int ix = std::clamp((int)floorf(gx), 0, w - 2);
            int iz = std::clamp((int)floorf(gz), 0, h - 2);
            const float* r0 = &data[(size_t)iz * w + ix];
            const float* r1 = r0 + w;
            return meshTri(r0[0], r0[1], r1[0], r1[1], clampf(gx - ix, 0.f, 1.f), clampf(gz - iz, 0.f, 1.f));
        }
        template <class Fn>
        void resample(float ox, float oz, float step, int W, int H, Fn&& fn) {
            x0 = ox; z0 = oz; res = step; invRes = 1.f / step; w = W; h = H;
            data.resize((size_t)w * h);
            for (int j = 0; j < h; j++) {
                float z = z0 + j * res;
                float* row = &data[(size_t)j * w];
                for (int i = 0; i < w; i++) row[i] = fn(x0 + i * res, z);
            }
        }
    };
    struct CompactHeightPatch {
        BigVec<uint16_t> data;
        int w = 0, h = 0;
        float x0 = 0, z0 = 0, res = 1.f, invRes = 1.f;
        float baseH = 0.f, scaleH = 1.f;

        bool empty() const { return data.empty(); }
        float sampleMeshTri(float x, float z) const {
            float gx = (x - x0) * invRes, gz = (z - z0) * invRes;
            int ix = std::clamp((int)floorf(gx), 0, w - 2);
            int iz = std::clamp((int)floorf(gz), 0, h - 2);
            const uint16_t* r0 = &data[(size_t)iz * w + ix];
            const uint16_t* r1 = r0 + w;
            float h00 = baseH + (float)r0[0] * scaleH;
            float h10 = baseH + (float)r0[1] * scaleH;
            float h01 = baseH + (float)r1[0] * scaleH;
            float h11 = baseH + (float)r1[1] * scaleH;
            return HeightPatch::meshTri(h00, h10, h01, h11, clampf(gx - ix, 0.f, 1.f), clampf(gz - iz, 0.f, 1.f));
        }
        template <class Fn>
        void resample(float ox, float oz, float step, int W, int H, Fn&& fn) {
            x0 = ox; z0 = oz; res = step; invRes = 1.f / step; w = W; h = H;
            size_t n = (size_t)w * h;
            BigVec<float> tmp(n);
            float mn = 1e9f, mx = -1e9f;
            for (int j = 0; j < h; j++) {
                float z = z0 + j * res;
                float* row = &tmp[(size_t)j * w];
                for (int i = 0; i < w; i++) {
                    float v = fn(x0 + i * res, z);
                    row[i] = v;
                    if (v < mn) mn = v;
                    if (v > mx) mx = v;
                }
            }
            baseH = mn;
            scaleH = std::max(1e-4f, (mx - mn) / 65535.f);
            float invScale = 1.f / scaleH;
            data.resize(n);
            for (size_t k = 0; k < n; k++)
                data[k] = (uint16_t)std::clamp((long)lroundf((tmp[k] - baseH) * invScale), 0l, 65535l);
        }
    };
    HeightPatch hf;              // 4 m San Francisco heightfield (freed after compaction)
    HeightPatch hf2;             // 4 m Menlo Park patch
    HeightPatch hf3;             // 12 m Peninsula & Woodside gap cache
    CompactHeightPatch hf10;     // post-upload 10 m SF ground-mesh corner cache (u16 quantized, ~1.4 MiB)
    CompactHeightPatch hf2_10;   // post-upload 10 m Menlo ground-mesh corner cache (u16 quantized)
    CompactHeightPatch hfAz;     // post-upload 4 m Alcatraz ground-mesh corner cache (u16 quantized)
    bool hfCompacted = false;
    // trees counted per 25 m cell (for the rustle of leaves and the birdsong around you)
    std::unordered_map<int, int> treeCells;
    float treesNear(float x, float z) const;   // trees within about 35 m, weighted toward the closest
    // Caltrain: route polyline, stations (distance along the line), track geometry helpers
    struct Station { const char* name; float s; };
    std::vector<Station> stations;
    float railLen() const;
    float railGrade(float s) const;                                 // top of the ballast
    Vector3 trackPoint(float s, float lateral, Vector2* dir) const; // lateral > 0 = west side going south
    float railDistance(float x, float z, float* s) const;
    Vector3 caltrainDropoff(int station, float* yaw) const;        // a clear spot on the platform to step off the train
    BigVec<House> houses;
    int rowhouseCount = 0, houseTooSteep = 0, houseTooHigh = 0, bayBoxes = 0;   // generation stats: street fronts built, and why some stay closed
    int wStat[4]{};   // closed fronts that could hold a room: [0] no margin, [1] rise > 6.5m, [2] narrow high door, [3] steep stair
    std::vector<std::pair<int, Vector2>> bayPlats;   // bay-window collision boxes: index into plats, and the way the bay faces (sim checks)
    DoorMap doorWays; // coarse grid of door approach segments (ax, az, bx, bz), mmap-backed & freed after generate()
    static constexpr float STOOP_REACH = 3.f;   // how far round a stoop stoopDetour can move a walker (clearance + ease)
    struct Stoop { float x0, x1, z0, z1; Vector2 out; };   // a house's front-step collision box, and the way to the street
    // Compact CSR-backed stoop lookup by 16 m cell.
    struct StoopMap {
        BigVec<Stoop> list;
        BigVec<int> keys;
        BigVec<uint32_t> off;
        BigVec<uint32_t> idx;
        BigVec<std::pair<int, uint32_t>> buildPairs;
        bool frozen = false;

        bool empty() const { return frozen ? idx.empty() : buildPairs.empty(); }
        size_t size() const { return frozen ? idx.size() : buildPairs.size(); }
        void reserve(size_t n) { buildPairs.reserve(n); }
        void finalize();
        template <class F>
        void forEach(int cell, F&& fn) const {
            if (!frozen || keys.empty()) return;
            auto it = std::lower_bound(keys.begin(), keys.end(), cell);
            if (it == keys.end() || *it != cell) return;
            size_t k = (size_t)(it - keys.begin());
            for (uint32_t j = off[k], e = off[k + 1]; j < e; j++) fn(list[idx[j]]);
        }
    };
    StoopMap stoops;
    void addStoop(float sx0, float sx1, float sz0, float sz1, Vector2 out);
    BigVec<Platform> plats;
    PlatGrid pgrid; int pgW = 0, pgH = 0;
    // Flat CSR grid over World::houses (same 24 m cells as pgrid) for lazy house-interior collision
    CellCSR houseGrid;
    int addHouse(const House& h, InteriorSrc src);
    // Shader-decoded 5x7 facade signs (replaces ~4.49M pixel-quad vertices)
    std::vector<FacadeSign> signs;
    std::vector<uint8_t> signChars;
    std::vector<SignCell> signCells;
    void addSign(Vector3 origin, Vector3 uAxis, Vector3 vAxis, Color color, const char* str, uint16_t flags = 0);
    void finalizeSigns();
    // Static GPU-instanced props (populated by world_city / world_peninsula / models, uploaded & drawn by inst::)
    std::vector<StaticPropInst> staticProps;
    void addStaticProp(const StaticPropInst& p);
    int addPlat(const Platform& p);
    // Aerial obstacles: thin or open things only an aircraft can hit (bridge cables and suspenders, radio and lattice
    // towers, tall poles). Capsules, a segment a-b swollen by r. Not platforms, so a skater never meets them (a
    // suspender runs down to the deck, a pole's plat is a box).
    struct Aerial { Vector3 a, b; float r; };
    std::vector<Aerial> aerials;
    std::unordered_map<int, std::vector<int>> aerialGrid;   // 48 m cells (x, z) -> indices into aerials
    void addAerial(Vector3 a, Vector3 b, float r);
    // does a ball of radius pr swept from p0 to p1 touch any aerial obstacle?
    bool aerialHit(Vector3 p0, Vector3 p1, float pr) const;
    std::vector<Rail> rails;
    std::vector<VehicleTop> vehicleTops;   // the traffic near the skater, as of the last Traffic::update
    std::vector<Pond> ponds;
    Grid sf, oak, mp;
    std::vector<Path> carPaths;      // bridges, Market St
    std::vector<int> carPathLanes;   // lanes per direction for each car path
    std::vector<int> carPathKind;    // 0 = bridge deck, 1 = Market St, 2 = highway
    std::vector<Path> tramPaths;     // Muni Metro streetcar lines
    std::vector<const char*> tramNames;
    std::vector<Path> cablePaths;    // cable car lines
    std::vector<Path> pedPaths;      // bridge walkways, promenades
    std::vector<Token> tokens;
    std::vector<GondolaLine> gondolas;
    std::vector<Spot> spots;
    std::vector<MapLabel> labels;
    std::vector<Vector3> tourists;   // idle people at viewpoints
    std::vector<Seat> seats;         // benches and park lawns where people sit (often with a laptop)
    std::vector<uint8_t> signals;    // per SF grid node (j * ni + i): 1 where the intersection has traffic lights
    std::vector<SignalHead> signalHeads;
    std::vector<Vector3> steamVents; // manholes letting off steam
    std::vector<Vector3> lamps;      // street lamp heads (they light the street at night)
    Vector2 lombardCurve[LOMBARD_CURVE_N + 1]{};
    bool lombardReady = false;
    bool lombardClosest(float x, float z, float& outD, Vector2* outN = nullptr) const;
    float lombardGround(float x, float z, float baseH, float yRef, float stepUp, const Vector2* lipAt) const;
    bool lombardCollide(Vector3& p, float r, float feetY, float height, Vector2* nrm, float* size, float stepUp, const Vector2* lipAt) const;
    bool lombardSolidAt(Vector3 p) const;
    BigVec<Chunk> chunks;
    static constexpr int WATER_GRID = 4;
    static constexpr int WATER_PARTS = WATER_GRID * WATER_GRID + 4;
    std::vector<Chunk> waterChunks;
    float waterX0 = 0, waterZ0 = 0, waterBlk = 160.f;
    int waterBx = 0, waterBz = 0;
    std::vector<uint8_t> waterHas;   // 1 if the 160 m block contains bay/ocean water (for near-pass inland culling)
    BigVec<InteriorSrc> interiorSrc;
    // Index by centre in all regions, including houses outside the collision grid.
    std::unordered_map<uint64_t, std::vector<int>> roomCells;
    std::vector<std::pair<float, int>> roomQueue;
    void nearbyRooms(Vector3 cam, std::vector<std::pair<float, int>>& out) const;
    std::unordered_map<int, Chunk> interiorMesh;   // index into interiorSrc -> its room
    BigVec<LeafSrc> leafSrcs;      // every canopy's leaves, cell by cell
    BigVec<FoliageCell> folCells;
    BigVec<FoliagePiece> folPieces;

    // generation scratch
    std::unordered_map<int, MeshBuilder> builders;
    MeshBuilder waterB[WATER_PARTS];
    std::unordered_map<int, BigVec<LeafSrc>> leafScratch;   // per cell key, as generated
    bool keepFoliageMesh = false;    // also mesh the leaves into the detail layer while generating (headless checks)
    // bake finished regions on worker threads as soon as generation is done with them, and hand them to the GPU
    // between generation steps: needs a GL context on the thread that calls generate()
    bool earlyBake = false;
    bool freezeEarly = false;   // headless checks: mark those cells done at the same point, without baking them
    int layer = LAYER_MAIN;          // which layer mb() builds into
    MeshBuilder& mb(float x, float z);
    MeshBuilder& mbKey(int key) { return builders[key]; }
    // Build room mesh for an enterable house/shop (pure const, used by streaming and headless checks).
    void buildHouseInteriorMesh(const House& h, float base, float top, float doorU, RNG& hr, MeshBuilder& geo) const;

private:
    void buildHeightfield();
    void buildGrid(Grid& g);
    void buildTerrainMesh();
    void buildBackdrop();
    void buildRoads(const Grid& g, int style); // 0 = city, 1 = suburban (no lines)
    void buildMarket();
    void buildLombard();
    void buildBlocks(const Grid& g, bool oakland);
    void buildStreetFurniture(const Grid& g, bool oakland);
    void buildGoldenGate();
    void buildBayBridge();
    void buildLandmarks();
    void buildWaterfront();
    void buildPedPaths();
    void buildParks();
    void buildAlcatraz();
    void buildSkateSpots();
    void renderMapPixels(Color* px, int W, int H, float X0, float Z0, float RES);
    void layMenloGrid();   // the town's street grid, laid before Caltrain so its platforms can stop short of the streets
    void buildCaltrain();
    void buildMenlo();
    void addEstate(float x0, float z0, float x1, float z1, int facing, RNG& r);
    void buildTramLines();
    void buildAirport();
    void buildGondolas();
    void buildMeta();
    void planFoliage();   // leafScratch -> leafSrcs, folCells, folPieces

    void addBox(float x0, float z0, float x1, float z1, float base, float top, uint8_t kind,
                Color side, Color topC, float ao = 0.8f);
    void addBridgePier(MeshBuilder& m, float x0, float z0, float x1, float z1, float lo, float hi, Color c);
    void addBuilding(float x0, float z0, float x1, float z1, float height, Color side, Color roof, int style, int facing, RNG& r);
    void addTower(float x0, float z0, float x1, float z1, float H, RNG& r, uint8_t shopMask = 0);
    // Build collision platforms for an enterable house/shop (no mutable state or const_cast).
    void buildHouseInteriorCollision(const House& h, float base, float top, float doorU, RNG& hr,
                                     std::vector<Platform>& outPlats) const;
    // Materialize or fetch cached lazy interior platforms for houseIdx (into internal thread-local LRU)
    const std::vector<Platform>& getHouseInteriorPlats(int houseIdx) const;
    template <class F>
    bool forEachPlatformInCell(size_t cell, float x, float z, float pad, F&& fn) const;
    void addTree(float x, float z, int type, float scale, RNG& r, bool solid = true, bool streetOK = false);   // streetOK: may stand on a street (the Embarcadero median)
    void addShrub(float x, float z, float scale, RNG& r, bool flowering = false);
    void addFlowerBed(float x0, float z0, float x1, float z1, int count, RNG& r);
    void addLamp(float x, float z, float yaw);
    // curbside things: 0 hydrant, 1 trash can, 2 newspaper boxes, 3 bike rack with bikes, 4 parked scooters, 5 bus shelter.
    // p is on the sidewalk, f runs along the street, o points out toward the road.
    void addClutter(Vector2 p, Vector2 f, Vector2 o, int kind, uint32_t h);
    void buildIntersections(const Grid& g);
    void addRamp(float x0, float z0, float x1, float z1, float rise, int axis, bool up, bool coping = true);
    void addLedge(float x0, float z0, float x1, float z1, float h, Color c);
    void addRailObj(Vector3 a, Vector3 b, const char* name = nullptr);
    void addStairs(float x0, float z0, float x1, float z1, float drop, int steps, int dir, bool handrails);
    void deckSegments(int axis, float center, float halfW, const std::vector<Vector2>& prof,
                      Color sideCol, Color railCol, const char* railName, int mbKeyBase);
    float deckHeightAt(const std::vector<Vector2>& prof, float s) const;

    struct GenLocks;
    struct DrawScratch;
    struct BakeJobs;
    struct StaticArena;
    struct DynPool;
    struct FolWork;
    struct RegionSpill;
    struct DynPoolDeleter { void operator()(DynPool* p) const; };
    struct FolWorkDeleter { void operator()(FolWork* p) const; };
    void initGenLocks();
    void destroyGenLocks();
    void ensureSpatialGrid();
    void finishBakeAndCompact(const char* label);
    void startEarlyBake();              // Peninsula/Menlo Park (z >= 2900)
    void startEarlyBakeStage(int stage); // 0: backdrop+water+seabed, 1: bridges, 2: Peninsula/Menlo, 3: all remaining after parks
    void uploadReady();                 // hand what is baked so far to the GPU
    std::unique_ptr<GenLocks> genLocks;
    std::unique_ptr<DrawScratch> drawScratch;
    std::unique_ptr<BakeJobs> bake;     // declared after builders, so its threads are stopped before they go
    std::vector<std::unique_ptr<StaticArena>> arenas; // shared GPU megabuffers for static chunks
    std::unique_ptr<DynPool, DynPoolDeleter> folPool; // reusable GL buffer pool for dynamic foliage pieces
    std::unique_ptr<DynPool, DynPoolDeleter> intPool; // reusable GL buffer pool for dynamic house interiors
    std::unique_ptr<FolWork, FolWorkDeleter> folWork; // per-World foliage worker pool (stopped in ~World)
    std::unique_ptr<RegionSpill> regionSpill;         // unlinked temp-file spill for on-demand region streaming
    const std::vector<Chunk>* regionBandChunks(int band) const;
};

// Zone flags
enum : int { Z_NOBUILD = 1, Z_NOROAD = 2, Z_GRASS = 4, Z_PLAZA = 8, Z_TREES = 16, Z_SCRUB = 32 };

bool marketDist(float x, float z, float* d);
