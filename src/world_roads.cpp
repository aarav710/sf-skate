// Road strips, ground draping, grid street asphalt/markings, Market Street, and shared box/rail helpers.
#include "world_city_internal.h"
#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------- helpers
void World::addBox(float x0, float z0, float x1, float z1, float base, float top, uint8_t kind,
                   Color side, Color topC, float ao) {
    mb((x0 + x1) / 2, (z0 + z1) / 2).box({x0, base, z0}, {x1, top, z1}, side, topC, ao);
    Platform p{x0, x1, z0, z1, top, top, base, 0, kind};
    addPlat(p);
}

void World::addRailObj(Vector3 a, Vector3 b, const char* name) {
    rails.push_back({a, b, name});
    MeshBuilder& m = mb((a.x + b.x) / 2, (a.z + b.z) / 2);
    Color steel = col(150, 155, 162, M_METAL);
    m.beam(a, b, 0.07f, 0.07f, steel);
    Vector3 d = Vector3Subtract(b, a);
    float L = sqrtf(d.x * d.x + d.z * d.z);
    int n = std::max(2, (int)(L / 2.5f) + 1);
    for (int i = 0; i < n; i++) {
        float t = (float)i / (n - 1);
        Vector3 p = Vector3Lerp(a, b, t);
        float gy = terrain(p.x, p.z);
        if (p.y - gy < 3.0f) m.beam({p.x, gy, p.z}, p, 0.06f, 0.06f, steel);
    }
}

static inline void addRunN(BigVec<MeshRun>& r, const void* d, uint32_t count) {
    if (!r.empty() && !memcmp(r.back().d, d, 4)) { r.back().end += count; return; }
    MeshRun q;
    memcpy(q.d, d, 4);
    q.end = (r.empty() ? 0u : r.back().end) + count;
    r.push_back(q);
}

// Lays the convex polygon q (x, z, counter-clockwise like the ground mesh's triangles) onto the ground mesh `off`
// above it: cut along every ground triangle it covers, so each piece lies in that triangle's plane. A strip drawn as
// flat quads between samples cuts the chords of a curved hill (the 10 m ground triangles fold along their edges and
// diagonals), and on steep ground like Telegraph Hill the grass broke up through the asphalt.
void drapePoly(const World& w, MeshBuilder& m, const Vector2* q, int nq, float off, Color c) {
    float ox, oz, S;
    Vector2 ctr = {0, 0};
    for (int k = 0; k < nq; k++) ctr = Vector2Add(ctr, q[k]);
    ctr = Vector2Scale(ctr, 1.f / nq);
    if (!groundMeshGrid(ctr.x, ctr.y, &ox, &oz, &S)) {   // no ground mesh here: follow terrain() at the corners
        signed char was = m.smooth;
        m.smooth = SMOOTH_FLAT;
        for (int k = 1; k + 1 < nq; k++)
            m.tri({q[0].x, w.terrain(q[0].x, q[0].y) + off, q[0].y}, {q[k].x, w.terrain(q[k].x, q[k].y) + off, q[k].y},
                  {q[k + 1].x, w.terrain(q[k + 1].x, q[k + 1].y) + off, q[k + 1].y}, c);
        m.smooth = was;
        return;
    }
    auto emitFanN = [&](const Vector3* verts, int nv, signed char qx, signed char qy, signed char qz) {
        if (m.frozen) MeshBuilder::frozenWrite();
        uint32_t nVerts = (uint32_t)(nv - 2) * 3u;
        size_t o = m.v.size();
        m.v.resize(o + (size_t)nVerts * 3);
        float* vp = m.v.data() + o;
        Vector3 v0 = verts[0];
        for (int k = 1; k + 1 < nv; k++) {
            Vector3 v1 = verts[k], v2 = verts[k + 1];
            vp[0] = v0.x; vp[1] = v0.y; vp[2] = v0.z;
            vp[3] = v1.x; vp[4] = v1.y; vp[5] = v1.z;
            vp[6] = v2.x; vp[7] = v2.y; vp[8] = v2.z;
            vp += 9;
        }
        addRunN(m.c, &c, nVerts);
        signed char nq4[4] = {qx, qy, qz, NRM_EXPLICIT};
        addRunN(m.n, nq4, nVerts);
    };
    float x0 = q[0].x, x1 = q[0].x, z0 = q[0].y, z1 = q[0].y;
    for (int k = 1; k < nq; k++) {
        x0 = std::min(x0, q[k].x); x1 = std::max(x1, q[k].x);
        z0 = std::min(z0, q[k].y); z1 = std::max(z1, q[k].y);
    }
    int i0 = (int)floorf((x0 - ox) / S), i1 = (int)floorf((x1 - ox) / S);
    int j0 = (int)floorf((z0 - oz) / S), j1 = (int)floorf((z1 - oz) / S);
    // Fast path: polygon lies inside a single ground cell and entirely on one side of its (0,0)-(1,1) diagonal
    // (common for crosswalk stripes and short lane markings) : emit directly without Sutherland-Hodgman clipping.
    if (i0 == i1 && j0 == j1 && nq <= 16) {
        float cx = ox + i0 * S, cz = oz + j0 * S;
        Vector2 loc[16];
        bool allT0 = true, allT1 = true;
        for (int k = 0; k < nq; k++) {
            float lx = q[k].x - cx, lz = q[k].y - cz;
            loc[k] = {lx, lz};
            if (lx < lz) allT0 = false;
            if (lx > lz) allT1 = false;
        }
        if (allT0 || allT1) {
            float area = 0;
            for (int k = 1; k + 1 < nq; k++)
                area += (loc[k].x - loc[0].x) * (loc[k + 1].y - loc[0].y) - (loc[k + 1].x - loc[0].x) * (loc[k].y - loc[0].y);
            if (area >= 1e-6f) {
                float h00 = w.terrainRaw(cx, cz), h10 = w.terrainRaw(cx + S, cz);
                float h01 = w.terrainRaw(cx, cz + S), h11 = w.terrainRaw(cx + S, cz + S);
                float invS = 1.f / S;
                float hx = (allT0 ? (h10 - h00) : (h11 - h01)) * invS;
                float hz = (allT0 ? (h11 - h10) : (h01 - h00)) * invS;
                // Exact upward normal of the ground triangle plane (eliminates road verts from bakeVerts sort/smooth)
                float nx = allT0 ? (h00 - h10) : (h01 - h11);
                float nz = allT0 ? (h10 - h11) : (h00 - h01);
                float invL = 126.f / sqrtf(nx * nx + S * S + nz * nz);
                signed char qx = (signed char)(nx * invL), qy = (signed char)(S * invL), qz = (signed char)(nz * invL);
                Vector3 verts[16];
                for (int k = 0; k < nq; k++)
                    verts[k] = {q[k].x, h00 + hx * loc[k].x + hz * loc[k].y + off, q[k].y};
                emitFanN(verts, nq, qx, qy, qz);
            }
            return;
        }
    }
    // Clipping and plane lookup run in coordinates local to each square: in world coordinates (x up to ~6000, z up to
    // ~10000) the products in the edge tests and the area lose metres squared to float rounding and real pieces of
    // road far from the origin came out with a negative area and were dropped
    Vector2 buf[2][16];
    Vector3 verts[16];
    float invS = 1.f / S;
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
            float cx = ox + i * S, cz = oz + j * S;
            float h00 = w.terrainRaw(cx, cz), h10 = w.terrainRaw(cx + S, cz);
            float h01 = w.terrainRaw(cx, cz + S), h11 = w.terrainRaw(cx + S, cz + S);
            // the two triangles of the square, as the ground mesh splits it (see terrain())
            static const Vector2 TRI[2][3] = {{{0, 0}, {1, 0}, {1, 1}}, {{0, 0}, {1, 1}, {0, 1}}};
            for (int t = 0; t < 2; t++) {
                int n = nq, cur = 0;
                for (int k = 0; k < nq; k++) buf[0][k] = {q[k].x - cx, q[k].y - cz};
                for (int e = 0; e < 3 && n >= 3; e++) {   // Sutherland-Hodgman against each triangle edge
                    Vector2 a = Vector2Scale(TRI[t][e], S), b = Vector2Scale(TRI[t][(e + 1) % 3], S);
                    auto side = [&](Vector2 p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); };
                    const Vector2* in = buf[cur];
                    Vector2* out = buf[cur ^ 1];
                    int no = 0;
                    for (int k = 0; k < n && no < 14; k++) {
                        Vector2 p = in[k], r = in[(k + 1) % n];
                        float sp = side(p), sr = side(r);
                        if (sp >= 0) out[no++] = p;
                        if ((sp >= 0) != (sr >= 0)) out[no++] = Vector2Lerp(p, r, sp / (sp - sr));
                    }
                    n = no;
                    cur ^= 1;
                }
                if (n < 3) continue;
                const Vector2* p = buf[cur];
                float area = 0;
                for (int k = 1; k + 1 < n; k++)
                    area += (p[k].x - p[0].x) * (p[k + 1].y - p[0].y) - (p[k + 1].x - p[0].x) * (p[k].y - p[0].y);
                if (area < 1e-6f) continue;
                // height and exact normal on this triangle's plane (the same plane terrain() reads there)
                float hx = (t == 0 ? (h10 - h00) : (h11 - h01)) * invS;
                float hz = (t == 0 ? (h11 - h10) : (h01 - h00)) * invS;
                float nx = t == 0 ? (h00 - h10) : (h01 - h11);
                float nz = t == 0 ? (h10 - h11) : (h00 - h01);
                float invL = 126.f / sqrtf(nx * nx + S * S + nz * nz);
                signed char qx = (signed char)(nx * invL), qy = (signed char)(S * invL), qz = (signed char)(nz * invL);
                for (int k = 0; k < n; k++)
                    verts[k] = {cx + p[k].x, h00 + hx * p[k].x + hz * p[k].y + off, cz + p[k].y};
                emitFanN(verts, n, qx, qy, qz);
            }
        }
}

void roadStrip(World& w, Vector2 a, Vector2 b, float halfL, float halfR, float ext, float off, Color c, float step, bool noShadow) {
    Vector2 d = Vector2Subtract(b, a);
    float L = Vector2Length(d);
    if (L < 0.01f) return;
    Vector2 dir = Vector2Scale(d, 1.f / L), right = {-dir.y, dir.x};
    Vector2 s = Vector2Subtract(a, Vector2Scale(dir, ext));
    float total = L + 2 * ext;
    // drapePoly cuts each piece to the ground triangles, so `step` no longer shapes the strip: pieces only need to be
    // short enough to keep the strip spread over the mesh chunks it crosses (at least 30 m, longer if step asks)
    int n = std::max(1, (int)ceilf(total / std::max(step, 30.f)));
    for (int k = 0; k < n; k++) {
        float s0 = total * k / n, s1 = total * (k + 1) / n;
        Vector2 p0 = Vector2Add(s, Vector2Scale(dir, s0)), p1 = Vector2Add(s, Vector2Scale(dir, s1));
        Vector2 q[4] = {Vector2Subtract(p0, Vector2Scale(right, halfL)), Vector2Subtract(p1, Vector2Scale(right, halfL)),
                        Vector2Add(p1, Vector2Scale(right, halfR)), Vector2Add(p0, Vector2Scale(right, halfR))};
        Vector2 mid = Vector2Add(p0, Vector2Scale(right, (halfR - halfL) * 0.5f));
        if (!cityBatchRoad(w, mid, q, off, c, noShadow)) {
            int was = w.layer;
            if (noShadow && w.layer == LAYER_MAIN) w.layer = LAYER_DETAIL_NOSHADOW;
            drapePoly(w, w.mb(mid.x, mid.y), q, 4, off, c);
            w.layer = was;
        }
    }
}

void groundPad(World& w, float x0, float z0, float x1, float z1, float off, Color c) {
    int nx = std::max(1, (int)ceilf((x1 - x0) / 5)), nz = std::max(1, (int)ceilf((z1 - z0) / 5));
    for (int j = 0; j < nz; j++)
        for (int i = 0; i < nx; i++) {
            float a = lerpf(x0, x1, (float)i / nx), b = lerpf(x0, x1, (float)(i + 1) / nx);
            float e = lerpf(z0, z1, (float)j / nz), f = lerpf(z0, z1, (float)(j + 1) / nz);
            MeshBuilder& m = w.mb((a + b) / 2, (e + f) / 2);
            signed char was = m.smooth;
            m.smooth = SMOOTH_FLAT;
            m.quad({a, w.terrain(a, e) + off, e}, {b, w.terrain(b, e) + off, e},
                   {b, w.terrain(b, f) + off, f}, {a, w.terrain(a, f) + off, f}, c);
            m.smooth = was;
        }
}

// ---------------------------------------------------------------- roads
void World::buildRoads(const Grid& g, int style) {
    beginCityBatch();
    Color yellow = col(225, 190, 60, M_GROUND), white = col(230, 230, 225, M_GROUND);
    for (int j = 0; j < g.nj; j++)
        for (int i = 0; i < g.ni; i++) {
            if (!g.nodeOk(i, j)) continue;
            for (int d = 0; d < 4; d++) {
                if (!g.edge(i, j, d)) continue;
                Vector2 a = g.node(i, j), b = g.node(i + DI[d], j + DJ[d]);
                Vector2 dir = {(float)DI[d], (float)DJ[d]}, right = {-dir.y, dir.x};
                if (d == 0 || d == 2) roadStrip(*this, a, b, g.roadHalf, g.roadHalf, g.roadHalf, 0.08f, withMat(C_ASPHALT, M_STREET));
                if (style == 1) continue; // suburban streets: no paint
                if (d == 0 || d == 2) {
                    // double yellow center line
                    Vector2 a2 = Vector2Add(a, Vector2Scale(dir, 13)), b2 = Vector2Subtract(b, Vector2Scale(dir, 13));
                    roadStrip(*this, Vector2Add(a2, Vector2Scale(right, 0.15f)), Vector2Add(b2, Vector2Scale(right, 0.15f)),
                              0.06f, 0.06f, 0, 0.12f, yellow, 8.f, true);
                    roadStrip(*this, Vector2Subtract(a2, Vector2Scale(right, 0.15f)), Vector2Subtract(b2, Vector2Scale(right, 0.15f)),
                              0.06f, 0.06f, 0, 0.12f, yellow, 8.f, true);
                }
                // crosswalk where this street leaves the intersection
                for (float l = -5.6f; l <= 5.61f; l += 1.4f) {
                    Vector2 c0 = Vector2Add(a, Vector2Add(Vector2Scale(dir, 8.5f), Vector2Scale(right, l)));
                    Vector2 c1 = Vector2Add(c0, Vector2Scale(dir, 2.6f));
                    roadStrip(*this, c0, c1, 0.3f, 0.3f, 0, 0.13f, white, 3.f, true);
                }
            }
        }
    endCityBatch(*this);
}

void World::buildMarket() {
    Vector2 a = {MK_AX, MK_AZ}, b = {MK_BX, MK_BZ};
    roadStrip(*this, a, b, MK_HALF, MK_HALF, 0, 0.085f, C_ASPHALT);
    Vector2 d = Vector2Normalize(Vector2Subtract(b, a)), r = {-d.y, d.x};
    Color rail = col(110, 110, 115, M_METAL), yellow = col(225, 190, 60, M_GROUND);
    for (float l : {-3.75f, -2.25f, 2.25f, 3.75f})
        roadStrip(*this, Vector2Add(a, Vector2Scale(r, l)), Vector2Add(b, Vector2Scale(r, l)), 0.06f, 0.06f, 0, 0.125f, rail, 8.f, true);
    roadStrip(*this, Vector2Add(a, Vector2Scale(r, 0.2f)), Vector2Add(b, Vector2Scale(r, 0.2f)), 0.07f, 0.07f, 0, 0.125f, yellow, 8.f, true);
    roadStrip(*this, Vector2Subtract(a, Vector2Scale(r, 0.2f)), Vector2Subtract(b, Vector2Scale(r, 0.2f)), 0.07f, 0.07f, 0, 0.125f, yellow, 8.f, true);
    // lamps along both sides
    float L = Vector2Distance(a, b);
    for (float s = 15; s < L - 10; s += 30)
        for (int side = -1; side <= 1; side += 2) {
            Vector2 p = Vector2Add(Vector2Add(a, Vector2Scale(d, s)), Vector2Scale(r, side * (MK_HALF + 0.8f)));
            addLamp(p.x, p.y, atan2f(-r.y * side, -r.x * side));
        }
    // cars U-turn at the ends of their path in a loop as wide as their lane: start it 32 m up Market so the loop
    // (7 m outer lane, plus the car) stays in Market's own roadway and clear of the Embarcadero, where turning
    // across the cross traffic had them driving through each other
    Path P;
    P.p = {Vector2Add(a, Vector2Scale(d, 32)), b};
    P.finish();
    carPaths.push_back(P);
    carPathLanes.push_back(2);
    carPathKind.push_back(1);
}

