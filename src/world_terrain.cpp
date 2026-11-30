// Terrain shape (coastlines + hills), zones, collision queries, ground mesh and minimap.
#include "world_internal.h"
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <deque>
#include <functional>
#include <climits>
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

const Color C_ASPHALT = col(58, 58, 63, M_GROUND);
const Color C_SIDEWALK = col(158, 156, 150, M_GROUND);
const Color C_PLAZA = col(172, 165, 154, M_GROUND);
const Color C_GRASS = col(92, 138, 68, M_GROUND);
const Color C_SAND = col(206, 190, 150, M_GROUND);
const Color C_YARD = col(104, 136, 80, M_GROUND);
const Color C_LOT = col(150, 147, 140, M_GROUND);

// ---------------------------------------------------------------- coastlines
struct PolyEdge { float ax, az, bx, bz, ex, ez, invLen2, invDy; };
struct Poly { int id; float shoreW; std::vector<Vector2> p; std::vector<PolyEdge> edges; float minx, maxx, minz, maxz; };
static std::vector<Poly> gPolys;
enum { P_SF, P_MARIN, P_OAK, P_YBI, P_TI, P_ALCATRAZ, P_ANGEL, P_SFO, P_PEN };

static void addPoly(int id, float shore, std::vector<Vector2> pts) {
    Poly P{id, shore, std::move(pts), {}, 1e9f, -1e9f, 1e9f, -1e9f};
    for (auto& v : P.p) {
        P.minx = std::min(P.minx, v.x); P.maxx = std::max(P.maxx, v.x);
        P.minz = std::min(P.minz, v.y); P.maxz = std::max(P.maxz, v.y);
    }
    size_t n = P.p.size();
    P.edges.reserve(n);
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        Vector2 a = P.p[j], b = P.p[i];
        float ex = b.x - a.x, ez = b.y - a.y;
        float len2 = ex * ex + ez * ez;
        float invLen2 = len2 > 0.f ? 1.f / len2 : 0.f;
        float invDy = (b.y != a.y) ? 1.f / (b.y - a.y) : 0.f;
        P.edges.push_back({a.x, a.y, b.x, b.y, ex, ez, invLen2, invDy});
    }
    gPolys.push_back(std::move(P));
}
static void addEllipse(int id, float shore, float cx, float cz, float rx, float rz, int n, float wob) {
    std::vector<Vector2> pts;
    for (int i = 0; i < n; i++) {
        float a = TAU_F * i / n;
        float w = 1.0f + wob * sinf(a * 3 + cx * 0.01f) + wob * 0.5f * cosf(a * 5 + cz * 0.01f);
        pts.push_back({cx + cosf(a) * rx * w, cz + sinf(a) * rz * w});
    }
    addPoly(id, shore, pts);
}

static float polySD(const Poly& P, float x, float z) {
    float d2 = 1e18f;
    bool inside = false;
    for (const PolyEdge& e : P.edges) {
        if (((e.az > z) != (e.bz > z)) && (x < e.ex * (z - e.az) * e.invDy + e.ax)) inside = !inside;
        float t = clampf(((x - e.ax) * e.ex + (z - e.az) * e.ez) * e.invLen2, 0.f, 1.f);
        float dx = x - (e.ax + e.ex * t), dz = z - (e.az + e.ez * t);
        float ed2 = dx * dx + dz * dz;
        if (ed2 < d2) d2 = ed2;
    }
    float d = sqrtf(d2);
    return inside ? d : -d;
}

struct Hill { float x, z, h, r; };
static const Hill SF_H[] = {
    {-300, 880, 55, 420},  {-340, 850, 62, 150}, {-250, 945, 58, 150},   // Twin Peaks
    {-520, 690, 45, 170},                                               // Mt Sutro
    {580, -400, 55, 190},                                               // Nob Hill
    {330, -760, 62, 170},                                               // Russian Hill
    {880, -880, 50, 110},                                               // Telegraph Hill
    {-150, -520, 45, 260},                                              // Pacific Heights
    {-1150, -880, 35, 230},                                             // Presidio
    {-560, -80, 30, 140},                                               // Lone Mountain
    {-430, 520, 40, 130},                                               // Buena Vista
    {-330, 170, 16, 90},                                                // Alamo Square
    {900, 1250, 35, 220},                                               // Potrero Hill
    {350, 1550, 55, 180},                                               // Bernal Heights
    {-500, 1300, 70, 220},                                              // Mt Davidson
    {-150, 1250, 45, 200},                                              // Diamond Heights
    {200, 2350, 230, 380},                                              // San Bruno Mtn (south backdrop)
    {-900, 2200, 120, 400},
};
static const Hill MARIN_H[] = {
    {-1500, -2850, 230, 420}, {-800, -2900, 150, 300}, {-1250, -2520, 70, 140},
    {-450, -2750, 90, 200},   {-2300, -2700, 180, 400}, {-1100, -3400, 260, 500},
    {-2600, -5300, 780, 1400},                                                    // Mount Tamalpais
    {-5200, -7200, 420, 1600}, {-800, -6500, 300, 1100},
};
// The Peninsula south of the city: the mountain spine you see from SFO
static const Hill PEN_H[] = {
    {200, 2350, 230, 380},   {980, 2440, 110, 260},                                // San Bruno Mtn, Sign Hill
    {-450, 3000, 300, 450},  {-200, 3650, 330, 520},                               // Sweeney Ridge
    {-900, 4300, 520, 700},  {-300, 5200, 420, 700},                               // Montara Mountain
    {600, 4200, 120, 500},   {900, 6100, 160, 650},                                // foothills
    {-300, 6800, 520, 950},  {-2600, 9200, 620, 1500}, {-2800, 11200, 680, 1700},  // Santa Cruz Mountains, far to the west
    {200, 9700, 110, 700},   {500, 11300, 120, 700},                               // Woodside / Portola Valley foothills
};
struct Flat { float x, z, r0, r1, h; };
static const Flat FLATS[] = {
    {-1100, -2410, 55, 125, 30.0f}, // Vista Point at the north end of the Golden Gate
    {1225, 775, 80, 130, 3.0f},     // ballpark
};

static float hillSum(const Hill* H, int n, float x, float z) {
    float s = 0;
    for (int i = 0; i < n; i++) {
        float d2 = sq(x - H[i].x) + sq(z - H[i].z);
        float r2 = H[i].r * H[i].r;
        if (d2 < 9 * r2) s += H[i].h * expf(-d2 / r2);
    }
    return s;
}
static float rolling(float x, float z) {
    return 2.0f * sinf(x * 0.0061f + 1.3f) * cosf(z * 0.0047f + 0.4f) + 1.2f * sinf(x * 0.013f + z * 0.009f);
}

static inline float fastHash01(int x, int z, int s) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)z * 668265263u + (uint32_t)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFFFFu) * (1.0f / 16777216.0f);
}
static inline float vn(float x, float z, float invCell, int seed) {
    float fx = x * invCell, fz = z * invCell;
    int i = (int)fx - (fx < (int)fx);
    int j = (int)fz - (fz < (int)fz);
    float tx = fx - i, tz = fz - j;
    tx = tx * tx * (3.f - 2.f * tx); tz = tz * tz * (3.f - 2.f * tz);
    return lerpf(lerpf(fastHash01(i, j, seed), fastHash01(i + 1, j, seed), tx),
                 lerpf(fastHash01(i, j + 1, seed), fastHash01(i + 1, j + 1, seed), tx), tz);
}
// Ridged noise: turns smooth domes into hills with ridges and gullies.
static inline float ridges(float x, float z) {
    float s = 0.f, amp = 0.5f, invCell = 1.f / 900.f;
    for (int o = 0; o < 4; o++) {
        float n = vn(x, z, invCell, 11 + o);
        s += amp * (1.f - fabsf(2.f * n - 1.f));
        amp *= 0.5f; invCell *= 2.f;
    }
    return s * (1.f / 0.9375f); // 0..1
}
static inline float roughen(float h, float x, float z) { return 3.f + (h - 3.f) * (0.55f + 0.7f * ridges(x, z)); }

static float landHeight(int id, float x, float z) {
    switch (id) {
    case P_SF: {
        float hs = hillSum(SF_H, sizeof(SF_H) / sizeof(Hill), x, z);
        float flat = 1 - 0.92f * smooth01(780, 1000, x) * smooth01(-780, -640, z);
        flat *= 1 - 0.85f * smooth01(380, 560, x) * smooth01(-40, 120, z) * (1 - smooth01(1050, 1200, z));
        float roll = rolling(x, z) * (x < 650 ? 0.6f : 0.2f);
        return 3.0f + (hs + roll) * flat;
    }
    case P_MARIN: return roughen(4.0f + hillSum(MARIN_H, sizeof(MARIN_H) / sizeof(Hill), x, z) + std::max(rolling(x, z) * 1.5f, -1.5f), x, z);
    case P_OAK: {
        // the East Bay shore bends away east south of Oakland, so the hills sit far across the water from SFO
        float shore = z < 1300 ? 4750.f : z < 2300 ? lerpf(4750, 5200, (z - 1300) / 1000) : z < 3800 ? lerpf(5200, 6300, (z - 2300) / 1500)
                    : z < 6000 ? lerpf(6300, 7000, (z - 3800) / 2200) : 7000 + (z - 6000) * 0.2f;
        float h = 3.0f + 330 * smooth01(shore, shore + 1500, x);
        if (x > 4500.f) h += rolling(x, z) * smooth01(4500, 5200, x) * 4;
        if (x > 6200.f) h += 140 * sinf(x * 0.0011f) * cosf(z * 0.0009f + 1.0f) * smooth01(6200, 8200, x);
        float dd = sq(x - 17000) + sq(z + 1500);
        if (dd < 20.f * sq(2200.f)) h += 900 * expf(-dd / sq(2200.f));                   // Mount Diablo, far on the horizon
        float ds = sq(x - 9500) + sq(z - 8000);
        if (ds < 20.f * sq(2200.f)) h += 250 * expf(-ds / sq(2200.f));
        if (z > 1300) return roughen(h, x, z);
        float rt = smooth01(5000, 6000, x);
        return rt > 0.f ? lerpf(h, roughen(h, x, z), rt) : h;
    }
    case P_YBI: return 3.0f + 48 * expf(-(sq(x - 2620) + sq(z - 170)) / sq(110));
    case P_TI: return 2.8f;
    case P_ALCATRAZ: {   // a level top for the prison, steep rocky sides, a low rim at the water, and the road's shelf
        float d = alcatrazD(x, z);
        float h = 3.f + (AZ_TOP - 3.f) * (1.f - smooth01(0.5f, 0.98f, d));
        float cliff = smooth01(0.5f, 0.65f, d) * (1.f - smooth01(0.85f, 1.f, d));
        h += cliff * 1.8f * sinf(x * 0.21f + z * 0.13f) * cosf(z * 0.19f - x * 0.07f);   // rock ribs
        return h;   // (the road's shelf is cut in baseHeight, after the beach, so by the dock it runs out along a seawall)
    }
    case P_SFO: return AIRPORT_Y;
    case P_PEN: {
        float h = 3.0f + hillSum(PEN_H, sizeof(PEN_H) / sizeof(Hill), x, z) + std::max(rolling(x, z) * 3.0f, -1.5f);
        if (z > 2600.f) h += std::max(0.f, 40 * sinf(x * 0.0021f + 0.7f) * cosf(z * 0.0017f)) * smooth01(2600, 3600, z);
        h = std::max(h, 2.5f);
        if (sq(x - 980) + sq(z - 2440) < sq(330)) return h; // keep Sign Hill smooth for its letters
        float rt = smooth01(2100, 2600, z);
        return rt > 0.f ? lerpf(h, roughen(h, x, z), rt) : h;
    }
    case P_ANGEL: return 3.0f + 240 * expf(-(sq(x - 330) + sq(z + 3050)) / sq(330));
    }
    return 0;
}

static void initRail();

void initGeography() {
    if (!gPolys.empty()) return;
    addPoly(P_SF, 25, {{-1480, 2600}, {-1480, -480}, {-1445, -640}, {-1370, -790}, {-1260, -910},
                       {-1160, -1015}, {-1085, -1078}, {-950, -1092}, {-700, -1098}, {-450, -1106},
                       {-150, -1110}, {100, -1116}, {250, -1136}, {450, -1150}, {650, -1152},
                       {850, -1142}, {1000, -1112}, {1120, -1042}, {1230, -922}, {1300, -762},
                       {1325, -500}, {1330, -200}, {1340, 100}, {1345, 400}, {1338, 700},
                       {1322, 1000}, {1352, 1300}, {1380, 1700}, {1400, 2000}, {1360, 2600}});
    addPoly(P_MARIN, 70, {{-2900, -2330}, {-2000, -2310}, {-1500, -2300}, {-1250, -2292}, {-1000, -2300},
                          {-800, -2335}, {-560, -2420}, {-330, -2560}, {-200, -2760}, {-160, -3000},
                          {-260, -3900}, {500, -5200}, {900, -8000}, {700, -14500}, {-12000, -14500},
                          {-12000, -7000}, {-5000, -3300}});
    addPoly(P_OAK, 30, {{3985, -2600}, {3965, -1500}, {3992, -800}, {4010, 0}, {4002, 600},
                        {3990, 1300}, {4500, 2300}, {5600, 3800}, {6300, 6000}, {6900, 9000}, {7400, 14500},
                        {18000, 14500}, {18000, -14500}, {2600, -14500}, {2900, -8000}, {3700, -5000}});
    addPoly(P_PEN, 40, {{-1700, 1900}, {1340, 1900}, {1360, 2620}, {1700, 2700}, {2150, 3300}, {2600, 5000},
                        {3400, 8000}, {4200, 11000}, {4800, 14500}, {-3000, 14500}, {-2200, 8000},
                        {-1900, 5000}, {-1600, 3200}});
    addEllipse(P_YBI, 30, 2620, 190, 180, 150, 24, 0.06f);
    addPoly(P_TI, 10, {{2430, -720}, {2860, -720}, {2880, -80}, {2700, 30}, {2560, 30}, {2430, -80}});
    addEllipse(P_ALCATRAZ, 12, 300, -1900, 130, 70, 16, 0.08f);
    addEllipse(P_ANGEL, 80, 330, -3050, 520, 420, 24, 0.1f);
    // SFO: flat reclaimed land on the bay shore south of the city
    // (rail profile is computed at the end of this function)
    addPoly(P_SFO, 12, {{1340, 1580}, {2660, 1580}, {2740, 1680}, {2740, 2530}, {2620, 2580}, {1340, 2600}});
    initRail();
}

float alcatrazRoad(float x, float z, float* roadY) {
    float best2 = 1e18f;
    *roadY = AZ_TOP;
    for (int k = 0; k + 1 < AZ_ROAD_N; k++) {
        Vector3 a = AZ_ROAD[k], b = AZ_ROAD[k + 1];
        float t;
        float d2 = distToSeg2DSq(x, z, a.x, a.z, b.x, b.z, &t);
        if (d2 < best2) { best2 = d2; *roadY = lerpf(a.y, b.y, t); }
    }
    return sqrtf(best2);
}

// Dig a basin under a pond: a short shelf just under the water surface y, then the bed, banked up just outside.
// pad widens the dug rectangle past the pond's edges.
static void digBasin(float& best, float x, float z, float x0, float z0, float x1, float z1, float y, float pad) {
    float ex = std::max(x0 - pad - x, x - x1 - pad), ez = std::max(z0 - pad - z, z - z1 - pad);
    if (ex > 40 || ez > 40) return;
    float d = (ex > 0 || ez > 0) ? sqrtf(sq(std::max(ex, 0.f)) + sq(std::max(ez, 0.f))) : std::max(ex, ez);
    if (d <= 0) {
        best = lerpf(y - 0.2f, y - 1.5f, smooth01(0, 8, -d - pad));   // a flat shelf, then the bed from the pond's edge in
    } else if (d < 40) {
        float rim = lerpf(y - 0.2f, y + 0.6f, smooth01(0, 4, d));
        best += std::max(rim - best, 0.f) * (1 - smooth01(4, 24, d));        // raise a low shore above the water
        best = std::min(best, rim + 0.15f * d);                                // and ease a high one down to it
    }
}

static float applyHeightMods(float best, float x, float z) {
    // SFO: a raised plateau that blends into the land around it, with a bank down to the bay
    if (x > 1220.f && x < 2860.f && z > 1450.f && z < 2700.f) {
        float dx = std::max(std::max(1360.f - x, 0.f), x - 2720.f), dz = std::max(std::max(1590.f - z, 0.f), z - 2560.f);
        float d2 = dx * dx + dz * dz;
        if (d2 == 0.f && best > -2) best = AIRPORT_Y;
        else if (d2 < 140.f * 140.f && best > 0.6f) best = lerpf(best, AIRPORT_Y, 1 - smooth01(0, 140, sqrtf(d2)));
    }
    // Alcatraz: the road's level shelf, wide enough that the 4 m ground mesh stays under the asphalt
    if (x > 140 && x < 460 && z > -2000 && z < -1800) {
        float ry, rd = alcatrazRoad(x, z, &ry);
        if (rd < 16.f) best = lerpf(ry, best, smooth01(9.5f, 16.f, rd));
    }
    if (best > 0) {
        if ((x > -1225.f && x < -975.f && z > -2535.f && z < -2285.f) ||
            (x > 1095.f && x < 1355.f && z > 645.f && z < 905.f)) {
            for (auto& F : FLATS) {
                float d2 = sq(x - F.x) + sq(z - F.z);
                if (d2 < F.r1 * F.r1) best = lerpf(best, F.h, 1 - smooth01(F.r0, F.r1, sqrtf(d2)));
            }
        }
        // ponds: dig a basin under the water and bank it up just outside, so the whole pond rectangle (where you
        // splash) is drawn as water and the ground around it stays above the surface
        if (x > -840.f && x < -700.f && z > -1080.f && z < -940.f)
            digBasin(best, x, z, LAGOON_X0, LAGOON_Z0, LAGOON_X1, LAGOON_Z1, LAGOON_Y, 0);   // (edges on both ground grids)
        if (x > -884.f && x < -716.f && z > 326.f && z < 454.f)
            digBasin(best, x, z, STOW_LAKE.x0, STOW_LAKE.z0, STOW_LAKE.x1, STOW_LAKE.z1, STOW_LAKE.y, POND_PAD);
    }
    // Menlo Park: gentle bayside flats rising slowly toward the wooded hills in the west
    if (best > 0.6f && x > 700.f && x < 4300.f && z > 8000.f && z < 11200.f) {
        float dx = std::max(std::max(1100.f - x, 0.f), x - 3900.f), dz = std::max(std::max(8400.f - z, 0.f), z - 10800.f);
        float d2 = dx * dx + dz * dz;
        if (d2 < 400.f * 400.f) {
            float target = 9 + clampf((2300 - x) * 0.012f, 0, 12) + 1.2f * sinf(x * 0.004f) * cosf(z * 0.005f);
            target = lerpf(target, 2.2f, smooth01(3300, 3780, x)); // low marshland at the bay
            best = lerpf(best, target, 1 - smooth01(0, 400, sqrtf(d2)));
        }
    }
    // Menlo Park salt ponds (after the marsh above, which would level the basins again)
    if (best > 0 && x > 3580 && x < 3930 && z > 8990 && z < 10620)
        for (const Basin& B : SALT_PONDS) digBasin(best, x, z, B.x0, B.z0, B.x1, B.z1, B.y, POND_PAD);
    return best;
}

static inline bool tileNeedsMods(float tx0, float tx1, float tz0, float tz1) {
    if (tx1 > 1220.f && tx0 < 2860.f && tz1 > 1450.f && tz0 < 2700.f) return true;   // SFO
    if (tx1 > 140.f && tx0 < 460.f && tz1 > -2000.f && tz0 < -1800.f) return true;   // Alcatraz road
    if (tx1 > -1225.f && tx0 < -975.f && tz1 > -2535.f && tz0 < -2285.f) return true; // FLATS[0]
    if (tx1 > 1095.f && tx0 < 1355.f && tz1 > 645.f && tz0 < 905.f) return true;     // FLATS[1]
    if (tx1 > -840.f && tx0 < -700.f && tz1 > -1080.f && tz0 < -940.f) return true;  // Lagoon
    if (tx1 > -884.f && tx0 < -716.f && tz1 > 326.f && tz0 < 454.f) return true;     // Stow Lake
    if (tx1 > 700.f && tx0 < 4300.f && tz1 > 8000.f && tz0 < 11200.f) return true;   // Menlo + salt ponds
    return false;
}

static float polyHeight(const Poly& P, float x, float z, float sd) {
    if (sd >= 0) {
        float shoreW = P.shoreW;
        if (P.id == P_SF) shoreW = lerpf(25, 140, smooth01(-1300, -1420, x)); // Ocean Beach is wide and flat
        float land = landHeight(P.id, x, z);
        return 0.6f + (land - 0.6f) * smooth01(0, shoreW, sd);
    }
    // off the shore: drop a metre or so right away, so the bed never lies just under the water surface
    // (the two would z-fight and flicker from a distance), then shelve on down to the bay floor
    float s = smooth01(0, 60, -sd);
    return 0.6f - 14.6f * s - 1.2f * clampf(-sd / 4.f, 0, 1) * (1.f - s);
}

static float baseHeight(float x, float z) {
    float best = -14.f;
    for (auto& P : gPolys) {
        if (x < P.minx - 150 || x > P.maxx + 150 || z < P.minz - 150 || z > P.maxz + 150) continue;
        float sd = polySD(P, x, z);
        if (sd <= -60.f) continue;
        best = std::max(best, polyHeight(P, x, z, sd));
    }
    return applyHeightMods(best, x, z);
}

// Per-tile exact polygon evaluation: active[0..nActive-1] are the polygons touching this tile,
// with astate[k] = 1 (strictly inside > maxShoreW) or 2 (near shore).
static inline float baseHeightTile(float x, float z, const int* active, const uint8_t* astate, int nActive, bool hasMod) {
    float best = -14.f;
    for (int k = 0; k < nActive; k++) {
        const Poly& P = gPolys[active[k]];
        if (astate[k] == 1) {
            best = std::max(best, landHeight(P.id, x, z));
        } else {
            float sd = polySD(P, x, z);
            if (sd <= -60.f) continue;
            best = std::max(best, polyHeight(P, x, z, sd));
        }
    }
    return hasMod ? applyHeightMods(best, x, z) : best;
}

// The Golden Gate's ends. The Presidio hillside falls about 1.2 m from west to east across the approach road, but the
// deck is flat side to side: its east lanes started a wall-high step above the road and the ground came up through
// its west side. So the last stretch of the approach, and the ground under the deck's first metres, is graded level
// across at the centre line's own height (the deck starts 0.05 m over it), easing back into the hillside to the sides
// and at both ends. The 40 m flat band covers the 10 m ground-mesh lines either side of the 28 m deck (x -1120..-1080),
// so the drawn triangles (and the ground the skater rides) are level across it too.
// At the Marin end the hillside, before the Vista Point flat takes over, reached a little above the deck's west edge:
// there the ground under the bridge is held just under the deck.
constexpr float GG_X = -1100, GG_FLAT = 20, GG_EASE = 60;
static float applyGoldenGateEase(float h, float x, float z) {
    float dx = fabsf(x - GG_X);
    if (dx >= GG_EASE || h <= 0) return h;
    float across = 1 - smooth01(GG_FLAT, GG_EASE, dx);
    if (z < -870 && z > -1015) {
        float w = across * smooth01(-870, -910, z) * (1 - smooth01(-990, -1015, z));
        if (w > 0) h = lerpf(h, baseHeight(GG_X, z), w);
    } else if (z < -2280 && z > -2375) {
        float w = across * (1 - smooth01(-2350, -2375, z));
        if (w > 0) h = lerpf(h, std::min(h, 29.9f), w);
    }
    return h;
}
static float rawHeight(float x, float z) {
    return applyGoldenGateEase(baseHeight(x, z), x, z);
}

// ---------------------------------------------------------------- Caltrain corridor
// 4th & King -> along the bayside of the Peninsula -> Menlo Park -> Palo Alto
static std::vector<Vector2> gRoute = {{1210, 880},  {1210, 1760}, {1300, 1900}, {1300, 2700}, {1500, 3600},
                                      {1900, 5000}, {2200, 6500}, {2400, 8000}, {2450, 10650}};
static std::vector<float> gCum, gGrade; // grade sampled every 10 m
constexpr float GRADE_STEP = 10.f;

static Vector2 routeAt(float s, Vector2* dir) {
    s = clampf(s, 0, gCum.back());
    size_t k = 1;
    while (k + 1 < gRoute.size() && gCum[k] < s) k++;
    float t = (s - gCum[k - 1]) / (gCum[k] - gCum[k - 1]);
    if (dir) *dir = Vector2Normalize(Vector2Subtract(gRoute[k], gRoute[k - 1]));
    return Vector2Lerp(gRoute[k - 1], gRoute[k], t);
}
static float routeDist(float x, float z, float* sOut) {
    float best2 = 1e18f, bs = 0;
    for (size_t k = 1; k < gRoute.size(); k++) {
        float t;
        float d2 = distToSeg2DSq(x, z, gRoute[k - 1].x, gRoute[k - 1].y, gRoute[k].x, gRoute[k].y, &t);
        if (d2 < best2) { best2 = d2; bs = gCum[k - 1] + t * (gCum[k] - gCum[k - 1]); }
    }
    if (sOut) *sOut = bs;
    return sqrtf(best2);
}
static float gradeAt(float s) {
    float f = clampf(s / GRADE_STEP, 0, (float)gGrade.size() - 1.001f);
    int i = (int)f;
    return lerpf(gGrade[i], gGrade[i + 1], f - i);
}
static void initRail() {
    gCum.assign(gRoute.size(), 0);
    for (size_t k = 1; k < gRoute.size(); k++) gCum[k] = gCum[k - 1] + Vector2Distance(gRoute[k - 1], gRoute[k]);
    int n = (int)(gCum.back() / GRADE_STEP) + 2;
    std::vector<float> raw(n), zs(n);
    for (int i = 0; i < n; i++) {
        Vector2 p = routeAt(i * GRADE_STEP, nullptr);
        raw[i] = std::max(rawHeight(p.x, p.y), 3.0f);
        zs[i] = p.y;
    }
    // smooth the grade on the Peninsula (trains don't like hills); follow the streets in the city
    gGrade.assign(n, 0);
    const int W = 30;
    for (int i = 0; i < n; i++) {
        float sum = 0;
        int c = 0;
        for (int k = std::max(0, i - W); k <= std::min(n - 1, i + W); k++) { sum += raw[k]; c++; }
        gGrade[i] = lerpf(raw[i] + 0.15f, sum / c, smooth01(1700, 1900, zs[i]));
    }
    // limit the Peninsula grade to 2.5%: the line cuts through hills instead of climbing them
    const float maxStep = 0.025f * GRADE_STEP;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 1; i < n; i++)
            if (zs[i] > 1850) gGrade[i] = clampf(gGrade[i], gGrade[i - 1] - maxStep, gGrade[i - 1] + maxStep);
        for (int i = n - 2; i >= 0; i--)
            if (zs[i] > 1850) gGrade[i] = clampf(gGrade[i], gGrade[i + 1] - maxStep, gGrade[i + 1] + maxStep);
    }
}

float analyticHeight(float x, float z) {
    float h = rawHeight(x, z);
    if (z > 1650 && x > 900 && x < 2900 && !gGrade.empty()) {
        float s;
        float d = routeDist(x, z, &s);
        if (d < 60) h = lerpf(h, gradeAt(s) - 0.4f, (1 - smooth01(12, 60, d)) * smooth01(1700, 1900, z));
    }
    return h;
}
static inline float analyticHeightTile(float x, float z, const int* active, const uint8_t* astate, int nActive,
                                       bool hasMod, bool hasGG, bool checkRail) {
    float h = baseHeightTile(x, z, active, astate, nActive, hasMod);
    if (hasGG) h = applyGoldenGateEase(h, x, z);
    if (checkRail && z > 1650 && x > 900 && x < 2900) {
        float s;
        float d = routeDist(x, z, &s);
        if (d < 60) h = lerpf(h, gradeAt(s) - 0.4f, (1 - smooth01(12, 60, d)) * smooth01(1700, 1900, z));
    }
    return h;
}

float World::railLen() const { return gCum.back(); }
float World::railGrade(float s) const { return gradeAt(s); }
float World::railDistance(float x, float z, float* s) const { return routeDist(x, z, s); }
Vector3 World::trackPoint(float s, float lateral, Vector2* dir) const {
    Vector2 d;
    Vector2 p = routeAt(s, &d);
    if (dir) *dir = d;
    Vector2 r = {-d.y, d.x};
    return {p.x + r.x * lateral, gradeAt(s), p.y + r.y * lateral};
}

// ---------------------------------------------------------------- zones
struct Zone { float x0, z0, x1, z1, cx, cz, r; bool circle; int flags; };
static std::vector<Zone> gZones;
static void zRect(float x0, float z0, float x1, float z1, int f) { gZones.push_back({x0, z0, x1, z1, 0, 0, 0, false, f}); }
static void zCirc(float cx, float cz, float r, int f) { gZones.push_back({cx - r, cz - r, cx + r, cz + r, cx, cz, r, true, f}); }

static void initZones() {
    if (!gZones.empty()) return;
    zRect(-1600, -1300, gx(4), gz(4), Z_NOBUILD | Z_NOROAD | Z_GRASS | Z_TREES);          // Presidio
    zRect(-1600, gz(12), gx(8), gz(14), Z_NOBUILD | Z_NOROAD | Z_GRASS | Z_TREES);        // Golden Gate Park
    zRect(gx(9), gz(11), gx(10), gz(12), Z_NOBUILD | Z_GRASS);                            // Alamo Square
    zRect(gx(10), gz(11), gx(11), gz(12), Z_NOBUILD);                                     // Painted Ladies block
    zRect(gx(12), gz(17), gx(13), gz(18), Z_NOBUILD | Z_GRASS | Z_TREES);                 // Dolores Park
    zCirc(-295, 895, 175, Z_NOBUILD | Z_NOROAD | Z_SCRUB);                                // Twin Peaks
    zCirc(-520, 690, 120, Z_NOBUILD | Z_NOROAD | Z_GRASS | Z_TREES);                      // Mt Sutro
    zCirc(880, -880, 80, Z_NOBUILD | Z_GRASS | Z_TREES);                                  // Pioneer Park / Coit
    zRect(gx(19), gz(6), gx(20), gz(7), Z_NOBUILD | Z_PLAZA);                             // Union Square
    zRect(gx(23), gz(7), gx(24), gz(8), Z_NOBUILD | Z_PLAZA);                             // Embarcadero Plaza
    zRect(gx(14), gz(12), gx(15), gz(13), Z_NOBUILD | Z_PLAZA);                           // Civic Center Plaza
    zRect(gx(14), gz(13), gx(15), gz(14), Z_NOBUILD | Z_PLAZA);                           // City Hall
    zRect(gx(6), -1300, gx(11), gz(1), Z_NOBUILD | Z_NOROAD | Z_GRASS);                   // Marina Green
    zRect(gx(4), -1300, gx(6), -880, Z_NOBUILD | Z_NOROAD | Z_GRASS | Z_TREES);           // Palace of Fine Arts
    zRect(gx(23), gz(16), 1400, gz(18), Z_NOBUILD | Z_NOROAD | Z_PLAZA);                  // ballpark
    zRect(gx(11), gz(5), gx(12), gz(6), Z_NOBUILD | Z_GRASS | Z_TREES);                   // Lafayette Park
    zCirc(-430, 520, 85, Z_NOBUILD | Z_GRASS | Z_TREES);                                  // Buena Vista
    zCirc(350, 1550, 95, Z_NOBUILD | Z_NOROAD | Z_SCRUB);                                 // Bernal Heights
    zRect(gx(21), gz(5), gx(22), gz(6), Z_NOBUILD | Z_PLAZA);                             // Transamerica
    zRect(gx(22), gz(11), gx(23), gz(12), Z_NOBUILD | Z_PLAZA);                           // Salesforce
    zRect(1180, gz(18), gx(24), gz(19), Z_NOBUILD | Z_PLAZA);                             // Caltrain 4th & King
    zCirc(-500, 1300, 110, Z_NOBUILD | Z_NOROAD | Z_GRASS | Z_TREES);                     // Mt Davidson
    zRect(gx(20), gz(2), gx(21), gz(3), Z_NOBUILD | Z_GRASS | Z_TREES);                   // Washington Square
}

int World::zoneFlags(float x, float z, bool strict) const {
    float s = strict ? 1.5f : 0.f;
    int f = 0;
    for (auto& Z : gZones) {
        if (x < Z.x0 + s || x > Z.x1 - s || z < Z.z0 + s || z > Z.z1 - s) continue;
        if (Z.circle && sq(x - Z.cx) + sq(z - Z.cz) > sq(Z.r - s)) continue;
        f |= Z.flags;
    }
    return f;
}

bool marketDist(float x, float z, float* d) {
    float t;
    *d = distToSeg2D(x, z, MK_AX, MK_AZ, MK_BX, MK_BZ, &t);
    return t > 0 && t < 1;
}

int buildStyleAt(float x, float z) {
    if (x > 3900) {
        if (sq(x - 4380) + sq(z + 60) < sq(260)) return BS_OAK_DOWNTOWN;
        return BS_OAK;
    }
    if (x > 825 && z > -660 && z < 120) return BS_TOWERS;
    if (x > 1000 && z >= 120 && z < 700) return BS_TOWERS; // Rincon Hill / Transbay
    if (z < -985 && x > 300) return BS_WHARF;
    if (x > 385 && z >= 120 && z < 1150) return BS_MIDRISE;   // SoMa
    if (x > 600 && z > -660 && z < 120) return BS_MIDRISE;    // Union Square / Chinatown
    if (x > 385 && x <= 600 && z > -660 && z < 0) return BS_MIDRISE; // Nob Hill
    if (x > 50 && x < 385 && z > -200 && z < 600) return BS_MIDRISE;  // Civic Center / Hayes
    if (x < -600) return BS_SUNSET;
    if (x > -100 && z > 650) return BS_MISSION;
    return BS_ROWHOUSE;
}

const char* World::district(float x, float z) const {
    if (x > MX0 - 50 && x < MX1 + 50 && z > MZ0 - 50 && z < MZ1 + 50) {
        float s;
        float rd = railDistance(x, z, &s);
        if (!stations.empty() && rd < 30 && fabsf(s - stations.back().s) < 90) return "Menlo Park Caltrain";
        if (fabsf(x - mp.node(6, 0).x) < 14) return "El Camino Real";
        if (x > mp.node(3, 0).x && x < mp.node(7, 0).x && fabsf(z - mp.node(0, 4).y) < 150) return "Downtown Menlo Park";
        if (x > 3250) return "Menlo Park Bayfront";
        return x > 2430 ? "Linfield Oaks, Menlo Park" : "Central Menlo Park";
    }
    if (z > 880 && z < 1010 && x > 1180 && x < 1265) return "Caltrain 4th & King";
    if (x > -1120 && x < -1080 && z < -960 && z > -2340) return "Golden Gate Bridge";
    if (x > gx(23) && x < gx(24) - 4 && z > gz(7) && z < gz(8)) return "Embarcadero Plaza";
    if (x > gx(19) && x < gx(20) && z > gz(6) && z < gz(7)) return "Union Square";
    if (x > gx(14) && x < gx(15) && z > gz(12) && z < gz(14)) return "Civic Center";
    if (x > gx(16) && x < gx(17) && fabsf(z - gz(3)) < 12) return "Lombard Street";
    if (x > gx(9) - 8 && x < gx(11) && z > gz(11) - 8 && z < gz(12) + 8) return "Alamo Square";
    if (z > 315 && z < 355 && x > 1300 && x < 4000) return x > 2420 && x < 2820 ? "Yerba Buena Island" : "Bay Bridge";
    float h = terrain(x, z);
    if (h < 0.3f && !overPier(x, z)) {   // a pier stands over the seabed: name it after the shore it belongs to
        if (z < -1150 && x < -300) return "Golden Gate Strait";
        if (x < -1400) return "Pacific Ocean";
        return "San Francisco Bay";
    }
    if (x > AX0 && x < AX1 + 25 && z > AZ0 && z < AZ1 + 65) return "SFO Airport";   // the airport fill reaches a little past the play box
    if (x > AX0 && x < 3900 && z > AZ0) return "Peninsula";                          // the shore around it, south of the city
    if (z < -2200) return "Marin Headlands";
    if (x > 3900) return "Oakland";
    if (x > 2400) return z < 50 ? "Treasure Island" : "Yerba Buena Island";
    if (x > 200 && x < 460 && z < -1800) return "Alcatraz";   // the island, Building 64 and its dock out to x 455
    if (sq(x + 295) + sq(z - 895) < sq(200)) return "Twin Peaks";
    if (x > gx(23) && z > gz(16) && z < gz(18)) return "Oracle Park";
    if (x > 1255) return "The Embarcadero";
    if (x > 825 && z > -660 && z < 120) return "Financial District";
    if (sq(x - 880) + sq(z + 880) < sq(150)) return "Telegraph Hill";
    if (z < -985 && x > 300) return "Fisherman's Wharf";
    if (x > 600 && z < -660) return "North Beach";
    if (x > 600 && x <= 825 && z > -660 && z < -300) return "Chinatown";
    if (x > 600 && x <= 825 && z >= -300 && z < 120) return "Union Square";
    if (x > 385 && x <= 600 && z > -660 && z < 0) return "Nob Hill";
    if (x > 200 && x <= 600 && z <= -660) return "Russian Hill";
    if (x > 385 && z >= 120 && z < 1150) return "SoMa";
    if (x > 700 && z >= 1150) return "Potrero Hill";
    if (x < -935 && z < -655) return "The Presidio";
    if (x > -935 && x < -165 && z < -900) return "The Marina";
    if (x < -495 && z > gz(12) && z < gz(14)) return "Golden Gate Park";
    if (x < -500 && z < gz(12)) return "Richmond District";
    if (x < -500) return "Sunset District";
    if (z < -300) return "Pacific Heights";
    if (x > 50 && x < 385 && z > 100 && z < 600) return "Civic Center";
    if (x > -500 && x < -100 && z > 380 && z < 700) return "Haight-Ashbury";
    if (z < 380 && x < 50) return "Western Addition";
    if (x > -100 && z > 650 && z < 1150) return "The Mission";
    if (x <= -100 && z > 650 && z < 1100) return "The Castro";
    if (z >= 1100) return x > 0 ? "Bernal Heights" : "Noe Valley";
    return "Hayes Valley";
}

// ---------------------------------------------------------------- heightfield
constexpr float HF_RES = 4.0f;
constexpr float HF3_X0 = -700.f, HF3_X1 = 4000.f, HF3_Z0 = 3400.f, HF3_Z1 = 11850.f, HF3_RES = 12.0f;

void World::buildHeightfield() {
    initGeography();
    initZones();
    hfW = (int)((WX1 - WX0) / HF_RES) + 1;
    hfH = (int)((WZ1 - WZ0) / HF_RES) + 1;
    hf.assign((size_t)hfW * hfH, 0.f);
    // Menlo Park patch (4 m)
    hf2W = (int)((MX1 - MX0 + 800) / HF_RES) + 1;
    hf2H = (int)((MZ1 - MZ0 + 800) / HF_RES) + 1;
    hf2.assign((size_t)hf2W * hf2H, 0.f);
    // Peninsula & Woodside gap cache (12 m)
    hf3W = (int)ceilf((HF3_X1 - HF3_X0) / HF3_RES) + 1;
    hf3H = (int)ceilf((HF3_Z1 - HF3_Z0) / HF3_RES) + 1;
    hf3.assign((size_t)hf3W * hf3H, 0.f);

    struct HFGrid { float* dst; int W, H; float x0, z0, res; };
    HFGrid grids[3] = {
        {hf.data(), hfW, hfH, WX0, WZ0, HF_RES},
        {hf2.data(), hf2W, hf2H, MX0 - 400.f, MZ0 - 400.f, HF_RES},
        {hf3.data(), hf3W, hf3H, HF3_X0, HF3_Z0, HF3_RES},
    };
    struct TileRow { int g, j0; };
    std::vector<TileRow> rows;
    constexpr int TILE = 16;
    for (int g = 0; g < 3; g++)
        for (int j0 = 0; j0 < grids[g].H; j0 += TILE) rows.push_back({g, j0});

    std::atomic<size_t> nextRow{0};
    bool hasRail = !gGrade.empty();
    int np = (int)gPolys.size();
    unsigned nt = std::max(2u, std::thread::hardware_concurrency());
    std::vector<std::thread> th;
    th.reserve(nt);
    for (unsigned t = 0; t < nt; t++) {
        th.emplace_back([&]() {
            int active[16];
            uint8_t astate[16];
            for (;;) {
                size_t idx = nextRow.fetch_add(1, std::memory_order_relaxed);
                if (idx >= rows.size()) break;
                const HFGrid& g = grids[rows[idx].g];
                int j0 = rows[idx].j0, j1 = std::min(j0 + TILE - 1, g.H - 1);
                float tz0 = g.z0 + j0 * g.res, tz1 = g.z0 + j1 * g.res;
                float cz = 0.5f * (tz0 + tz1);
                for (int i0 = 0; i0 < g.W; i0 += TILE) {
                    int i1 = std::min(i0 + TILE - 1, g.W - 1);
                    float tx0 = g.x0 + i0 * g.res, tx1 = g.x0 + i1 * g.res;
                    float cx = 0.5f * (tx0 + tx1);
                    float halfDiag = 0.5f * sqrtf(sq(tx1 - tx0) + sq(tz1 - tz0)) + 0.01f;
                    int nActive = 0;
                    for (int p = 0; p < np; p++) {
                        const Poly& P = gPolys[p];
                        if (tx1 < P.minx - 150.f || tx0 > P.maxx + 150.f || tz1 < P.minz - 150.f || tz0 > P.maxz + 150.f)
                            continue;
                        float sdC = polySD(P, cx, cz);
                        float maxShore = (P.id == P_SF) ? 140.f : P.shoreW;
                        if (sdC < -(halfDiag + 60.f)) continue;
                        active[nActive] = p;
                        astate[nActive] = (sdC > halfDiag + maxShore) ? 1 : 2;
                        nActive++;
                    }
                    bool hasMod = tileNeedsMods(tx0, tx1, tz0, tz1);
                    bool checkRail = hasRail && tz1 > 1650.f && tx1 > 900.f && tx0 < 2900.f;
                    if (nActive == 0 && !hasMod && !checkRail) {
                        for (int j = j0; j <= j1; j++) {
                            float* row = g.dst + (size_t)j * g.W;
                            for (int i = i0; i <= i1; i++) row[i] = -14.f;
                        }
                        continue;
                    }
                    bool hasGG = tx1 > GG_X - GG_EASE && tx0 < GG_X + GG_EASE &&
                                 ((tz1 > -1015.f && tz0 < -870.f) || (tz1 > -2375.f && tz0 < -2280.f));
                    if (nActive == 1 && astate[0] == 1 && !hasMod && !hasGG && !checkRail) {
                        int pid = gPolys[active[0]].id;
                        for (int j = j0; j <= j1; j++) {
                            float z = g.z0 + j * g.res;
                            float* row = g.dst + (size_t)j * g.W;
                            for (int i = i0; i <= i1; i++)
                                row[i] = landHeight(pid, g.x0 + i * g.res, z);
                        }
                        continue;
                    }
                    for (int j = j0; j <= j1; j++) {
                        float z = g.z0 + j * g.res;
                        float* row = g.dst + (size_t)j * g.W;
                        for (int i = i0; i <= i1; i++)
                            row[i] = analyticHeightTile(g.x0 + i * g.res, z, active, astate, nActive, hasMod, hasGG, checkRail);
                    }
                }
            }
        });
    }
    for (auto& t : th) t.join();
}

// The ground is drawn as 10 m triangles (see buildTerrainMesh), coarser than the 4 m heightfield. On a curved
// hill the two part by up to a metre or more, which sank the skater into slopes and let the camera slip under
// the drawn hill. So the ground everything rides on is those same triangles, read off the heightfield at their corners.
// Alcatraz gets its own finer ground mesh over this box (aligned to both the 10 m and 4 m grids)
constexpr float AZB_X0 = 140, AZB_X1 = 460, AZB_Z0 = -2000, AZB_Z1 = -1800;

static float meshTri(float h00, float h10, float h01, float h11, float tx, float tz) {
    // each square splits along its (0,0)-(1,1) diagonal, the same way the mesh does
    return tx >= tz ? h00 + (h10 - h00) * tx + (h11 - h10) * tz
                    : h00 + (h11 - h01) * tx + (h01 - h00) * tz;
}

float World::terrain(float x, float z) const {
    constexpr float S = 10.f;
    if (x >= AZB_X0 && x < AZB_X1 && z >= AZB_Z0 && z < AZB_Z1) {
        constexpr float S4 = 4.f;
        float gx = (x - AZB_X0) / S4, gz = (z - AZB_Z0) / S4;
        float x0 = AZB_X0 + floorf(gx) * S4, z0 = AZB_Z0 + floorf(gz) * S4;
        return meshTri(terrainRaw(x0, z0), terrainRaw(x0 + S4, z0), terrainRaw(x0, z0 + S4), terrainRaw(x0 + S4, z0 + S4), gx - floorf(gx), gz - floorf(gz));
    }
    if (x >= WX0 && z >= WZ0 && x < WX1 - S && z < WZ1 - S) {
        float gx = (x - WX0) / S, gz = (z - WZ0) / S;
        float x0 = WX0 + floorf(gx) * S, z0 = WZ0 + floorf(gz) * S;
        return meshTri(terrainRaw(x0, z0), terrainRaw(x0 + S, z0), terrainRaw(x0, z0 + S), terrainRaw(x0 + S, z0 + S), gx - floorf(gx), gz - floorf(gz));
    }
    if (x >= MX0 - 390 && z >= MZ0 - 390 && x < MX1 + 380 && z < MZ1 + 380) {   // Menlo Park's own 10 m mesh
        float gx = (x - (MX0 - 390)) / S, gz = (z - (MZ0 - 390)) / S;
        float x0 = MX0 - 390 + floorf(gx) * S, z0 = MZ0 - 390 + floorf(gz) * S;
        return meshTri(terrainRaw(x0, z0), terrainRaw(x0 + S, z0), terrainRaw(x0, z0 + S), terrainRaw(x0 + S, z0 + S), gx - floorf(gx), gz - floorf(gz));
    }
    return terrainRaw(x, z);
}

bool groundMeshGrid(float x, float z, float* ox, float* oz, float* S) {
    // the same regions, in the same order, as terrain() above
    if (x >= AZB_X0 && x < AZB_X1 && z >= AZB_Z0 && z < AZB_Z1) { *ox = AZB_X0; *oz = AZB_Z0; *S = 4.f; return true; }
    if (x >= WX0 && z >= WZ0 && x < WX1 - 10.f && z < WZ1 - 10.f) { *ox = WX0; *oz = WZ0; *S = 10.f; return true; }
    if (x >= MX0 - 390 && z >= MZ0 - 390 && x < MX1 + 380 && z < MZ1 + 380) { *ox = MX0 - 390; *oz = MZ0 - 390; *S = 10.f; return true; }
    return false;
}

static inline float terrainRawInline(const World& w, float x, float z) {
    float fx = (x - WX0) * (1.f / HF_RES), fz = (z - WZ0) * (1.f / HF_RES);
    if (fx >= 0.f && fz >= 0.f && fx < (float)(w.hfW - 1) && fz < (float)(w.hfH - 1)) {
        int i = (int)fx, j = (int)fz;
        float tx = fx - i, tz = fz - j;
        const float* r0 = &w.hf[(size_t)j * w.hfW + i];
        const float* r1 = r0 + w.hfW;
        return lerpf(lerpf(r0[0], r0[1], tx), lerpf(r1[0], r1[1], tx), tz);
    }
    // Check detailed 4 m Menlo Park patch BEFORE 12 m Peninsula/Woodside cache
    float gx2 = (x - (MX0 - 400.f)) * (1.f / HF_RES), gz2 = (z - (MZ0 - 400.f)) * (1.f / HF_RES);
    if (gx2 >= 0.f && gz2 >= 0.f && gx2 < (float)(w.hf2W - 1) && gz2 < (float)(w.hf2H - 1) && !w.hf2.empty()) {
        int i = (int)gx2, j = (int)gz2;
        const float* r0 = &w.hf2[(size_t)j * w.hf2W + i];
        const float* r1 = r0 + w.hf2W;
        return lerpf(lerpf(r0[0], r0[1], gx2 - i), lerpf(r1[0], r1[1], gx2 - i), gz2 - j);
    }
    float gx3 = (x - HF3_X0) * (1.f / HF3_RES), gz3 = (z - HF3_Z0) * (1.f / HF3_RES);
    if (gx3 >= 0.f && gz3 >= 0.f && gx3 < (float)(w.hf3W - 1) && gz3 < (float)(w.hf3H - 1) && !w.hf3.empty()) {
        int i = (int)gx3, j = (int)gz3;
        const float* r0 = &w.hf3[(size_t)j * w.hf3W + i];
        const float* r1 = r0 + w.hf3W;
        return lerpf(lerpf(r0[0], r0[1], gx3 - i), lerpf(r1[0], r1[1], gx3 - i), gz3 - j);
    }
    return analyticHeight(x, z);
}

float World::terrainRaw(float x, float z) const {
    return terrainRawInline(*this, x, z);
}

// ---------------------------------------------------------------- platforms / collision

int World::addPlat(const Platform& p) {
    if (pgrid.empty()) {
        pgW = (int)((PX1 + 100 - PG_X0) / PG_CELL) + 1;
        pgH = (int)((MZ1 + 100 - PG_Z0) / PG_CELL) + 1;
        pgrid.resize((size_t)pgW * pgH);
    }
    int idx = (int)plats.size();
    plats.push_back(p);
    int i0 = (int)floorf((p.x0 - PG_X0) / PG_CELL), i1 = (int)floorf((p.x1 - PG_X0) / PG_CELL);
    int j0 = (int)floorf((p.z0 - PG_Z0) / PG_CELL), j1 = (int)floorf((p.z1 - PG_Z0) / PG_CELL);
    i0 = std::max(i0, 0); j0 = std::max(j0, 0); i1 = std::min(i1, pgW - 1); j1 = std::min(j1, pgH - 1);
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) pgrid[(size_t)j * pgW + i].push_back(idx);
    return idx;
}

bool World::overPier(float x, float z) const {
    int i = (int)floorf((x - PG_X0) / PG_CELL), j = (int)floorf((z - PG_Z0) / PG_CELL);
    if (i < 0 || j < 0 || i >= pgW || j >= pgH) return false;
    for (int idx : pgrid[(size_t)j * pgW + i])
        if (plats[idx].kind == PK_PIER && plats[idx].contains(x, z)) return true;
    return false;
}

float World::ground(float x, float z, float yRef, float stepUp, const Vector2* lipAt) const {
    float h = terrain(x, z);
    int i = (int)floorf((x - PG_X0) / PG_CELL), j = (int)floorf((z - PG_Z0) / PG_CELL);
    if (i < 0 || j < 0 || i >= pgW || j >= pgH) return h;
    for (int idx : pgrid[(size_t)j * pgW + i]) {
        const Platform& p = plats[idx];
        if (!p.contains(x, z)) continue;
        float t = p.top(x, z), lip = lipAt ? p.top(lipAt->x, lipAt->y) : t;
        if (lip <= yRef + stepUp && t > h) h = t;
    }
    for (auto& pd : ponds)
        if (x > pd.x0 && x < pd.x1 && z > pd.z0 && z < pd.z1) h = std::min(h, terrain(x, z) - 0.6f);
    return h;
}

float World::skaterGround(float x, float z, float yRef, float stepUp, const Vector2* lipAt) const {
    float h = ground(x, z, yRef, stepUp, lipAt);
    for (const VehicleTop& v : vehicleTops) {
        float t = v.at(x, z), lip = lipAt ? v.at(lipAt->x, lipAt->y) : t;
        if (lip < -1e8f) lip = t;   // (coming from off the roof: its edge is the lip)
        if (lip <= yRef + stepUp && t > h) h = t;
    }
    return h;
}

bool World::collide(Vector3& p, float r, float feetY, float height, Vector2* nrm, float* size, float stepUp, const Vector2* lipAt) const {
    bool hit = false;
    if (size) *size = 0;
    for (int iter = 0; iter < 3; iter++) {
        bool any = false;
        int i0 = (int)floorf((p.x - r - PG_X0) / PG_CELL), i1 = (int)floorf((p.x + r - PG_X0) / PG_CELL);
        int j0 = (int)floorf((p.z - r - PG_Z0) / PG_CELL), j1 = (int)floorf((p.z + r - PG_Z0) / PG_CELL);
        for (int j = std::max(j0, 0); j <= std::min(j1, pgH - 1); j++)
            for (int i = std::max(i0, 0); i <= std::min(i1, pgW - 1); i++)
                for (int idx : pgrid[(size_t)j * pgW + i]) {
                    const Platform& pl = plats[idx];
                    if (!pl.contains(p.x, p.z, r)) continue;
                    float cx = clampf(p.x, pl.x0, pl.x1), cz = clampf(p.z, pl.z0, pl.z1);
                    float t = lipAt ? pl.top(lipAt->x, lipAt->y) : pl.top(cx, cz);
                    if (t <= feetY + stepUp || pl.base >= feetY + height) continue;
                    float dx = p.x - cx, dz = p.z - cz;
                    float d2 = dx * dx + dz * dz;
                    Vector2 n;
                    float push;
                    if (d2 > 1e-8f) {
                        float d = sqrtf(d2);
                        if (d >= r) continue;
                        n = {dx / d, dz / d};
                        push = r - d;
                    } else {
                        // center inside the box: push out along the shallowest side
                        float l = p.x - pl.x0, rr = pl.x1 - p.x, f = p.z - pl.z0, b = pl.z1 - p.z;
                        float m = std::min(std::min(l, rr), std::min(f, b));
                        if (m == l) n = {-1, 0}; else if (m == rr) n = {1, 0}; else if (m == f) n = {0, -1}; else n = {0, 1};
                        push = m + r;
                    }
                    p.x += n.x * push;
                    p.z += n.y * push;
                    if (nrm) *nrm = n;
                    if (size) *size = std::max(*size, std::max(pl.x1 - pl.x0, pl.z1 - pl.z0));
                    hit = any = true;
                }
        if (!any) break;
    }
    return hit;
}

bool World::collideSwept(Vector3 from, Vector3& p, float r, float feetY, float height, Vector2* nrm, float* size,
                         float stepUp, bool lipAtFrom) const {
    // collide() only looks at where the mover ends up: one step longer than the radius can put the centre past the
    // middle of a thin box, and the push-out then goes out the far side. Steps shorter than the radius never get the
    // centre inside a box it wasn't already overlapping, so every hit is caught from the side it was approached from.
    float dx = p.x - from.x, dz = p.z - from.z;
    float len = sqrtf(dx * dx + dz * dz);
    float maxStep = clampf(r * 0.7f, 0.05f, 0.25f);
    int steps = std::min(std::max((int)ceilf(len / maxStep), 1), 256);
    if (size) *size = 0;
    bool hit = false;
    Vector3 q = {from.x, p.y, from.z};
    float sx = dx / steps, sz = dz / steps;
    Vector2 lip = {from.x, from.z};
    for (int k = 0; k < steps; k++) {
        q.x += sx;
        q.z += sz;
        Vector2 n;
        float s;
        if (!collide(q, r, feetY, height, &n, &s, stepUp, lipAtFrom ? &lip : nullptr)) continue;
        hit = true;
        if (nrm) *nrm = n;
        if (size) *size = std::max(*size, s);
        float into = sx * n.x + sz * n.y;   // < 0: the rest of the move heads into the wall, keep only the slide
        if (into < 0) { sx -= n.x * into; sz -= n.y * into; }
    }
    p.x = q.x;
    p.z = q.z;
    return hit;
}

static int aerialKey(int i, int j) { return (i + 4096) * 8192 + (j + 4096); }
static constexpr float AERIAL_CELL = 48.f;

void World::addAerial(Vector3 a, Vector3 b, float r) {
    int idx = (int)aerials.size();
    aerials.push_back({a, b, r});
    int i0 = (int)floorf((std::min(a.x, b.x) - r) / AERIAL_CELL), i1 = (int)floorf((std::max(a.x, b.x) + r) / AERIAL_CELL);
    int j0 = (int)floorf((std::min(a.z, b.z) - r) / AERIAL_CELL), j1 = (int)floorf((std::max(a.z, b.z) + r) / AERIAL_CELL);
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) aerialGrid[aerialKey(i, j)].push_back(idx);
}

// squared distance between segments p1-q1 and p2-q2 (Ericson, Real-Time Collision Detection 5.1.9)
static float segSegDist2(Vector3 p1, Vector3 q1, Vector3 p2, Vector3 q2) {
    Vector3 d1 = Vector3Subtract(q1, p1), d2 = Vector3Subtract(q2, p2), r = Vector3Subtract(p1, p2);
    float a = Vector3DotProduct(d1, d1), e = Vector3DotProduct(d2, d2), f = Vector3DotProduct(d2, r);
    float s, t;
    if (a <= 1e-9f && e <= 1e-9f) return Vector3DotProduct(r, r);
    if (a <= 1e-9f) { s = 0; t = clampf(f / e, 0, 1); }
    else {
        float c = Vector3DotProduct(d1, r);
        if (e <= 1e-9f) { t = 0; s = clampf(-c / a, 0, 1); }
        else {
            float b = Vector3DotProduct(d1, d2), den = a * e - b * b;
            s = den > 1e-9f ? clampf((b * f - c * e) / den, 0, 1) : 0;
            t = (b * s + f) / e;
            if (t < 0) { t = 0; s = clampf(-c / a, 0, 1); }
            else if (t > 1) { t = 1; s = clampf((b - c) / a, 0, 1); }
        }
    }
    Vector3 c1 = Vector3Add(p1, Vector3Scale(d1, s)), c2 = Vector3Add(p2, Vector3Scale(d2, t));
    Vector3 d = Vector3Subtract(c1, c2);
    return Vector3DotProduct(d, d);
}

bool World::aerialHit(Vector3 p0, Vector3 p1, float pr) const {
    if (aerials.empty()) return false;
    int i0 = (int)floorf((std::min(p0.x, p1.x) - pr) / AERIAL_CELL), i1 = (int)floorf((std::max(p0.x, p1.x) + pr) / AERIAL_CELL);
    int j0 = (int)floorf((std::min(p0.z, p1.z) - pr) / AERIAL_CELL), j1 = (int)floorf((std::max(p0.z, p1.z) + pr) / AERIAL_CELL);
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
            auto it = aerialGrid.find(aerialKey(i, j));
            if (it == aerialGrid.end()) continue;
            for (int idx : it->second) {
                const Aerial& o = aerials[idx];
                float R = o.r + pr;
                if (std::min(p0.y, p1.y) - R > std::max(o.a.y, o.b.y) || std::max(p0.y, p1.y) + R < std::min(o.a.y, o.b.y)) continue;
                if (segSegDist2(p0, p1, o.a, o.b) < R * R) return true;
            }
        }
    return false;
}

bool World::solidAt(Vector3 p, bool bigProps, bool piers) const {
    if (terrain(p.x, p.z) > p.y - 0.25f) return true;
    int i = (int)floorf((p.x - PG_X0) / PG_CELL), j = (int)floorf((p.z - PG_Z0) / PG_CELL);
    if (i < 0 || j < 0 || i >= pgW || j >= pgH) return false;
    for (int idx : pgrid[(size_t)j * pgW + i]) {
        const Platform& pl = plats[idx];
        // big prop boxes (gondola terminals, the ballpark wall...) count too when asked: over 3 m tall and
        // over 2 m across both ways, which leaves out furniture, benches, planters, stair ramps and poles
        bool big = bigProps && pl.kind == PK_PROP && std::max(pl.h0, pl.h1) - pl.base > 3.f && pl.x1 - pl.x0 > 2.f && pl.z1 - pl.z0 > 2.f;
        if (pl.kind != PK_BUILDING && pl.kind != PK_DECK && !big && !(piers && pl.kind == PK_PIER)) continue;
        if (pl.contains(p.x, p.z, 0.3f) && p.y < pl.top(p.x, p.z) + 0.3f && p.y > pl.base) return true;
    }
    return false;
}

float World::ceiling(float x, float z, float feetY) const {
    int i = (int)floorf((x - PG_X0) / PG_CELL), j = (int)floorf((z - PG_Z0) / PG_CELL);
    float best = 1e9f;
    if (i < 0 || j < 0 || i >= pgW || j >= pgH) return best;
    for (int idx : pgrid[(size_t)j * pgW + i]) {
        const Platform& pl = plats[idx];
        if (pl.kind != PK_BUILDING && pl.kind != PK_DECK) continue;
        if (!pl.contains(x, z) || pl.base < feetY + 1.0f) continue;
        best = std::min(best, pl.base);
    }
    return best;
}

static int doorCell(float x, float z) { return (int)floorf(x / 16.f) * 4096 + (int)floorf(z / 16.f); }

bool World::doorBlocked(float x, float z, float pad) const {
    if (doorWays.empty()) return false;
    float pad2 = pad * pad;
    for (int dx = -1; dx <= 1; dx++)
        for (int dz = -1; dz <= 1; dz++) {
            auto r = doorWays.equal_range(doorCell(x + dx * 16.f, z + dz * 16.f));
            for (auto it = r.first; it != r.second; ++it)
                if (distToSeg2DSq(x, z, it->second.x, it->second.y, it->second.z, it->second.w) < pad2) return true;
        }
    return false;
}

bool World::nearGridStreet(float x, float z, float pad) const {
    for (const Grid* g : {&sf, &oak, &mp}) {
        float r = std::min(g->walkOff + pad, g->sp * 0.5f - 1.f);
        float r2 = r * r;
        float ui = (x - g->x0) / g->sp, uj = (z - g->z0) / g->sp;
        int ri = (int)lroundf(ui), rj = (int)lroundf(uj);
        if (fabsf(ui - ri) * g->sp < r)   // beside a street running along z: its segments around z
            for (int j = (int)floorf(uj) - 1; j <= (int)floorf(uj) + 1; j++)
                if (g->in(ri, j) && g->edge(ri, j, 2) && distToSeg2DSq(x, z, g->node(ri, j).x, g->node(ri, j).y, g->node(ri, j + 1).x, g->node(ri, j + 1).y) < r2) return true;
        if (fabsf(uj - rj) * g->sp < r)   // ...or along x
            for (int i = (int)floorf(ui) - 1; i <= (int)floorf(ui) + 1; i++)
                if (g->in(i, rj) && g->edge(i, rj, 0) && distToSeg2DSq(x, z, g->node(i, rj).x, g->node(i, rj).y, g->node(i + 1, rj).x, g->node(i + 1, rj).y) < r2) return true;
    }
    return false;
}

bool World::nearPedPath(float x, float z, float reach) const {
    float reach2 = reach * reach;
    for (const Path& P : pedPaths)
        for (size_t k = 0; k + 1 < P.p.size(); k++)
            if (distToSeg2DSq(x, z, P.p[k].x, P.p[k].y, P.p[k + 1].x, P.p[k + 1].y) < reach2) return true;
    return false;
}

Vector2 World::stoopDetour(float x, float z, Vector2 routeDir) const {
    // The walking line runs ~2 m out from the house fronts, and a tall stoop reaches up to 3 m out: a walker
    // following it would go straight through the steps (too tall to step onto from the side, and far from the
    // skater nothing pushes them out of a wall). So they swing out round the front of each stoop, easing over
    // in the few metres before it and back after, with room for their body.
    if (stoops.empty()) return {0, 0};
    const float R = 0.45f, L = 1.8f;   // clearance for the body; how long the swing out and back takes
    float best = 0;
    Vector2 bestN = {0, 0};
    static_assert(0.45f + 1.8f <= STOOP_REACH, "stoops are registered in every cell within STOOP_REACH");
    auto r = stoops.equal_range(doorCell(x, z));   // (each stoop is listed in every cell within STOOP_REACH of it)
    for (auto it = r.first; it != r.second; ++it) {
        const Stoop& st = it->second;
        Vector2 n = st.out, t = {-n.y, n.x};
        // a route heading toward or away from the house (the cross street at a corner) passes beside it
        if ((routeDir.x != 0 || routeDir.y != 0) && fabsf(routeDir.x * n.x + routeDir.y * n.y) > 0.7f) continue;
        float sa = n.x * st.x0 + n.y * st.z0, sb = n.x * st.x1 + n.y * st.z1;
        float ta = t.x * st.x0 + t.y * st.z0, tb = t.x * st.x1 + t.y * st.z1;
        float s0 = std::min(sa, sb), s1 = std::max(sa, sb), t0 = std::min(ta, tb), t1 = std::max(ta, tb);
        float ps = n.x * x + n.y * z, pt = t.x * x + t.y * z;
        if (ps >= s1 + R || ps < s0 - 0.5f) continue;   // already clear in front, or beside the house itself
        float off = std::max(std::max(t0 - R - pt, pt - t1 - R), 0.f);   // how far before / after the steps
        if (off >= L) continue;
        float k = 1.f - off / L, ease = k * k * (3 - 2 * k);
        float d = (s1 + R - ps) * ease;
        if (d > best) { best = d; bestN = n; }
    }
    return {bestN.x * best, bestN.y * best};
}

// Street furniture asks this before it goes down, so no lamp, tree or bin ends up inside a building or landmark
// (Coit Tower's base used to swallow the lamps and trees of the hilltop, a lamp head poking out of its roof).
bool World::buildingAt(float x, float z, float pad, float y0, float y1) const {
    if (pgrid.empty()) return false;
    int i0 = std::max((int)floorf((x - pad - PG_X0) / PG_CELL), 0), i1 = std::min((int)floorf((x + pad - PG_X0) / PG_CELL), pgW - 1);
    int j0 = std::max((int)floorf((z - pad - PG_Z0) / PG_CELL), 0), j1 = std::min((int)floorf((z + pad - PG_Z0) / PG_CELL), pgH - 1);
    i1 = std::max(i1, 0); j1 = std::max(j1, 0); i0 = std::min(i0, pgW - 1); j0 = std::min(j0, pgH - 1);   // clamp like addPlat
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++)
            for (int idx : pgrid[(size_t)j * pgW + i]) {
                const Platform& pl = plats[idx];
                if (pl.kind != PK_BUILDING || !pl.contains(x, z, pad)) continue;
                if (pl.base < y1 && std::max(pl.h0, pl.h1) > y0) return true;
            }
    return false;
}

int World::houseAt(float x, float z, float y) const {
    for (int i = 0; i < (int)houses.size(); i++) {
        const House& h = houses[i];
        if (x > h.x0 && x < h.x1 && z > h.z0 && z < h.z1 && y > h.floorY - 1.f && y < h.floorY + 3.f) return i;
    }
    return -1;
}

bool World::onBridge(float x, float z) const {
    return (x > -1115 && x < -1085 && z < -1050 && z > -2340) || (z > 318 && z < 352 && x > 1320 && x < 3990);
}

const Pond* World::pondAt(float x, float z, float y) const {
    for (auto& pd : ponds)
        if (x > pd.x0 && x < pd.x1 && z > pd.z0 && z < pd.z1 && y < terrain(x, z) + 0.2f) return &pd;
    return nullptr;
}

bool World::isWater(float x, float z, float y) const {
    if (pondAt(x, z, y)) return true;
    return terrain(x, z) < 0.15f && y < 0.4f;
}

const char* World::waterKind(float x, float z, float y) const {
    if (const Pond* pd = pondAt(x, z, y)) return pd->kind;
    return x < -1400 ? "ocean" : "bay";   // the same Pacific / bay split areaName() uses
}

bool Grid::edge(int i, int j, int d) const {
    switch (d) {
    case 0: return in(i + 1, j) && ex[j * ni + i];
    case 1: return in(i - 1, j) && ex[j * ni + i - 1];
    case 2: return in(i, j + 1) && ez[j * ni + i];
    default: return in(i, j - 1) && ez[(j - 1) * ni + i];
    }
}
void Grid::setEdge(int i, int j, int d, bool v) {
    switch (d) {
    case 0: if (in(i + 1, j)) ex[j * ni + i] = v; break;
    case 1: if (in(i - 1, j)) ex[j * ni + i - 1] = v; break;
    case 2: if (in(i, j + 1)) ez[j * ni + i] = v; break;
    default: if (in(i, j - 1)) ez[(j - 1) * ni + i] = v; break;
    }
}

void World::buildGrid(Grid& g) {
    g.ok.assign(g.ni * g.nj, 0);
    g.ex.assign(g.ni * g.nj, 0);
    g.ez.assign(g.ni * g.nj, 0);
    for (int j = 0; j < g.nj; j++)
        for (int i = 0; i < g.ni; i++) {
            Vector2 p = g.node(i, j);
            bool ok = terrain(p.x, p.y) >= 0.9f && !(zoneFlags(p.x, p.y, true) & Z_NOROAD) &&
                      inPlay(p.x, p.y);
            g.ok[j * g.ni + i] = ok;
        }
    for (int j = 0; j < g.nj; j++)
        for (int i = 0; i < g.ni; i++) {
            if (!g.ok[j * g.ni + i]) continue;
            for (int d = 0; d < 4; d += 2) {
                int ni = i + DI[d], nj = j + DJ[d];
                if (!g.nodeOk(ni, nj)) continue;
                Vector2 a = g.node(i, j), b = g.node(ni, nj);
                bool ok = !(zoneFlags((a.x + b.x) / 2, (a.y + b.y) / 2, true) & Z_NOROAD);
                for (int k = 1; k < 6 && ok; k++) {
                    float t = k / 6.f;
                    if (terrain(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t)) < 0.8f) ok = false;
                }
                g.setEdge(i, j, d, ok);
            }
        }
}

// ---------------------------------------------------------------- ground mesh
static inline float vnoise2(float x, float z, float cell, int seed) {
    return vn(x, z, 1.f / cell, seed);
}


static Color groundColor(const World& w, float x, float z, float h, float slope) {
    if (h < 0.5f) return col(196, 182, 146, M_GROUND);
    if (x > AZB_X0 && x < AZB_X1 && z > AZB_Z0 && z < AZB_Z1) {   // Alcatraz
        float d = alcatrazD(x, z), ry, rd = alcatrazRoad(x, z, &ry);
        float n = vnoise2(x, z, 18.f, 11);
        if (rd < 9.5f) return mixC(col(150, 146, 138, M_GROUND), col(132, 128, 120, M_GROUND), n);   // gravel shoulders
        if (d < 0.53f) return mixC(col(176, 172, 164, M_GROUND), col(160, 156, 148, M_GROUND), n);   // the paved top
        Color rock = mixC(col(118, 108, 96, M_GROUND), col(92, 86, 80, M_GROUND), n);
        Color garden = mixC(col(84, 120, 62, M_GROUND), col(128, 140, 80, M_GROUND), n);   // the prison gardens, gone wild
        if (d > 0.96f) return rock;
        return mixC(garden, rock, smooth01(0.35f, 0.8f, n) * 0.6f + smooth01(0.9f, 1.4f, slope) * 0.6f);
    }
    if (x > MX0 - 400 && x < MX1 + 400 && z > MZ0 - 400 && z < MZ1 + 400) {
        float n2 = vnoise2(x, z, 60.f, 9);
        if (x > 3450) return mixC(col(150, 140, 96, M_GROUND), col(110, 120, 80, M_GROUND), n2); // bayside marsh
        return mixC(col(78, 132, 60, M_GROUND), col(104, 140, 68, M_GROUND), n2);                 // irrigated lawns
    }
    if (x > 1365 && x < 2715 && z > 1595 && z < 2555) // airfield grass, patchy
        return mixC(col(124, 146, 82, M_GROUND), col(168, 164, 104, M_GROUND), vnoise2(x, z, 90.f, 7));
    int zf = w.zoneFlags(x, z, false);
    float n = vnoise2(x, z, 140.f, 3) * 0.65f + vnoise2(x, z, 45.f, 5) * 0.35f;
    if (zf & Z_PLAZA) return C_PLAZA;
    if (zf & Z_SCRUB) return mixC(col(150, 140, 90, M_GROUND), col(105, 125, 70, M_GROUND), n);
    if (zf & Z_GRASS) return mixC(C_GRASS, col(80, 125, 62, M_GROUND), n);
    bool sfUrban = x > -1385 && x < 1272 && z > -1120 && z < 1830 && x < 1500;
    bool oakUrban = x > 4035 && x < 4700 && z > -1610 && z < 1800;
    if (x < 1500 && z > -1200 && z < 1900 && x <= -1385) return C_SAND; // Ocean Beach
    if (x >= 1272 && x < 1500 && z > -1000 && z < 1300) return C_PLAZA; // Embarcadero promenade
    if (x > 2400 && x < 2900 && z < 40 && z > -800) return C_LOT;        // Treasure Island
    if (sfUrban || oakUrban) {
        float x0 = sfUrban ? -1375.f : 4080.f, z0 = sfUrban ? -1095.f : -1565.f, sp = sfUrban ? 110.f : 95.f;
        float fx = (x - x0) / sp, fz = (z - z0) / sp;
        float dx = fabsf(x - x0 - roundf(fx) * sp), dz = fabsf(z - z0 - roundf(fz) * sp);
        float dl = std::min(dx, dz);
        float md;
        if (sfUrban && marketDist(x, z, &md) && md < MK_HALF + 4) return C_SIDEWALK;
        if (dl <= BLOCK_INSET + 0.5f) return C_SIDEWALK;
        int st = buildStyleAt(x, z);
        if ((st == BS_ROWHOUSE || st == BS_SUNSET || st == BS_MISSION || st == BS_OAK) && dl > 31) return C_YARD;
        return C_LOT;
    }
    // natural hills: golden grass with green patches, rock on steep slopes
    Color g = mixC(col(182, 160, 98, M_GROUND), col(96, 126, 66, M_GROUND), smooth01(0.3f, 0.7f, n));
    if (z < -2200 || x > 4700) g = mixC(g, col(110, 130, 70, M_GROUND), 0.3f);
    if (h > 180 && (z > 3300 || z < -4500)) g = mixC(g, col(62, 92, 58, M_GROUND), smooth01(0.35f, 0.75f, n)); // forested ridges
    if (slope > 0.75f) g = mixC(g, col(128, 116, 102, M_GROUND), smooth01(0.75f, 1.2f, slope));
    return g;
}

// The bay floor is drawn down to this depth, where the water has all but closed over it; below that one flat
// floor stands in for it (see buildTerrainMesh), so the see-through water never shows empty space
constexpr float SEABED_MIN = -7.f;
// The depth range the sea mesh's red channel covers (see buildTerrainMesh); the shader's decode must match (SEA_D0, SEA_D1 in render.cpp)
constexpr float SEA_D0 = -4.f, SEA_D1 = 6.f;
constexpr float CHUNK = 400.f;

struct QNrm { signed char x, y, z; };
static inline QNrm quantNormal(float nx, float ny, float nz) {
    float l = sqrtf(nx * nx + ny * ny + nz * nz);
    if (l < 1e-6f) return {0, 126, 0};
    return {(signed char)(nx / l * 126), (signed char)(ny / l * 126), (signed char)(nz / l * 126)};
}
template <class F> static void parallelFor(int n, F fn) {
    if (n <= 0) return;
    unsigned nt = std::max(2u, std::thread::hardware_concurrency());
    if ((unsigned)n < nt) nt = (unsigned)n;
    std::vector<std::thread> th;
    th.reserve(nt);
    for (unsigned t = 0; t < nt; t++)
        th.emplace_back([t, nt, n, &fn]() {
            for (int i = (int)t; i < n; i += (int)nt) fn(i);
        });
    for (auto& t : th) t.join();
}
template <class F> static void parallelJobs(size_t n, F fn) {
    if (n == 0) return;
    unsigned nt = std::max(2u, std::thread::hardware_concurrency());
    if (n < nt) nt = (unsigned)n;
    std::atomic<size_t> next{0};
    std::vector<std::thread> th;
    th.reserve(nt);
    for (unsigned t = 0; t < nt; t++)
        th.emplace_back([&next, n, &fn]() {
            for (;;) {
                size_t k = next.fetch_add(1, std::memory_order_relaxed);
                if (k >= n) break;
                fn(k);
            }
        });
    for (auto& t : th) t.join();
}

void World::buildTerrainMesh() {
    const float S = 10.f;
    int nx = (int)((WX1 - WX0) / S), nz = (int)((WZ1 - WZ0) / S);
    std::vector<float> H((size_t)(nx + 1) * (nz + 1));
    std::vector<Color> C((size_t)(nx + 1) * (nz + 1));
    std::vector<QNrm> N(C.size());   // smooth normals straight from the heightfield, seamless across chunks
    parallelFor(nz + 1, [&](int j) {
        float z = WZ0 + j * S;
        float* hRow = &H[(size_t)j * (nx + 1)];
        for (int i = 0; i <= nx; i++) hRow[i] = terrainRaw(WX0 + i * S, z);
    });
    parallelFor(nz + 1, [&](int j) {
        float z = WZ0 + j * S;
        size_t row = (size_t)j * (nx + 1);
        size_t rowP = (size_t)std::min(j + 1, nz) * (nx + 1);
        size_t rowM = (size_t)std::max(j - 1, 0) * (nx + 1);
        for (int i = 0; i <= nx; i++) {
            float x = WX0 + i * S;
            float h = H[row + i];
            float hx = H[row + std::min(i + 1, nx)] - H[row + std::max(i - 1, 0)];
            float hz = H[rowP + i] - H[rowM + i];
            float slope = sqrtf(hx * hx + hz * hz) / (2 * S);
            C[row + i] = groundColor(*this, x, z, h, slope);
            N[row + i] = quantNormal(-hx / (2 * S), 1.f, -hz / (2 * S));
        }
    });
    struct CellJob { MeshBuilder* m; int i0, i1, j0, j1; size_t quads; };
    {
        constexpr int CELL_STEP = (int)(CHUNK / 10.f); // 40 quads = 400 m exact
        std::vector<CellJob> jobs;
        for (int j0 = 0; j0 < nz; j0 += CELL_STEP) {
            int j1 = std::min(j0 + CELL_STEP, nz);
            for (int i0 = 0; i0 < nx; i0 += CELL_STEP) {
                int i1 = std::min(i0 + CELL_STEP, nx);
                size_t qcnt = 0;
                for (int j = j0; j < j1; j++) {
                    float z0 = WZ0 + j * S;
                    bool zAz = z0 >= AZB_Z0 && z0 < AZB_Z1;
                    for (int i = i0; i < i1; i++) {
                        size_t a = (size_t)j * (nx + 1) + i, b = a + 1, c = a + nx + 1, d = c + 1;
                        if (std::max(std::max(H[a], H[b]), std::max(H[c], H[d])) < SEABED_MIN) continue;
                        if (zAz) {
                            float x0 = WX0 + i * S;
                            if (x0 >= AZB_X0 && x0 < AZB_X1) continue;
                        }
                        qcnt++;
                    }
                }
                if (qcnt > 0) {
                    MeshBuilder* m = &mb(WX0 + i0 * S + S * 0.5f, WZ0 + j0 * S + S * 0.5f);
                    jobs.push_back({m, i0, i1, j0, j1, qcnt});
                }
            }
        }
        parallelJobs(jobs.size(), [&](size_t k) {
            const CellJob& jb = jobs[k];
            MeshBuilder& m = *jb.m;
            m.v.reserve(m.v.size() + jb.quads * 18);
            for (int j = jb.j0; j < jb.j1; j++) {
                float z0 = WZ0 + j * S;
                for (int i = jb.i0; i < jb.i1; i++) {
                    size_t a = (size_t)j * (nx + 1) + i, b = a + 1, c = a + nx + 1, d = c + 1;
                    float mx = std::max(std::max(H[a], H[b]), std::max(H[c], H[d]));
                    if (mx < SEABED_MIN) continue;
                    float x0 = WX0 + i * S;
                    if (x0 >= AZB_X0 && x0 < AZB_X1 && z0 >= AZB_Z0 && z0 < AZB_Z1) continue;   // Alcatraz: its own mesh below
                    Vector3 pa = {x0, H[a], z0}, pb = {x0 + S, H[b], z0}, pc = {x0, H[c], z0 + S}, pd = {x0 + S, H[d], z0 + S};
                    m.vertNPre(pa, C[a], N[a].x, N[a].y, N[a].z);
                    m.vertNPre(pb, C[b], N[b].x, N[b].y, N[b].z);
                    m.vertNPre(pd, C[d], N[d].x, N[d].y, N[d].z);
                    m.vertNPre(pa, C[a], N[a].x, N[a].y, N[a].z);
                    m.vertNPre(pd, C[d], N[d].x, N[d].y, N[d].z);
                    m.vertNPre(pc, C[c], N[c].x, N[c].y, N[c].z);
                }
            }
        });
    }
    // Alcatraz at the heightfield's own 4 m spacing, so the ground you see is the ground you ride
    {
        const float S4 = 4.f;
        int ax = (int)((AZB_X1 - AZB_X0) / S4), az = (int)((AZB_Z1 - AZB_Z0) / S4);
        std::vector<float> H4((size_t)(ax + 1) * (az + 1));
        for (int j = 0; j <= az; j++)
            for (int i = 0; i <= ax; i++) H4[(size_t)j * (ax + 1) + i] = terrainRaw(AZB_X0 + i * S4, AZB_Z0 + j * S4);
        auto at = [&](int i, int j) { return H4[(size_t)std::clamp(j, 0, az) * (ax + 1) + std::clamp(i, 0, ax)]; };
        std::vector<Color> C4(H4.size());
        std::vector<QNrm> N4(H4.size());
        for (int j = 0; j <= az; j++)
            for (int i = 0; i <= ax; i++) {
                float hx = at(i + 1, j) - at(i - 1, j), hz = at(i, j + 1) - at(i, j - 1);
                float x = AZB_X0 + i * S4, z = AZB_Z0 + j * S4;
                C4[(size_t)j * (ax + 1) + i] = groundColor(*this, x, z, at(i, j), sqrtf(hx * hx + hz * hz) / (2 * S4));
                N4[(size_t)j * (ax + 1) + i] = quantNormal(-hx / (2 * S4), 1.f, -hz / (2 * S4));
            }
        for (int j = 0; j < az; j++)
            for (int i = 0; i < ax; i++) {
                size_t a = (size_t)j * (ax + 1) + i, b = a + 1, c = a + ax + 1, d = c + 1;
                if (std::max(std::max(H4[a], H4[b]), std::max(H4[c], H4[d])) < SEABED_MIN) continue;
                float x0 = AZB_X0 + i * S4, z0 = AZB_Z0 + j * S4;
                MeshBuilder& m = mb(x0 + S4 / 2, z0 + S4 / 2);
                Vector3 pa = {x0, H4[a], z0}, pb = {x0 + S4, H4[b], z0}, pc = {x0, H4[c], z0 + S4}, pd = {x0 + S4, H4[d], z0 + S4};
                m.vertNPre(pa, C4[a], N4[a].x, N4[a].y, N4[a].z);
                m.vertNPre(pb, C4[b], N4[b].x, N4[b].y, N4[b].z);
                m.vertNPre(pd, C4[d], N4[d].x, N4[d].y, N4[d].z);
                m.vertNPre(pa, C4[a], N4[a].x, N4[a].y, N4[a].z);
                m.vertNPre(pd, C4[d], N4[d].x, N4[d].y, N4[d].z);
                m.vertNPre(pc, C4[c], N4[c].x, N4[c].y, N4[c].z);
            }
    }
    // detailed ground around Menlo Park
    {
        const float S2 = 10.f, X0 = MX0 - 390, Z0 = MZ0 - 390;
        int mx = (int)((MX1 - MX0 + 780) / S2), mz = (int)((MZ1 - MZ0 + 780) / S2);
        std::vector<float> H2((size_t)(mx + 1) * (mz + 1));
        std::vector<Color> C2(H2.size());
        std::vector<QNrm> N2(H2.size());
        parallelFor(mz + 1, [&](int j) {
            float z = Z0 + j * S2;
            float* hRow = &H2[(size_t)j * (mx + 1)];
            for (int i = 0; i <= mx; i++) hRow[i] = terrainRaw(X0 + i * S2, z);
        });
        parallelFor(mz + 1, [&](int j) {
            float z = Z0 + j * S2;
            size_t row = (size_t)j * (mx + 1);
            size_t rowP = (size_t)std::min(j + 1, mz) * (mx + 1);
            size_t rowM = (size_t)std::max(j - 1, 0) * (mx + 1);
            for (int i = 0; i <= mx; i++) {
                size_t k = row + i;
                float hx = H2[row + std::min(i + 1, mx)] - H2[row + std::max(i - 1, 0)];
                float hz = H2[rowP + i] - H2[rowM + i];
                C2[k] = groundColor(*this, X0 + i * S2, z, H2[k], sqrtf(hx * hx + hz * hz) / (2 * S2));
                N2[k] = quantNormal(-hx / (2 * S2), 1.f, -hz / (2 * S2));
            }
        });
        int cxMin = (int)floorf((X0 + S2 * 0.5f - WX0) / CHUNK);
        int cxMax = (int)floorf((X0 + (mx - 1) * S2 + S2 * 0.5f - WX0) / CHUNK);
        int czMin = (int)floorf((Z0 + S2 * 0.5f - WZ0) / CHUNK);
        int czMax = (int)floorf((Z0 + (mz - 1) * S2 + S2 * 0.5f - WZ0) / CHUNK);
        std::vector<CellJob> jobs2;
        for (int cz = czMin; cz <= czMax; cz++) {
            float bz0 = WZ0 + cz * CHUNK, bz1 = bz0 + CHUNK;
            int j0 = std::clamp((int)ceilf((bz0 - (Z0 + S2 * 0.5f)) / S2), 0, mz);
            int j1 = std::clamp((int)ceilf((bz1 - (Z0 + S2 * 0.5f)) / S2), 0, mz);
            while (j0 < mz && (int)floorf((Z0 + j0 * S2 + S2 * 0.5f - WZ0) / CHUNK) < cz) j0++;
            while (j0 > 0 && (int)floorf((Z0 + (j0 - 1) * S2 + S2 * 0.5f - WZ0) / CHUNK) >= cz) j0--;
            while (j1 < mz && (int)floorf((Z0 + j1 * S2 + S2 * 0.5f - WZ0) / CHUNK) <= cz) j1++;
            while (j1 > j0 && (int)floorf((Z0 + (j1 - 1) * S2 + S2 * 0.5f - WZ0) / CHUNK) > cz) j1--;
            if (j0 >= j1) continue;
            for (int cx = cxMin; cx <= cxMax; cx++) {
                float bx0 = WX0 + cx * CHUNK, bx1 = bx0 + CHUNK;
                int i0 = std::clamp((int)ceilf((bx0 - (X0 + S2 * 0.5f)) / S2), 0, mx);
                int i1 = std::clamp((int)ceilf((bx1 - (X0 + S2 * 0.5f)) / S2), 0, mx);
                while (i0 < mx && (int)floorf((X0 + i0 * S2 + S2 * 0.5f - WX0) / CHUNK) < cx) i0++;
                while (i0 > 0 && (int)floorf((X0 + (i0 - 1) * S2 + S2 * 0.5f - WX0) / CHUNK) >= cx) i0--;
                while (i1 < mx && (int)floorf((X0 + i1 * S2 + S2 * 0.5f - WX0) / CHUNK) <= cx) i1++;
                while (i1 > i0 && (int)floorf((X0 + (i1 - 1) * S2 + S2 * 0.5f - WX0) / CHUNK) > cx) i1--;
                if (i0 >= i1) continue;
                MeshBuilder* m = &mb(X0 + i0 * S2 + S2 * 0.5f, Z0 + j0 * S2 + S2 * 0.5f);
                jobs2.push_back({m, i0, i1, j0, j1, (size_t)(i1 - i0) * (j1 - j0)});
            }
        }
        parallelJobs(jobs2.size(), [&](size_t k) {
            const CellJob& jb = jobs2[k];
            MeshBuilder& m = *jb.m;
            m.v.reserve(m.v.size() + jb.quads * 18);
            for (int j = jb.j0; j < jb.j1; j++) {
                float z0 = Z0 + j * S2;
                for (int i = jb.i0; i < jb.i1; i++) {
                    size_t a = (size_t)j * (mx + 1) + i, b = a + 1, c = a + mx + 1, d = c + 1;
                    float x0 = X0 + i * S2;
                    Vector3 pa = {x0, H2[a], z0}, pb = {x0 + S2, H2[b], z0}, pc = {x0, H2[c], z0 + S2}, pd = {x0 + S2, H2[d], z0 + S2};
                    m.vertNPre(pa, C2[a], N2[a].x, N2[a].y, N2[a].z);
                    m.vertNPre(pb, C2[b], N2[b].x, N2[b].y, N2[b].z);
                    m.vertNPre(pd, C2[d], N2[d].x, N2[d].y, N2[d].z);
                    m.vertNPre(pa, C2[a], N2[a].x, N2[a].y, N2[a].z);
                    m.vertNPre(pd, C2[d], N2[d].x, N2[d].y, N2[d].z);
                    m.vertNPre(pc, C2[c], N2[c].x, N2[c].y, N2[c].z);
                }
            }
        });
    }
    // the deep bay floor under everything, below the deepest seabed
    mbKey(900020).quad({-40000, -14.5f, -40000}, {40000, -14.5f, -40000}, {40000, -14.5f, 40000}, {-40000, -14.5f, 40000}, col(150, 140, 112, M_GROUND));
    // the sea, at y = 0 and animated by the shader. Not one big quad: every vertex carries the depth of the seabed
    // under it in its red channel (SEA_D0..SEA_D1 metres over 0..255), so the shader can let the water thin out to
    // nothing where it meets the sand, and wash up and down the beach, instead of starting at a hard line where the
    // surface cuts the ground. The mesh follows the ground mesh's own triangles, so the depth interpolates exactly as
    // the ground's height does. Cells of 10 m along the shore, fans of 16 x 16 cells over the deep water (their sides
    // next to a shore block split at every cell so the two meet without cracks), nothing over dry land, and strips
    // out to the edge of the world around the heightfield.
    {
        constexpr int BL = 16;
        constexpr float FAR_XZ = 40000.f, DEEP = 3.f, DRY = 0.05f;
        auto code = [&](float depth) {
            float u = (clampf(depth, SEA_D0, SEA_D1) - SEA_D0) / (SEA_D1 - SEA_D0);
            return col((int)(u * 255.f + 0.5f), 78, 98, M_SEA);
        };
        auto hAt = [&](int i, int j) { return H[(size_t)j * (nx + 1) + i]; };
        auto X = [&](int i) { return WX0 + i * S; };
        auto Z = [&](int j) { return WZ0 + j * S; };
        Color deepC = code(SEA_D1);
        int bx = (nx + BL - 1) / BL, bz = (nz + BL - 1) / BL;
        enum { DEEP_B, SHORE_B, LAND_B };
        std::vector<unsigned char> kind((size_t)bx * bz);
        for (int bj = 0; bj < bz; bj++)
            for (int bi = 0; bi < bx; bi++) {
                float lo = 1e9f, hi = -1e9f;
                for (int j = bj * BL; j <= std::min(bj * BL + BL, nz); j++)
                    for (int i = bi * BL; i <= std::min(bi * BL + BL, nx); i++) { lo = std::min(lo, hAt(i, j)); hi = std::max(hi, hAt(i, j)); }
                kind[(size_t)bj * bx + bi] = hi < -DEEP ? DEEP_B : lo > DRY ? LAND_B : SHORE_B;
            }
        auto kindAt = [&](int bi, int bj) { return bi < 0 || bj < 0 || bi >= bx || bj >= bz ? -1 : (int)kind[(size_t)bj * bx + bi]; };
        // a quad a b d c (the ground mesh's winding), split a-b-d, a-d-c
        auto cell = [&](Vector3 a, Vector3 b, Vector3 d, Vector3 c, Color ka, Color kb, Color kd, Color kc) {
            waterB.vert(a, ka); waterB.vert(b, kb); waterB.vert(d, kd);
            waterB.vert(a, ka); waterB.vert(d, kd); waterB.vert(c, kc);
        };
        for (int bj = 0; bj < bz; bj++)
            for (int bi = 0; bi < bx; bi++) {
                int k = kind[(size_t)bj * bx + bi];
                int i0 = bi * BL, i1 = std::min(i0 + BL, nx), j0 = bj * BL, j1 = std::min(j0 + BL, nz);
                if (k == LAND_B) continue;
                if (k == SHORE_B) {
                    for (int j = j0; j < j1; j++)
                        for (int i = i0; i < i1; i++) {
                            float ha = hAt(i, j), hb = hAt(i + 1, j), hc = hAt(i, j + 1), hd = hAt(i + 1, j + 1);
                            if (std::min(std::min(ha, hb), std::min(hc, hd)) > DRY) continue;
                            cell({X(i), 0, Z(j)}, {X(i + 1), 0, Z(j)}, {X(i + 1), 0, Z(j + 1)}, {X(i), 0, Z(j + 1)},
                                 code(-ha), code(-hb), code(-hd), code(-hc));
                        }
                    continue;
                }
                // deep: a fan from the middle to the rim, the rim split into cells on the sides that meet a shore block
                std::vector<Vector3> rim;
                auto side = [&](int ia, int ja, int ib, int jb, int nbi, int nbj) {   // from (ia,ja) towards (ib,jb), excluding the end
                    bool split = kindAt(nbi, nbj) == SHORE_B;
                    int steps = std::max(abs(ib - ia), abs(jb - ja));
                    int di = (ib > ia) - (ib < ia), dj = (jb > ja) - (jb < ja);
                    if (!split) { rim.push_back({X(ia), 0, Z(ja)}); return; }
                    for (int s = 0; s < steps; s++) rim.push_back({X(ia + di * s), 0, Z(ja + dj * s)});
                };
                side(i0, j0, i1, j0, bi, bj - 1);   // north, west to east
                side(i1, j0, i1, j1, bi + 1, bj);   // east, north to south
                side(i1, j1, i0, j1, bi, bj + 1);   // south, east to west
                side(i0, j1, i0, j0, bi - 1, bj);   // west, south to north
                Vector3 mid = {(X(i0) + X(i1)) / 2, 0, (Z(j0) + Z(j1)) / 2};
                for (size_t r = 0; r < rim.size(); r++) {
                    waterB.vert(mid, deepC);
                    waterB.vert(rim[r], deepC);
                    waterB.vert(rim[(r + 1) % rim.size()], deepC);
                }
            }
        // out to the edge of the world: a strip off every rim segment (the same ones the blocks end on), and the corners
        float xa = X(0), xb = X(nx), za = Z(0), zb = Z(nz), F = FAR_XZ;
        for (int bi = 0; bi < bx; bi++) {
            int k = kind[(size_t)bi], k2 = kind[(size_t)(bz - 1) * bx + bi];
            int i0 = bi * BL, i1 = std::min(i0 + BL, nx);
            for (int i = i0; i < i1; i += (k == SHORE_B ? 1 : BL))
                cell({X(i), 0, -F}, {X(std::min(i + (k == SHORE_B ? 1 : BL), i1)), 0, -F}, {X(std::min(i + (k == SHORE_B ? 1 : BL), i1)), 0, za}, {X(i), 0, za}, deepC, deepC, deepC, deepC);
            for (int i = i0; i < i1; i += (k2 == SHORE_B ? 1 : BL))
                cell({X(i), 0, zb}, {X(std::min(i + (k2 == SHORE_B ? 1 : BL), i1)), 0, zb}, {X(std::min(i + (k2 == SHORE_B ? 1 : BL), i1)), 0, F}, {X(i), 0, F}, deepC, deepC, deepC, deepC);
        }
        for (int bj = 0; bj < bz; bj++) {
            int k = kind[(size_t)bj * bx], k2 = kind[(size_t)bj * bx + bx - 1];
            int j0 = bj * BL, j1 = std::min(j0 + BL, nz);
            for (int j = j0; j < j1; j += (k == SHORE_B ? 1 : BL))
                cell({-F, 0, Z(j)}, {xa, 0, Z(j)}, {xa, 0, Z(std::min(j + (k == SHORE_B ? 1 : BL), j1))}, {-F, 0, Z(std::min(j + (k == SHORE_B ? 1 : BL), j1))}, deepC, deepC, deepC, deepC);
            for (int j = j0; j < j1; j += (k2 == SHORE_B ? 1 : BL))
                cell({xb, 0, Z(j)}, {F, 0, Z(j)}, {F, 0, Z(std::min(j + (k2 == SHORE_B ? 1 : BL), j1))}, {xb, 0, Z(std::min(j + (k2 == SHORE_B ? 1 : BL), j1))}, deepC, deepC, deepC, deepC);
        }
        cell({-F, 0, -F}, {xa, 0, -F}, {xa, 0, za}, {-F, 0, za}, deepC, deepC, deepC, deepC);
        cell({xb, 0, -F}, {F, 0, -F}, {F, 0, za}, {xb, 0, za}, deepC, deepC, deepC, deepC);
        cell({-F, 0, zb}, {xa, 0, zb}, {xa, 0, F}, {-F, 0, F}, deepC, deepC, deepC, deepC);
        cell({xb, 0, zb}, {F, 0, zb}, {F, 0, F}, {xb, 0, F}, deepC, deepC, deepC, deepC);
    }
}

// ---------------------------------------------------------------- distant mountains
// A coarse mesh straight from the terrain function, covering everything outside the
// detailed heightfield so the Peninsula, East Bay and Marin mountains frame the horizon.
void World::buildBackdrop() {
    const float S = 80.f, X0 = -16000, X1 = 20000, Z0 = -16000, Z1 = 16000;
    int nx = (int)((X1 - X0) / S), nz = (int)((Z1 - Z0) / S);
    std::vector<float> H((size_t)(nx + 1) * (nz + 1));
    std::vector<Color> C(H.size());
    std::vector<QNrm> N(H.size());
    parallelFor(nz + 1, [&](int j) {
        float z = Z0 + j * S;
        bool zIn = z > WZ0 + S && z < WZ1 - S;
        float* hRow = &H[(size_t)j * (nx + 1)];
        for (int i = 0; i <= nx; i++) {
            float x = X0 + i * S;
            bool inside = zIn && x > WX0 + S && x < WX1 - S;
            hRow[i] = inside ? terrain(x, z) : terrainRaw(x, z);
        }
    });
    parallelFor(nz + 1, [&](int j) {
        float z = Z0 + j * S;
        size_t row = (size_t)j * (nx + 1);
        size_t rowP = (size_t)std::min(j + 1, nz) * (nx + 1);
        size_t rowM = (size_t)std::max(j - 1, 0) * (nx + 1);
        for (int i = 0; i <= nx; i++) {
            size_t k = row + i;
            float hx = H[row + std::min(i + 1, nx)] - H[row + std::max(i - 1, 0)];
            float hz = H[rowP + i] - H[rowM + i];
            C[k] = groundColor(*this, X0 + i * S, z, H[k], sqrtf(hx * hx + hz * hz) / (2 * S));
            N[k] = quantNormal(-hx / (2 * S), 1.f, -hz / (2 * S));
        }
    });
    struct BackJob { MeshBuilder* m; int i0, i1, j0, j1; size_t quads; };
    std::vector<BackJob> jobs;
    auto skipQuad = [&](float x0, float z0) {
        if (x0 >= WX0 && x0 + S <= WX1 && z0 >= WZ0 && z0 + S <= WZ1) return true;
        if (x0 >= MX0 - 390 && x0 + S <= MX1 + 390 && z0 >= MZ0 - 390 && z0 + S <= MZ1 + 390) return true;
        return false;
    };
    for (int cj = 0; cj * 25 < nz; cj++) {
        int j0 = cj * 25, j1 = std::min(j0 + 25, nz);
        for (int ci = 0; ci * 25 < nx; ci++) {
            int i0 = ci * 25, i1 = std::min(i0 + 25, nx);
            size_t qcnt = 0;
            for (int j = j0; j < j1; j++) {
                float z0 = Z0 + j * S;
                for (int i = i0; i < i1; i++) {
                    if (skipQuad(X0 + i * S, z0)) continue;
                    size_t a = (size_t)j * (nx + 1) + i, b = a + 1, c = a + nx + 1, d = c + 1;
                    if (std::max(std::max(H[a], H[b]), std::max(H[c], H[d])) < SEABED_MIN) continue;
                    qcnt++;
                }
            }
            if (qcnt > 0) {
                MeshBuilder* m = &mbKey(800000 + cj * 1000 + ci);
                jobs.push_back({m, i0, i1, j0, j1, qcnt});
            }
        }
    }
    parallelJobs(jobs.size(), [&](size_t k) {
        const BackJob& jb = jobs[k];
        MeshBuilder& m = *jb.m;
        m.v.reserve(m.v.size() + jb.quads * 18);
        for (int j = jb.j0; j < jb.j1; j++) {
            float z0 = Z0 + j * S;
            for (int i = jb.i0; i < jb.i1; i++) {
                float x0 = X0 + i * S;
                if (skipQuad(x0, z0)) continue;
                size_t a = (size_t)j * (nx + 1) + i, b = a + 1, c = a + nx + 1, d = c + 1;
                if (std::max(std::max(H[a], H[b]), std::max(H[c], H[d])) < SEABED_MIN) continue;
                Vector3 pa = {x0, H[a], z0}, pb = {x0 + S, H[b], z0}, pc = {x0, H[c], z0 + S}, pd = {x0 + S, H[d], z0 + S};
                m.vertNPre(pa, C[a], N[a].x, N[a].y, N[a].z);
                m.vertNPre(pb, C[b], N[b].x, N[b].y, N[b].z);
                m.vertNPre(pd, C[d], N[d].x, N[d].y, N[d].z);
                m.vertNPre(pa, C[a], N[a].x, N[a].y, N[a].z);
                m.vertNPre(pd, C[d], N[d].x, N[d].y, N[d].z);
                m.vertNPre(pc, C[c], N[c].x, N[c].y, N[c].z);
            }
        }
    });
}

// ---------------------------------------------------------------- minimap image
static void fillRect(Color* px, int W, int H, int x0, int y0, int x1, int y1, Color c) {
    x0 = std::max(x0, 0); y0 = std::max(y0, 0); x1 = std::min(x1, W - 1); y1 = std::min(y1, H - 1);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) px[y * W + x] = c;
}

constexpr float MAP_X0 = -1700, MAP_Z0 = -3300, MAP_RES = 4.f;

void World::buildMap() {
    buildMapImage(mapImg, MAP_X0, MAP_Z0, 4800, 2600, MAP_RES);
    buildMapImage(mapImg2, 1000, 8500, 3900, 11000, 4.f);
}

void World::buildMapImage(Image& img, float X0, float Z0, float X1, float Z1, float RES) {
    int W = (int)((X1 - X0) / RES), H = (int)((Z1 - Z0) / RES);
    Color* px = (Color*)MemAlloc(W * H * sizeof(Color));
    parallelFor(H, [&](int y) {
        float wz = Z0 + y * RES;
        Color* row = px + (size_t)y * W;
        for (int x = 0; x < W; x++) {
            float wx = X0 + x * RES;
            float h = terrain(wx, wz);
            Color c;
            if (h < 0.15f) c = mixC(Color{70, 130, 170, 255}, Color{40, 90, 135, 255}, clampf(-h / 10.f, 0, 1));
            else {
                Color g = groundColor(*this, wx, wz, h, 0);
                g = scaleC(g, 1.15f);
                g = scaleC(g, 0.85f + 0.15f * clampf(h / 120.f, 0, 1) + 0.0f);
                c = Color{g.r, g.g, g.b, 255};
                if (h > 40) c = scaleC(c, 1.0f + 0.002f * ((int)h % 20 < 2 ? -30 : 0)); // faint contour lines
            }
            row[x] = c;
        }
    });
    auto toPx = [&](float wx, float wz, int& x, int& y) { x = (int)((wx - X0) / RES); y = (int)((wz - Z0) / RES); };
    Color road = {245, 245, 240, 255};
    for (const Grid* g : {&sf, &oak, &mp})
        for (int j = 0; j < g->nj; j++)
            for (int i = 0; i < g->ni; i++)
                for (int d = 0; d < 4; d += 2) {
                    if (!g->edge(i, j, d)) continue;
                    Vector2 a = g->node(i, j), b = g->node(i + DI[d], j + DJ[d]);
                    int x0, y0, x1, y1;
                    toPx(std::min(a.x, b.x) - g->roadHalf, std::min(a.y, b.y) - g->roadHalf, x0, y0);
                    toPx(std::max(a.x, b.x) + g->roadHalf, std::max(a.y, b.y) + g->roadHalf, x1, y1);
                    fillRect(px, W, H, x0, y0, x1, y1, road);
                }
    for (int k = 0; k <= 400; k++) { // Market Street
        float t = k / 400.f;
        int x, y;
        toPx(lerpf(MK_AX, MK_BX, t), lerpf(MK_AZ, MK_BZ, t), x, y);
        fillRect(px, W, H, x - 2, y - 2, x + 2, y + 2, road);
    }
    for (auto& p : plats) {
        Color c;
        if (p.kind == PK_BUILDING) c = {150, 145, 140, 255};
        else if (p.kind == PK_DECK) c = (p.x0 < -1000) ? Color{205, 70, 50, 255} : Color{170, 175, 180, 255};
        else if (p.kind == PK_PIER) c = {175, 160, 135, 255};
        else continue;
        int x0, y0, x1, y1;
        toPx(p.x0, p.z0, x0, y0);
        toPx(p.x1, p.z1, x1, y1);
        fillRect(px, W, H, x0, y0, x1, y1, c);
    }
    for (auto& P : tramPaths) // Muni Metro lines in red
        for (size_t k = 0; k + 1 < P.p.size(); k++)
            for (int s = 0; s <= 200; s++) {
                int x, y;
                toPx(lerpf(P.p[k].x, P.p[k + 1].x, s / 200.f), lerpf(P.p[k].y, P.p[k + 1].y, s / 200.f), x, y);
                fillRect(px, W, H, x - 1, y - 1, x, y, {205, 40, 50, 255});
            }
    for (auto& P : cablePaths)
        for (int s = 0; s <= 200; s++) {
            int x, y;
            toPx(lerpf(P.p[0].x, P.p[1].x, s / 200.f), lerpf(P.p[0].y, P.p[1].y, s / 200.f), x, y);
            fillRect(px, W, H, x - 1, y - 1, x, y, {130, 70, 40, 255});
        }
    for (float s = 0; s < railLen(); s += 3) { // Caltrain
        Vector3 p = trackPoint(s, 0, nullptr);
        int x, y;
        toPx(p.x, p.z, x, y);
        fillRect(px, W, H, x - 1, y - 1, x + 1, y + 1, ((int)(s / 30) % 2) ? Color{60, 60, 66, 255} : Color{220, 220, 220, 255});
    }
    for (auto& st : stations) {
        Vector3 p = trackPoint(st.s, 0, nullptr);
        int x, y;
        toPx(p.x, p.z, x, y);
        fillRect(px, W, H, x - 4, y - 18, x + 4, y + 18, {200, 40, 50, 255});
    }
    img.data = px;
    img.width = W;
    img.height = H;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
}

// ---------------------------------------------------------------- mesh chunks

MeshBuilder& World::mb(float x, float z) {
    int cx = (int)floorf((x - WX0) / CHUNK), cz = (int)floorf((z - WZ0) / CHUNK);
    int key = cz * 1000 + cx;
    MeshBuilder& b = builders[key + layer * LAYER_STRIDE];
    // foliage built through this cell keeps its leaves as sources to mesh near the camera (World::updateFoliage),
    // with a stand-in for the far layer
    b.leafSrc = &leafScratch[key];
    b.detailB = keepFoliageMesh ? &builders[key + LAYER_DETAIL * LAYER_STRIDE] : nullptr;
    b.farB = &builders[key + LAYER_FAR * LAYER_STRIDE];
    return b;
}

void World::planFoliage() {
    std::vector<int> keys;
    for (auto& kv : leafScratch)
        if (!kv.second.empty()) keys.push_back(kv.first);
    std::sort(keys.begin(), keys.end());
    leafSrcs.clear(); folCells.clear(); folPieces.clear(); folCellAt.clear();
    for (int key : keys) {
        const std::vector<LeafSrc>& src = leafScratch[key];
        FoliageCell fc;
        fc.key = key;
        fc.c0 = {WX0 + (key % 1000) * CHUNK, WZ0 + (key / 1000) * CHUNK};
        fc.c1 = {fc.c0.x + CHUNK, fc.c0.y + CHUNK};
        fc.p0 = (int)folPieces.size();
        int first = (int)leafSrcs.size();
        leafSrcs.insert(leafSrcs.end(), src.begin(), src.end());
        // consecutive canopies (one yard, one street) up to FOLIAGE_PIECE vertices a piece
        for (int s0 = first; s0 < (int)leafSrcs.size();) {
            FoliagePiece p;
            p.cell = (int)folCells.size();
            p.s0 = s0;
            p.verts = 0;
            p.mn = {1e9f, 1e9f, 1e9f};
            p.mx = {-1e9f, -1e9f, -1e9f};
            int s1 = s0;
            for (; s1 < (int)leafSrcs.size() && (s1 == s0 || p.verts + leafSrcs[s1].verts() <= FOLIAGE_PIECE); s1++) {
                const LeafSrc& l = leafSrcs[s1];
                p.verts += l.verts();
                float m = l.len * 1.3f;   // a leaf reaches past the cloud's radius by up to its (scaled) length
                Vector3 e = {l.rad.x + m, l.rad.y + m, l.rad.z + m};
                p.mn = Vector3Min(p.mn, Vector3Subtract(l.c, e));
                p.mx = Vector3Max(p.mx, Vector3Add(l.c, e));
            }
            p.s1 = s1;
            folPieces.push_back(p);
            s0 = s1;
        }
        fc.np = (int)folPieces.size() - fc.p0;
        folCellAt[key] = (int)folCells.size();
        folCells.push_back(fc);
    }
    leafScratch.clear();
    for (auto& kv : builders) kv.second.leafSrc = nullptr;
}

void World::meshFoliage(const FoliagePiece& p, MeshBuilder& out) const {
    out.v.reserve(p.verts * 3);
    for (int s = p.s0; s < p.s1; s++) out.leafCloud(leafSrcs[s]);
}

// distance in the ground plane from (x, z) to a box
static float boxDist2(Vector2 c0, Vector2 c1, float x, float z) {
    float dx = std::max(std::max(c0.x - x, 0.f), x - c1.x), dz = std::max(std::max(c0.y - z, 0.f), z - c1.y);
    return sqrtf(dx * dx + dz * dz);
}

void World::foliagePlan(Vector3 cam, Vector3 player, std::vector<int>& load, std::vector<int>& drop) const {
    load.clear(); drop.clear();
    std::vector<std::pair<std::pair<float, float>, int>> want;
    for (const FoliageCell& c : folCells) {
        float d = std::min(boxDist2(c.c0, c.c1, cam.x, cam.z), boxDist2(c.c0, c.c1, player.x, player.z));
        if (d > FOLIAGE_DROP) {
            for (int i = c.p0; i < c.p0 + c.np; i++)
                if (folPieces[i].state) drop.push_back(i);
        } else if (d < FOLIAGE_LOAD) {
            // a cell shows its leaves only once all of them are in: finish the nearest cell first, nearest piece first
            for (int i = c.p0; i < c.p0 + c.np; i++) {
                const FoliagePiece& p = folPieces[i];
                Vector2 a = {p.mn.x, p.mn.z}, b = {p.mx.x, p.mx.z};
                float dp = std::min(boxDist2(a, b, cam.x, cam.z), boxDist2(a, b, player.x, player.z));
                want.push_back({{d, dp}, i});
            }
        }
    }
    std::sort(want.begin(), want.end());
    for (auto& w : want) load.push_back(w.second);
}


// GPU vertex: position, normal (xyz + "explicit" flag), color (alpha = material), and the bare ground height
// under the vertex, which the shader uses for contact shadow where walls, trunks and poles meet the ground.
struct GVert { float x, y, z; signed char n[4]; unsigned char c[4]; float gy; };
static_assert(sizeof(GVert) == 24, "packed vertex");

// A chunk ready for the GPU: each distinct vertex once plus an index list, in two buffers: position + color (all
// the far pass and the shadow maps need) and normal + height above the bare ground (near pass only).
// Packed layout (20 bytes a vertex): position as whole 1/1024 m steps from the chunk's origin in 64 bits (x and z
// 21 bits each, y 22), color; normal, height above ground as a half float. Every chunk rounds to the same grid, so
// an edge two chunks share stays shared. A chunk too big for that (the bay floor, the water) keeps floats (24).
constexpr float QS = 1.f / 1024.f;
constexpr long QXZ_MAX = (1l << 21) - 1, QY_MAX = (1l << 22) - 1;
struct QA { uint32_t p[2]; unsigned char c[4]; };
struct QB { signed char n[4]; uint16_t h, pad; };
struct QV { QA a; QB b; };
struct PC { float x, y, z; unsigned char c[4]; };
struct NG { signed char n[4]; float h; };
struct FV { PC a; NG b; };
static_assert(sizeof(QV) == 20 && sizeof(FV) == 24, "packed vertex");
struct Baked { Chunk ch; BigVec<unsigned char> a, b, idx; size_t in = 0, verts = 0; };

// Per-worker reusable scratch buffers so bakeChunk() avoids thousands of mmap/munmap syscalls across chunks.
struct BakeKey { uint64_t k; uint32_t i; int z; };
struct BakeScratch {
    BigVec<GVert> g;
    BigVec<BakeKey> keys, keysTmp;
    BigVec<Vector3> fa, fu;
    BigVec<uint32_t> table, idx;
    BigVec<QV> uniqQ;
    BigVec<FV> uniqF;
};

// Fill in normals: explicit/analytical ones are kept, SMOOTH_FLAT takes the triangle face normal directly, and the
// rest are averaged over the triangles meeting at each corner whose faces bend less than the smoothing angle.
static void bakeVerts(const World& w, const MeshBuilder& b, BakeScratch& sc, Vector3& mnOut, Vector3& mxOut) {
    size_t n = b.count() / 3 * 3;
    BigVec<GVert>& out = sc.g;
    out.resize(n);
    mnOut = {1e9f, 1e9f, 1e9f};
    mxOut = {-1e9f, -1e9f, -1e9f};
    if (n == 0) return;
    BigVec<BakeKey>& keys = sc.keys;
    keys.clear();
    int lo[3] = {INT_MAX, INT_MAX, INT_MAX}, hi[3] = {INT_MIN, INT_MIN, INT_MIN};
    // 16-entry direct-mapped (x, z) ground height cache backed by fast inline terrainRaw()
    float fcx[16], fcz[16], fch[16];
    for (int k = 0; k < 16; k++) fcx[k] = NAN;
    auto fastFloor = [](float f) -> int { int i = (int)f; return i - (f < (float)i); };
    auto fastGroundH = [&](float x, float z) {
        int slot = (fastFloor(x * 2.f) ^ fastFloor(z * 2.f)) & 15;
        if (fcx[slot] == x && fcz[slot] == z) return fch[slot];
        float h = terrainRawInline(w, x, z);
        fcx[slot] = x; fcz[slot] = z; fch[slot] = h;
        return h;
    };
    auto fastRound500 = [](float f) -> int {
        float s = f * 500.f;
        return (int)(s + (s >= 0.f ? 0.5f : -0.5f));
    };

    size_t rc = 0, rn = 0;
    uint32_t cEnd = b.c[0].end, nEnd = b.n[0].end;
    unsigned char ccur[4];
    signed char ncur[4];
    memcpy(ccur, b.c[0].d, 4);
    memcpy(ncur, b.n[0].d, 4);
    float mnx = 1e9f, mny = 1e9f, mnz = 1e9f, mxx = -1e9f, mxy = -1e9f, mxz = -1e9f;
    const float* vp = b.v.data();
    GVert* gp = out.data();
    bool anyFlat = false;
    for (size_t i = 0; i < n; i++) {
        if (i >= cEnd) {
            do { rc++; } while (b.c[rc].end <= i);
            cEnd = b.c[rc].end;
            memcpy(ccur, b.c[rc].d, 4);
        }
        if (i >= nEnd) {
            do { rn++; } while (b.n[rn].end <= i);
            nEnd = b.n[rn].end;
            memcpy(ncur, b.n[rn].d, 4);
        }
        GVert& g = gp[i];
        float vx = vp[i * 3], vy = vp[i * 3 + 1], vz = vp[i * 3 + 2];
        g.x = vx; g.y = vy; g.z = vz;
        mnx = std::min(mnx, vx); mxx = std::max(mxx, vx);
        mny = std::min(mny, vy); mxy = std::max(mxy, vy);
        mnz = std::min(mnz, vz); mxz = std::max(mxz, vz);
        memcpy(g.c, ccur, 4);
        memcpy(g.n, ncur, 4);
        signed char mode = ncur[3];
        if (mode == NRM_EXPLICIT) { g.gy = vy - 100.f; continue; }   // terrain, foliage: no contact shadow
        if (mode == NRM_GIVEN_AO) {                                 // analytical normal + contact shadow, no sort
            g.n[3] = 0;
            g.gy = fastGroundH(vx, vz);
            continue;
        }
        if (mode == SMOOTH_FLAT) { anyFlat = true; continue; }      // orthogonal faces: unit face normal directly
        int p0 = fastRound500(vx), p1 = fastRound500(vy), p2 = fastRound500(vz);
        lo[0] = std::min(lo[0], p0); hi[0] = std::max(hi[0], p0);
        lo[1] = std::min(lo[1], p1); hi[1] = std::max(hi[1], p1);
        lo[2] = std::min(lo[2], p2); hi[2] = std::max(hi[2], p2);
        keys.push_back({(uint64_t)(uint32_t)p0 << 32 | (uint32_t)p1, (uint32_t)i, p2});
    }
    mnOut = {mnx, mny, mnz};
    mxOut = {mxx, mxy, mxz};
    bool hasSmooth = !keys.empty();
    if (!hasSmooth && !anyFlat) return;   // all normals explicit or analytical: nothing more to do
    if (!hasSmooth) {
        // Fast path: only SMOOTH_FLAT triangles need face normals
        for (size_t t = 0; t < n / 3; t++) {
            GVert* gt = gp + t * 3;
            signed char m0 = gt[0].n[3], m1 = gt[1].n[3], m2 = gt[2].n[3];
            if (m0 != SMOOTH_FLAT && m1 != SMOOTH_FLAT && m2 != SMOOTH_FLAT) continue;
            const float* p = vp + t * 9;
            float e1x = p[3] - p[0], e1y = p[4] - p[1], e1z = p[5] - p[2];
            float e2x = p[6] - p[0], e2y = p[7] - p[1], e2z = p[8] - p[2];
            float cx = e1y * e2z - e1z * e2y;
            float cy = e1z * e2x - e1x * e2z;
            float cz = e1x * e2y - e1y * e2x;
            float l2 = cx * cx + cy * cy + cz * cz;
            signed char qx = 0, qy = 126, qz = 0;
            if (l2 > 1e-18f) {
                float s = 126.f / sqrtf(l2);
                qx = (signed char)(cx * s); qy = (signed char)(cy * s); qz = (signed char)(cz * s);
            }
            if (m0 == SMOOTH_FLAT && m1 == SMOOTH_FLAT && m2 == SMOOTH_FLAT) {
                for (int k = 0; k < 3; k++) {
                    GVert& g = gt[k];
                    g.n[0] = qx; g.n[1] = qy; g.n[2] = qz; g.n[3] = 0;
                    g.gy = fastGroundH(g.x, g.z);
                }
            } else {
                for (int k = 0; k < 3; k++) {
                    GVert& g = gt[k];
                    if (g.n[3] == SMOOTH_FLAT) {
                        g.n[0] = qx; g.n[1] = qy; g.n[2] = qz; g.n[3] = 0;
                        g.gy = fastGroundH(g.x, g.z);
                    }
                }
            }
        }
        return;
    }
    sc.fa.resize(n / 3);
    sc.fu.resize(n / 3);
    auto needsFace = [&](const GVert& g) {
        signed char m = g.n[3];
        if (m == NRM_EXPLICIT) return false;
        if (m == SMOOTH_CRISP && (g.n[0] | g.n[1] | g.n[2]) != 0) return false; // already NRM_GIVEN_AO
        return true;
    };
    for (size_t t = 0; t < n / 3; t++) {
        GVert* gt = gp + t * 3;
        if (!needsFace(gt[0]) && !needsFace(gt[1]) && !needsFace(gt[2])) continue;
        const float* p = vp + t * 9;
        Vector3 e1 = {p[3] - p[0], p[4] - p[1], p[5] - p[2]}, e2 = {p[6] - p[0], p[7] - p[1], p[8] - p[2]};
        Vector3 c = Vector3CrossProduct(e1, e2);
        float l = Vector3Length(c);
        Vector3 fu_t = l > 1e-9f ? Vector3Scale(c, 1.f / l) : V3(0, 1, 0);
        signed char m0 = gt[0].n[3], m1 = gt[1].n[3], m2 = gt[2].n[3];
        if (m0 == SMOOTH_FLAT && m1 == SMOOTH_FLAT && m2 == SMOOTH_FLAT) {
            signed char qx = (signed char)(fu_t.x * 126), qy = (signed char)(fu_t.y * 126), qz = (signed char)(fu_t.z * 126);
            for (int k = 0; k < 3; k++) {
                GVert& g = gt[k];
                g.n[0] = qx; g.n[1] = qy; g.n[2] = qz; g.n[3] = 0;
                g.gy = fastGroundH(g.x, g.z);
            }
            continue;
        }
        sc.fa[t] = Vector3Scale(c, 0.5f);
        sc.fu[t] = fu_t;
        if (m0 == SMOOTH_FLAT || m1 == SMOOTH_FLAT || m2 == SMOOTH_FLAT) {
            signed char qx = (signed char)(fu_t.x * 126), qy = (signed char)(fu_t.y * 126), qz = (signed char)(fu_t.z * 126);
            for (int k = 0; k < 3; k++) {
                GVert& g = gt[k];
                if (g.n[3] == SMOOTH_FLAT) {
                    g.n[0] = qx; g.n[1] = qy; g.n[2] = qz; g.n[3] = 0;
                    g.gy = fastGroundH(g.x, g.z);
                }
            }
        }
    }
    BigVec<Vector3>& fa = sc.fa;
    BigVec<Vector3>& fu = sc.fu;
    // when the chunk's spans fit, k becomes x, y, z from its corner in one number: that orders the corners exactly
    // as comparing x, y, z in turn does, so the sort (and the order the normals are summed in) comes out the same
    int bits[3];
    for (int a = 0; a < 3; a++) {
        uint64_t span = (uint64_t)((int64_t)hi[a] - lo[a]);
        bits[a] = 0;
        while (span >> bits[a]) bits[a]++;
    }
    int totalBits = bits[0] + bits[1] + bits[2];
    if (totalBits <= 64) {
        for (BakeKey& q : keys) {
            uint64_t x = (uint64_t)((int64_t)(int)(q.k >> 32) - lo[0]), y = (uint64_t)((int64_t)(int)(uint32_t)q.k - lo[1]);
            uint64_t z = (uint64_t)((int64_t)q.z - lo[2]);
            q.k = (x << bits[1] << bits[2]) | (y << bits[2]) | z;
        }
        size_t kn = keys.size();
        if (kn < 256) {
            std::sort(keys.begin(), keys.end(), [](const BakeKey& a, const BakeKey& b) { return a.k < b.k; });
        } else if (totalBits > 0) {
            // O(N) 8-bit LSD radix sort: skips constant/zero byte passes and preserves exact sorted and tie order
            int nPasses = (totalBits + 7) / 8;
            uint32_t hist[8][256] = {};
            for (size_t i = 0; i < kn; i++) {
                uint64_t v = keys[i].k;
                for (int p = 0; p < nPasses; p++) hist[p][(v >> (p * 8)) & 0xFF]++;
            }
            sc.keysTmp.resize(kn);
            BakeKey* src = keys.data();
            BakeKey* dst = sc.keysTmp.data();
            for (int p = 0; p < nPasses; p++) {
                uint32_t* h = hist[p];
                bool skip = false;
                uint32_t sum = 0;
                for (int bkt = 0; bkt < 256; bkt++) {
                    uint32_t c = h[bkt];
                    if (c == kn) { skip = true; break; }
                    h[bkt] = sum;
                    sum += c;
                }
                if (skip) continue;
                int shift = p * 8;
                for (size_t i = 0; i < kn; i++) {
                    uint32_t bkt = (uint32_t)((src[i].k >> shift) & 0xFF);
                    dst[h[bkt]++] = src[i];
                }
                std::swap(src, dst);
            }
            if (src != keys.data()) keys.swap(sc.keysTmp);
        }
    } else {
        std::sort(keys.begin(), keys.end(), [](const BakeKey& a, const BakeKey& b) {
            int ax = (int)(a.k >> 32), bx = (int)(b.k >> 32), ay = (int)(uint32_t)a.k, by = (int)(uint32_t)b.k;
            return ax != bx ? ax < bx : ay != by ? ay < by : a.z < b.z;
        });
    }
    // ground height: one lookup, reused for corners at exactly the same x,z (nearly all of a group, often the next)
    float gx = out[keys[0].i].x, gz = out[keys[0].i].z, gh = fastGroundH(gx, gz);
    for (size_t s0 = 0; s0 < keys.size();) {
        size_t s1 = s0 + 1;
        while (s1 < keys.size() && keys[s1].k == keys[s0].k && keys[s1].z == keys[s0].z) s1++;
        bool big = s1 - s0 > 48;   // a fan of dozens of faces: not worth smoothing
        for (size_t a = s0; a < s1; a++) {
            if (a + 16 < keys.size()) {   // corners come in position order, so all over the arrays: fetch ahead
                uint32_t pi = keys[a + 16].i;
                __builtin_prefetch(&out[pi]);
                __builtin_prefetch(&fu[pi / 3]);
                __builtin_prefetch(&fa[pi / 3]);
            }
            GVert& g = out[keys[a].i];
            if (memcmp(&g.x, &gx, 4) || memcmp(&g.z, &gz, 4)) { gx = g.x; gz = g.z; gh = fastGroundH(gx, gz); }
            g.gy = gh;
        }
        for (size_t a = s0; a < s1; a++) {
            uint32_t vi = keys[a].i;
            Vector3 fv = fu[vi / 3], sum = fa[vi / 3];
            float th = out[vi].n[3] == SMOOTH_ORGANIC ? 0.26f : 0.82f;   // cos 75 / cos 35 degrees
            if (!big)
                for (size_t q = s0; q < s1; q++) {
                    uint32_t ui = keys[q].i;
                    if (ui / 3 == vi / 3) continue;
                    float d = Vector3DotProduct(fu[ui / 3], fv);
                    // faces are wound either way (no culling), so a face pointing back counts the other way round
                    if (fabsf(d) >= th) sum = Vector3Add(sum, Vector3Scale(fa[ui / 3], d < 0 ? -1.f : 1.f));
                }
            float l = Vector3Length(sum);
            Vector3 nn = l > 1e-9f ? Vector3Scale(sum, 1.f / l) : fv;
            if (Vector3DotProduct(nn, fv) < 0.2f) nn = fv;
            out[vi].n[0] = (signed char)(nn.x * 126); out[vi].n[1] = (signed char)(nn.y * 126); out[vi].n[2] = (signed char)(nn.z * 126);
            out[vi].n[3] = 0;
        }
        s0 = s1;
    }
}

static inline uint16_t toHalf(float f) {   // exact IEEE-754 round-to-nearest-even; tiny values flush to zero, huge ones clamp
    uint32_t u;
    memcpy(&u, &f, 4);
    uint32_t sign = (u >> 16) & 0x8000u;
    uint32_t mag = u & 0x7fffffffu;
    if (mag < 0x38800000u) return (uint16_t)sign;              // < 2^-14 (6.1035e-5)
    if (mag >= 0x477fe000u) return (uint16_t)(sign | 0x7bffu); // >= 65504.0
    uint32_t r = ((mag - 0x38000000u) + 0xfffu + ((mag >> 13) & 1u)) >> 13;
    return (uint16_t)(sign | r);
}

template <class V> static inline uint64_t hashVert(const V& v) {
    static_assert(sizeof(V) == 20 || sizeof(V) == 24, "QV or FV");
    uint64_t h = 0x9E3779B97F4A7C15ull;
    if constexpr (sizeof(V) == 20) {
        uint64_t w0, w1;
        uint32_t w2;
        memcpy(&w0, (const char*)&v, 8);
        memcpy(&w1, (const char*)&v + 8, 8);
        memcpy(&w2, (const char*)&v + 16, 4);
        h = (h ^ w0) * 0xff51afd7ed558ccdull; h ^= h >> 31;
        h = (h ^ w1) * 0xff51afd7ed558ccdull; h ^= h >> 31;
        h = (h ^ w2) * 0xff51afd7ed558ccdull; h ^= h >> 31;
    } else {
        uint64_t w0, w1, w2;
        memcpy(&w0, (const char*)&v, 8);
        memcpy(&w1, (const char*)&v + 8, 8);
        memcpy(&w2, (const char*)&v + 16, 8);
        h = (h ^ w0) * 0xff51afd7ed558ccdull; h ^= h >> 31;
        h = (h ^ w1) * 0xff51afd7ed558ccdull; h ^= h >> 31;
        h = (h ^ w2) * 0xff51afd7ed558ccdull; h ^= h >> 31;
    }
    return h;
}

template <class V> static inline bool eqVert(const V& a, const V& b) {
    static_assert(sizeof(V) == 20 || sizeof(V) == 24, "QV or FV");
    if constexpr (sizeof(V) == 20) {
        uint64_t a0, a1, b0, b1;
        uint32_t a2, b2;
        memcpy(&a0, (const char*)&a, 8); memcpy(&b0, (const char*)&b, 8);
        memcpy(&a1, (const char*)&a + 8, 8); memcpy(&b1, (const char*)&b + 8, 8);
        memcpy(&a2, (const char*)&a + 16, 4); memcpy(&b2, (const char*)&b + 16, 4);
        return ((a0 ^ b0) | (a1 ^ b1) | (uint64_t)(a2 ^ b2)) == 0;
    } else {
        uint64_t a0, a1, a2, b0, b1, b2;
        memcpy(&a0, (const char*)&a, 8); memcpy(&b0, (const char*)&b, 8);
        memcpy(&a1, (const char*)&a + 8, 8); memcpy(&b1, (const char*)&b + 8, 8);
        memcpy(&a2, (const char*)&a + 16, 8); memcpy(&b2, (const char*)&b + 16, 8);
        return ((a0 ^ b0) | (a1 ^ b1) | (a2 ^ b2)) == 0;
    }
}

// Merge identical vertices (open-addressing hash on the raw bytes), keeping first-seen order.
template <class V, class F>
static void dedup(size_t n, F get, BigVec<V>& uniq, BigVec<uint32_t>& idx, BigVec<uint32_t>& table) {
    size_t cap = 64;
    while (cap < n) cap <<= 1;
    table.resize(cap);
    memset(table.data(), 0xFF, cap * sizeof(uint32_t));
    uniq.clear();
    if (uniq.capacity() < n) uniq.reserve(n);
    idx.resize(n);
    size_t mask = cap - 1;
    // each vertex is made and hashed AHEAD steps before its lookup, and its slot fetched in the meantime (the
    // lookups themselves stay in order, so the result is the same)
    constexpr size_t AHEAD = 16;
    V ring[AHEAD];
    uint64_t rhash[AHEAD];
    auto make = [&](size_t i) {
        V& v = ring[i & (AHEAD - 1)];
        get(i, v);
        uint64_t h = hashVert(v);
        rhash[i & (AHEAD - 1)] = h;
        __builtin_prefetch(&table[h & mask]);
    };
    for (size_t i = 0; i < n && i < AHEAD; i++) make(i);
    uint32_t* tbl = table.data();
    uint32_t* idxp = idx.data();
    for (size_t i = 0; i < n; i++) {
        V v = ring[i & (AHEAD - 1)];
        uint64_t h = rhash[i & (AHEAD - 1)];
        if (i + AHEAD < n) make(i + AHEAD);
        if (uniq.size() * 4 >= cap * 3) {
            cap <<= 1;
            mask = cap - 1;
            table.resize(cap);
            tbl = table.data();
            memset(tbl, 0xFF, cap * sizeof(uint32_t));
            for (uint32_t u = 0; u < (uint32_t)uniq.size(); u++) {
                size_t rs = hashVert(uniq[u]) & mask;
                while (tbl[rs] != UINT32_MAX) rs = (rs + 1) & mask;
                tbl[rs] = u;
            }
        }
        size_t s = h & mask;
        while (tbl[s] != UINT32_MAX && !eqVert(uniq[tbl[s]], v)) s = (s + 1) & mask;
        if (tbl[s] == UINT32_MAX) { tbl[s] = (uint32_t)uniq.size(); uniq.push_back(v); }
        idxp[i] = tbl[s];
    }
}

// Runs on the worker threads: normals, then packing and dedup; frees the builder as soon as it is done with.
static void bakeChunk(const World& w, MeshBuilder& mb, Baked& out, BakeScratch& sc) {
    Chunk& ch = out.ch;
    bakeVerts(w, mb, sc, ch.mn, ch.mx);
    mb.release();
    const BigVec<GVert>& g = sc.g;
    out.in = g.size();
    long ox = lroundf(floorf(ch.mn.x * 1024.f)), oy = lroundf(floorf(ch.mn.y * 1024.f)), oz = lroundf(floorf(ch.mn.z * 1024.f));
    float orgX = ox * QS, orgY = oy * QS, orgZ = oz * QS;
    ch.packed = !g.empty() &&
                (ch.mx.x - orgX) * 1024.f + 0.5f < (float)(QXZ_MAX + 1) &&
                (ch.mx.y - orgY) * 1024.f + 0.5f < (float)(QY_MAX + 1) &&
                (ch.mx.z - orgZ) * 1024.f + 0.5f < (float)(QXZ_MAX + 1);
    auto split = [&](auto& uniq) {
        using VA = decltype(uniq[0].a);
        using VB = decltype(uniq[0].b);
        size_t nv = uniq.size();
        out.verts = nv;
        out.a.resize(nv * sizeof(VA));
        out.b.resize(nv * sizeof(VB));
        VA* pa = reinterpret_cast<VA*>(out.a.data());
        VB* pb = reinterpret_cast<VB*>(out.b.data());
        const auto* src = uniq.data();
        for (size_t i = 0; i < nv; i++) {
            pa[i] = src[i].a;
            pb[i] = src[i].b;
        }
    };
    const GVert* gp = g.data();
    if (ch.packed) {
        ch.org = {orgX, orgY, orgZ, 1};
        dedup<QV>(g.size(), [&](size_t i, QV& v) {
            const GVert& q = gp[i];
            uint32_t x = (uint32_t)((q.x - orgX) * 1024.f + 0.5f);
            uint32_t y = (uint32_t)((q.y - orgY) * 1024.f + 0.5f);
            uint32_t z = (uint32_t)((q.z - orgZ) * 1024.f + 0.5f);
            v.a.p[0] = x | (y & 0x7ffu) << 21;
            v.a.p[1] = z | (y >> 11) << 21;
            memcpy(v.a.c, q.c, 4);
            memcpy(v.b.n, q.n, 4);
            v.b.h = toHalf(q.y - q.gy);
            v.b.pad = 0;
        }, sc.uniqQ, sc.idx, sc.table);
        split(sc.uniqQ);
    } else {
        dedup<FV>(g.size(), [&](size_t i, FV& v) {
            const GVert& q = gp[i];
            v.a = {q.x, q.y, q.z, {q.c[0], q.c[1], q.c[2], q.c[3]}};
            v.b = {{q.n[0], q.n[1], q.n[2], q.n[3]}, q.y - q.gy};
        }, sc.uniqF, sc.idx, sc.table);
        split(sc.uniqF);
    }
    ch.count = (int)sc.idx.size();
    ch.idx32 = out.verts > 65536;
    if (ch.idx32) {
        out.idx.resize(sc.idx.size() * 4);
        memcpy(out.idx.data(), sc.idx.data(), out.idx.size());
    } else {
        size_t ni = sc.idx.size();
        out.idx.resize(ni * 2);
        uint16_t* dst = reinterpret_cast<uint16_t*>(out.idx.data());
        const uint32_t* src = sc.idx.data();
        for (size_t i = 0; i < ni; i++) dst[i] = (uint16_t)src[i];
    }
}

// locations raylib binds by name: 0 vertexPosition, 1 vertexTexCoord (height above ground here), 2 vertexNormal,
// 3 vertexColor; the shaders take a packed position at 10 (PACKED_LOC). Two VAOs share the buffers: the full one
// and a slim one (position, normal + color) for the far pass.
static Chunk uploadBaked(Baked& bk) {
    Chunk ch = bk.ch;
    bool p = ch.packed;
    int sa = p ? sizeof(QA) : sizeof(PC), sb = p ? sizeof(QB) : sizeof(NG);
    for (int k = 0; k < 2; k++) {
        unsigned& vao = k ? ch.vaoFar : ch.vao;
        vao = rlLoadVertexArray();
        rlEnableVertexArray(vao);
        if (k == 0) ch.vboA = rlLoadVertexBuffer(bk.a.data(), (int)bk.a.size(), false);
        else rlEnableVertexBuffer(ch.vboA);
        if (p) {
            glVertexAttribIPointer(PACKED_LOC, 2, GL_UNSIGNED_INT, sa, nullptr);
            glEnableVertexAttribArray(PACKED_LOC);
        } else {
            rlSetVertexAttribute(0, 3, GL_FLOAT, false, sa, 0);
            rlEnableVertexAttribute(0);
        }
        rlSetVertexAttribute(3, 4, GL_UNSIGNED_BYTE, true, sa, p ? 8 : 12);
        rlEnableVertexAttribute(3);
        if (k == 0) ch.vboB = rlLoadVertexBuffer(bk.b.data(), (int)bk.b.size(), false);
        else rlEnableVertexBuffer(ch.vboB);
        rlSetVertexAttribute(2, 4, GL_BYTE, true, sb, 0);
        rlEnableVertexAttribute(2);
        if (k == 0) {   // the slim VAO has the normal but not the height above the ground
            rlSetVertexAttribute(1, 1, p ? GL_HALF_FLOAT : GL_FLOAT, false, sb, 4);
            rlEnableVertexAttribute(1);
            ch.ebo = rlLoadVertexBufferElement(bk.idx.data(), (int)bk.idx.size(), false);
        } else rlEnableVertexBufferElement(ch.ebo);
    }
    rlDisableVertexArray();
    return ch;
}

// The cells south of here are finished before the city itself is built (see World::generate)
constexpr float EARLY_BAKE_Z = 2900;   // the first row of cells clear of SFO

static bool isFarSouthKey(int key) {
    if (key < 0) return false;
    int base = key % LAYER_STRIDE;
    return (base >= 0 && base < 800000 && WZ0 + (base / 1000) * CHUNK >= EARLY_BAKE_Z) ||
           base == 900021 || base == 900031;
}

// Builders bake on worker threads and come back to this (the GL) thread for the GPU, nearly as soon as they are
// ready, so the baked copy of the whole city is never in memory at once. Work can be added in batches: the cells
// generation is done with early (startEarlyBakeStage), then everything else (upload). Far-south Peninsula/Menlo
// chunks live in a low-priority queue (bgTodo) so workers always finish SF/bridges/water/backdrop/Oakland first.
struct World::BakeJobs {
    struct Item {
        MeshBuilder* mb = nullptr;
        int key = -1;
        bool isBg = false;
        Baked bk;
        Chunk ch;
    };
    std::deque<Item> items;                          // this thread only (workers get pointers)
    std::unordered_map<const MeshBuilder*, Item*> of;
    std::deque<Item*> todo;                          // high-priority foreground queue
    std::deque<Item*> bgTodo;                        // low-priority far-south Peninsula/Menlo queue
    std::vector<Item*> ready;                        // baked foreground items waiting for the GPU
    std::deque<Item*> bgReady;                       // baked far-south items waiting for the GPU
    bool closed = false;                             // shutdown: workers leave
    unsigned targetWorkers = 0;                      // workers with wid >= targetWorkers park on cv
    std::mutex m;
    std::condition_variable work, done;
    std::vector<std::thread> th;
    size_t fgTotal = 0, fgUploaded = 0, bgTotal = 0, bgUploaded = 0;
    size_t verts = 0, uniq = 0, idxN = 0, packedV = 0, gpuBytes = 0;
    int idx32 = 0, floatCh = 0;

    ~BakeJobs() {
        {
            std::lock_guard<std::mutex> lk(m);
            todo.clear();
            bgTodo.clear();
        }
        close();
    }
    void close() {
        {
            std::lock_guard<std::mutex> lk(m);
            closed = true;
        }
        work.notify_all();
        for (auto& t : th) t.join();
        th.clear();
    }
    void setWorkers(const World& w, unsigned want) {
        if (want < 1) want = 1;
        {
            std::lock_guard<std::mutex> lk(m);
            targetWorkers = want;
            while (th.size() < want) {
                unsigned wid = (unsigned)th.size();
                th.emplace_back([this, pw = &w, wid] {
                    BakeScratch sc;
                    for (;;) {
                        Item* it;
                        {
                            std::unique_lock<std::mutex> lk(m);
                            work.wait(lk, [&] {
                                if (closed) return true;
                                if (wid >= targetWorkers) return false;
                                return !todo.empty() || !bgTodo.empty();
                            });
                            if (closed) return;
                            if (!todo.empty()) {
                                it = todo.front();
                                todo.pop_front();
                            } else {
                                it = bgTodo.front();
                                bgTodo.pop_front();
                            }
                        }
                        bakeChunk(*pw, *it->mb, it->bk, sc);
                        std::lock_guard<std::mutex> lk(m);
                        if (it->isBg) bgReady.push_back(it);
                        else ready.push_back(it);
                        done.notify_one();
                    }
                });
            }
        }
        work.notify_all();
    }
    // queue these (biggest first so no thread is left with a big one at the end) and keep nt workers active
    void add(const World& w, std::vector<std::pair<MeshBuilder*, int>> mbs, bool isBg, unsigned nt) {
        std::stable_sort(mbs.begin(), mbs.end(),
                         [](const std::pair<MeshBuilder*, int>& a, const std::pair<MeshBuilder*, int>& b) {
                             return a.first->count() > b.first->count();
                         });
        {
            std::lock_guard<std::mutex> lk(m);
            for (auto& kv : mbs) {
                MeshBuilder* b = kv.first;
                if (of.count(b)) continue;
                b->frozen = true;
                items.push_back({b, kv.second, isBg, {}, {}});
                Item* it = &items.back();
                of[b] = it;
                if (isBg) { bgTodo.push_back(it); bgTotal++; }
                else { todo.push_back(it); fgTotal++; }
            }
        }
        setWorkers(w, nt);
    }
    void promoteBg() {
        std::lock_guard<std::mutex> lk(m);
        if (bgTodo.empty()) return;
        while (!bgTodo.empty()) {
            todo.push_back(bgTodo.front());
            bgTodo.pop_front();
        }
        work.notify_all();
    }
    void recordAndUpload(Item* it) {
        Baked& bk = it->bk;
        verts += bk.in;
        uniq += bk.verts;
        idxN += bk.ch.count;
        if (bk.ch.packed) packedV += bk.verts;
        else floatCh++;
        idx32 += bk.ch.idx32;
        gpuBytes += bk.a.size() + bk.b.size() + bk.idx.size();
        it->ch = uploadBaked(bk);
        bk = Baked{};
        if (it->isBg) bgUploaded++;
        else fgUploaded++;
    }
    // to the GPU: foreground chunks ready so far, or (wait) all queued foreground chunks
    void uploadFg(bool wait) {
        for (;;) {
            std::vector<Item*> now;
            {
                std::unique_lock<std::mutex> lk(m);
                if (wait) done.wait(lk, [&] { return !ready.empty() || fgUploaded == fgTotal; });
                now.swap(ready);
            }
            for (Item* it : now) recordAndUpload(it);
            if (!wait || fgUploaded == fgTotal) return;
        }
    }
    // to the GPU: wait for every queued chunk (both foreground and far-south)
    void uploadAll() {
        for (;;) {
            std::vector<Item*> nowFg;
            std::deque<Item*> nowBg;
            {
                std::unique_lock<std::mutex> lk(m);
                done.wait(lk, [&] {
                    return !ready.empty() || !bgReady.empty() || (fgUploaded == fgTotal && bgUploaded == bgTotal);
                });
                nowFg.swap(ready);
                nowBg.swap(bgReady);
            }
            for (Item* it : nowFg) recordAndUpload(it);
            for (Item* it : nowBg) recordAndUpload(it);
            if (fgUploaded == fgTotal && bgUploaded == bgTotal) return;
        }
    }
};

void World::startEarlyBakeStage(int stage) {
    std::vector<std::pair<MeshBuilder*, int>> list;
    if (stage == 0) {
        if (!waterB.frozen && waterB.count() >= 3) list.push_back({&waterB, -1});
        for (auto& kv : builders) {
            if (kv.second.frozen || kv.second.count() < 3) continue;
            int base = kv.first % LAYER_STRIDE;
            if (base == 900020 || (base >= 800000 && base <= 899999))
                list.push_back({&kv.second, kv.first});
        }
    } else if (stage == 1) {
        for (auto& kv : builders) {
            if (kv.second.frozen || kv.second.count() < 3) continue;
            int base = kv.first % LAYER_STRIDE;
            if ((base >= 900001 && base <= 900003) || (base >= 900011 && base <= 900013))
                list.push_back({&kv.second, kv.first});
        }
    } else if (stage == 2) {
        for (auto& kv : builders) {
            if (kv.second.frozen || kv.second.count() < 3) continue;
            if (isFarSouthKey(kv.first))
                list.push_back({&kv.second, kv.first});
        }
    } else if (stage == 3) {
        if (!waterB.frozen && waterB.count() >= 3) list.push_back({&waterB, -1});
        for (auto& kv : builders) {
            if (kv.second.frozen || kv.second.count() < 3) continue;
            list.push_back({&kv.second, kv.first});
        }
    }
    for (auto& kv : list) kv.first->frozen = true;   // from here on, a write to one stops the program
    TraceLog(LOG_INFO, "SFSKATE: early bake stage %d of %zu chunks", stage, list.size());
    if (!earlyBake || list.empty()) return;   // freezeEarly alone: the headless checks, no GL
    if (!bake) bake = std::make_unique<BakeJobs>();
    bool isBg = (stage == 2);
    bake->add(*this, std::move(list), isBg, std::max(1u, std::max(2u, std::thread::hardware_concurrency()) - 1));
}

void World::startEarlyBake() { startEarlyBakeStage(2); }

void World::uploadReady() { if (bake) bake->uploadFg(false); }

World::World() = default;
World::~World() = default;

static void initChunkMeta(const World& w, Chunk& ch, int key) {
    // the cell's own square decides when a layer switches, so the detail and far layers trade places exactly
    int base = key % LAYER_STRIDE;
    ch.layer = key / LAYER_STRIDE;
    ch.c0 = {ch.mn.x, ch.mn.z};
    ch.c1 = {ch.mx.x, ch.mx.z};
    if (base < 800000) {
        ch.c0 = {WX0 + (base % 1000) * CHUNK, WZ0 + (base / 1000) * CHUNK};
        ch.c1 = {ch.c0.x + CHUNK, ch.c0.y + CHUNK};
    }
    if (ch.layer == LAYER_FAR) {
        auto it = w.folCellAt.find(base);
        if (it != w.folCellAt.end()) ch.fol = it->second;
    }
}

void World::upload(const std::function<void()>& meanwhile, bool asyncFarSouth) {
    // every chunk in map order (the draw order), including the ones baked early (frozen: emptied by their bake)
    std::vector<MeshBuilder*> list;
    std::vector<int> keys;
    std::vector<std::pair<MeshBuilder*, int>> fgRest, bgRest;
    for (auto& kv : builders)
        if (kv.second.frozen || kv.second.count() >= 3) { list.push_back(&kv.second); keys.push_back(kv.first); }
    list.push_back(&waterB);
    keys.push_back(-1);
    if (!bake) bake = std::make_unique<BakeJobs>();
    for (size_t k = 0; k < list.size(); k++) {
        if (bake->of.count(list[k])) continue;
        if (asyncFarSouth && isFarSouthKey(keys[k])) bgRest.push_back({list[k], keys[k]});
        else fgRest.push_back({list[k], keys[k]});
    }
    unsigned nt = std::max(2u, std::thread::hardware_concurrency());
    unsigned ntDuring = std::max(1u, nt - 1);
    size_t early = bake->fgUploaded + bake->bgUploaded;
    // normals, ground heights, packing and dedup for every chunk in parallel; this thread hands each one to the GPU
    double bakeT0 = GetTime();
    if (!fgRest.empty()) bake->add(*this, std::move(fgRest), false, ntDuring);
    if (!bgRest.empty()) bake->add(*this, std::move(bgRest), true, ntDuring);
    if (!asyncFarSouth) bake->promoteBg();
    if (bake->fgUploaded < bake->fgTotal || (!asyncFarSouth && bake->bgUploaded < bake->bgTotal))
        bake->setWorkers(*this, ntDuring);
    if (meanwhile) meanwhile();   // GL setup on this thread while nt-1 workers bake (leaves a core for shader compile)
    double upT0 = GetTime();
    if (bake->fgUploaded < bake->fgTotal || (!asyncFarSouth && bake->bgUploaded < bake->bgTotal))
        bake->setWorkers(*this, nt);
    auto emitChunk = [&](Chunk ch, int key, const MeshBuilder* mb) {
        if (mb == &waterB) { water = ch; return; }
        initChunkMeta(*this, ch, key);
        chunks.push_back(ch);
    };
    if (!asyncFarSouth) {
        bake->uploadAll();
        bake->close();
        TraceLog(LOG_INFO, "SFSKATE: bake and upload %.3fs (%.3fs after the renderer setup), %zu chunks uploaded during generation",
                 GetTime() - bakeT0, GetTime() - upT0, early);
        for (size_t k = 0; k < list.size(); k++) emitChunk(bake->of[list[k]]->ch, keys[k], list[k]);
        const BakeJobs& b = *bake;
        TraceLog(LOG_INFO, "SFSKATE: %zu static vertices in %d chunks", b.verts, (int)chunks.size());
        TraceLog(LOG_INFO, "SFSKATE: %zu unique vertices (%zu packed, %zu float in %d chunks), %zu indices (%d chunks 32-bit), %.0f MB on GPU",
                 b.uniq, b.packedV, b.uniq - b.packedV, b.floatCh, b.idxN, b.idx32, b.gpuBytes / 1048576.0);
        bake.reset();
        builders.clear();
        return;
    }
    bake->uploadFg(true);
    TraceLog(LOG_INFO, "SFSKATE: foreground bake and upload %.3fs (%.3fs after the renderer setup), %zu early, %zu far-south deferred",
             GetTime() - bakeT0, GetTime() - upT0, early, bake->bgTotal);
    for (size_t k = 0; k < list.size(); k++) {
        BakeJobs::Item* it = bake->of[list[k]];
        if (!it->isBg) emitChunk(it->ch, keys[k], list[k]);
    }
    const BakeJobs& b = *bake;
    TraceLog(LOG_INFO, "SFSKATE: %zu static vertices in %d foreground chunks", b.verts, (int)chunks.size());
    TraceLog(LOG_INFO, "SFSKATE: %zu unique vertices (%zu packed, %zu float in %d chunks), %zu indices (%d chunks 32-bit), %.0f MB on GPU",
             b.uniq, b.packedV, b.uniq - b.packedV, b.floatCh, b.idxN, b.idx32, b.gpuBytes / 1048576.0);
    if (bake->bgTotal == 0) {
        bake->close();
        bake.reset();
        builders.clear();
    } else {
        bake->setWorkers(*this, 1);
    }
}

void World::pumpBackgroundUpload(double budgetSec) {
    if (!bake) return;
    double t0 = GetTime();
    for (;;) {
        BakeJobs::Item* it = nullptr;
        {
            std::lock_guard<std::mutex> lk(bake->m);
            if (!bake->bgReady.empty()) {
                it = bake->bgReady.front();
                bake->bgReady.pop_front();
            }
        }
        if (!it) break;
        bake->recordAndUpload(it);
        Chunk ch = it->ch;
        initChunkMeta(*this, ch, it->key);
        chunks.push_back(ch);
        if (GetTime() - t0 >= budgetSec) break;
    }
    if (bake->bgUploaded == bake->bgTotal) {
        size_t nBg = bake->bgTotal;
        bake->close();
        bake.reset();
        builders.clear();
        TraceLog(LOG_INFO, "SFSKATE: background far-south upload complete (%zu chunks)", nBg);
    }
}

void World::finishBackgroundUpload() {
    if (!bake) return;
    unsigned nt = std::max(2u, std::thread::hardware_concurrency());
    bake->setWorkers(*this, nt);
    while (bake->bgUploaded < bake->bgTotal) {
        std::deque<BakeJobs::Item*> now;
        {
            std::unique_lock<std::mutex> lk(bake->m);
            bake->done.wait(lk, [&] { return !bake->bgReady.empty() || bake->bgUploaded == bake->bgTotal; });
            now.swap(bake->bgReady);
        }
        for (BakeJobs::Item* it : now) {
            bake->recordAndUpload(it);
            Chunk ch = it->ch;
            initChunkMeta(*this, ch, it->key);
            chunks.push_back(ch);
        }
    }
    size_t nBg = bake->bgTotal;
    bake->close();
    bake.reset();
    builders.clear();
    TraceLog(LOG_INFO, "SFSKATE: background far-south upload complete (%zu chunks)", nBg);
}

// Packed chunks are placed by a per-chunk origin (w = 1: read the packed position); anything else drawn with these
// shaders gets w = 0 (set back in endStatic).
static int locOrg = -1;
static void setChunkOrg(Vector4 org) { rlSetUniform(locOrg, &org, RL_SHADER_UNIFORM_VEC4, 1); }

static void drawChunk(const Chunk& ch, bool slim) {
    setChunkOrg(ch.org);
    rlEnableVertexArray(slim ? ch.vaoFar : ch.vao);
    glDrawElements(GL_TRIANGLES, ch.count, ch.idx32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, nullptr);
}

// Static meshes go straight to GL with the current camera's matrices (the immediate-mode batch is flushed first).
static void beginStatic(const Shader& sh) {
    rlDrawRenderBatchActive();
    rlEnableShader(sh.id);
    rlSetUniformMatrix(sh.locs[SHADER_LOC_MATRIX_MVP], MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection()));
    locOrg = GetShaderLocation(sh, "chunkOrg");
}
static void endStatic() {
    setChunkOrg({0, 0, 0, 0});
    rlDisableVertexArray();
    rlDisableShader();
}

void World::drawPass(const Camera3D& cam, float nearD, float farD, const Shader& sh, bool slim) {
    beginStatic(sh);
    // the four side planes of the view frustum, straight from the view-projection matrix (Gribb & Hartmann):
    // chunks off to the side cost as much vertex work as visible ones, so skip them
    float16 mv = MatrixToFloatV(MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection()));   // column-major
    const float* a = mv.v;
    auto row = [&](int r) { return Vector4{a[r], a[4 + r], a[8 + r], a[12 + r]}; };
    Vector4 r0 = row(0), r1 = row(1), r3 = row(3);
    Vector4 planes[4] = {{r3.x + r0.x, r3.y + r0.y, r3.z + r0.z, r3.w + r0.w}, {r3.x - r0.x, r3.y - r0.y, r3.z - r0.z, r3.w - r0.w},
                         {r3.x + r1.x, r3.y + r1.y, r3.z + r1.z, r3.w + r1.w}, {r3.x - r1.x, r3.y - r1.y, r3.z - r1.z, r3.w - r1.w}};
    Vector3 fwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    // in view and within [nearD, farD]: the distance to the box's nearest point, else -1
    auto inView = [&](const Chunk& ch) {
        Vector3 c = Vector3Scale(Vector3Add(ch.mn, ch.mx), 0.5f);
        float rad = Vector3Distance(ch.mn, ch.mx) * 0.5f;
        Vector3 d = Vector3Subtract(c, cam.position);
        if (Vector3DotProduct(d, fwd) < -rad) return -1.f;
        for (auto& p : planes) {   // the box corner furthest along the plane normal still behind it: outside
            float v = p.x * (p.x > 0 ? ch.mx.x : ch.mn.x) + p.y * (p.y > 0 ? ch.mx.y : ch.mn.y) + p.z * (p.z > 0 ? ch.mx.z : ch.mn.z) + p.w;
            if (v < 0) return -1.f;
        }
        // nearest and farthest distance from camera to the chunk box
        Vector3 q = {std::max(std::max(ch.mn.x - cam.position.x, 0.f), cam.position.x - ch.mx.x),
                     std::max(std::max(ch.mn.y - cam.position.y, 0.f), cam.position.y - ch.mx.y),
                     std::max(std::max(ch.mn.z - cam.position.z, 0.f), cam.position.z - ch.mx.z)};
        float nearest = Vector3Length(q);
        if (nearest > farD) return -1.f;
        Vector3 f = {std::max(fabsf(ch.mn.x - cam.position.x), fabsf(ch.mx.x - cam.position.x)),
                     std::max(fabsf(ch.mn.y - cam.position.y), fabsf(ch.mx.y - cam.position.y)),
                     std::max(fabsf(ch.mn.z - cam.position.z), fabsf(ch.mx.z - cam.position.z))};
        if (Vector3Length(f) < nearD) return -1.f;
        return nearest;
    };
    for (auto& ch : chunks) {
        float nearest = inView(ch);
        if (nearest < 0) continue;
        if (ch.layer != LAYER_MAIN) {
            float dx = std::max(std::max(ch.c0.x - cam.position.x, 0.f), cam.position.x - ch.c1.x);
            float dz = std::max(std::max(ch.c0.y - cam.position.z, 0.f), cam.position.z - ch.c1.y);
            float dc = sqrtf(dx * dx + dz * dz);
            if (ch.layer == LAYER_DETAIL && dc >= DETAIL_DIST) continue;
            // up close the cell's leaves take over from its canopy blobs, once they are all in
            if (ch.layer == LAYER_FAR && dc < DETAIL_DIST && (ch.fol < 0 || folCells[ch.fol].ready())) continue;
            if (ch.layer == LAYER_INTERIOR && nearest > INTERIOR_DIST) continue;
        }
        drawChunk(ch, slim);
    }
    for (auto& p : folPieces) {
        if (p.state != 3 || !folCells[p.cell].ready()) continue;
        if (boxDist2(p.ch.c0, p.ch.c1, cam.position.x, cam.position.z) >= DETAIL_DIST) continue;
        if (inView(p.ch) >= 0) drawChunk(p.ch, slim);
    }
    // the rooms near the camera: seen only from inside or through the front door, so not from behind the street wall
    Vector3 e = cam.position;
    for (auto& kv : interiorMesh) {
        const House& h = interiorSrc[kv.first].h;
        bool inside = e.x > h.x0 && e.x < h.x1 && e.z > h.z0 && e.z < h.z1;
        float front = h.facing == 0 ? h.z0 - e.z : h.facing == 1 ? e.z - h.z1 : h.facing == 2 ? h.x0 - e.x : e.x - h.x1;
        if ((inside || front > -0.05f) && inView(kv.second) >= 0) drawChunk(kv.second, slim);
    }
    endStatic();
}

static void freeChunk(Chunk& ch) {
    rlUnloadVertexArray(ch.vao);
    rlUnloadVertexArray(ch.vaoFar);
    rlUnloadVertexBuffer(ch.vboA);
    rlUnloadVertexBuffer(ch.vboB);
    rlUnloadVertexBuffer(ch.ebo);
    ch = Chunk{};
}

// Rooms are meshed one house at a time on this (the GL) thread: about 0.1-0.3 ms each, so a few a frame keeps up
// with skating and a teleport fills in nearest first. Like the static interior layer they cast no sun shadow.
InteriorStats World::updateInteriors(Vector3 cam, double budget) {
    InteriorStats st;
    double t0 = GetTime();
    auto dist = [&](const House& h) {   // camera to the room's box
        float dx = std::max(std::max(h.x0 - cam.x, 0.f), cam.x - h.x1), dz = std::max(std::max(h.z0 - cam.z, 0.f), cam.z - h.z1);
        float dy = std::max(std::max(h.floorY - cam.y, 0.f), cam.y - (h.floorY + 3.6f));   // floor to ceiling
        return sqrtf(dx * dx + dy * dy + dz * dz);
    };
    for (auto it = interiorMesh.begin(); it != interiorMesh.end();) {
        if (dist(interiorSrc[it->first].h) > INTERIOR_DROP) { freeChunk(it->second); it = interiorMesh.erase(it); }
        else ++it;
    }
    std::vector<std::pair<float, int>> want;
    for (int i = 0; i < (int)interiorSrc.size(); i++) {
        const House& h = interiorSrc[i].h;
        if (fabsf((h.x0 + h.x1) * 0.5f - cam.x) > INTERIOR_LOAD + 20.f || fabsf((h.z0 + h.z1) * 0.5f - cam.z) > INTERIOR_LOAD + 20.f) continue;
        float d = dist(h);
        if (d < INTERIOR_LOAD && !interiorMesh.count(i)) want.push_back({d, i});
    }
    std::sort(want.begin(), want.end());
    BakeScratch sc;
    size_t k = 0;
    for (; k < want.size() && (k == 0 || GetTime() - t0 < budget); k++) {
        const InteriorSrc& s = interiorSrc[want[k].second];
        MeshBuilder m;
        RNG hr = s.hr;
        addHouseInterior(s.h, s.base, s.top, s.doorU, hr, &m);
        Baked bk;
        bakeChunk(*this, m, bk, sc);
        Chunk ch = uploadBaked(bk);
        ch.layer = LAYER_INTERIOR;
        ch.c0 = {ch.mn.x, ch.mn.z};
        ch.c1 = {ch.mx.x, ch.mx.z};
        interiorMesh[want[k].second] = ch;
        st.built++;
    }
    for (; k < want.size() && want[k].first < 30.f; k++) st.missingNear++;
    st.cached = (int)interiorMesh.size();
    st.ms = (GetTime() - t0) * 1000.0;
    return st;
}

void World::freeInteriors() {
    for (auto& kv : interiorMesh) freeChunk(kv.second);
    interiorMesh.clear();
}

// Leaves are meshed and baked on worker threads (pure CPU: leafCloud() from the sources, then the same packing and
// dedup as the startup bake; foliage normals are all given, so the bake never reads the terrain); this thread only
// hands the finished buffers to GL. The queue is rebuilt every frame in priority order and kept short.
namespace {
struct FolDone { int piece; Baked bk; double ms; };
struct FolWork {
    std::vector<std::thread> th;
    std::mutex m;
    std::condition_variable cv;
    std::vector<int> queue;
    size_t head = 0;
    std::vector<FolDone> done;
    bool quit = false;
} fw;
}

FoliageStats World::updateFoliage(Vector3 cam, Vector3 player, double budget) {
    FoliageStats st;
    double t0 = GetTime();
    if (folPieces.empty()) return st;
    if (fw.th.empty()) {
        unsigned hw = std::thread::hardware_concurrency();
        unsigned nt = hw > 4 ? std::min(3u, hw - 3) : 1;
        fw.quit = false;
        for (unsigned t = 0; t < nt; t++)
            fw.th.emplace_back([this] {
                BakeScratch sc;
                for (;;) {
                    int i;
                    {
                        std::unique_lock<std::mutex> lk(fw.m);
                        fw.cv.wait(lk, [] { return fw.quit || fw.head < fw.queue.size(); });
                        if (fw.quit) return;
                        i = fw.queue[fw.head++];
                    }
                    double b0 = GetTime();
                    MeshBuilder mbd;
                    meshFoliage(folPieces[i], mbd);
                    FolDone d{i, Baked{}, 0};
                    bakeChunk(*this, mbd, d.bk, sc);
                    d.ms = (GetTime() - b0) * 1000.0;
                    std::lock_guard<std::mutex> lk(fw.m);
                    fw.done.push_back(std::move(d));
                }
            });
    }
    static std::vector<int> load, drop;
    foliagePlan(cam, player, load, drop);
    std::vector<FolDone> done;
    {
        std::lock_guard<std::mutex> lk(fw.m);
        done.swap(fw.done);
        for (size_t k = fw.head; k < fw.queue.size(); k++) folPieces[fw.queue[k]].state = 0;   // not started: re-planned below
        fw.queue.clear();
        fw.head = 0;
        for (int i : load) {
            FoliagePiece& p = folPieces[i];
            if (p.state == 0 && fw.queue.size() < 48) { p.state = 1; fw.queue.push_back(i); }
            if (p.state != 3) st.wanted++;
        }
    }
    fw.cv.notify_all();
    for (int i : drop) {
        FoliagePiece& p = folPieces[i];
        if (p.state == 3) { freeChunk(p.ch); folCells[p.cell].loaded--; st.freed++; p.state = 0; }
        // state 1 (being meshed, or waiting for the GPU) is settled when it arrives
    }
    // hand finished pieces to the GPU: the nearest cells first. A bare cell close to the camera (just teleported)
    // gets more time, so the leaves in front of the skater are back within a frame or two.
    bool urgent = false;
    for (int i : load) {
        const FoliageCell& c = folCells[folPieces[i].cell];
        if (boxDist2(c.c0, c.c1, cam.x, cam.z) > 150.f) break;   // load is sorted nearest cell first
        if (!c.ready()) { urgent = true; break; }
    }
    double limit = urgent ? std::max(budget, 8e-3) : budget;
    std::stable_sort(done.begin(), done.end(), [&](const FolDone& a, const FolDone& b) {
        const FoliageCell &ca = folCells[folPieces[a.piece].cell], &cb = folCells[folPieces[b.piece].cell];
        return boxDist2(ca.c0, ca.c1, cam.x, cam.z) < boxDist2(cb.c0, cb.c1, cam.x, cam.z);
    });
    std::vector<FolDone> keep;
    for (FolDone& d : done) {
        FoliagePiece& p = folPieces[d.piece];
        st.worstBake = std::max(st.worstBake, d.ms);
        const FoliageCell& c = folCells[p.cell];
        float dist = std::min(boxDist2(c.c0, c.c1, cam.x, cam.z), boxDist2(c.c0, c.c1, player.x, player.z));
        if (dist > FOLIAGE_DROP) { p.state = 0; continue; }   // moved away meanwhile
        if (st.uploaded && GetTime() - t0 >= limit) { keep.push_back(std::move(d)); continue; }   // next frame
        p.gpuBytes = d.bk.a.size() + d.bk.b.size() + d.bk.idx.size();
        p.ch = uploadBaked(d.bk);
        p.ch.layer = LAYER_DETAIL;
        p.ch.c0 = c.c0;
        p.ch.c1 = c.c1;
        p.state = 3;
        folCells[p.cell].loaded++;
        st.uploaded++;
        d.bk = Baked{};
    }
    if (!keep.empty()) {
        std::lock_guard<std::mutex> lk(fw.m);
        for (auto& d : keep) fw.done.push_back(std::move(d));
    }
    for (auto& p : folPieces)
        if (p.state == 3) { st.loaded++; st.gpuMB += p.gpuBytes / 1048576.0; }
    for (auto& c : folCells) {
        if (boxDist2(c.c0, c.c1, cam.x, cam.z) >= DETAIL_DIST) continue;
        st.cellsNear++;
        st.cellsReady += c.ready();
    }
    st.ms = (GetTime() - t0) * 1000.0;
    return st;
}

void World::freeFoliage() {
    {
        std::lock_guard<std::mutex> lk(fw.m);
        fw.quit = true;
    }
    fw.cv.notify_all();
    for (auto& t : fw.th) t.join();
    fw.th.clear();
    fw.queue.clear();
    fw.head = 0;
    fw.done.clear();
    for (auto& p : folPieces) {
        if (p.state == 3) freeChunk(p.ch);
        p.state = 0;
    }
    for (auto& c : folCells) c.loaded = 0;
}

int World::drawCasters(Matrix lightView, float half, float zFar, const Shader& sh, bool far) {
    beginStatic(sh);
    int n = 0;
    auto cast = [&](const Chunk& ch) {
        // the chunk box in light space must overlap the shadow map's square and depth range
        Vector3 lo = {1e9f, 1e9f, 1e9f}, hi = {-1e9f, -1e9f, -1e9f};
        for (int k = 0; k < 8; k++) {
            Vector3 p = {(k & 1) ? ch.mx.x : ch.mn.x, (k & 2) ? ch.mx.y : ch.mn.y, (k & 4) ? ch.mx.z : ch.mn.z};
            p = Vector3Transform(p, lightView);
            lo = Vector3Min(lo, p); hi = Vector3Max(hi, p);
        }
        if (hi.x < -half || lo.x > half || hi.y < -half || lo.y > half || hi.z < -zFar || lo.z > 0) return;
        drawChunk(ch, true);
        n++;
    };
    for (auto& ch : chunks) {
        if (ch.layer == LAYER_INTERIOR || (far && ch.layer == LAYER_DETAIL)) continue;
        // near cascades: the leaves, or the canopy blobs where a cell's leaves aren't in yet
        if (!far && ch.layer == LAYER_FAR && (ch.fol < 0 || folCells[ch.fol].ready())) continue;
        cast(ch);
    }
    if (!far)
        for (auto& p : folPieces)
            if (p.state == 3 && folCells[p.cell].ready()) cast(p.ch);
    endStatic();
    return n;
}

void World::drawWater(const Shader& sh, bool slim) {
    beginStatic(sh);
    drawChunk(water, slim);
    endStatic();
}

