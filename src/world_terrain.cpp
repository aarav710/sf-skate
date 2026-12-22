// Terrain shape (coastlines + hills), zones, heightfield, compaction, and street grid generation.
#include "world_internal.h"
#include "world_cache.h"
#include "gfx_util.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>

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

// Ridged noise: turns smooth domes into hills with ridges and gullies.
static inline float ridges(float x, float z) {
    float s = 0.f, amp = 0.5f, invCell = 1.f / 900.f;
    for (int o = 0; o < 4; o++) {
        float n = vnoise2(x, z, invCell, 11 + o);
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
    hf.alloc(WX0, WZ0, HF_RES, (int)((WX1 - WX0) / HF_RES) + 1, (int)((WZ1 - WZ0) / HF_RES) + 1);
    hf2.alloc(MX0 - 400.f, MZ0 - 400.f, HF_RES, (int)((MX1 - MX0 + 800) / HF_RES) + 1, (int)((MZ1 - MZ0 + 800) / HF_RES) + 1);
    hf3.alloc(HF3_X0, HF3_Z0, HF3_RES, (int)ceilf((HF3_X1 - HF3_X0) / HF3_RES) + 1, (int)ceilf((HF3_Z1 - HF3_Z0) / HF3_RES) + 1);

    HeightPatch* patches[3] = {&hf, &hf2, &hf3};
    auto data = [](HeightPatch& p) { return worldCache::Block{p.data.data(), p.data.size() * sizeof(float)}; };
    auto blocks = {data(hf), data(hf2), data(hf3)};
    if (earlyBake && worldCache::read("terrain.bin", blocks)) {
        TraceLog(LOG_INFO, "SFSKATE: terrain cache hit");
        return;
    }
    struct TileRow { int g, j0; };
    std::vector<TileRow> rows;
    constexpr int TILE = 16;
    for (int g = 0; g < 3; g++)
        for (int j0 = 0; j0 < patches[g]->h; j0 += TILE) rows.push_back({g, j0});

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
                HeightPatch& g = *patches[rows[idx].g];
                int j0 = rows[idx].j0, j1 = std::min(j0 + TILE - 1, g.h - 1);
                float tz0 = g.z0 + j0 * g.res, tz1 = g.z0 + j1 * g.res;
                float cz = 0.5f * (tz0 + tz1);
                for (int i0 = 0; i0 < g.w; i0 += TILE) {
                    int i1 = std::min(i0 + TILE - 1, g.w - 1);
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
                            float* row = g.data.data() + (size_t)j * g.w;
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
                            float* row = g.data.data() + (size_t)j * g.w;
                            for (int i = i0; i <= i1; i++)
                                row[i] = landHeight(pid, g.x0 + i * g.res, z);
                        }
                        continue;
                    }
                    for (int j = j0; j <= j1; j++) {
                        float z = g.z0 + j * g.res;
                        float* row = g.data.data() + (size_t)j * g.w;
                        for (int i = i0; i <= i1; i++)
                            row[i] = analyticHeightTile(g.x0 + i * g.res, z, active, astate, nActive, hasMod, hasGG, checkRail);
                    }
                }
            }
        });
    }
    for (auto& t : th) t.join();
    if (earlyBake) worldCache::write("terrain.bin", blocks);
}

// The ground is drawn as 10 m triangles (see buildTerrainMesh), coarser than the 4 m heightfield.
// Alcatraz gets its own 4 m ground mesh. Each region matches GROUND_MESH_REGIONS in world_internal.h.
float World::terrain(float x, float z) const {
    const CompactHeightPatch* compact[3] = {&hfAz, &hf10, &hf2_10};
    for (int r = 0; r < 3; r++) {
        const GroundMeshRegion& rg = GROUND_MESH_REGIONS[r];
        if (!rg.contains(x, z)) continue;
        if (hfCompacted) return compact[r]->sampleMeshTri(x, z);
        float gx = (x - rg.x0) / rg.step, gz = (z - rg.z0) / rg.step;
        int ix = (int)floorf(gx), iz = (int)floorf(gz);
        float x0 = rg.x0 + ix * rg.step, z0 = rg.z0 + iz * rg.step;
        return HeightPatch::meshTri(terrainRaw(x0, z0), terrainRaw(x0 + rg.step, z0),
                                    terrainRaw(x0, z0 + rg.step), terrainRaw(x0 + rg.step, z0 + rg.step),
                                    gx - ix, gz - iz);
    }
    return terrainRaw(x, z);
}

bool groundMeshGrid(float x, float z, float* ox, float* oz, float* S) {
    for (const GroundMeshRegion& rg : GROUND_MESH_REGIONS)
        if (rg.contains(x, z)) { *ox = rg.x0; *oz = rg.z0; *S = rg.step; return true; }
    return false;
}

static inline float terrainRawInline(const World& w, float x, float z) {
    float out;
    if (w.hf.sampleBilinear(x, z, out)) return out;
    // Check detailed 4 m Menlo Park patch BEFORE 12 m Peninsula/Woodside cache
    if (w.hf2.sampleBilinear(x, z, out)) return out;
    if (w.hf3.sampleBilinear(x, z, out)) return out;
    return analyticHeight(x, z);
}

float World::terrainRaw(float x, float z) const {
    return terrainRawInline(*this, x, z);
}

void World::compactHeightfields() {
    std::lock_guard<std::mutex> lk(genLocks->hfM);
    if (hfCompacted || hf.empty()) return;
    CompactHeightPatch* dst[3] = {&hfAz, &hf10, &hf2_10};
    auto rawFn = [&](float x, float z) { return terrainRawInline(*this, x, z); };
    for (int r = 0; r < 3; r++) {
        const GroundMeshRegion& rg = GROUND_MESH_REGIONS[r];
        int W = (int)ceilf((rg.x1 - rg.x0) / rg.step) + 1;
        int H = (int)ceilf((rg.z1 - rg.z0) / rg.step) + 1;
        dst[r]->resample(rg.x0, rg.z0, rg.step, W, H, rawFn);
    }
    hfCompacted = true;
    hf.clear();
    hf2.clear();
    hf3.clear();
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

