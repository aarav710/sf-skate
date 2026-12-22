// Spatial grids, collision queries (ground, collide, solidAt, ceiling, buildingAt, houseAt), signs, and water checks.
#include "world_internal.h"
#include "gfx_util.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

static std::atomic<uint64_t> gWorldEpoch{1};

void bumpWorldEpoch() {
    gWorldEpoch.fetch_add(1, std::memory_order_relaxed);
}

void World::initGenLocks() { genLocks = std::make_unique<GenLocks>(); }
void World::destroyGenLocks() { genLocks.reset(); }

void World::StoopMap::finalize() {
    if (frozen) return;
    std::sort(buildPairs.begin(), buildPairs.end());
    keys.clear();
    off.clear();
    idx.clear();
    idx.reserve(buildPairs.size());
    size_t i = 0, n = buildPairs.size();
    while (i < n) {
        int k = buildPairs[i].first;
        keys.push_back(k);
        off.push_back((uint32_t)idx.size());
        while (i < n && buildPairs[i].first == k) {
            idx.push_back(buildPairs[i].second);
            i++;
        }
    }
    off.push_back((uint32_t)idx.size());
    BigVec<std::pair<int, uint32_t>>().swap(buildPairs);

    exactFit(list);
    exactFit(keys);
    exactFit(off);
    exactFit(idx);
    frozen = true;
}

void World::addStoop(float sx0, float sx1, float sz0, float sz1, Vector2 out) {
    uint32_t si = (uint32_t)stoops.list.size();
    stoops.list.push_back({sx0, sx1, sz0, sz1, out});
    int ci0 = (int)floorf((sx0 - STOOP_REACH) / 16.f), ci1 = (int)floorf((sx1 + STOOP_REACH) / 16.f);
    int cj0 = (int)floorf((sz0 - STOOP_REACH) / 16.f), cj1 = (int)floorf((sz1 + STOOP_REACH) / 16.f);
    for (int ci = ci0; ci <= ci1; ci++)
        for (int cj = cj0; cj <= cj1; cj++)
            stoops.buildPairs.push_back({ci * 4096 + cj, si});
    stoops.frozen = false;
}

void World::ensureSpatialGrid() {
    if (pgW == 0 || pgH == 0) {
        pgW = (int)((PX1 + 100 - PG_X0) / PG_CELL) + 1;
        pgH = (int)((MZ1 + 100 - PG_Z0) / PG_CELL) + 1;
    }
}

void World::finalizeCollision() {
    doorWays.release();
    pgrid.finalize();
    houseGrid.finalize();
    stoops.finalize();
    exactFit(plats);
    exactFit(houses);
    exactFit(interiorSrc);
    // Pre-link contiguous rail segments (e.g. Lombard handrails) for O(1) chaining during Player::grind
    for (size_t i = 0; i < rails.size(); i++) {
        Rail& r = rails[i];
        r.nextA = r.nextB = -1;
        Vector3 rd = Vector3Subtract(r.b, r.a);
        float rLxz = sqrtf(rd.x * rd.x + rd.z * rd.z);
        if (rLxz < 0.05f) continue;
        Vector2 dirB = {rd.x / rLxz, rd.z / rLxz};
        Vector2 dirA = {-dirB.x, -dirB.y};
        for (size_t j = 0; j < rails.size(); j++) {
            if (j == i) continue;
            const Rail& q = rails[j];
            Vector3 qd = Vector3Subtract(q.b, q.a);
            float qLxz = sqrtf(qd.x * qd.x + qd.z * qd.z);
            if (qLxz < 0.05f) continue;
            Vector2 qDirVec = {qd.x / qLxz, qd.z / qLxz};
            if (r.nextB < 0) {
                float da = Vector3Distance(q.a, r.b), db = Vector3Distance(q.b, r.b);
                if (da < 0.15f || db < 0.15f) {
                    int qDir = da <= db ? 1 : -1;
                    if ((dirB.x * qDirVec.x + dirB.y * qDirVec.y) * qDir > 0.85f) {
                        r.nextB = (int)j;
                        r.nextBDir = (int8_t)qDir;
                    }
                }
            }
            if (r.nextA < 0) {
                float da = Vector3Distance(q.a, r.a), db = Vector3Distance(q.b, r.a);
                if (da < 0.15f || db < 0.15f) {
                    int qDir = da <= db ? 1 : -1;
                    if ((dirA.x * qDirVec.x + dirA.y * qDirVec.y) * qDir > 0.85f) {
                        r.nextA = (int)j;
                        r.nextADir = (int8_t)qDir;
                    }
                }
            }
            if (r.nextA >= 0 && r.nextB >= 0) break;
        }
    }
    rails.shrink_to_fit();
    bayPlats.shrink_to_fit();
    {
        std::lock_guard<std::mutex> lk(genLocks->propM);
        staticProps.shrink_to_fit();
    }
    releaseMallocPages();
}

const std::vector<Platform>& World::getHouseInteriorPlats(int houseIdx) const {
    struct Entry {
        const World* w = nullptr;
        uint64_t epoch = 0;
        int houseIdx = -1;
        uint64_t stamp = 0;
        std::vector<Platform> plats;
    };
    constexpr int CAP = 64;
    thread_local Entry cache[CAP];
    thread_local uint64_t tick = 0;
    uint64_t ep = gWorldEpoch.load(std::memory_order_relaxed);
    int oldest = 0;
    for (int i = 0; i < CAP; i++) {
        if (cache[i].w == this && cache[i].epoch == ep && cache[i].houseIdx == houseIdx) {
            cache[i].stamp = ++tick;
            return cache[i].plats;
        }
        if (cache[i].stamp < cache[oldest].stamp) oldest = i;
    }
    Entry& e = cache[oldest];
    e.w = this;
    e.epoch = ep;
    e.houseIdx = houseIdx;
    e.stamp = ++tick;
    e.plats.clear();
    const InteriorSrc* src = nullptr;
    if (houseIdx >= 0 && houseIdx < (int)interiorSrc.size() && interiorSrc[houseIdx].houseIdx == houseIdx)
        src = &interiorSrc[houseIdx];
    else {
        for (const auto& s : interiorSrc)
            if (s.houseIdx == houseIdx) { src = &s; break; }
    }
    if (src) {
        RNG hr = src->hr;
        buildHouseInteriorCollision(houses[houseIdx], src->base, src->top, src->doorU, hr, e.plats);
    }
    return e.plats;
}

template <class F>
bool World::forEachPlatformInCell(size_t cell, float x, float z, float pad, F&& fn) const {
    if (!pgrid.empty()) {
        for (int idx : pgrid[cell])
            if (fn(plats[idx])) return true;
    }
    if (!houseGrid.empty()) {
        for (int hi : houseGrid[cell]) {
            const House& hs = houses[hi];
            if (x < hs.x0 - pad || x > hs.x1 + pad || z < hs.z0 - pad || z > hs.z1 + pad) continue;
            for (const Platform& pl : getHouseInteriorPlats(hi))
                if (fn(pl)) return true;
        }
    }
    return false;
}

int World::addHouse(const House& h, InteriorSrc src) {
    ensureSpatialGrid();
    if (houseGrid.empty()) houseGrid.init((size_t)pgW * pgH);
    else if (houseGrid.frozen) houseGrid.unfreeze();
    int hi = (int)houses.size();
    houses.push_back(h);
    src.houseIdx = hi;
    interiorSrc.push_back(src);
    int i0 = std::max((int)floorf((h.x0 - 0.5f - PG_X0) / PG_CELL), 0);
    int i1 = std::min((int)floorf((h.x1 + 0.5f - PG_X0) / PG_CELL), pgW - 1);
    int j0 = std::max((int)floorf((h.z0 - 0.5f - PG_Z0) / PG_CELL), 0);
    int j1 = std::min((int)floorf((h.z1 + 0.5f - PG_Z0) / PG_CELL), pgH - 1);
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) houseGrid.push((size_t)j * pgW + i, hi);
    return hi;
}

int World::addPlat(const Platform& p) {
    ensureSpatialGrid();
    if (pgrid.empty()) {
        pgrid.init((size_t)pgW * pgH);
        pgrid.buildNodes.reserve(262144);
    } else if (pgrid.frozen) {
        pgrid.unfreeze();
    }
    int idx = (int)plats.size();
    plats.push_back(p);
    int i0 = std::max((int)floorf((p.x0 - PG_X0) / PG_CELL), 0);
    int i1 = std::min((int)floorf((p.x1 - PG_X0) / PG_CELL), pgW - 1);
    int j0 = std::max((int)floorf((p.z0 - PG_Z0) / PG_CELL), 0);
    int j1 = std::min((int)floorf((p.z1 - PG_Z0) / PG_CELL), pgH - 1);
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) pgrid.push((size_t)j * pgW + i, idx);
    return idx;
}

bool World::overPier(float x, float z) const {
    int i = (int)floorf((x - PG_X0) / PG_CELL), j = (int)floorf((z - PG_Z0) / PG_CELL);
    if (i < 0 || j < 0 || i >= pgW || j >= pgH || pgrid.empty()) return false;
    for (int idx : pgrid[(size_t)j * pgW + i])
        if (plats[idx].kind == PK_PIER && plats[idx].contains(x, z)) return true;
    return false;
}

float World::ground(float x, float z, float yRef, float stepUp, const Vector2* lipAt) const {
    float h = lombardGround(x, z, terrain(x, z), yRef, stepUp, lipAt);
    int i = (int)floorf((x - PG_X0) / PG_CELL), j = (int)floorf((z - PG_Z0) / PG_CELL);
    if (i < 0 || j < 0 || i >= pgW || j >= pgH) return h;
    size_t cell = (size_t)j * pgW + i;
    forEachPlatformInCell(cell, x, z, 0.f, [&](const Platform& p) {
        if (!p.contains(x, z)) return false;
        float t = p.top(x, z), lip = lipAt ? p.top(lipAt->x, lipAt->y) : t;
        if (lip <= yRef + stepUp && t > h) h = t;
        return false;
    });
    for (auto& pd : ponds)
        if (x > pd.x0 && x < pd.x1 && z > pd.z0 && z < pd.z1) h = std::min(h, terrain(x, z) - 0.6f);
    return h;
}

float World::skaterGround(float x, float z, float yRef, float stepUp, const Vector2* lipAt) const {
    float h = ground(x, z, yRef, stepUp, lipAt);
    for (const VehicleTop& v : vehicleTops) {
        float t = v.at(x, z), lip = lipAt ? v.at(lipAt->x, lipAt->y) : t;
        if (lip < -1e8f) lip = t;
        if (lip <= yRef + stepUp && t > h) h = t;
    }
    return h;
}

bool World::collide(Vector3& p, float r, float feetY, float height, Vector2* nrm, float* size, float stepUp, const Vector2* lipAt) const {
    bool hit = false;
    if (size) *size = 0;
    for (int iter = 0; iter < 3; iter++) {
        bool any = false;
        auto testPlat = [&](const Platform& pl) {
            if (!pl.contains(p.x, p.z, r)) return false;
            float cx = clampf(p.x, pl.x0, pl.x1), cz = clampf(p.z, pl.z0, pl.z1);
            float t = lipAt ? pl.top(lipAt->x, lipAt->y) : pl.top(cx, cz);
            if (t <= feetY + stepUp || pl.base >= feetY + height) return false;
            float dx = p.x - cx, dz = p.z - cz;
            float d2 = dx * dx + dz * dz;
            Vector2 n;
            float push;
            if (d2 > 1e-8f) {
                float d = sqrtf(d2);
                if (d >= r) return false;
                n = {dx / d, dz / d};
                push = r - d;
            } else {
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
            return false;
        };
        int i0 = (int)floorf((p.x - r - PG_X0) / PG_CELL), i1 = (int)floorf((p.x + r - PG_X0) / PG_CELL);
        int j0 = (int)floorf((p.z - r - PG_Z0) / PG_CELL), j1 = (int)floorf((p.z + r - PG_Z0) / PG_CELL);
        for (int j = std::max(j0, 0); j <= std::min(j1, pgH - 1); j++)
            for (int i = std::max(i0, 0); i <= std::min(i1, pgW - 1); i++)
                forEachPlatformInCell((size_t)j * pgW + i, p.x, p.z, r, testPlat);
        if (lombardCollide(p, r, feetY, height, nrm, size, stepUp, lipAt)) hit = any = true;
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

bool World::rayBlocked2D(Vector3 from, Vector3 to, float r, float feetY, float height, float stepUp) const {
    float ax = from.x, az = from.z;
    float dx = to.x - ax, dz = to.z - az;
    float len2 = dx * dx + dz * dz;
    float invL2 = len2 > 1e-8f ? (1.f / len2) : 0.f;
    float minX = std::min(ax, to.x) - r, maxX = std::max(ax, to.x) + r;
    float minZ = std::min(az, to.z) - r, maxZ = std::max(az, to.z) + r;
    // Fallback to swept Lombard check only if segment bbox overlaps Lombard Street
    if (lombardReady && maxX >= LOMBARD_X0 - 1.5f && minX <= LOMBARD_X1 + 1.5f &&
        maxZ >= LOMBARD_ZC - LOMBARD_WALL_Z - 1.5f && minZ <= LOMBARD_ZC + LOMBARD_WALL_Z + 1.5f) {
        Vector3 tmp = to;
        Vector2 n;
        return collideSwept(from, tmp, r, feetY, height, &n, nullptr, stepUp, false);
    }
    float r2 = r * r;
    auto segHitsPlat = [&](const Platform& pl) -> bool {
        if (pl.base >= feetY + height || std::max(pl.h0, pl.h1) <= feetY + stepUp) return false;
        float x0 = pl.x0 - r, x1 = pl.x1 + r, z0 = pl.z0 - r, z1 = pl.z1 + r;
        float tmin = 0.f, tmax = 1.f;
        if (fabsf(dx) < 1e-8f) { if (ax < x0 || ax > x1) return false; }
        else {
            float inv = 1.f / dx;
            float t0 = (x0 - ax) * inv, t1 = (x1 - ax) * inv;
            if (t0 > t1) std::swap(t0, t1);
            tmin = std::max(tmin, t0); tmax = std::min(tmax, t1);
            if (tmin > tmax) return false;
        }
        if (fabsf(dz) < 1e-8f) { if (az < z0 || az > z1) return false; }
        else {
            float inv = 1.f / dz;
            float t0 = (z0 - az) * inv, t1 = (z1 - az) * inv;
            if (t0 > t1) std::swap(t0, t1);
            tmin = std::max(tmin, t0); tmax = std::min(tmax, t1);
            if (tmin > tmax) return false;
        }
        auto checkT = [&](float t) -> bool {
            float px = ax + dx * t, pz = az + dz * t;
            float cx = clampf(px, pl.x0, pl.x1), cz = clampf(pz, pl.z0, pl.z1);
            float ex = px - cx, ez = pz - cz;
            if (ex * ex + ez * ez >= r2) return false;
            return pl.top(cx, cz) > feetY + stepUp;
        };
        if (checkT(tmin) || checkT(tmax) || checkT(0.5f * (tmin + tmax))) return true;
        if (invL2 > 0.f) {
            const float xs[2] = {pl.x0, pl.x1}, zs[2] = {pl.z0, pl.z1};
            for (int xi = 0; xi < 2; xi++)
                for (int zi = 0; zi < 2; zi++) {
                    float tc = clampf(((xs[xi] - ax) * dx + (zs[zi] - az) * dz) * invL2, tmin, tmax);
                    float px = ax + dx * tc, pz = az + dz * tc;
                    if (sq(px - xs[xi]) + sq(pz - zs[zi]) < r2 && pl.top(xs[xi], zs[zi]) > feetY + stepUp)
                        return true;
                }
        }
        return false;
    };
    auto testCell = [&](int ci, int cj) -> bool {
        if (ci < 0 || cj < 0 || ci >= pgW || cj >= pgH) return false;
        size_t cell = (size_t)cj * pgW + ci;
        if (!pgrid.empty()) {
            for (int idx : pgrid[cell])
                if (segHitsPlat(plats[idx])) return true;
        }
        if (!houseGrid.empty()) {
            for (int hi : houseGrid[cell]) {
                const House& hs = houses[hi];
                if (maxX < hs.x0 || minX > hs.x1 || maxZ < hs.z0 || minZ > hs.z1) continue;
                for (const Platform& pl : getHouseInteriorPlats(hi))
                    if (segHitsPlat(pl)) return true;
            }
        }
        return false;
    };
    int bi0 = std::max((int)floorf((minX - PG_X0) / PG_CELL), 0);
    int bi1 = std::min((int)floorf((maxX - PG_X0) / PG_CELL), pgW - 1);
    int bj0 = std::max((int)floorf((minZ - PG_Z0) / PG_CELL), 0);
    int bj1 = std::min((int)floorf((maxZ - PG_Z0) / PG_CELL), pgH - 1);
    if (bi0 > bi1 || bj0 > bj1) return false;
    float rCell = r / PG_CELL;
    // Fast path for short segments spanning <= 4 cells (or radius large enough to cross multiple borders)
    if ((bi1 - bi0 + 1) * (bj1 - bj0 + 1) <= 4 || rCell >= 0.5f) {
        for (int j = bj0; j <= bj1; j++)
            for (int i = bi0; i <= bi1; i++)
                if (testCell(i, j)) return true;
        return false;
    }
    // 2D Amanatides-Woo DDA along the ray (plus 1-cell border margin when within radius r of a grid line or corner)
    float fx = (ax - PG_X0) / PG_CELL, fz = (az - PG_Z0) / PG_CELL;
    int ci = (int)floorf(fx), cj = (int)floorf(fz);
    int endI = (int)floorf((to.x - PG_X0) / PG_CELL), endJ = (int)floorf((to.z - PG_Z0) / PG_CELL);
    int stepI = dx > 0.f ? 1 : (dx < 0.f ? -1 : 0);
    int stepJ = dz > 0.f ? 1 : (dz < 0.f ? -1 : 0);
    float tDeltaX = stepI ? fabsf(PG_CELL / dx) : 1e30f;
    float tDeltaZ = stepJ ? fabsf(PG_CELL / dz) : 1e30f;
    float nextX = PG_X0 + (ci + (stepI > 0 ? 1 : 0)) * PG_CELL;
    float nextZ = PG_Z0 + (cj + (stepJ > 0 ? 1 : 0)) * PG_CELL;
    float tMaxX = stepI ? (nextX - ax) / dx : 1e30f;
    float tMaxZ = stepJ ? (nextZ - az) / dz : 1e30f;
    auto checkNearBorders = [&](int i, int j, float tx, float tz) -> bool {
        if (testCell(i, j)) return true;
        float lx = (tx - PG_X0) / PG_CELL - i, lz = (tz - PG_Z0) / PG_CELL - j;
        int ox = lx < rCell ? -1 : (lx > 1.f - rCell ? 1 : 0);
        int oz = lz < rCell ? -1 : (lz > 1.f - rCell ? 1 : 0);
        if (ox && testCell(i + ox, j)) return true;
        if (oz && testCell(i, j + oz)) return true;
        if (ox && oz && testCell(i + ox, j + oz)) return true;
        return false;
    };
    if (checkNearBorders(ci, cj, ax, az)) return true;
    int maxSteps = std::abs(endI - ci) + std::abs(endJ - cj) + 4;
    for (int s = 0; s < maxSteps && (ci != endI || cj != endJ); s++) {
        float tHit;
        if (tMaxX < tMaxZ) { tHit = tMaxX; tMaxX += tDeltaX; ci += stepI; }
        else { tHit = tMaxZ; tMaxZ += tDeltaZ; cj += stepJ; }
        if (tHit > 1.0001f) break;
        float tc = clampf(tHit, 0.f, 1.f);
        if (checkNearBorders(ci, cj, ax + dx * tc, az + dz * tc)) return true;
    }
    return checkNearBorders(endI, endJ, to.x, to.z);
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
    if (bigProps && lombardSolidAt(p)) return true;
    int i = (int)floorf((p.x - PG_X0) / PG_CELL), j = (int)floorf((p.z - PG_Z0) / PG_CELL);
    if (i < 0 || j < 0 || i >= pgW || j >= pgH) return false;
    return forEachPlatformInCell((size_t)j * pgW + i, p.x, p.z, 0.3f, [&](const Platform& pl) {
        bool big = bigProps && pl.kind == PK_PROP && std::max(pl.h0, pl.h1) - pl.base > 3.f && pl.x1 - pl.x0 > 2.f && pl.z1 - pl.z0 > 2.f;
        if (pl.kind != PK_BUILDING && pl.kind != PK_DECK && !big && !(piers && pl.kind == PK_PIER)) return false;
        return pl.contains(p.x, p.z, 0.3f) && p.y < pl.top(p.x, p.z) + 0.3f && p.y > pl.base;
    });
}

float World::ceiling(float x, float z, float feetY) const {
    int i = (int)floorf((x - PG_X0) / PG_CELL), j = (int)floorf((z - PG_Z0) / PG_CELL);
    float best = 1e9f;
    if (i < 0 || j < 0 || i >= pgW || j >= pgH) return best;
    forEachPlatformInCell((size_t)j * pgW + i, x, z, 0.f, [&](const Platform& pl) {
        if (pl.kind != PK_BUILDING && pl.kind != PK_DECK) return false;
        if (!pl.contains(x, z) || pl.base < feetY + 1.0f) return false;
        best = std::min(best, pl.base);
        return false;
    });
    return best;
}

static int doorCell(float x, float z) { return (int)floorf(x / 16.f) * 4096 + (int)floorf(z / 16.f); }

bool World::doorBlocked(float x, float z, float pad) const {
    if (doorWays.empty()) return false;
    float pad2 = pad * pad;
    size_t mask = doorWays.head.size() - 1;
    for (int dx = -1; dx <= 1; dx++)
        for (int dz = -1; dz <= 1; dz++) {
            int k = doorCell(x + dx * 16.f, z + dz * 16.f);
            size_t b = ((uint32_t)k * 2654435761u) & mask;
            for (uint32_t u = doorWays.head[b]; u != UINT32_MAX; u = doorWays.nodes[u].next) {
                const auto& nd = doorWays.nodes[u];
                if (nd.key == k && distToSeg2DSq(x, z, nd.val.x, nd.val.y, nd.val.z, nd.val.w) < pad2) return true;
            }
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
    stoops.forEach(doorCell(x, z), [&](const Stoop& st) {
        Vector2 n = st.out, t = {-n.y, n.x};
        // a route heading toward or away from the house (the cross street at a corner) passes beside it
        if ((routeDir.x != 0 || routeDir.y != 0) && fabsf(routeDir.x * n.x + routeDir.y * n.y) > 0.7f) return;
        float sa = n.x * st.x0 + n.y * st.z0, sb = n.x * st.x1 + n.y * st.z1;
        float ta = t.x * st.x0 + t.y * st.z0, tb = t.x * st.x1 + t.y * st.z1;
        float s0 = std::min(sa, sb), s1 = std::max(sa, sb), t0 = std::min(ta, tb), t1 = std::max(ta, tb);
        float ps = n.x * x + n.y * z, pt = t.x * x + t.y * z;
        if (ps >= s1 + R || ps < s0 - 0.5f) return;   // already clear in front, or beside the house itself
        float off = std::max(std::max(t0 - R - pt, pt - t1 - R), 0.f);   // how far before / after the steps
        if (off >= L) return;
        float k = 1.f - off / L, ease = k * k * (3 - 2 * k);
        float d = (s1 + R - ps) * ease;
        if (d > best) { best = d; bestN = n; }
    });
    return {bestN.x * best, bestN.y * best};
}

// Street furniture asks this before it goes down, so no lamp, tree or bin ends up inside a building or landmark
// (Coit Tower's base used to swallow the lamps and trees of the hilltop, a lamp head poking out of its roof).

bool World::buildingAt(float x, float z, float pad, float y0, float y1) const {
    if (pgrid.empty()) return false;
    int i0 = std::max((int)floorf((x - pad - PG_X0) / PG_CELL), 0), i1 = std::min((int)floorf((x + pad - PG_X0) / PG_CELL), pgW - 1);
    int j0 = std::max((int)floorf((z - pad - PG_Z0) / PG_CELL), 0), j1 = std::min((int)floorf((z + pad - PG_Z0) / PG_CELL), pgH - 1);
    i1 = std::max(i1, 0); j1 = std::max(j1, 0); i0 = std::min(i0, pgW - 1); j0 = std::min(j0, pgH - 1);
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
            if (forEachPlatformInCell((size_t)j * pgW + i, x, z, pad, [&](const Platform& pl) {
                    return pl.kind == PK_BUILDING && pl.contains(x, z, pad) && pl.base < y1 && std::max(pl.h0, pl.h1) > y0;
                })) return true;
        }
    return false;
}

int World::houseAt(float x, float z, float y) const {
    if (!houseGrid.empty() && pgW > 0 && pgH > 0) {
        int i = (int)floorf((x - PG_X0) / PG_CELL), j = (int)floorf((z - PG_Z0) / PG_CELL);
        if (i < 0 || j < 0 || i >= pgW || j >= pgH) return -1;
        for (int hi : houseGrid[(size_t)j * pgW + i]) {
            const House& h = houses[hi];
            if (x > h.x0 && x < h.x1 && z > h.z0 && z < h.z1 && y >= h.floorY - 0.5f && y < h.floorY + 3.6f) return hi;
        }
        return -1;
    }
    for (int i = 0; i < (int)houses.size(); i++) {
        const House& h = houses[i];
        if (x > h.x0 && x < h.x1 && z > h.z0 && z < h.z1 && y >= h.floorY - 0.5f && y < h.floorY + 3.6f) return i;
    }
    return -1;
}

bool World::onBridge(float x, float z) const {
    return (x > -1115 && x < -1085 && z < -1050 && z > -2340) || (z > 318 && z < 352 && x > 1320 && x < 3990);
}

const Pond* World::pondAt(float x, float z, float y) const {
    for (auto& pd : ponds) {
        if (x > pd.x0 && x < pd.x1 && z > pd.z0 && z < pd.z1) {
            float surf = std::isfinite(pd.y) ? pd.y : terrain(x, z);
            if (y < surf + 0.2f) return &pd;
        }
    }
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
    if (!in(i, j)) return false;
    switch (d) {
    case 0: return in(i + 1, j) && ex[j * ni + i];
    case 1: return in(i - 1, j) && ex[j * ni + i - 1];
    case 2: return in(i, j + 1) && ez[j * ni + i];
    default: return in(i, j - 1) && ez[(j - 1) * ni + i];
    }
}
void Grid::setEdge(int i, int j, int d, bool v) {
    if (!in(i, j)) return;
    switch (d) {
    case 0: if (in(i + 1, j)) ex[j * ni + i] = v; break;
    case 1: if (in(i - 1, j)) ex[j * ni + i - 1] = v; break;
    case 2: if (in(i, j + 1)) ez[j * ni + i] = v; break;
    default: if (in(i, j - 1)) ez[(j - 1) * ni + i] = v; break;
    }
}

