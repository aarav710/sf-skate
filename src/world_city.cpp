// Parallel city mesh batching, trees/shrubs/flowers, street furniture, intersections, and parks.
#include "world_city_internal.h"
#include "models.h"
#include "instance.h"
#include <atomic>
#include <climits>
#include <thread>

// ---------------------------------------------------------------- fast foliage & per-cell parallel batch engine
namespace {
constexpr float CHUNK_SZ = 400.f;
inline int cellKeyOf(float x, float z) {
    return (int)floorf((z - WZ0) / CHUNK_SZ) * 1000 + (int)floorf((x - WX0) / CHUNK_SZ);
}

inline void emitLeafCloudFast(MeshBuilder& m, Vector3 c, Vector3 rad, int count, float len, float width,
                              Color base, uint32_t seed, bool withCore) {
    if (!m.leafSrc && !(m.detailB && m.detailB != &m)) {
        RNG lr(1); lr.s = seed;
        m.leafCloud(c, rad, count, len, width, base, lr, withCore, 0.f);
        return;
    }
    LeafSrc src = LeafSrc::make(c, rad, len, width, 0.f, base, seed, (uint16_t)count, withCore);
    if (m.leafSrc) m.leafSrc->push_back(src);
    if (m.detailB && m.detailB != &m) {
        m.detailB->leafCloud(src);
    }
}

struct RoadJob { Vector2 q[4]; float off; Color c; bool noShadow; };
struct ShopJob { float x0, z0, x1, z1, top; int facing; };
struct TreeJob {
    float x, y, z, s, rot;
    Color leafCol;
    int type;
    uint8_t variant;
    uint32_t cloudSeeds[8];
};
struct ShrubJob {
    float x, y, z, s;
    bool flowering;
    uint32_t rngStart;
    uint32_t cloudSeeds[3];
    uint32_t postCloudRng[3];
};
struct BoxJob { Vector3 mn, mx; Color side, top; float ao; };
struct PrismJob { Vector3 base; int n; float r0, r1, h; Color side, top; float rot; };

enum JobKind : uint32_t {
    JK_ROAD = 0, JK_SHOP = 1, JK_BLDG = 2, JK_TREE = 3, JK_SHRUB = 4,
    JK_BOX = 5, JK_PRISM = 6
};

struct CellBucket {
    MeshBuilder* m = nullptr;
    MeshBuilder* mDet = nullptr;
    MeshBuilder* mNoSh = nullptr;
    size_t estMainVerts = 0, estLeafSrcs = 0;
    std::vector<uint32_t> order;
    std::vector<RoadJob> roads;
    std::vector<ShopJob> shops;
    std::vector<BuildingJob> bldgs;
    std::vector<TreeJob> trees;
    std::vector<ShrubJob> shrubs;
    std::vector<BoxJob> boxes;
    std::vector<PrismJob> prisms;
    std::vector<Platform> outPlats;
    std::vector<Seat> outSeats;
};

struct CityBatch {
    int depth = 0;
    int lastKey = INT_MIN;
    int lastIdx = -1;
    std::unordered_map<int, int> keyToIdx;
    std::vector<CellBucket> buckets;

    CellBucket& bucket(World& w, float x, float z) {
        int key = cellKeyOf(x, z);
        if (key == lastKey) return buckets[lastIdx];
        auto it = keyToIdx.find(key);
        if (it != keyToIdx.end()) {
            lastKey = key; lastIdx = it->second;
            return buckets[it->second];
        }
        MeshBuilder& mbRef = w.mb(x, z);
        MeshBuilder& detRef = w.builders[key + LAYER_DETAIL_STATIC * LAYER_STRIDE];
        MeshBuilder& noShRef = w.builders[key + LAYER_DETAIL_NOSHADOW * LAYER_STRIDE];
        int idx = (int)buckets.size();
        keyToIdx.emplace(key, idx);
        buckets.emplace_back();
        buckets.back().m = &mbRef;
        buckets.back().mDet = &detRef;
        buckets.back().mNoSh = &noShRef;
        lastKey = key; lastIdx = idx;
        return buckets.back();
    }
};
thread_local CityBatch gBatch;

static void emitTreeMesh(MeshBuilder& m, const TreeJob& j) {
    // Non-palm trunks & limbs are GPU-instanced via SP_TREE0..5; emit canopy leaf clouds at exact branch tips.
    inst::TreeSpec spec;
    inst::treeVariantLayout(j.type, j.variant, spec);
    float cy = cosf(j.rot), sy = sinf(j.rot);
    for (int k = 0; k < spec.nClouds; k++) {
        const auto& cl = spec.clouds[k];
        Vector3 c = {j.x + (cy * cl.pos.x - sy * cl.pos.z) * j.s,
                     j.y + cl.pos.y * j.s,
                     j.z + (sy * cl.pos.x + cy * cl.pos.z) * j.s};
        emitLeafCloudFast(m, c, Vector3Scale(cl.rad, j.s), cl.count,
                          cl.len * j.s, cl.width * j.s,
                          scaleC(j.leafCol, cl.shade), j.cloudSeeds[k], cl.withCore);
    }
}

static void emitShrubMesh(MeshBuilder& m, const ShrubJob& j) {
    RNG r(1); r.s = j.rngStart;
    Color leaf = jitterC(col(78, 136, 56), r, 0.14f);
    int n = r.irange(2, 3);
    for (int k = 0; k < n; k++) {
        float a = r.range(0, TAU_F), rr = k == 0 ? 0 : 0.55f * j.s;
        emitLeafCloudFast(m, {j.x + cosf(a) * rr, j.y + 0.5f * j.s, j.z + sinf(a) * rr},
                          {0.75f * j.s, 0.55f * j.s, 0.75f * j.s}, 16, 0.42f * j.s, 0.26f * j.s, leaf, j.cloudSeeds[k], k == 0);
        r.s = j.postCloudRng[k];
    }
    if (j.flowering) {
        static const Color P[] = {col(226, 70, 120), col(246, 206, 64), col(240, 240, 236), col(150, 90, 200), col(236, 110, 60)};
        Color pc = P[r.irange(0, 4)];
        for (int k = 0; k < 7; k++) {
            float a = r.range(0, TAU_F), rr = r.range(0.1f, 0.7f) * j.s;
            Vector3 p = {j.x + cosf(a) * rr, j.y + r.range(0.4f, 0.95f) * j.s, j.z + sinf(a) * rr};
            m.leaf(p, V3(cosf(a), 0.8f, sinf(a)), 0.2f, 0.18f, r.range(0, TAU_F), pc);
        }
    }
}

template <class V>
static inline void reserveGrow(V& vec, size_t add) {
    size_t need = vec.size() + add;
    if (need > vec.capacity()) {
        size_t cap = std::max(need + (need >> 3), vec.capacity() * 2);
        vec.reserve(cap);
    }
}

static void runBucket(World& w, CellBucket& bk) {
    MeshBuilder& m = *bk.m;
    if (bk.estMainVerts) {
        reserveGrow(m.v, bk.estMainVerts * 3);
        size_t estRuns = bk.estMainVerts / 4 + 16;
        reserveGrow(m.c, estRuns);
        reserveGrow(m.n, estRuns);
    }
    if (bk.estLeafSrcs && m.leafSrc) reserveGrow(*m.leafSrc, bk.estLeafSrcs);
    for (uint32_t tag : bk.order) {
        uint32_t kind = tag >> 28, idx = tag & 0x0FFFFFFFu;
        switch (kind) {
        case JK_ROAD:  drapePoly(w, bk.roads[idx].noShadow ? *bk.mNoSh : m, bk.roads[idx].q, 4, bk.roads[idx].off, bk.roads[idx].c); break;
        case JK_SHOP: {
            const ShopJob& sj = bk.shops[idx];
            ShopfrontSpec sp;
            sp.x0 = sj.x0; sp.z0 = sj.z0; sp.x1 = sj.x1; sp.z1 = sj.z1;
            sp.facing = sj.facing; sp.maxTopY = sj.top;
            sp.deferPlats = &bk.outPlats; sp.deferSeats = &bk.outSeats;
            sp.detailM = bk.mDet; sp.noShadowM = bk.mNoSh;
            addShopfront(w, m, sp);
            break;
        }
        case JK_BLDG:  emitBuildingMesh(w, m, bk.mDet, bk.mNoSh, bk.bldgs[idx], &bk.outPlats, &bk.outSeats); break;
        case JK_TREE:  emitTreeMesh(m, bk.trees[idx]); break;
        case JK_SHRUB: emitShrubMesh(m, bk.shrubs[idx]); break;
        case JK_BOX:   m.box(bk.boxes[idx].mn, bk.boxes[idx].mx, bk.boxes[idx].side, bk.boxes[idx].top, bk.boxes[idx].ao); break;
        case JK_PRISM: {
            const PrismJob& p = bk.prisms[idx];
            m.prism(p.base, p.n, p.r0, p.r1, p.h, p.side, p.top, p.rot);
            break;
        }
        }
    }
}
}   // namespace

void beginCityBatch() { gBatch.depth++; }

void endCityBatch(World& w) {
    CityBatch& batch = gBatch;
    if (batch.depth <= 0) return;
    if (--batch.depth > 0) return;
    if (batch.buckets.empty()) return;

    // Sort bucket indices largest-first for clean dynamic load balancing across cores
    std::vector<size_t> work(batch.buckets.size());
    size_t totalJobs = 0;
    for (size_t i = 0; i < work.size(); i++) {
        work[i] = i;
        totalJobs += batch.buckets[i].order.size();
    }
    std::sort(work.begin(), work.end(), [&](size_t a, size_t b) {
        return batch.buckets[a].estMainVerts > batch.buckets[b].estMainVerts;
    });

    unsigned nt = std::max(1u, std::thread::hardware_concurrency());
    nt = (unsigned)std::min<size_t>(nt, work.size());
    if (nt <= 1 || totalJobs < 32) {
        for (size_t bi : work) runBucket(w, batch.buckets[bi]);
    } else {
        std::atomic<size_t> next{0};
        auto worker = [&]() {
            for (;;) {
                size_t k = next.fetch_add(1, std::memory_order_relaxed);
                if (k >= work.size()) break;
                runBucket(w, batch.buckets[work[k]]);
            }
        };
        std::vector<std::thread> threads;
        threads.reserve(nt - 1);
        for (unsigned t = 1; t < nt; t++) threads.emplace_back(worker);
        worker();
        for (auto& th : threads) th.join();
    }
    // Flush deferred outdoor prop platforms & seats deterministically on the main thread
    for (const CellBucket& bk : batch.buckets) {
        for (const Platform& p : bk.outPlats) w.addPlat(p);
        for (const Seat& s : bk.outSeats) w.seats.push_back(s);
    }
    std::unordered_map<int, int>().swap(batch.keyToIdx);
    std::vector<CellBucket>().swap(batch.buckets);
    batch.lastKey = INT_MIN;
    batch.lastIdx = -1;
}

bool cityBatchRoad(World& w, Vector2 mid, const Vector2 q[4], float off, Color c, bool noShadow) {
    if (gBatch.depth <= 0 || w.layer != LAYER_MAIN) return false;
    CellBucket& bk = gBatch.bucket(w, mid.x, mid.y);
    uint32_t idx = (uint32_t)bk.roads.size();
    RoadJob rj{{q[0], q[1], q[2], q[3]}, off, c, noShadow};
    bk.roads.push_back(rj);
    bk.order.push_back((JK_ROAD << 28) | idx);
    bk.estMainVerts += noShadow ? 0 : 12;
    return true;
}


bool cityBatchBuilding(World& w, float x, float z, const BuildingJob& bj, size_t estMainVerts) {
    if (gBatch.depth <= 0 || w.layer != LAYER_MAIN) return false;
    CellBucket& bk = gBatch.bucket(w, x, z);
    uint32_t idx = (uint32_t)bk.bldgs.size();
    bk.bldgs.push_back(bj);
    bk.order.push_back((JK_BLDG << 28) | idx);
    bk.estMainVerts += estMainVerts;
    return true;
}

bool cityBatchShop(World& w, float x0, float z0, float x1, float z1, float top, int facing) {
    if (gBatch.depth <= 0 || w.layer != LAYER_MAIN) return false;
    CellBucket& bk = gBatch.bucket(w, (x0 + x1) / 2, (z0 + z1) / 2);
    uint32_t idx = (uint32_t)bk.shops.size();
    bk.shops.push_back({x0, z0, x1, z1, top, facing});
    bk.order.push_back((JK_SHOP << 28) | idx);
    bk.estMainVerts += 160;
    return true;
}
// ---------------------------------------------------------------- trees, lamps
float World::treesNear(float x, float z) const {
    int cx = (int)floorf(x / 25.f), cz = (int)floorf(z / 25.f);
    float n = 0;
    for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++) {
            auto it = treeCells.find((cz + dz) * 100000 + cx + dx);
            if (it != treeCells.end()) n += it->second * (dx == 0 && dz == 0 ? 1.f : 0.5f);
        }
    return n;
}

void World::addTree(float x, float z, int type, float s, RNG& r, bool solid, bool streetOK) {
    if (solid && doorBlocked(x, z, 2.6f)) return; // never plant a trunk in front of a front door
    // ...nor in a traffic lane, on the sidewalk walking line (the street trees stand 1 m+ outside it) or on a promenade
    // (walkers follow these without dodging trunks)
    if (solid && !streetOK && (nearGridStreet(x, z, 0.5f) || nearPedPath(x, z, 2.2f))) return;
    float y = terrain(x, z);
    if (y < 0.8f) return;
    if (buildingAt(x, z, 0.5f * s, y - 0.2f, y + 5.f)) return;   // not inside a building or landmark base
    treeCells[(int)floorf(z / 25.f) * 100000 + (int)floorf(x / 25.f)]++;
    if (solid) {
        float pr = type == 4 ? 0.45f * s : type == 5 ? 0.5f * s : 0.3f * s;
        addPlat({x - pr, x + pr, z - pr, z + pr, y + 5, y + 5, y - 1, 0, PK_POLE});
    }

    Color bark = jitterC(col(96, 72, 52), r, 0.15f);
    Color leaf = jitterC(type == 1 ? col(56, 104, 62) : type == 3 ? col(112, 134, 96) : col(88, 150, 62), r, 0.1f);
    float rot = r.range(0, TAU_F);
    TreeJob tj{};
    tj.x = x; tj.y = y; tj.z = z; tj.s = s; tj.rot = rot; tj.leafCol = leaf; tj.type = type;
    tj.variant = (uint8_t)(hashu((int)(x * 4.f), (int)(z * 4.f), 30 + type) & 7u);
    Color barkCol = bark;
    inst::StaticPropKind spKind = inst::SP_TREE3;
    size_t nClouds = 0;
    switch (type) {
    case 0:
        spKind = inst::SP_TREE0;
        nClouds = 4;
        for (int k = 0; k < 4; k++) {
            r.next(); r.next();
            if (k != 3) r.next();
            tj.cloudSeeds[k] = r.s;
            MeshBuilder::skipLeafCloud(24, 0.f, r);
        }
        break;
    case 1:
        spKind = inst::SP_TREE1;
        nClouds = 6;
        r.next();
        for (int k = 0; k < 6; k++) {
            tj.cloudSeeds[k] = r.s;
            MeshBuilder::skipLeafCloud(22, 0.f, r);
        }
        break;
    case 2: {
        // GPU-instanced palm tree (8 deterministic variants; preserve exact RNG draws)
        r.next();
        for (int k = 0; k < 11; k++) { r.next(); r.next(); r.next(); }
        for (int k = 0; k < 6; k++) { r.next(); r.next(); }
        uint8_t var = (uint8_t)(hashu((int)(x * 4.f), (int)(z * 4.f), 22) & 7u);
        addStaticProp({inst::SP_PALM, var, 0, x, y, z, rot, 0.f, s, WHITE});
        return;
    }
    case 4:
        spKind = inst::SP_TREE4;
        nClouds = 6;
        barkCol = jitterC(col(84, 70, 58), r, 0.1f);
        tj.leafCol = jitterC(col(80, 124, 54), r, 0.1f);
        for (int k = 0; k < 5; k++) {
            r.next(); r.next(); r.next(); r.next(); r.next();
            tj.cloudSeeds[k] = r.s;
            MeshBuilder::skipLeafCloud(28, 0.f, r);
        }
        tj.cloudSeeds[5] = r.s;
        MeshBuilder::skipLeafCloud(24, 0.f, r);
        break;
    case 5:
        spKind = inst::SP_TREE5;
        nClouds = 8;
        barkCol = jitterC(col(122, 64, 46), r, 0.1f);
        tj.leafCol = jitterC(col(38, 76, 48), r, 0.1f);
        for (int k = 0; k < 8; k++) {
            tj.cloudSeeds[k] = r.s;
            MeshBuilder::skipLeafCloud(22, 0.f, r);
        }
        break;
    default:
        spKind = inst::SP_TREE3;
        nClouds = 5;
        r.next(); r.next();
        for (int k = 0; k < 5; k++) {
            if (k != 4) r.next();
            tj.cloudSeeds[k] = r.s;
            MeshBuilder::skipLeafCloud(24, 0.f, r);
        }
        break;
    }

    addStaticProp({spKind, tj.variant, 0, x, y, z, rot, 0.f, s, barkCol});

    if (gBatch.depth > 0 && layer == LAYER_MAIN) {
        CellBucket& bk = gBatch.bucket(*this, x, z);
        uint32_t idx = (uint32_t)bk.trees.size();
        bk.trees.push_back(tj);
        bk.order.push_back((JK_TREE << 28) | idx);
        bk.estLeafSrcs += nClouds;
    } else {
        emitTreeMesh(mb(x, z), tj);
    }
}

// Low bush: a few overlapping clumps of small leaves close to the ground, optionally dotted with flowers.
void World::addShrub(float x, float z, float s, RNG& r, bool flowering) {
    float y = terrain(x, z);
    if (y < 0.8f) return;
    ShrubJob sj{};
    sj.x = x; sj.y = y; sj.z = z; sj.s = s; sj.flowering = flowering; sj.rngStart = r.s;
    r.next(); // leaf
    int n = r.irange(2, 3);
    for (int k = 0; k < n; k++) {
        r.next(); // a
        sj.cloudSeeds[k] = r.s;
        MeshBuilder::skipLeafCloud(16, 0.f, r);
        sj.postCloudRng[k] = r.s;
    }
    if (flowering) {
        r.next(); // pc
        for (int k = 0; k < 28; k++) r.next();
    }
    if (gBatch.depth > 0 && layer == LAYER_MAIN) {
        CellBucket& bk = gBatch.bucket(*this, x, z);
        uint32_t idx = (uint32_t)bk.shrubs.size();
        bk.shrubs.push_back(sj);
        bk.order.push_back((JK_SHRUB << 28) | idx);
        bk.estMainVerts += flowering ? 42 : 0;
        bk.estLeafSrcs += (size_t)n;
    } else {
        emitShrubMesh(mb(x, z), sj);
    }
}

// A patch of individual flowers with stems and leaves, in a mixed color or two.
void World::addFlowerBed(float x0, float z0, float x1, float z1, int count, RNG& r) {
    static const Color P[] = {col(228, 64, 112), col(250, 210, 60), col(244, 244, 240), col(160, 96, 210), col(240, 120, 56), col(230, 60, 60)};
    Color a = P[r.irange(0, 5)], b = P[r.irange(0, 5)];
    for (int k = 0; k < count; k++) {
        float x = r.range(x0, x1), z = r.range(z0, z1), y = terrain(x, z);
        if (y < 0.8f) continue;
        float fh = r.range(0.28f, 0.55f);
        Color petal = r.chance(0.6f) ? a : b;
        // Preserve exact RNG draws matching MeshBuilder::flower()
        uint32_t seed = r.s;
        r.next(); r.next(); // top
        r.next(); r.next(); // 2 leaves
        int np = 5 + (r.next() & 1);
        for (int i = 0; i < np; i++) r.next();
        uint8_t var = (uint8_t)(seed & 7u);
        float yaw = ((seed >> 3) & 0xFF) * (TAU_F / 256.f);
        addStaticProp({inst::SP_FLOWER, var, 0, x, y, z, yaw, 0.f, fh, petal});
    }
}

void World::addLamp(float x, float z, float yaw) {
    if (doorBlocked(x, z, 2.1f)) return;
    float y = terrain(x, z);
    // keep the pole out of buildings and landmark bases, and the arm's lamp head out of their walls
    Vector3 head = {x + cosf(yaw) * 1.4f, y + 6.6f, z + sinf(yaw) * 1.4f};
    if (buildingAt(x, z, 0.2f, y - 0.2f, y + 6.6f) || buildingAt(head.x, head.z, 0.3f, head.y - 0.3f, head.y + 0.1f)) return;
    lamps.push_back({head.x, head.y - 0.4f, head.z});
    addPlat({x - 0.15f, x + 0.15f, z - 0.15f, z + 0.15f, y + 6.5f, y + 6.5f, y - 1, 0, PK_POLE});
    addStaticProp({inst::SP_LAMP, 0, 0, x, y, z, yaw, 0.f, 1.f, WHITE});
}

void World::addClutter(Vector2 p, Vector2 f, Vector2 o, int kind, uint32_t h) {
    float y = terrain(p.x, p.y);
    if (buildingAt(p.x, p.y, kind == 5 ? 2.2f : 1.0f, y - 0.2f, y + 2.6f)) return;   // not inside a building or landmark base
    auto at = [&](float alongF, float up, float outO) { return V3(p.x + f.x * alongF + o.x * outO, y + up, p.y + f.y * alongF + o.y * outO); };
    auto pole = [&](float alongF, float outO, float hw, float top) {   // collision for something small and solid
        Vector3 q = at(alongF, 0, outO);
        addPlat({q.x - hw, q.x + hw, q.z - hw, q.z + hw, y + top, y + top, y - 1, 0, PK_POLE});
    };
    float yaw = atan2f(-o.x, o.y);
    uint8_t mirror = (f.x * o.y - f.y * o.x < 0.f) ? 1u : 0u;
    switch (kind) {
    case 0: {
        pole(0, 0, 0.18f, 0.75f);
        static const Color CAP[] = {col(40, 90, 170), col(200, 40, 40), col(230, 190, 40), col(240, 240, 235)};
        addStaticProp({inst::SP_HYDRANT, 0, 0, p.x, y, p.y, yaw, 0.f, 1.f, CAP[(h >> 17) % 4]});
        break;
    }
    case 1:
        pole(0, 0, 0.3f, 1.0f);
        addStaticProp({inst::SP_TRASHCAN, 0, 0, p.x, y, p.y, yaw, 0.f, 1.f, WHITE});
        break;
    case 2: {
        static const Color NB[] = {col(30, 70, 160), col(200, 40, 40), col(230, 190, 40), col(40, 120, 70), col(230, 230, 230), col(120, 60, 140)};
        int n = 2 + (h >> 18) % 2;
        Vector3 q0 = at(-n * 0.28f, 0, -0.25f), q1 = at(n * 0.28f, 0, 0.25f);
        addPlat({std::min(q0.x, q1.x), std::max(q0.x, q1.x), std::min(q0.z, q1.z), std::max(q0.z, q1.z), y + 1.05f, y + 1.05f, y - 1, 0, PK_POLE});
        for (int k = 0; k < n; k++) {
            float a = (k - (n - 1) * 0.5f) * 0.56f;
            Vector3 q = at(a, 0, 0);
            addStaticProp({inst::SP_NEWSBOX, 0, 0, q.x, terrain(q.x, q.z), q.z, yaw, 0.f, 1.f, NB[(h >> (20 + k * 3)) % 6]});
        }
        break;
    }
    case 3: {
        static const Color BK[] = {col(200, 40, 40), col(30, 30, 34), col(40, 100, 170), col(230, 230, 225), col(60, 140, 90), col(230, 140, 40)};
        pole(0.15f, 0, 0.6f, 0.9f);
        addStaticProp({inst::SP_BIKERACK, 0, 0, p.x, y, p.y, yaw, 0.f, 1.f, WHITE});
        int bikes = 1 + (h >> 18) % 2;
        auto H = [&](float hx, float hz) { return terrain(hx, hz); };
        for (int k = 0; k < bikes; k++) {
            float a = k ? 0.7f : -0.2f;
            Vector3 q = at(a, 0, 0);
            float qy = 0.f, bp = 0.f, br = 0.f;
            fitVehicleSlope(q.x, q.z, yaw, 0.25f, 0.52f, H, qy, bp, br);
            addStaticProp({inst::SP_BIKE, 0, packPropRoll(br), q.x, qy, q.z, yaw, bp, 1.f, BK[(h >> (20 + k * 3)) % 6]});
        }
        break;
    }
    case 4: {
        static const Color SC[] = {col(90, 200, 70), col(30, 30, 32), col(230, 70, 60), col(240, 210, 50)};
        pole(0, 0, 0.35f, 1.0f);
        int n = 1 + (h >> 18) % 3;
        auto H = [&](float hx, float hz) { return terrain(hx, hz); };
        for (int k = 0; k < n; k++) {
            float a = (k - (n - 1) * 0.5f) * 0.42f;
            Vector3 q = at(a, 0, 0);
            float qy = 0.f, sp = 0.f, sr = 0.f;
            fitVehicleSlope(q.x, q.z, yaw, 0.20f, 0.42f, H, qy, sp, sr);
            addStaticProp({inst::SP_SCOOTER, mirror, packPropRoll(sr), q.x, qy, q.z, yaw, sp, 1.f, SC[(h >> (20 + k * 2)) % 4]});
        }
        break;
    }
    case 5: {
        float L = 1.9f;
        for (int a = -1; a <= 1; a += 2) seats.push_back({at(a * 0.45f, 0.49f, 0.42f), atan2f(-o.y, -o.x), false});
        Vector3 q0 = at(-L, 0, 0.5f), q1 = at(L, 0, 0.62f);
        addPlat({std::min(q0.x, q1.x), std::max(q0.x, q1.x), std::min(q0.z, q1.z), std::max(q0.z, q1.z), y + 2.3f, y + 2.3f, y - 1, 0, PK_POLE});
        for (int a = -1; a <= 1; a += 2) pole(a * L, -0.6f, 0.08f, 2.4f);
        auto box = [&](float f0, float f1, float o0, float o1, float top, float base, uint8_t pk) {
            Vector3 c0 = at(f0, 0, o0), c1 = at(f1, 0, o1);
            addPlat({std::min(c0.x, c1.x), std::max(c0.x, c1.x), std::min(c0.z, c1.z), std::max(c0.z, c1.z), y + top, y + top, base, 0, pk});
        };
        box(-L - 0.05f, -L + 0.05f, -0.55f, 0.55f, 2.15f, y - 1, PK_POLE);   // glass end panel
        box(L - 0.06f, L + 0.06f, -0.55f, 0.55f, 2.2f, y - 1, PK_POLE);      // ad panel
        pole(-L - 0.4f, 0.75f, 0.06f, 2.9f);                                   // stop sign pole
        box(-L - 0.15f, L + 0.15f, -0.77f, 0.73f, 2.56f, y + 2.44f, PK_DECK);  // roof: a ceiling to bump your head on
        addStaticProp({inst::SP_SHELTER, mirror, 0, p.x, y, p.y, yaw, 0.f, 1.f, WHITE});
        break;
    }
    }
}

// Intersections: traffic signals downtown (a pole on the near-right corner of each approach with a mast arm over
// the lanes; the lamps themselves are drawn live by Traffic), four-way stop signs in the neighborhoods, manhole
// covers in the road, a few letting off steam.
void World::buildIntersections(const Grid& g) {
    signals.assign((size_t)g.ni * g.nj, 0);
    for (int j = 0; j < g.nj; j++)
        for (int i = 0; i < g.ni; i++) {
            if (!g.nodeOk(i, j)) continue;
            bool ex = g.edge(i, j, 0) || g.edge(i, j, 1), ez = g.edge(i, j, 2) || g.edge(i, j, 3);
            Vector2 n = g.node(i, j);
            float md, rs;
            if (marketDist(n.x, n.y, &md) && md < 30) continue;
            if (n.y > 800 && railDistance(n.x, n.y, &rs) < 20) continue;
            if (i == 24 || terrain(n.x, n.y) < 1.f) continue;   // the Embarcadero has its own median
            int style = buildStyleAt(n.x, n.y);
            uint32_t hh = hashu(i, j, 404);
            // manhole covers out in the lanes
            for (int d = 0; d < 4; d++) {
                if (!g.edge(i, j, d) || ((hh >> d) & 1)) continue;
                Vector2 dir = {(float)DI[d], (float)DJ[d]}, right = {-dir.y, dir.x};
                Vector2 q = {n.x + dir.x * 16.f + right.x * 2.2f, n.y + dir.y * 16.f + right.y * 2.2f};
                float qy = 0.f, mp = 0.f, mr = 0.f;
                auto H = [&](float hx, float hz) { return terrain(hx, hz) + 0.085f; };
                fitVehicleSlope(q.x, q.y, 0.f, 0.36f, 0.36f, H, qy, mp, mr);
                addStaticProp({inst::SP_MANHOLE, 0, packPropRoll(mr), q.x, qy, q.y, 0.f, mp, 1.f, WHITE});
                bool steamy = style == BS_TOWERS || style == BS_MIDRISE || style == BS_MISSION || style == BS_WHARF;
                if (steamy && hash01(i * 4 + d, j, 77) < 0.16f) steamVents.push_back({q.x, qy, q.y});
            }
            if (!ex || !ez) continue;
            bool signal = style == BS_TOWERS || style == BS_MIDRISE || style == BS_MISSION || style == BS_WHARF;
            if (signal) signals[(size_t)j * g.ni + i] = 1;
            // each approach: arriving from direction d means heading -dir; its curb is on the driver's right
            for (int d = 0; d < 4; d++) {
                if (!g.edge(i, j, d)) continue;
                Vector2 head = {-(float)DI[d], -(float)DJ[d]}, right = {-head.y, head.x};
                // the near-right corner, 7.7 m out from both streets
                Vector2 c = {n.x - head.x * 7.7f + right.x * 7.7f, n.y - head.y * 7.7f + right.y * 7.7f};
                if (doorBlocked(c.x, c.y, 3.6f)) continue;
                float y = terrain(c.x, c.y);
                if (buildingAt(c.x, c.y, 0.3f, y - 0.2f, y + 6.5f)) continue;   // a corner inside a landmark's base
                Vector3 face = {-head.x, 0, -head.y};   // toward the oncoming cars
                if (signal) {
                    Vector2 tip = {c.x - right.x * 5.2f, c.y - right.y * 5.2f};
                    for (int k = 0; k < 2; k++) {   // one head hanging from the arm, one on the pole at eye level
                        Vector3 hp = k ? V3(c.x + face.x * 0.18f, y + 3.1f, c.y + face.z * 0.18f) : V3(tip.x, y + 5.35f, tip.y);
                        signalHeads.push_back({Vector3Add(hp, Vector3Scale(face, 0.17f)), {face.x, face.z}, (int)(j * g.ni + i), (uint8_t)(d < 2 ? 0 : 1)});
                    }
                    addPlat({c.x - 0.15f, c.x + 0.15f, c.y - 0.15f, c.y + 0.15f, y + 6.3f, y + 6.3f, y - 1, 0, PK_POLE});
                } else {
                    addPlat({c.x - 0.08f, c.x + 0.08f, c.y - 0.08f, c.y + 0.08f, y + 2.6f, y + 2.6f, y - 1, 0, PK_POLE});
                }
                float yaw = atan2f(face.z, face.x);
                addStaticProp({signal ? inst::SP_SIGNAL : inst::SP_STOPSIGN, 0, 0, c.x, y, c.y, yaw, 0.f, 1.f, WHITE});
            }
        }
}

void World::buildStreetFurniture(const Grid& g, bool oakland) {
    beginCityBatch();
    RNG r(oakland ? 4242 : 2424);
    for (int j = 0; j < g.nj; j++)
        for (int i = 0; i < g.ni; i++)
            for (int d = 0; d < 4; d += 2) {
                if (!g.edge(i, j, d)) continue;
                Vector2 a = g.node(i, j);
                Vector2 dir = {(float)DI[d], (float)DJ[d]}, right = {-dir.y, dir.x};
                float L = g.sp;
                bool embarcadero = !oakland && i == 24 && d == 2;
                int slot = 0;
                for (float s = 15; s < L - 13; s += 7.5f, slot++) {
                    Vector2 c = Vector2Add(a, Vector2Scale(dir, s));
                    float rs;
                    if (!oakland && c.y > 800 && railDistance(c.x, c.y, &rs) < 12) continue;
                    if (embarcadero) { // palm-lined median on the Embarcadero
                        if (slot % 3 == 0) addTree(c.x, c.y, 2, r.range(0.9f, 1.15f), r, true, true);
                        continue;
                    }
                    int style = buildStyleAt(c.x, c.y);
                    for (int side = -1; side <= 1; side += 2) {
                        Vector2 lat = Vector2Scale(right, (float)side);
                        // street lamp
                        if ((slot + (side > 0 ? 0 : 2)) % 4 == 0) {
                            Vector2 p = Vector2Add(c, Vector2Scale(lat, 7.7f));
                            if (terrain(p.x, p.y) > 1 && !doorBlocked(p.x, p.y, 2.1f)) addLamp(p.x, p.y, atan2f(-lat.y, -lat.x));
                            continue;
                        }
                        // parked car
                        float md;
                        bool nearMarket = !oakland && (marketDist(c.x, c.y, &md) ? md < 16 : false);
                        if (!nearMarket && r.chance(style == BS_TOWERS ? 0.08f : 0.16f)) {
                            Vector2 p = Vector2Add(c, Vector2Scale(lat, 5.6f));
                            float yaw = atan2f(dir.y * side, dir.x * side);
                            float h0 = terrain(p.x - dir.x * 2, p.y - dir.y * 2), h1 = terrain(p.x + dir.x * 2, p.y + dir.y * 2);
                            int type = r.chance(0.2f) ? CT_SUV : (r.chance(0.08f) ? CT_VAN : CT_SEDAN);
                            const CarModel& cm = carModel(type);
                            Color carC = randomCarColor(r);
                            if (doorBlocked(p.x, p.y, 3.4f)) continue;
                            // Selectively replace a parked car on flat commercial streets with an SF Shared Spaces parklet!
                            uint32_t pkH = hashu((int)floorf(c.x * 2.f) + side * 13, (int)floorf(c.y * 2.f), 611);
                            bool commercialStreet = !oakland && (style == BS_MIDRISE || style == BS_WHARF ||
                                (style == BS_MISSION && (i == 14 || i == 15 || j == 17 || j == 19)) ||
                                (style == BS_ROWHOUSE && inNorthBeachDistrict(c.x, c.y)));
                            if (commercialStreet && s >= 22.f && s <= L - 22.f && fabsf(h1 - h0) < 0.25f &&
                                (pkH & 0xFFu) < 58u && !doorBlocked(p.x, p.y, 4.2f)) {
                                Vector2 pp = Vector2Add(c, Vector2Scale(lat, 5.90f));
                                float py = terrain(pp.x, pp.y);
                                if (py > 1.2f && !buildingAt(pp.x, pp.y, 1.4f, py - 0.1f, py + 2.6f)) {
                                    // Local +Z = (-lat) points toward street traffic; local -Z opens to sidewalk
                                    float pYaw = atan2f(lat.x, -lat.y);
                                    static const Color PK_ACC[] = {col(42, 86, 62), col(148, 46, 42), col(36, 62, 102), col(176, 128, 46), WHITE};
                                    float ex = fabsf(dir.x) > 0.5f ? 2.72f : 1.02f, ez = fabsf(dir.x) > 0.5f ? 1.02f : 2.72f;
                                    emitParklet(*this, {pp.x, py, pp.y}, pYaw, (uint8_t)((pkH >> 8) & 1u), PK_ACC[(pkH >> 9) % 5], ex, ez);
                                    continue;
                                }
                            }
                            float y = 0.f, pitch = 0.f, roll = 0.f;
                            auto H = [&](float hx, float hz) { return terrain(hx, hz) + 0.08f; };
                            fitVehicleSlope(p.x, p.y, yaw, cm.halfLen * 0.72f, cm.halfWid * 0.85f, H, y, pitch, roll);
                            addStaticProp({inst::SP_CAR, (uint8_t)type, packPropRoll(roll), p.x, y, p.y, yaw, pitch, 1.f, carC});
                            float hl = cm.halfLen, hw = cm.halfWid;
                            float ex = fabsf(dir.x) > 0.5f ? hl : hw, ez = fabsf(dir.x) > 0.5f ? hw : hl;
                            addPlat({p.x - ex, p.x + ex, p.y - ez, p.y + ez, y + cm.height - 0.1f, y + cm.height - 0.1f, y - 0.8f, 0, PK_CAR});
                            continue;
                        }
                        // sidewalk tree
                        bool leafy = style == BS_ROWHOUSE || style == BS_MISSION || style == BS_SUNSET || style == BS_OAK || style == BS_MIDRISE;
                        if (leafy && r.chance(0.22f)) {
                            Vector2 p = Vector2Add(c, Vector2Scale(lat, 10.1f));
                            if (terrain(p.x, p.y) > 1.2f && !doorBlocked(p.x, p.y, 2.6f)) addTree(p.x, p.y, r.chance(0.15f) ? 2 : 0, r.range(0.8f, 1.1f), r, true);
                        }
                        // curbside clutter between the parked cars and the walking line (hashed, so the rest of the
                        // street keeps its layout). Shelters and news boxes cluster downtown, bikes and bins everywhere.
                        if (!nearMarket && slot % 2 == 1) {
                            uint32_t hh = hashu((int)floorf(c.x * 3.f) + side * 7, (int)floorf(c.y * 3.f), 99);
                            float u = (hh & 0xFFFF) / 65536.f;
                            bool busy = style == BS_TOWERS || style == BS_MIDRISE || style == BS_MISSION || style == BS_WHARF || style == BS_OAK_DOWNTOWN;
                            int kind = -1;
                            if (u < 0.07f) kind = 0;
                            else if (u < (busy ? 0.15f : 0.11f)) kind = 1;
                            else if (u < (busy ? 0.2f : 0.12f)) kind = 2;
                            else if (u < (busy ? 0.25f : 0.15f)) kind = 3;
                            else if (u < (busy ? 0.3f : 0.17f)) kind = 4;
                            else if (busy && u < 0.33f && s > 30 && s < L - 30) kind = 5;
                            Vector2 p = Vector2Add(c, Vector2Scale(lat, kind == 5 ? 8.55f : 7.75f));
                            if (kind >= 0 && terrain(p.x, p.y) > 1.f && !doorBlocked(p.x, p.y, kind == 5 ? 4.6f : 3.9f))
                                addClutter(p, dir, Vector2Scale(lat, -1.f), kind, hh);
                        }
                    }
                }
            }
    endCityBatch(*this);
}

// ---------------------------------------------------------------- parks and nature
void World::buildParks() {
    beginCityBatch();
    RNG r(5150);
    auto qBox = [&](float x, float z, Vector3 mn, Vector3 mx, Color side, Color top, float ao) {
        if (gBatch.depth > 0 && layer == LAYER_MAIN) {
            CellBucket& bk = gBatch.bucket(*this, x, z);
            uint32_t idx = (uint32_t)bk.boxes.size();
            bk.boxes.push_back({mn, mx, side, top, ao});
            bk.order.push_back((JK_BOX << 28) | idx);
            bk.estMainVerts += 30;
        } else {
            mb(x, z).box(mn, mx, side, top, ao);
        }
    };
    // Golden Gate Park: forest with meadows, JFK Drive through the middle, Stow Lake
    float pz0 = gz(12) + 8, pz1 = gz(14) - 8;
    roadStrip(*this, {gx(0) - 60, 335}, {gx(8), 335}, 5.0f, 5.0f, 0, 0.08f, C_ASPHALT);
    // the lake sits in a basin dug into the slope (rawHeight), so the whole pond is drawn as water
    ponds.push_back({STOW_LAKE.x0, STOW_LAKE.z0, STOW_LAKE.x1, STOW_LAKE.z1, "lake", STOW_LAKE.y});
    {
        MeshBuilder& m = mb(-800, 390);
        float e = POND_SHEET, y = STOW_LAKE.y;
        m.quad({STOW_LAKE.x0 - e, y, STOW_LAKE.z0 - e}, {STOW_LAKE.x1 + e, y, STOW_LAKE.z0 - e}, {STOW_LAKE.x1 + e, y, STOW_LAKE.z1 + e},
               {STOW_LAKE.x0 - e, y, STOW_LAKE.z1 + e}, col(40, 90, 100, M_WATER));
    }
    for (int k = 0; k < 2600; k++) {
        float x = r.range(-1460, gx(8) - 6), z = r.range(pz0, pz1);
        if (fabsf(z - 335) < 9) continue;
        if (x > -850 && x < -750 && z > 355 && z < 425) continue;
        if (hash01((int)floorf(x / 70), (int)floorf(z / 70), 9) < 0.3f) continue; // meadow
        addTree(x, z, r.chance(0.4f) ? 3 : (r.chance(0.5f) ? 1 : 0), r.range(0.9f, 1.4f), r, true);
    }
    // Presidio forest (keep the bridge approach clear)
    for (int k = 0; k < 2400; k++) {
        float x = r.range(-1440, gx(4) - 6), z = r.range(-1060, gz(4) - 6);
        if (fabsf(x + 1100) < 24) continue;
        if (terrain(x, z) < 3) continue;
        addTree(x, z, r.chance(0.55f) ? 3 : 1, r.range(0.9f, 1.5f), r, true);
    }
    // smaller parks: scatter trees over zones that have them
    struct PZ { float x0, z0, x1, z1; int n; };
    PZ small[] = {{gx(12), gz(17), gx(13), gz(18), 30}, {gx(11), gz(5), gx(12), gz(6), 30}, {gx(20), gz(2), gx(21), gz(3), 18},
                  {-605, 575, -435, 805, 120}, {-510, 435, -350, 605, 60}, {800, -960, 960, -800, 35},
                  {-610, 1190, -390, 1410, 120}, {gx(9), gz(11), gx(10), gz(12), 10}};
    for (auto& p : small)
        for (int k = 0; k < p.n; k++) {
            float x = r.range(p.x0 + 6, p.x1 - 6), z = r.range(p.z0 + 6, p.z1 - 6);
            int zf = zoneFlags(x, z, true);
            if (!(zf & (Z_TREES | Z_GRASS))) continue;
            if (sq(x - 880) + sq(z + 880) < sq(30)) continue; // Coit Tower base
            if (sq(x + 470) + sq(z - 770) < sq(30)) continue; // Sutro Tower base
            addTree(x, z, r.chance(0.3f) ? 2 : (r.chance(0.5f) ? 3 : 0), r.range(0.9f, 1.3f), r, true);
        }
    // Twin Peaks / Bernal scrub
    for (int k = 0; k < 400; k++) {
        float a = r.range(0, TAU_F), d = sqrtf(r.f()) * 170;
        float x = -295 + cosf(a) * d, z = 895 + sinf(a) * d;
        if (hash01((int)x, (int)z) < 0.5f) continue;
        float y = terrain(x, z);
        Color sc = jitterC(col(110, 120, 70), r, 0.15f);
        float rot = r.f();
        if (gBatch.depth > 0 && layer == LAYER_MAIN) {
            CellBucket& bk = gBatch.bucket(*this, x, z);
            uint32_t idx = (uint32_t)bk.prisms.size();
            bk.prisms.push_back({{x, y - 0.3f, z}, 5, 1.2f, 0.5f, 1.2f, sc, col(100, 115, 65), rot});
            bk.order.push_back((JK_PRISM << 28) | idx);
            bk.estMainVerts += 45;
        } else {
            mb(x, z).prism({x, y - 0.3f, z}, 5, 1.2f, 0.5f, 1.2f, sc, col(100, 115, 65), rot);
        }
    }
    // Marin, Angel Island, Yerba Buena: decorative trees (out of reach, no collision)
    for (int k = 0; k < 2500; k++) {
        float x = r.range(-2800, -200), z = r.range(-3800, -2350);
        float h = terrain(x, z);
        if (h < 6 || h > 230) continue;
        if (hash01((int)floorf(x / 120), (int)floorf(z / 120), 4) < 0.45f) continue;
        bool nearVista = sq(x + 1100) + sq(z + 2410) < sq(140);
        if (nearVista && sq(x + 1100) + sq(z + 2410) < sq(80)) continue;
        addTree(x, z, r.chance(0.6f) ? 3 : 1, r.range(1.0f, 1.8f), r, nearVista);
    }
    for (int k = 0; k < 600; k++) {
        float a = r.range(0, TAU_F), d = sqrtf(r.f()) * 470;
        float x = 330 + cosf(a) * d, z = -3050 + sinf(a) * d * 0.8f;
        if (terrain(x, z) > 6) addTree(x, z, r.chance(0.5f) ? 3 : 1, r.range(1.2f, 1.9f), r, false);
    }
    for (int k = 0; k < 220; k++) {
        float x = r.range(2460, 2790), z = r.range(60, 300);
        if (terrain(x, z) > 5 && fabsf(z - 335) > 22) addTree(x, z, r.chance(0.5f) ? 3 : 1, r.range(1.0f, 1.5f), r, false);
    }
    // Sausalito & East Bay hillside houses (scenery)
    for (int k = 0; k < 500; k++) {
        float x = r.range(-700, -200), z = r.range(-3100, -2450);
        float h = terrain(x, z);
        if (h < 4 || h > 90) continue;
        Color c = PASTEL[r.irange(0, 11)];
        float w = r.range(6, 10), d = r.range(6, 10), ht = r.range(5, 9);
        qBox(x, z, {x, h - 2, z}, {x + w, h + ht, z + d}, withMat(c, M_PLAIN), col(110, 90, 80, M_ROOF), 0.8f);
    }
    for (int k = 0; k < 2500; k++) {
        float x = r.range(4720, 6300), z = r.range(-2500, 2500);
        float h = terrain(x, z);
        if (h < 4 || h > 260) continue;
        if (h > 120 && r.chance(0.6f)) { addTree(x, z, 3, r.range(1.5f, 2.2f), r, false); continue; }
        Color c = r.chance(0.5f) ? PASTEL[r.irange(0, 11)] : STONE[r.irange(0, 7)];
        float w = r.range(8, 14), ht = r.range(5, 9), d = r.range(8, 14);
        qBox(x, z, {x, h - 2, z}, {x + w, h + ht, z + d}, withMat(c, M_PLAIN), col(110, 90, 80, M_ROOF), 0.8f);
    }
    // south of the city (Daly City) – scenery houses beyond the street grid
    for (int k = 0; k < 900; k++) {
        float x = r.range(-1400, 1300), z = r.range(1860, 2450);
        float h = terrain(x, z);
        if (h < 2 || h > 150) continue;
        if (sq(x - 1000) + sq(z - 2450) < sq(320)) continue; // Sign Hill stays bare
        float rs;
        if (railDistance(x, z, &rs) < 22) continue;
        Color c = PASTEL[r.irange(0, 11)];
        float w = r.range(8, 12), ht = r.range(5, 8), d = r.range(10, 16);
        Color rf = withMat(jitterC(col(196, 170, 150), r, 0.1f), M_ROOF);
        qBox(x, z, {x, h - 2, z}, {x + w, h + ht, z + d}, withMat(c, M_PLAIN), rf, 0.8f);
    }
    endCityBatch(*this);
}
