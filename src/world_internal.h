// Helpers shared between the world_*.cpp files.
#pragma once
#include "world.h"
#include <mutex>

struct World::GenLocks {
    std::mutex signM, propM, hfM;
};

// Shared house/shop shell dimensions (used by world_city.cpp, world_shops.cpp, and world_interiors.cpp)
constexpr float WALL_T = 0.35f, CEIL_H = 3.6f, DOOR_HW = 0.6f, OPEN_H = 2.65f, CELL_W = 2.6f;
void beginCityBatch();
void endCityBatch(World& w);
void drapePoly(const World& w, MeshBuilder& m, const Vector2* q, int nq, float off, Color c);
bool cityBatchRoad(World& w, Vector2 mid, const Vector2 q[4], float off, Color c, bool noShadow = false);

// Boxes on the street-facing side of a lot. u = along the facade, o = outward distance.
inline void facadeBox(MeshBuilder& m, float x0, float z0, float x1, float z1, int facing, float u0, float u1,
                      float y0, float y1, float o0, float o1, Color c) {
    Vector3 mn, mx;
    switch (facing) {
    case 0: mn = {u0, y0, z0 - o1}; mx = {u1, y1, z0 - o0}; break;
    case 1: mn = {u0, y0, z1 + o0}; mx = {u1, y1, z1 + o1}; break;
    case 2: mn = {x0 - o1, y0, u0}; mx = {x0 - o0, y1, u1}; break;
    default: mn = {x1 + o0, y0, u0}; mx = {x1 + o1, y1, u1}; break;
    }
    m.box(mn, mx, c, c, 1.f);
}

// The street side of a lot as a coordinate frame: (u along the facade, y, o outward) -> world.
struct Facade {
    MeshBuilder& m;
    float x0, z0, x1, z1;
    int facing;
    Vector3 P(float u, float y, float o) const {
        switch (facing) {
        case 0: return {u, y, z0 - o};
        case 1: return {u, y, z1 + o};
        case 2: return {x0 - o, y, u};
        default: return {x1 + o, y, u};
        }
    }
    void box(float u0, float u1, float y0, float y1, float o0, float o1, Color c) const {
        facadeBox(m, x0, z0, x1, z1, facing, u0, u1, y0, y1, o0, o1, c);
    }
    void frontBox(float u0, float u1, float y0, float y1, float o0, float o1, Color c, bool topFace = true) const {
        signed char was = m.smooth;
        if (m.smooth == SMOOTH_CRISP) m.smooth = SMOOTH_FLAT;
        m.quad(P(u0, y0, o1), P(u1, y0, o1), P(u1, y1, o1), P(u0, y1, o1), c);
        m.quad(P(u0, y0, o0), P(u0, y0, o1), P(u0, y1, o1), P(u0, y1, o0), c);
        m.quad(P(u1, y0, o0), P(u1, y0, o1), P(u1, y1, o1), P(u1, y1, o0), c);
        if (topFace) m.quad(P(u0, y1, o0), P(u1, y1, o0), P(u1, y1, o1), P(u0, y1, o1), c);
        m.smooth = was;
    }
    void panel(float u0, float u1, float y0, float y1, float o, Color c) const {
        signed char was = m.smooth;
        if (m.smooth == SMOOTH_CRISP) m.smooth = SMOOTH_FLAT;
        m.quad(P(u0, y0, o), P(u1, y0, o), P(u1, y1, o), P(u0, y1, o), c);
        m.smooth = was;
    }
    void tri(float ua, float ya, float ub, float yb, float uc, float yc, float o, Color c) const {
        signed char was = m.smooth;
        if (m.smooth == SMOOTH_CRISP) m.smooth = SMOOTH_FLAT;
        m.tri(P(ua, ya, o), P(ub, yb, o), P(uc, yc, o), c);
        m.smooth = was;
    }
};

// Canonical 43-glyph sign alphabet shared by sign encoding (world_shops.cpp) and headless tests (sim.cpp).
inline constexpr const char SIGN_GLYPH_ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789&-'.!/:";
int decodeSignGlyphs(const char* str, uint8_t out[64]);
float emitHorizontalSign(World& w, Vector3 center, Vector3 uDir, float maxW, float height, Color c,
                         const char* str, uint16_t flags = SIGN_SANS);
float facadeText(World& w, const Facade& F, const char* str, float u, float y, float o, float height, float maxW,
                 Color c, uint16_t style = SIGN_SANS);

float analyticHeight(float x, float z);
void initGeography();

// Market Street runs diagonally from the Ferry Building toward Twin Peaks.
constexpr float MK_AX = 1265, MK_AZ = -200, MK_BX = -120, MK_BZ = 840, MK_HALF = 11;

enum BuildStyle { BS_TOWERS, BS_MIDRISE, BS_ROWHOUSE, BS_SUNSET, BS_MISSION, BS_WHARF, BS_OAK_DOWNTOWN, BS_OAK, BS_LADY = 50 };
int buildStyleAt(float x, float z);

// Commercial storefront district selector (shared across world_city, world_landmarks, world_peninsula)
enum ShopDistrict : uint8_t {
    SD_AUTO = 0,
    SD_DOWNTOWN,    // Union Square / FiDi / SoMa / Nob Hill / Oakland Downtown
    SD_CHINATOWN,   // Chinatown (Grant Ave / Stockton St)
    SD_NORTH_BEACH, // North Beach (Columbus Ave / Grant Ave north)
    SD_MISSION,     // The Mission (Mission St / Valencia St)
    SD_WHARF,       // Fisherman's Wharf / Pier 39
    SD_MENLO        // Downtown Menlo Park (Santa Cruz Ave / El Camino)
};
// Canonical neighborhood bounding boxes (single source of truth across world_shops.cpp and world_city.cpp).
inline bool inMenloDistrict(float /*x*/, float z) { return z > 3400.f; }
inline bool inWharfDistrict(float x, float z) { return x > 300.f && z < -985.f; }
inline bool inNorthBeachDistrict(float x, float z) { return x > 580.f && x <= 1160.f && z >= -985.f && z < -655.f; }
inline bool inChinatownDistrict(float x, float z) { return x > 580.f && x <= 835.f && z >= -655.f && z < -435.f; }
inline bool inMissionDistrict(float x, float z) { return x > -100.f && x <= 420.f && z > 640.f && z < 1200.f; }

ShopDistrict shopDistrictAt(float x, float z);
// Typed storefront specification (replaces positional NAN sentinels and untyped modes).
struct ShopfrontSpec {
    float x0 = 0, z0 = 0, x1 = 0, z1 = 0;
    int facing = 0;
    ShopDistrict dist = SD_AUTO;
    bool hasFixedFloorY = false;
    float fixedFloorY = 0.f;
    bool withOutdoorProps = true;
    float maxTopY = 1e9f;
    bool hasOpenDoor = false;
    float openDoorU = 0.f;
    float openDoorY = 0.f;
    ShopKind openShopKind = SHOP_NONE;
    std::vector<Platform>* deferPlats = nullptr;
    std::vector<Seat>* deferSeats = nullptr;
    MeshBuilder* detailM = nullptr;
    MeshBuilder* noShadowM = nullptr;
};
void addShopfront(World& w, MeshBuilder& m, const ShopfrontSpec& spec);
void emitCafeTable(World& w, Vector3 pos, float yaw, uint8_t var, Color umb, float halfBox, float boxH, float boxBot,
                   std::vector<Platform>* deferPlats = nullptr, std::vector<Seat>* deferSeats = nullptr);
void emitParklet(World& w, Vector3 pos, float yaw, uint8_t var, Color accent, float ex, float ez);

// Ground palette
extern const Color C_ASPHALT, C_SIDEWALK, C_PLAZA, C_GRASS, C_SAND, C_YARD, C_LOT;
constexpr float CHUNK = 400.f;

// Alcatraz: a flat-topped rock with the prison on top, and a road that winds up from the dock on the east end,
// west along the south shore, round the west tip and back east along the north side to the top. Points are
// (x, road height, z). The road sits on a level shelf cut into the slope (alcatrazRoad gives the distance to its
// centerline and the road height there).
constexpr float AZ_X = 300, AZ_Z = -1900, AZ_TOP = 33;
constexpr float AZB_X0 = 140, AZB_X1 = 460, AZB_Z0 = -2000, AZB_Z1 = -1800;
inline const Vector3 AZ_ROAD[] = {{418, 3.4f, -1884}, {392, 4.6f, -1860}, {300, 9.f, -1852},   {230, 12.f, -1864}, {205, 15.f, -1900},
                                  {235, 18.5f, -1930}, {280, 22.5f, -1940}, {330, 27.5f, -1936}, {362, AZ_TOP, -1914}};
constexpr int AZ_ROAD_N = sizeof(AZ_ROAD) / sizeof(AZ_ROAD[0]);
float alcatrazRoad(float x, float z, float* roadY);
inline float alcatrazD(float x, float z) { return sqrtf(sq((x - AZ_X) / 118.f) + sq((z - AZ_Z) / 60.f)); }   // 0 center, ~1 foot of the cliffs

// Canonical ground-mesh regions in lookup priority order (Alcatraz 4 m, SF 10 m, Menlo Park 10 m).
struct GroundMeshRegion {
    float x0, z0, x1, z1, step;
    bool contains(float x, float z) const { return x >= x0 && x < x1 && z >= z0 && z < z1; }
};
inline constexpr GroundMeshRegion GROUND_MESH_REGIONS[3] = {
    {AZB_X0, AZB_Z0, AZB_X1, AZB_Z1, 4.f},
    {WX0, WZ0, WX1 - 10.f, WZ1 - 10.f, 10.f},
    {MX0 - 390.f, MZ0 - 390.f, MX1 + 380.f, MZ1 + 380.f, 10.f},
};

// The ground mesh (and so terrain()) at (x, z): squares of size S from (ox, oz), each split along its (0,0)-(1,1)
// diagonal. False where terrain() reads the raw heightfield instead.
bool groundMeshGrid(float x, float z, float* ox, float* oz, float* S);
void groundPad(World& w, float x0, float z0, float x1, float z1, float off, Color c);
// A flat strip from a to b (halfL / halfR either side, ext past each end) laid `off` above the ground mesh, cut to its
// triangles. step is the longest piece the strip is split into for the mesh chunks (never under 30 m).
void roadStrip(World& w, Vector2 a, Vector2 b, float halfL, float halfR, float ext, float off, Color c, float step = 5.f, bool noShadow = false);
extern const Color PASTEL[12];
