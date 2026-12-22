#include "instance_internal.h"
#include "world_internal.h"
#include "gfx_util.h"
#include "gl_headers.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>

void World::addStaticProp(const StaticPropInst& p) {
    std::lock_guard<std::mutex> lk(genLocks->propM);
    staticProps.push_back(p);
}

namespace inst {

void treeVariantLayout(int type, int variant, TreeSpec& out) {
    out.nLimbs = 0;
    out.nClouds = 0;
    int v = variant & 7;
    switch (type) {
    case 0: {
        RNG r(hashu(v, 500, 17));
        float th = 2.6f;
        out.limbs[out.nLimbs++] = {{0, -0.2f, 0}, {0, th, 0}, 0.2f, 0.11f, 6};
        for (int k = 0; k < 4; k++) {
            float a = k * TAU_F / 4.f + r.range(-0.4f, 0.4f), reach = (k == 3 ? 0.f : 1.5f);
            Vector3 from = {0, th * r.range(0.75f, 1.f), 0};
            Vector3 c = {cosf(a) * reach, (k == 3 ? 4.7f : r.range(3.5f, 4.2f)), sinf(a) * reach};
            out.limbs[out.nLimbs++] = {from, c, 0.09f, 0.04f, 5};
            out.clouds[out.nClouds++] = {c, {1.5f, 1.15f, 1.5f}, 24, 0.85f, 0.5f, 1.f, k == 3};
        }
        break;
    }
    case 1: {
        RNG r(hashu(v, 501, 17));
        out.limbs[out.nLimbs++] = {{0, -0.2f, 0}, {r.range(-0.1f, 0.1f), 8.0f, 0}, 0.25f, 0.04f, 6};
        for (int k = 0; k < 6; k++) {
            float t = (k + 0.5f) / 6.f, rr = 1.9f - 1.5f * t;
            out.clouds[out.nClouds++] = {{0, 1.2f + 6.2f * t, 0}, {rr, 0.75f, rr}, 22, 0.75f, 0.2f, 0.95f + 0.2f * t, k == 2};
        }
        break;
    }
    case 4: {
        RNG r(hashu(v, 504, 17));
        out.limbs[out.nLimbs++] = {{0, -0.2f, 0}, {0.3f, 3.0f, 0}, 0.55f, 0.3f, 7};
        for (int k = 0; k < 5; k++) {
            float a = k * TAU_F / 5.f + r.range(-0.3f, 0.3f), rr = r.range(2.8f, 4.4f);
            Vector3 elbow = {cosf(a) * rr * 0.45f, 3.6f + r.range(0, 0.8f), sinf(a) * rr * 0.45f};
            Vector3 c = {cosf(a) * rr, 4.9f + r.range(0, 1.2f), sinf(a) * rr};
            out.limbs[out.nLimbs++] = {{0.3f, 2.8f, 0}, elbow, 0.2f, 0.12f, 5};
            out.limbs[out.nLimbs++] = {elbow, c, 0.12f, 0.05f, 5};
            out.clouds[out.nClouds++] = {c, {2.5f, 1.6f, 2.5f}, 28, 0.95f, 0.55f, r.range(0.9f, 1.1f), k == 0};
        }
        out.clouds[out.nClouds++] = {{0, 6.2f, 0}, {2.6f, 1.4f, 2.6f}, 24, 0.95f, 0.55f, 1.f, false};
        break;
    }
    case 5: {
        out.limbs[out.nLimbs++] = {{0, -0.2f, 0}, {0, 24.f, 0}, 0.6f, 0.06f, 8};
        for (int k = 0; k < 8; k++) {
            float t = (k + 0.5f) / 8.f, rr = 3.0f - 2.4f * t;
            out.clouds[out.nClouds++] = {{0, 5.5f + 17.f * t, 0}, {rr, 1.1f, rr}, 22, 0.9f, 0.2f, 0.9f + 0.25f * t, k == 3};
        }
        break;
    }
    default: {
        RNG r(hashu(v, 503, 17));
        Vector3 top = {r.range(-0.4f, 0.4f), 6.0f, r.range(-0.4f, 0.4f)};
        out.limbs[out.nLimbs++] = {{0, -0.2f, 0}, top, 0.3f, 0.14f, 6};
        for (int k = 0; k < 5; k++) {
            float a = k * TAU_F / 5.f, rr = (k == 4 ? 0.f : 2.4f);
            Vector3 c = {top.x + cosf(a) * rr, top.y + (k == 4 ? 2.2f : r.range(0.4f, 1.4f)), top.z + sinf(a) * rr};
            out.limbs[out.nLimbs++] = {{top.x, top.y - 0.8f, top.z}, c, 0.1f, 0.04f, 5};
            out.clouds[out.nClouds++] = {c, {2.2f, 1.4f, 2.2f}, 24, 1.1f, 0.26f, 1.f, k == 4};
        }
        break;
    }
    }
}

namespace {

struct BatchSpan {
    int prefab = 0;
    int kind = -1;
    int firstInst = 0;
    int count = 0;
};

struct StaticCell {
    Vector3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
    std::vector<BatchSpan> spans;
};

// Compact 16-byte axis-aligned canopy blob instance (vs 52 B full 3x4 Inst matrix).
// pos: u16x3 normalized over cell [mn, mn + span]; rad: u16x3 normalized over [0, 64 m]; col: RGBA (a = M_FOLIAGE).
struct BlobInst {
    uint16_t px, py, pz;
    uint16_t rx, ry, rz;
    unsigned char r, g, b, a;
};
static_assert(sizeof(BlobInst) == 16, "compact BlobInst");

struct FarBlobCell {
    int fol = -1;
    Vector2 c0{}, c1{};
    Vector3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
    float span = 1.f;
    int firstInst = 0;
    int count = 0;
};

struct StaticState {
    unsigned vao = 0, vbo = 0, ibo = 0;
    unsigned blobVao = 0, blobIbo = 0;
    PrefabTable tbl;
    std::vector<StaticCell> cells;
    std::vector<FarBlobCell> farBlobs;
    std::vector<std::pair<float, const StaticCell*>> visCells;
    UniformLocCache<4> instOnCache;
    UniformLocCache<4> orgCache;
    bool ready = false;
} gStatic;

static inline int staticPrefabId(StaticPropKind kind, uint8_t variant) {
    if (kind >= SP_COUNT) return -1;
    int cnt = gStatic.tbl.kindCnt[kind];
    if (cnt <= 0) return -1;
    return gStatic.tbl.kindOff[kind] + (variant % cnt);
}

static inline Inst propToInst(const StaticPropInst& p) {
    float cy = cosf(p.yaw), sy = sinf(p.yaw), cp = cosf(p.pitch), sp = sinf(p.pitch), sc = p.scale;
    float fx = cp * cy * sc, fy = sp * sc, fz = cp * sy * sc;
    float r0x = -sy * sc, r0y = 0.f, r0z = cy * sc;
    float u0x = -sp * cy * sc, u0y = cp * sc, u0z = -sp * sy * sc;
    float ux = u0x, uy = u0y, uz = u0z;
    float rx = r0x, ry = r0y, rz = r0z;
    if (p.rollQ != 0) {
        float roll = unpackPropRoll(p.rollQ), cr = cosf(roll), sr = sinf(roll);
        ux = u0x * cr + r0x * sr; uy = u0y * cr + r0y * sr; uz = u0z * cr + r0z * sr;
        rx = -u0x * sr + r0x * cr; ry = -u0y * sr + r0y * cr; rz = -u0z * sr + r0z * cr;
    }
    Inst in;
    in.r[0] = fx; in.r[1] = ux; in.r[2]  = rx; in.r[3]  = p.x;
    in.r[4] = fy; in.r[5] = uy; in.r[6]  = ry; in.r[7]  = p.y;
    in.r[8] = fz; in.r[9] = uz; in.r[10] = rz; in.r[11] = p.z;
    in.c[0] = p.tint.r; in.c[1] = p.tint.g; in.c[2] = p.tint.b; in.c[3] = p.tint.a;
    return in;
}

static inline int staticCellKey(float x, float z) {
    return (int)floorf((z - WZ0) / 240.f) * 2000 + (int)floorf((x - WX0) / 240.f);
}

static int getInstOnLoc(const Shader& s) {
    return gStatic.instOnCache.get(s.id, [](unsigned id) { return glGetUniformLocation(id, "instOn"); });
}
static int getOrgLoc(const Shader& s) {
    return gStatic.orgCache.get(s.id, [](unsigned id) { return glGetUniformLocation(id, "chunkOrg"); });
}
static void bindBlobAttribsBytes(size_t baseByte) {
    glVertexAttribPointer(11, 3, GL_UNSIGNED_SHORT, GL_TRUE, sizeof(BlobInst), (void*)(baseByte + offsetof(BlobInst, px)));
    glVertexAttribPointer(12, 3, GL_UNSIGNED_SHORT, GL_TRUE, sizeof(BlobInst), (void*)(baseByte + offsetof(BlobInst, rx)));
    glVertexAttribPointer(14, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(BlobInst), (void*)(baseByte + offsetof(BlobInst, r)));
}

} // namespace

struct QPosKey {
    int64_t x, y, z;
    bool operator==(const QPosKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct QPosHash {
    size_t operator()(const QPosKey& k) const {
        uint64_t h = (uint64_t)k.x * 73856093ull ^ (uint64_t)k.y * 19349663ull ^ (uint64_t)k.z * 83492791ull;
        return (size_t)(h ^ (h >> 33));
    }
};

Prefab bakePrefab(const PrefBuilder& pb, BigVec<PrefVert>& outVerts,
                  float maxDist, bool castNear, bool castFar, float fixedH) {
    Prefab pf;
    pf.firstVert = (int)outVerts.size();
    pf.maxDist = maxDist;
    pf.castNear = castNear;
    pf.castFar = castFar;

    size_t nv = pb.mb.count();
    if (nv == 0) return pf;

    // Expand run-length encoded color and normal arrays
    std::vector<unsigned char> cols(nv * 4);
    uint32_t cur = 0;
    for (const auto& r : pb.mb.c) {
        for (; cur < r.end && cur < nv; cur++) memcpy(cols.data() + cur * 4, r.d, 4);
    }
    std::vector<signed char> nrms(nv * 4);
    cur = 0;
    for (const auto& r : pb.mb.n) {
        for (; cur < r.end && cur < nv; cur++) memcpy(nrms.data() + cur * 4, r.d, 4);
    }

    const float* v = pb.mb.v.data();
    size_t nt = nv / 3;
    std::vector<Vector3> faceN(nt);
    bool anySmooth = false;
    for (size_t t = 0; t < nt; t++) {
        size_t i0 = t * 3, i1 = i0 + 1, i2 = i0 + 2;
        Vector3 p0 = {v[i0 * 3], v[i0 * 3 + 1], v[i0 * 3 + 2]};
        Vector3 p1 = {v[i1 * 3], v[i1 * 3 + 1], v[i1 * 3 + 2]};
        Vector3 p2 = {v[i2 * 3], v[i2 * 3 + 1], v[i2 * 3 + 2]};
        Vector3 fn = Vector3CrossProduct(Vector3Subtract(p1, p0), Vector3Subtract(p2, p0));
        float l = Vector3Length(fn);
        faceN[t] = l > 1e-7f ? Vector3Scale(fn, 1.f / l) : V3(0, 1, 0);
        signed char w0 = nrms[i0 * 4 + 3];
        if (w0 == SMOOTH_CRISP || w0 == SMOOTH_ORGANIC) anySmooth = true;
    }

    // Group smooth vertices by quantized position so organic/crisp meshes smooth like bakeChunk()
    std::unordered_map<QPosKey, std::vector<size_t>, QPosHash> posMap;
    if (anySmooth) {
        posMap.reserve(nv);
        for (size_t i = 0; i < nv; i++) {
            signed char w = nrms[i * 4 + 3];
            if (w == SMOOTH_CRISP || w == SMOOTH_ORGANIC) {
                QPosKey key{(int64_t)llroundf(v[i * 3] * 1024.f), (int64_t)llroundf(v[i * 3 + 1] * 1024.f),
                            (int64_t)llroundf(v[i * 3 + 2] * 1024.f)};
                posMap[key].push_back(i / 3);
            }
        }
    }

    float maxR2 = 0.f, mnY = 1e9f, mxY = -1e9f;
    outVerts.reserve(outVerts.size() + nv);
    for (size_t i = 0; i < nv; i++) {
        float px = v[i * 3], py = v[i * 3 + 1], pz = v[i * 3 + 2];
        maxR2 = std::max(maxR2, px * px + py * py + pz * pz);
        mnY = std::min(mnY, py);
        mxY = std::max(mxY, py);

        signed char nx, ny, nz, nw;
        signed char w = nrms[i * 4 + 3];
        if (w == NRM_EXPLICIT) {
            nx = nrms[i * 4 + 0]; ny = nrms[i * 4 + 1]; nz = nrms[i * 4 + 2]; nw = NRM_EXPLICIT;
        } else if (w == NRM_GIVEN_AO) {
            nx = nrms[i * 4 + 0]; ny = nrms[i * 4 + 1]; nz = nrms[i * 4 + 2]; nw = 0;
        } else if (w == SMOOTH_FLAT) {
            Vector3 fn = faceN[i / 3];
            nx = (signed char)(fn.x * 126.f); ny = (signed char)(fn.y * 126.f); nz = (signed char)(fn.z * 126.f); nw = 0;
        } else {
            Vector3 fn = faceN[i / 3];
            float cosThr = (w == SMOOTH_ORGANIC) ? 0.25f : 0.82f;
            QPosKey key{(int64_t)llroundf(px * 1024.f), (int64_t)llroundf(py * 1024.f), (int64_t)llroundf(pz * 1024.f)};
            Vector3 acc = {0, 0, 0};
            auto it = posMap.find(key);
            if (it != posMap.end()) {
                for (size_t ti : it->second) {
                    Vector3 on = faceN[ti];
                    if (Vector3DotProduct(fn, on) >= cosThr) acc = Vector3Add(acc, on);
                }
            }
            float l = Vector3Length(acc);
            Vector3 nn = l > 1e-6f ? Vector3Scale(acc, 1.f / l) : fn;
            nx = (signed char)(nn.x * 126.f); ny = (signed char)(nn.y * 126.f); nz = (signed char)(nn.z * 126.f); nw = 0;
        }

        PrefVert pv;
        pv.px = px; pv.py = py; pv.pz = pz;
        pv.hGround = fixedH >= 0.f ? fixedH : std::max(0.f, py);
        pv.tintK = i < pb.tint.size() ? pb.tint[i] : 0.f;
        pv.nx = nx; pv.ny = ny; pv.nz = nz; pv.nw = nw;
        pv.r = cols[i * 4 + 0]; pv.g = cols[i * 4 + 1]; pv.b = cols[i * 4 + 2]; pv.a = cols[i * 4 + 3];
        outVerts.push_back(pv);
    }

    pf.vertCount = (int)nv;
    pf.maxRadius = sqrtf(maxR2);
    pf.minY = mnY;
    pf.maxY = mxY;
    return pf;
}


void freeStatic() {
    if (gStatic.vao) glDeleteVertexArrays(1, &gStatic.vao);
    if (gStatic.vbo) glDeleteBuffers(1, &gStatic.vbo);
    if (gStatic.ibo) glDeleteBuffers(1, &gStatic.ibo);
    if (gStatic.blobVao) glDeleteVertexArrays(1, &gStatic.blobVao);
    if (gStatic.blobIbo) glDeleteBuffers(1, &gStatic.blobIbo);
    gStatic.vao = gStatic.vbo = gStatic.ibo = 0;
    gStatic.blobVao = gStatic.blobIbo = 0;
    gStatic.tbl.prefabs.clear();
    gStatic.cells.clear();
    gStatic.farBlobs.clear();
    gStatic.visCells.clear();
    gStatic.tbl.farBlobPrefab = -1;
    gStatic.tbl.palmFarShadowPrefab = -1;
    gStatic.ready = false;
}

void uploadStatic(World& w) {
    freeStatic();
    BigVec<PrefVert> verts;
    verts.reserve(48000);
    buildStaticPrefabs(gStatic.tbl, verts);

    struct TmpCell {
        Vector3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
        std::unordered_map<int, std::vector<Inst>> byPref;
    };
    std::unordered_map<int, TmpCell> cellMap;
    cellMap.reserve(256);
    for (const auto& p : w.staticProps) {
        int pid = staticPrefabId(p.kind, p.variant);
        if (pid < 0) continue;
        const Prefab& pf = gStatic.tbl.prefabs[pid];
        int key = staticCellKey(p.x, p.z);
        TmpCell& tc = cellMap[key];
        float r = pf.maxRadius * p.scale;
        tc.mn.x = std::min(tc.mn.x, p.x - r);
        tc.mx.x = std::max(tc.mx.x, p.x + r);
        tc.mn.y = std::min(tc.mn.y, p.y + std::min(pf.minY * p.scale, -r));
        tc.mx.y = std::max(tc.mx.y, p.y + std::max(pf.maxY * p.scale, r));
        tc.mn.z = std::min(tc.mn.z, p.z - r);
        tc.mx.z = std::max(tc.mx.z, p.z + r);
        tc.byPref[pid].push_back(propToInst(p));
    }

    size_t nProps = w.staticProps.size();
    BigVec<Inst> allInst;
    allInst.reserve(nProps);

    gStatic.cells.reserve(cellMap.size());
    std::vector<int> pids;
    for (auto& kv : cellMap) {
        StaticCell sc;
        sc.mn = kv.second.mn;
        sc.mx = kv.second.mx;
        pids.clear();
        pids.reserve(kv.second.byPref.size());
        for (const auto& pkv : kv.second.byPref) pids.push_back(pkv.first);
        std::sort(pids.begin(), pids.end());
        sc.spans.reserve(pids.size());
        for (int pid : pids) {
            auto& vec = kv.second.byPref[pid];
            BatchSpan sp;
            sp.prefab = pid;
            sp.kind = -1;
            for (int k = 0; k < SP_COUNT; k++) {
                if (pid >= gStatic.tbl.kindOff[k] && pid < gStatic.tbl.kindOff[k] + gStatic.tbl.kindCnt[k]) {
                    sp.kind = k;
                    break;
                }
            }
            sp.firstInst = (int)allInst.size();
            sp.count = (int)vec.size();
            allInst.insert(allInst.end(), vec.begin(), vec.end());
            sc.spans.push_back(sp);
        }
        gStatic.cells.push_back(std::move(sc));
    }
    cellMap.clear();

    BigVec<BlobInst> allBlobs;
    if (!w.folCells.empty()) {
        allBlobs.reserve(w.leafSrcs.size());
        gStatic.farBlobs.reserve(w.folCells.size());
        auto packPos = [](float v, float mn, float invSpan) -> uint16_t {
            return (uint16_t)std::clamp((long)lroundf((v - mn) * invSpan * 65535.f), 0l, 65535l);
        };
        auto packRad = [](float r) -> uint16_t {
            return (uint16_t)std::clamp((long)lroundf(r * (65535.f / 64.f)), 0l, 65535l);
        };
        for (int ci = 0; ci < (int)w.folCells.size(); ci++) {
            const FoliageCell& fc = w.folCells[ci];
            if (fc.s1 <= fc.s0) continue;
            FarBlobCell fb;
            fb.fol = ci;
            fb.c0 = fc.c0;
            fb.c1 = fc.c1;
            fb.firstInst = (int)allBlobs.size();
            fb.count = fc.s1 - fc.s0;
            Vector3 cMn{1e9f, 1e9f, 1e9f}, cMx{-1e9f, -1e9f, -1e9f};
            for (int si = fc.s0; si < fc.s1; si++) {
                const LeafSrc& s = w.leafSrcs[si];
                Vector3 rad = s.rad();
                float rx = rad.x * 0.88f, ry = rad.y * 0.88f, rz = rad.z * 0.88f;
                fb.mn.x = std::min(fb.mn.x, s.c.x - rx); fb.mx.x = std::max(fb.mx.x, s.c.x + rx);
                fb.mn.y = std::min(fb.mn.y, s.c.y - 0.8f * ry); fb.mx.y = std::max(fb.mx.y, s.c.y + ry);
                fb.mn.z = std::min(fb.mn.z, s.c.z - rz); fb.mx.z = std::max(fb.mx.z, s.c.z + rz);
                cMn.x = std::min(cMn.x, s.c.x); cMx.x = std::max(cMx.x, s.c.x);
                cMn.y = std::min(cMn.y, s.c.y); cMx.y = std::max(cMx.y, s.c.y);
                cMn.z = std::min(cMn.z, s.c.z); cMx.z = std::max(cMx.z, s.c.z);
            }
            fb.span = std::max({cMx.x - cMn.x, cMx.y - cMn.y, cMx.z - cMn.z, 1.f});
            fb.mn = {std::min(fb.mn.x, cMn.x), std::min(fb.mn.y, cMn.y), std::min(fb.mn.z, cMn.z)};
            // Ensure normalized offset covers [fb.mn, fb.mn + fb.span] for every center in the cell.
            fb.span = std::max({cMx.x - fb.mn.x, cMx.y - fb.mn.y, cMx.z - fb.mn.z, 1.f});
            float invSpan = 1.f / fb.span;
            for (int si = fc.s0; si < fc.s1; si++) {
                const LeafSrc& s = w.leafSrcs[si];
                Vector3 rad = s.rad();
                BlobInst bi{};
                bi.px = packPos(s.c.x, fb.mn.x, invSpan);
                bi.py = packPos(s.c.y, fb.mn.y, invSpan);
                bi.pz = packPos(s.c.z, fb.mn.z, invSpan);
                bi.rx = packRad(rad.x * 0.88f);
                bi.ry = packRad(rad.y * 0.88f);
                bi.rz = packRad(rad.z * 0.88f);
                bi.r = s.base.r; bi.g = s.base.g; bi.b = s.base.b; bi.a = M_FOLIAGE;
                allBlobs.push_back(bi);
            }
            gStatic.farBlobs.push_back(fb);
        }
    }

    std::vector<StaticPropInst>().swap(w.staticProps);

    if ((allInst.empty() && allBlobs.empty()) || verts.empty()) return;

    glGenBuffers(1, &gStatic.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, gStatic.vbo);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(PrefVert), verts.data(), GL_STATIC_DRAW);

    auto bindPrefVerts = []() {
        glBindBuffer(GL_ARRAY_BUFFER, gStatic.vbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PrefVert), (void*)offsetof(PrefVert, px));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PrefVert), (void*)offsetof(PrefVert, hGround));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_BYTE, GL_TRUE, sizeof(PrefVert), (void*)offsetof(PrefVert, nx));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(PrefVert), (void*)offsetof(PrefVert, r));
    };

    if (!allInst.empty()) {
        glGenVertexArrays(1, &gStatic.vao);
        glBindVertexArray(gStatic.vao);
        bindPrefVerts();
        glGenBuffers(1, &gStatic.ibo);
        glBindBuffer(GL_ARRAY_BUFFER, gStatic.ibo);
        glBufferData(GL_ARRAY_BUFFER, allInst.size() * sizeof(Inst), allInst.data(), GL_STATIC_DRAW);
        for (int i = 0; i < 3; i++) {
            glEnableVertexAttribArray(11 + i);
            glVertexAttribDivisor(11 + i, 1);
        }
        glEnableVertexAttribArray(14);
        glVertexAttribDivisor(14, 1);
        bindInstAttribsBytes(0);
    }

    if (!allBlobs.empty()) {
        glGenVertexArrays(1, &gStatic.blobVao);
        glBindVertexArray(gStatic.blobVao);
        bindPrefVerts();
        glGenBuffers(1, &gStatic.blobIbo);
        glBindBuffer(GL_ARRAY_BUFFER, gStatic.blobIbo);
        glBufferData(GL_ARRAY_BUFFER, allBlobs.size() * sizeof(BlobInst), allBlobs.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(11);
        glVertexAttribDivisor(11, 1);
        glEnableVertexAttribArray(12);
        glVertexAttribDivisor(12, 1);
        glEnableVertexAttribArray(14);
        glVertexAttribDivisor(14, 1);
        bindBlobAttribsBytes(0);
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    gStatic.ready = true;
    TraceLog(LOG_INFO, "SFSKATE: static instancing uploaded %zu props + %zu compact far blobs (%zu cells, %.2f MB GPU)",
             nProps, allBlobs.size(), gStatic.cells.size(),
             (verts.size() * sizeof(PrefVert) + allInst.size() * sizeof(Inst) + allBlobs.size() * sizeof(BlobInst)) / 1048576.0);
}

void drawStaticPass(const World& w, const Camera3D& cam, float nearD, float farD, const Shader& sh) {
    if (!gStatic.ready) return;
    rlDrawRenderBatchActive();
    rlEnableShader(sh.id);
    Matrix mvp = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    rlSetUniformMatrix(sh.locs[SHADER_LOC_MATRIX_MVP], mvp);
    int locOn = getInstOnLoc(sh);
    int locOrg = getOrgLoc(sh);
    ViewFrustum fr = ViewFrustum::fromMVP(cam, mvp);

    if (gStatic.vao) {
        glUniform1i(locOn, 2);
        glBindVertexArray(gStatic.vao);
        glBindBuffer(GL_ARRAY_BUFFER, gStatic.ibo);

        gStatic.visCells.clear();
        for (const auto& cell : gStatic.cells) {
            float nearest = fr.testBox(cell.mn, cell.mx, nearD, farD);
            if (nearest >= 0.f) gStatic.visCells.push_back({nearest, &cell});
        }
        std::sort(gStatic.visCells.begin(), gStatic.visCells.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        const bool isFar = nearD > 100.f;
        for (const auto& vc : gStatic.visCells) {
            float nearest = vc.first;
            const auto& spans = vc.second->spans;
            for (size_t si = 0; si < spans.size(); si++) {
                const auto& sp = spans[si];
                bool useFarLod = false;
                if (sp.kind >= 0 && gStatic.tbl.kindFarLod[sp.kind] >= 0) {
                    useFarLod = isFar || (sp.kind == SP_PALM ? nearest > 150.f : nearest > 110.f);
                }
                int farLodId = useFarLod ? gStatic.tbl.kindFarLod[sp.kind] : -1;
                const Prefab& pf = gStatic.tbl.prefabs[farLodId >= 0 ? farLodId : sp.prefab];
                if (nearest > pf.maxDist || nearD > pf.maxDist) continue;
                int firstInst = sp.firstInst, count = sp.count;
                if (farLodId >= 0) {
                    while (si + 1 < spans.size() && spans[si + 1].kind == sp.kind &&
                           spans[si + 1].firstInst == firstInst + count) {
                        count += spans[si + 1].count;
                        si++;
                    }
                }
                bindInstAttribsBytes((size_t)firstInst * sizeof(Inst));
                glDrawArraysInstanced(GL_TRIANGLES, pf.firstVert, pf.vertCount, count);
            }
        }
    }

    if (gStatic.blobVao && gStatic.tbl.farBlobPrefab >= 0 && !gStatic.farBlobs.empty()) {
        const Prefab& bpf = gStatic.tbl.prefabs[gStatic.tbl.farBlobPrefab];
        glUniform1i(locOn, 3);
        glBindVertexArray(gStatic.blobVao);
        glBindBuffer(GL_ARRAY_BUFFER, gStatic.blobIbo);
        for (const auto& fb : gStatic.farBlobs) {
            float nearest = fr.testBox(fb.mn, fb.mx, nearD, farD);
            if (nearest < 0.f || nearest > bpf.maxDist) continue;
            float dc = boxDist2D(fb.c0, fb.c1, cam.position.x, cam.position.z);
            if (nearD < 200.f && dc < DETAIL_DIST && fb.fol >= 0 && fb.fol < (int)w.folCells.size() && w.folCells[fb.fol].ready()) continue;
            if (locOrg >= 0) glUniform4f(locOrg, fb.mn.x, fb.mn.y, fb.mn.z, fb.span);
            bindBlobAttribsBytes((size_t)fb.firstInst * sizeof(BlobInst));
            glDrawArraysInstanced(GL_TRIANGLES, bpf.firstVert, bpf.vertCount, fb.count);
        }
        if (locOrg >= 0) glUniform4f(locOrg, 0.f, 0.f, 0.f, 0.f);
    }

    glUniform1i(locOn, 0);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    rlDisableShader();
}

int drawStaticCasters(const World& w, Matrix lightView, float half, float zFar, const Shader& sh, bool far, bool coarseFoliage) {
    if (!gStatic.ready) return 0;
    const bool coarse = far || coarseFoliage;
    rlDrawRenderBatchActive();
    rlEnableShader(sh.id);
    Matrix mvp = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    rlSetUniformMatrix(sh.locs[SHADER_LOC_MATRIX_MVP], mvp);
    int locOn = getInstOnLoc(sh);
    int locOrg = getOrgLoc(sh);
    int drawn = 0;

    if (gStatic.vao) {
        glUniform1i(locOn, 2);
        glBindVertexArray(gStatic.vao);
        glBindBuffer(GL_ARRAY_BUFFER, gStatic.ibo);

        for (const auto& cell : gStatic.cells) {
            if (!inLightBox(lightView, half, zFar, cell.mn, cell.mx)) continue;
            const auto& spans = cell.spans;
            for (size_t si = 0; si < spans.size(); si++) {
                const auto& sp = spans[si];
                const Prefab& pf = gStatic.tbl.prefabs[sp.prefab];
                if (far ? !pf.castFar : !pf.castNear) continue;
                int lodId = -1;
                if (coarse && sp.kind >= 0) {
                    if (sp.kind == SP_PALM && gStatic.tbl.palmFarShadowPrefab >= 0) lodId = gStatic.tbl.palmFarShadowPrefab;
                    else if (gStatic.tbl.kindFarLod[sp.kind] >= 0) lodId = gStatic.tbl.kindFarLod[sp.kind];
                }
                if (lodId >= 0) {
                    int firstInst = sp.firstInst, count = sp.count;
                    while (si + 1 < spans.size() && spans[si + 1].kind == sp.kind &&
                           spans[si + 1].firstInst == firstInst + count) {
                        const Prefab& npf = gStatic.tbl.prefabs[spans[si + 1].prefab];
                        if (far ? !npf.castFar : !npf.castNear) break;
                        count += spans[si + 1].count;
                        si++;
                    }
                    const Prefab& usePf = gStatic.tbl.prefabs[lodId];
                    bindInstAttribsBytes((size_t)firstInst * sizeof(Inst));
                    glDrawArraysInstanced(GL_TRIANGLES, usePf.firstVert, usePf.vertCount, count);
                    drawn++;
                    continue;
                }
                bindInstAttribsBytes((size_t)sp.firstInst * sizeof(Inst));
                glDrawArraysInstanced(GL_TRIANGLES, pf.firstVert, pf.vertCount, sp.count);
                drawn++;
            }
        }
    }

    if (gStatic.blobVao && gStatic.tbl.farBlobPrefab >= 0 && !gStatic.farBlobs.empty()) {
        const Prefab& bpf = gStatic.tbl.prefabs[gStatic.tbl.farBlobPrefab];
        glUniform1i(locOn, 3);
        glBindVertexArray(gStatic.blobVao);
        glBindBuffer(GL_ARRAY_BUFFER, gStatic.blobIbo);
        for (const auto& fb : gStatic.farBlobs) {
            if (!coarse && fb.fol >= 0 && fb.fol < (int)w.folCells.size() && w.folCells[fb.fol].ready()) continue;
            if (!inLightBox(lightView, half, zFar, fb.mn, fb.mx)) continue;
            if (locOrg >= 0) glUniform4f(locOrg, fb.mn.x, fb.mn.y, fb.mn.z, fb.span);
            bindBlobAttribsBytes((size_t)fb.firstInst * sizeof(BlobInst));
            glDrawArraysInstanced(GL_TRIANGLES, bpf.firstVert, bpf.vertCount, fb.count);
            drawn++;
        }
        if (locOrg >= 0) glUniform4f(locOrg, 0.f, 0.f, 0.f, 0.f);
    }

    glUniform1i(locOn, 0);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    rlDisableShader();
    return drawn;
}

} // namespace inst
