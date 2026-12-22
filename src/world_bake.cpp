// Multithreaded chunk baking (vertex smoothing, packing, deduplication, and standalone VAO/VBO upload).
#include "world_gpu_internal.h"
#include "gl_headers.h"
#include <cassert>
#include <climits>
#include <cstring>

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
        float h = w.hfCompacted ? w.terrain(x, z) : w.terrainRaw(x, z);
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
            g.gy = (g.c[3] == M_INTERIOR) ? (vy - 100.f) : fastGroundH(vx, vz);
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
                    g.gy = (g.c[3] == M_INTERIOR) ? (g.y - 100.f) : fastGroundH(g.x, g.z);
                }
            } else {
                for (int k = 0; k < 3; k++) {
                    GVert& g = gt[k];
                    if (g.n[3] == SMOOTH_FLAT) {
                        g.n[0] = qx; g.n[1] = qy; g.n[2] = qz; g.n[3] = 0;
                        g.gy = (g.c[3] == M_INTERIOR) ? (g.y - 100.f) : fastGroundH(g.x, g.z);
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
                g.gy = (g.c[3] == M_INTERIOR) ? (g.y - 100.f) : fastGroundH(g.x, g.z);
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
                    g.gy = (g.c[3] == M_INTERIOR) ? (g.y - 100.f) : fastGroundH(g.x, g.z);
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
    float gx = NAN, gz = NAN, gh = 0.f;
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
            if (g.c[3] == M_INTERIOR) { g.gy = g.y - 100.f; continue; }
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

template <class V> static inline uint64_t hashVert(const V& v) {
    static_assert(sizeof(V) == 14 || sizeof(V) == 24, "QV or FV");
    uint64_t h = 0x9E3779B97F4A7C15ull;
    if constexpr (sizeof(V) == 14) {
        uint64_t w0, w1 = 0;
        memcpy(&w0, (const char*)&v, 8);
        memcpy(&w1, (const char*)&v + 8, 5);
        h = (h ^ w0) * 0xff51afd7ed558ccdull; h ^= h >> 31;
        h = (h ^ w1) * 0xff51afd7ed558ccdull; h ^= h >> 31;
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
    static_assert(sizeof(V) == 14 || sizeof(V) == 24, "QV or FV");
    if constexpr (sizeof(V) == 14) {
        uint64_t a0, b0, a1 = 0, b1 = 0;
        memcpy(&a0, (const char*)&a, 8); memcpy(&b0, (const char*)&b, 8);
        memcpy(&a1, (const char*)&a + 8, 5); memcpy(&b1, (const char*)&b + 8, 5);
        return ((a0 ^ b0) | (a1 ^ b1)) == 0;
    } else {
        uint64_t a0, a1, a2, b0, b1, b2;
        memcpy(&a0, (const char*)&a, 8); memcpy(&b0, (const char*)&b, 8);
        memcpy(&a1, (const char*)&a + 8, 8); memcpy(&b1, (const char*)&b + 8, 8);
        memcpy(&a2, (const char*)&a + 16, 8); memcpy(&b2, (const char*)&b + 16, 8);
        return ((a0 ^ b0) | (a1 ^ b1) | (a2 ^ b2)) == 0;
    }
}

// Shared open-addressing vertex deduplication table reused by both packed QV and float FV paths.
template <class V>
struct VertDedup {
    BigVec<V>* uniq = nullptr;
    BigVec<uint32_t>* table = nullptr;
    uint32_t* tbl = nullptr;
    size_t cap = 0, mask = 0, maxCap = 0;

    void init(BigVec<V>& u, BigVec<uint32_t>& t, size_t targetCap, size_t capLimit, size_t estUniq) {
        uniq = &u;
        table = &t;
        maxCap = capLimit;
        cap = 64;
        while (cap < targetCap && (maxCap == 0 || cap < maxCap)) cap <<= 1;
        mask = cap - 1;
        table->resize(cap);
        tbl = table->data();
        memset(tbl, 0xFF, cap * sizeof(uint32_t));
        uniq->clear();
        if (uniq->capacity() < estUniq) uniq->reserve(estUniq);
    }

    void clear() {
        uniq->clear();
        memset(tbl, 0xFF, cap * sizeof(uint32_t));
    }

    void maybeGrow() {
        if (uniq->size() * 4 < cap * 3) return;
        if (maxCap != 0 && cap >= maxCap) return;
        cap <<= 1;
        mask = cap - 1;
        table->resize(cap);
        tbl = table->data();
        memset(tbl, 0xFF, cap * sizeof(uint32_t));
        for (uint32_t u = 0; u < (uint32_t)uniq->size(); u++) {
            size_t rs = hashVert((*uniq)[u]) & mask;
            while (tbl[rs] != UINT32_MAX) rs = (rs + 1) & mask;
            tbl[rs] = u;
        }
    }

    uint32_t insert(const V& v, uint64_t h) {
        size_t s = h & mask;
        while (tbl[s] != UINT32_MAX && !eqVert((*uniq)[tbl[s]], v)) s = (s + 1) & mask;
        if (tbl[s] == UINT32_MAX) { tbl[s] = (uint32_t)uniq->size(); uniq->push_back(v); }
        return tbl[s];
    }

    uint32_t insert(const V& v) { return insert(v, hashVert(v)); }
};

// Merge identical vertices (open-addressing hash on the raw bytes), keeping first-seen order.
template <class V, class F>
static void dedup(size_t n, F get, BigVec<V>& uniq, BigVec<uint32_t>& idx, BigVec<uint32_t>& table) {
    VertDedup<V> vd;
    vd.init(uniq, table, n, 0, std::min(n, n * 3 / 5 + 64));
    idx.resize(n);
    constexpr size_t AHEAD = 16;
    V ring[AHEAD];
    uint64_t rhash[AHEAD];
    auto make = [&](size_t i) {
        V& v = ring[i & (AHEAD - 1)];
        get(i, v);
        uint64_t h = hashVert(v);
        rhash[i & (AHEAD - 1)] = h;
        __builtin_prefetch(&vd.tbl[h & vd.mask]);
    };
    for (size_t i = 0; i < n && i < AHEAD; i++) make(i);
    uint32_t* idxp = idx.data();
    for (size_t i = 0; i < n; i++) {
        V v = ring[i & (AHEAD - 1)];
        uint64_t h = rhash[i & (AHEAD - 1)];
        if (i + AHEAD < n) make(i + AHEAD);
        vd.maybeGrow();
        idxp[i] = vd.insert(v, h);
    }
}

// Two identical indices produce identical shader outputs, so a filled
// triangle with a repeated index cannot cover a sample. Check after packing
// (including quantization) and smoothing, keeping the remaining draw order.
template <class Index>
static void writeTriangles(Baked& out, const BigVec<uint32_t>& indices) {
    out.idx.resize(indices.size() * sizeof(Index));
    Index* dst = reinterpret_cast<Index*>(out.idx.data());
    size_t count = 0;
    for (size_t i = 0; i < indices.size(); i += 3) {
        uint32_t a = indices[i], b = indices[i + 1], c = indices[i + 2];
        if (a == b || b == c || c == a) continue;
        dst[count++] = (Index)a;
        dst[count++] = (Index)b;
        dst[count++] = (Index)c;
    }
    out.ch.count = (int)count;
    out.idx.resize(count * sizeof(Index));
}

// Runs on the worker threads: normals, then packing and dedup; frees the builder as soon as it is done with.
// Packed chunks exceeding 65,532 unique vertices are automatically split into triangle-aligned 16-bit sub-chunks
// (so every packed sub-chunk uses 16-bit indices and gets tighter per-sub-chunk frustum bounds).
void bakeChunk(const World& w, MeshBuilder& mb, std::vector<Baked>& outs, BakeScratch& sc) {
    outs.clear();
    Vector3 mn{}, mx{};
    bakeVerts(w, mb, sc, mn, mx);
    mb.release();
    const BigVec<GVert>& g = sc.g;
    if (g.empty()) return;
    long ox = lroundf(floorf(mn.x * 128.f)), oy = lroundf(floorf(mn.y * 128.f)), oz = lroundf(floorf(mn.z * 128.f));
    float orgX = ox * QS, orgY = oy * QS, orgZ = oz * QS;
    bool packed = (mx.x - orgX) * 128.f + 0.5f < (float)(Q_MAX + 1) &&
                  (mx.y - orgY) * 128.f + 0.5f < (float)(Q_MAX + 1) &&
                  (mx.z - orgZ) * 128.f + 0.5f < (float)(Q_MAX + 1);
    const GVert* gp = g.data();
    if (packed) {
        constexpr size_t MAX_SUB_VERTS = 65532;
        size_t n = g.size();
        size_t nTris = n / 3;
        VertDedup<QV> vd;
        vd.init(sc.uniqQ, sc.table, std::min<size_t>(n, 65536) * 2, 131072,
                std::min<size_t>(n * 3 / 5 + 64, MAX_SUB_VERTS + 4));
        sc.idx.clear();
        if (sc.idx.capacity() < std::min<size_t>(n, 196608)) sc.idx.reserve(std::min<size_t>(n, 196608));

        Vector3 sMn = {1e9f, 1e9f, 1e9f}, sMx = {-1e9f, -1e9f, -1e9f};
        auto flushSub = [&]() {
            if (sc.idx.empty()) return;
            outs.emplace_back();
            Baked& out = outs.back();
            out.ch.mn = sMn;
            out.ch.mx = sMx;
            out.ch.org = {orgX, orgY, orgZ, QS};
            out.ch.packed = true;
            out.ch.idx32 = false;
            out.in = sc.idx.size();
            size_t nv = sc.uniqQ.size();
            out.verts = nv;
            out.a.resize(nv * sizeof(QA));
            out.b.resize(nv * sizeof(QB));
            out.h.resize(nv);
            QA* pa = reinterpret_cast<QA*>(out.a.data());
            QB* pb = reinterpret_cast<QB*>(out.b.data());
            unsigned char* ph = out.h.data();
            const QV* src = sc.uniqQ.data();
            for (size_t i = 0; i < nv; i++) { pa[i] = src[i].a; pb[i] = src[i].b; ph[i] = src[i].h; }
            writeTriangles<uint16_t>(out, sc.idx);
            if (!out.ch.count) outs.pop_back();
            vd.clear();
            sc.idx.clear();
            sMn = {1e9f, 1e9f, 1e9f};
            sMx = {-1e9f, -1e9f, -1e9f};
        };

        auto packQV = [&](const GVert& q, QV& v) {
            v = {};
            uint32_t x = (uint32_t)((q.x - orgX) * 128.f + 0.5f);
            uint32_t y = (uint32_t)((q.y - orgY) * 128.f + 0.5f);
            uint32_t z = (uint32_t)((q.z - orgZ) * 128.f + 0.5f);
            v.a.p[0] = (uint16_t)std::min<uint32_t>(x, Q_MAX);
            v.a.p[1] = (uint16_t)std::min<uint32_t>(y, Q_MAX);
            v.a.p[2] = (uint16_t)std::min<uint32_t>(z, Q_MAX);
            encodeOct(q.n, v.a.oct);
            memcpy(v.b.c, q.c, 4);
            if (q.n[3] == NRM_EXPLICIT) {
                v.h = U8_EXPLICIT_SENTINEL;
                // Tag the unused low sub-stride bits of material alpha so cityFar skips hBuf texelFetch completely.
                if (v.b.c[3] >= 2) v.b.c[3] = (unsigned char)(v.b.c[3] - 2);
            } else {
                float hg = std::clamp(q.y - q.gy, 0.f, H_MAX);
                v.h = (uint8_t)std::clamp((int)lroundf(hg * 40.f), 0, 254);
            }
        };

        for (size_t t = 0; t < nTris; t++) {
            if (sc.uniqQ.size() + 3 > MAX_SUB_VERTS) flushSub();
            vd.maybeGrow();
            for (int k = 0; k < 3; k++) {
                const GVert& q = gp[t * 3 + k];
                sMn.x = std::min(sMn.x, q.x); sMx.x = std::max(sMx.x, q.x);
                sMn.y = std::min(sMn.y, q.y); sMx.y = std::max(sMx.y, q.y);
                sMn.z = std::min(sMn.z, q.z); sMx.z = std::max(sMx.z, q.z);
                QV v;
                packQV(q, v);
                sc.idx.push_back(vd.insert(v));
            }
        }
        flushSub();
    } else {
        outs.emplace_back();
        Baked& out = outs.back();
        Chunk& ch = out.ch;
        ch.mn = mn; ch.mx = mx;
        ch.packed = false;
        out.in = g.size();
        dedup<FV>(g.size(), [&](size_t i, FV& v) {
            const GVert& q = gp[i];
            v.a = {q.x, q.y, q.z, {q.c[0], q.c[1], q.c[2], q.c[3]}};
            v.b = {{q.n[0], q.n[1], q.n[2], q.n[3]}, q.y - q.gy};
        }, sc.uniqF, sc.idx, sc.table);
        size_t nv = sc.uniqF.size();
        out.verts = nv;
        out.a.resize(nv * sizeof(PC));
        out.b.resize(nv * sizeof(NG));
        PC* pa = reinterpret_cast<PC*>(out.a.data());
        NG* pb = reinterpret_cast<NG*>(out.b.data());
        const FV* src = sc.uniqF.data();
        for (size_t i = 0; i < nv; i++) { pa[i] = src[i].a; pb[i] = src[i].b; }
        ch.idx32 = out.verts > 65536;
        if (ch.idx32) writeTriangles<uint32_t>(out, sc.idx);
        else writeTriangles<uint16_t>(out, sc.idx);
        if (!ch.count) outs.pop_back();
    }
    // Release oversized scratch allocations immediately so bake workers never retain peak spikes
    if (sc.g.capacity() > 262144) sc = BakeScratch{};
}

void bakeChunkSingle(const World& w, MeshBuilder& mb, Baked& out, BakeScratch& sc) {
    std::vector<Baked> tmp;
    bakeChunk(w, mb, tmp, sc);
    assert(tmp.size() <= 1 && "bakeChunkSingle chunk exceeded 65532 unique vertices");
    if (tmp.size() > 1)
        TraceLog(LOG_WARNING, "SFSKATE: bakeChunkSingle split into %zu sub-chunks; extra sub-chunks dropped", tmp.size());
    if (!tmp.empty()) out = std::move(tmp[0]);
    else out = Baked{};
}

// locations raylib binds by name: 0 vertexPosition, 1 vertexTexCoord, 2 vertexNormal, 3 vertexColor;
// packed chunks use 4-byte-aligned 8 B QA (u16x3 pos at loc 10 + snorm8x2 oct normal at loc 2) and
// 4 B QB (RGBA8 color at loc 3), plus a 1 B GL_R8 texture buffer (unit 5) for ground height / explicit flag.
void setupPackedVao(unsigned& vao, unsigned vboA, unsigned vboB, unsigned ebo) {
    if (!vao) vao = rlLoadVertexArray();
    rlEnableVertexArray(vao);
    rlEnableVertexBuffer(vboA);
    glVertexAttribIPointer(PACKED_LOC, 3, GL_UNSIGNED_SHORT, sizeof(QA), nullptr);
    glEnableVertexAttribArray(PACKED_LOC);
    rlSetVertexAttribute(2, 2, GL_BYTE, true, sizeof(QA), 6);
    rlEnableVertexAttribute(2);
    rlEnableVertexBuffer(vboB);
    rlSetVertexAttribute(3, 4, GL_UNSIGNED_BYTE, true, sizeof(QB), 0);
    rlEnableVertexAttribute(3);
    rlEnableVertexBufferElement(ebo);
    rlDisableVertexArray();
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

unsigned createHeightTbo(unsigned vboH) {
    unsigned tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_BUFFER, tex);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_R8, vboH);
    glBindTexture(GL_TEXTURE_BUFFER, 0);
    return tex;
}

Chunk uploadStandalone(const Baked& bk) {
    Chunk ch = bk.ch;
    ch.vertCount = (int)bk.verts;
    ch.arena = -1;
    ch.poolSlot = -1;
    ch.baseVertex = 0;
    ch.idxByteOff = 0;
    if (ch.packed) {
        ch.vboA = rlLoadVertexBuffer(bk.a.data(), (int)bk.a.size(), false);
        ch.vboB = rlLoadVertexBuffer(bk.b.data(), (int)bk.b.size(), false);
        ch.vboH = rlLoadVertexBuffer(bk.h.data(), (int)bk.h.size(), false);
        ch.hTex = createHeightTbo(ch.vboH);
        ch.ebo = rlLoadVertexBufferElement(bk.idx.data(), (int)bk.idx.size(), false);
        setupPackedVao(ch.vao, ch.vboA, ch.vboB, ch.ebo);
        ch.vaoFar = ch.vao;
        return ch;
    }
    int sa = sizeof(PC), sb = sizeof(NG);
    ch.vao = rlLoadVertexArray();
    rlEnableVertexArray(ch.vao);
    ch.vboA = rlLoadVertexBuffer(bk.a.data(), (int)bk.a.size(), false);
    rlSetVertexAttribute(0, 3, GL_FLOAT, false, sa, 0);
    rlEnableVertexAttribute(0);
    rlSetVertexAttribute(3, 4, GL_UNSIGNED_BYTE, true, sa, 12);
    rlEnableVertexAttribute(3);
    ch.vboB = rlLoadVertexBuffer(bk.b.data(), (int)bk.b.size(), false);
    rlSetVertexAttribute(2, 4, GL_BYTE, true, sb, 0);
    rlEnableVertexAttribute(2);
    rlSetVertexAttribute(1, 1, GL_FLOAT, false, sb, 4);
    rlEnableVertexAttribute(1);
    ch.ebo = rlLoadVertexBufferElement(bk.idx.data(), (int)bk.idx.size(), false);
    rlDisableVertexArray();
    ch.vaoFar = ch.vao;
    return ch;
}

void freeStandaloneChunk(Chunk& ch) {
    if (ch.vao) rlUnloadVertexArray(ch.vao);
    if (ch.vaoFar && ch.vaoFar != ch.vao) rlUnloadVertexArray(ch.vaoFar);
    if (ch.vboA) rlUnloadVertexBuffer(ch.vboA);
    if (ch.vboB) rlUnloadVertexBuffer(ch.vboB);
    if (ch.hTex) glDeleteTextures(1, &ch.hTex);
    if (ch.vboH) rlUnloadVertexBuffer(ch.vboH);
    if (ch.ebo) rlUnloadVertexBuffer(ch.ebo);
    ch = Chunk{};
}


