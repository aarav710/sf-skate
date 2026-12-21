// Ground mesh, bay water mesh, distant mountain backdrop, and minimap texture rendering.
#include "world_internal.h"
#include "world_cache.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

static Color groundColor(const World& w, float x, float z, float h, float slope) {
    if (h < 0.5f) return col(196, 182, 146, M_GROUND);
    if (x > AZB_X0 && x < AZB_X1 && z > AZB_Z0 && z < AZB_Z1) {   // Alcatraz
        float d = alcatrazD(x, z), ry, rd = alcatrazRoad(x, z, &ry);
        float n = vnoise2(x, z, 1.f / 18.f, 11);
        if (rd < 9.5f) return mixC(col(150, 146, 138, M_GROUND), col(132, 128, 120, M_GROUND), n);
        if (d < 0.53f) return mixC(col(176, 172, 164, M_GROUND), col(160, 156, 148, M_GROUND), n);
        Color rock = mixC(col(118, 108, 96, M_GROUND), col(92, 86, 80, M_GROUND), n);
        Color garden = mixC(col(84, 120, 62, M_GROUND), col(128, 140, 80, M_GROUND), n);
        if (d > 0.96f) return rock;
        return mixC(garden, rock, smooth01(0.35f, 0.8f, n) * 0.6f + smooth01(0.9f, 1.4f, slope) * 0.6f);
    }
    if (x > MX0 - 400 && x < MX1 + 400 && z > MZ0 - 400 && z < MZ1 + 400) {
        float n2 = vnoise2(x, z, 1.f / 60.f, 9);
        if (x > 3450) return mixC(col(150, 140, 96, M_GROUND), col(110, 120, 80, M_GROUND), n2);
        return mixC(col(78, 132, 60, M_GROUND), col(104, 140, 68, M_GROUND), n2);
    }
    if (x > 1365 && x < 2715 && z > 1595 && z < 2555)
        return mixC(col(124, 146, 82, M_GROUND), col(168, 164, 104, M_GROUND), vnoise2(x, z, 1.f / 90.f, 7));
    int zf = w.zoneFlags(x, z, false);
    float n = vnoise2(x, z, 1.f / 140.f, 3) * 0.65f + vnoise2(x, z, 1.f / 45.f, 5) * 0.35f;
    if (zf & Z_PLAZA) return C_PLAZA;
    if (zf & Z_SCRUB) return mixC(col(150, 140, 90, M_GROUND), col(105, 125, 70, M_GROUND), n);
    if (zf & Z_GRASS) return mixC(C_GRASS, col(80, 125, 62, M_GROUND), n);
    bool sfUrban = x > -1385 && x < 1272 && z > -1120 && z < 1830 && x < 1500;
    bool oakUrban = x > 4035 && x < 4700 && z > -1610 && z < 1800;
    if (x < 1500 && z > -1200 && z < 1900 && x <= -1385) return C_SAND;
    if (x >= 1272 && x < 1500 && z > -1000 && z < 1300) return C_PLAZA;
    if (x > 2400 && x < 2900 && z < 40 && z > -800) return C_LOT;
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
    Color g = mixC(col(182, 160, 98, M_GROUND), col(96, 126, 66, M_GROUND), smooth01(0.3f, 0.7f, n));
    if (z < -2200 || x > 4700) g = mixC(g, col(110, 130, 70, M_GROUND), 0.3f);
    if (h > 180 && (z > 3300 || z < -4500)) g = mixC(g, col(62, 92, 58, M_GROUND), smooth01(0.35f, 0.75f, n));
    if (slope > 0.75f) g = mixC(g, col(128, 116, 102, M_GROUND), smooth01(0.75f, 1.2f, slope));
    return g;
}

constexpr float SEABED_MIN = -7.f;
constexpr float SEA_D0 = -4.f, SEA_D1 = 6.f;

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

// Shared heightfield grid sampler and quad emitter used by SF, Alcatraz, Menlo, and Backdrop meshes.
struct HeightGrid {
    float X0, Z0, S;
    int nx, nz;
    BigVec<float> H;
    BigVec<Color> C;
    BigVec<QNrm> N;

    template <class HeightFn>
    void sample(const World& w, float x0, float z0, float step, int cols, int rows, HeightFn&& heightFn) {
        X0 = x0; Z0 = z0; S = step; nx = cols; nz = rows;
        size_t total = (size_t)(nx + 1) * (nz + 1);
        H.resize(total);
        C.resize(total);
        N.resize(total);
        parallelFor(nz + 1, [&](int j) {
            float z = Z0 + j * S;
            float* hRow = &H[(size_t)j * (nx + 1)];
            for (int i = 0; i <= nx; i++) hRow[i] = heightFn(X0 + i * S, z);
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
                C[k] = groundColor(w, X0 + i * S, z, H[k], sqrtf(hx * hx + hz * hz) / (2.f * S));
                N[k] = quantNormal(-hx / (2.f * S), 1.f, -hz / (2.f * S));
            }
        });
    }

    float maxQuadH(int i, int j) const {
        size_t a = (size_t)j * (nx + 1) + i, c = a + nx + 1;
        return std::max(std::max(H[a], H[a + 1]), std::max(H[c], H[c + 1]));
    }

    void emitQuad(MeshBuilder& m, int i, int j) const {
        size_t a = (size_t)j * (nx + 1) + i, b = a + 1, c = a + nx + 1, d = c + 1;
        float x0 = X0 + i * S, z0 = Z0 + j * S;
        Vector3 pa = {x0, H[a], z0}, pb = {x0 + S, H[b], z0}, pc = {x0, H[c], z0 + S}, pd = {x0 + S, H[d], z0 + S};
        m.vertNPre(pa, C[a], N[a].x, N[a].y, N[a].z);
        m.vertNPre(pb, C[b], N[b].x, N[b].y, N[b].z);
        m.vertNPre(pd, C[d], N[d].x, N[d].y, N[d].z);
        m.vertNPre(pa, C[a], N[a].x, N[a].y, N[a].z);
        m.vertNPre(pd, C[d], N[d].x, N[d].y, N[d].z);
        m.vertNPre(pc, C[c], N[c].x, N[c].y, N[c].z);
    }
};

struct GridJob { MeshBuilder* m; int i0, i1, j0, j1; size_t quads; };

template <class SkipFn>
static void emitGridJobs(const HeightGrid& g, const std::vector<GridJob>& jobs, bool cullSeabed, SkipFn&& skip) {
    parallelJobs(jobs.size(), [&](size_t k) {
        const GridJob& jb = jobs[k];
        MeshBuilder& m = *jb.m;
        m.v.reserve(m.v.size() + jb.quads * 18);
        // Emit narrow strips so the previous row's vertices are still in
        // the post-transform cache. Four quads span two rows of five vertices.
        // Keep each quad's diagonal, winding and chunk ownership unchanged.
        constexpr int stripWidth = 4;
        for (int start = jb.i0; start < jb.i1; start += stripWidth) {
            int end = std::min(start + stripWidth, jb.i1);
            for (int j = jb.j0; j < jb.j1; j++) {
                float z0 = g.Z0 + j * g.S;
                for (int i = start; i < end; i++) {
                    if (cullSeabed && g.maxQuadH(i, j) < SEABED_MIN) continue;
                    if (skip(g.X0 + i * g.S, z0)) continue;
                    g.emitQuad(m, i, j);
                }
            }
        }
    });
}

void World::buildTerrainMesh() {
    const float S = 10.f;
    int nx = (int)((WX1 - WX0) / S), nz = (int)((WZ1 - WZ0) / S);
    HeightGrid sfGrid;
    sfGrid.sample(*this, WX0, WZ0, S, nx, nz, [&](float x, float z) { return terrainRaw(x, z); });
    {
        constexpr int CELL_STEP = (int)(CHUNK / 10.f);
        auto skipAz = [](float x0, float z0) {
            return x0 >= AZB_X0 && x0 < AZB_X1 && z0 >= AZB_Z0 && z0 < AZB_Z1;
        };
        std::vector<GridJob> jobs;
        for (int j0 = 0; j0 < nz; j0 += CELL_STEP) {
            int j1 = std::min(j0 + CELL_STEP, nz);
            for (int i0 = 0; i0 < nx; i0 += CELL_STEP) {
                int i1 = std::min(i0 + CELL_STEP, nx);
                size_t qcnt = 0;
                for (int j = j0; j < j1; j++) {
                    float z0 = WZ0 + j * S;
                    for (int i = i0; i < i1; i++)
                        if (sfGrid.maxQuadH(i, j) >= SEABED_MIN && !skipAz(WX0 + i * S, z0)) qcnt++;
                }
                if (qcnt > 0)
                    jobs.push_back({&mb(WX0 + i0 * S + S * 0.5f, WZ0 + j0 * S + S * 0.5f), i0, i1, j0, j1, qcnt});
            }
        }
        emitGridJobs(sfGrid, jobs, true, skipAz);
    }

    // Alcatraz at 4 m spacing
    {
        const float S4 = 4.f;
        HeightGrid azGrid;
        azGrid.sample(*this, AZB_X0, AZB_Z0, S4, (int)((AZB_X1 - AZB_X0) / S4), (int)((AZB_Z1 - AZB_Z0) / S4),
                      [&](float x, float z) { return terrainRaw(x, z); });
        for (int j = 0; j < azGrid.nz; j++)
            for (int i = 0; i < azGrid.nx; i++) {
                if (azGrid.maxQuadH(i, j) < SEABED_MIN) continue;
                azGrid.emitQuad(mb(AZB_X0 + i * S4 + S4 * 0.5f, AZB_Z0 + j * S4 + S4 * 0.5f), i, j);
            }
    }

    // Detailed ground around Menlo Park
    {
        const GroundMeshRegion& mp = GROUND_MESH_REGIONS[2];
        const float S2 = mp.step, X0 = mp.x0, Z0 = mp.z0;
        int mx = (int)((mp.x1 + 10.f - X0) / S2), mz = (int)((mp.z1 + 10.f - Z0) / S2);
        HeightGrid mpGrid;
        mpGrid.sample(*this, X0, Z0, S2, mx, mz, [&](float x, float z) { return terrainRaw(x, z); });
        auto clampAxisRange = [&](int c, float origin, float worldOrigin, int lim, int& a0, int& a1) {
            float b0 = worldOrigin + c * CHUNK, b1 = b0 + CHUNK;
            a0 = std::clamp((int)ceilf((b0 - (origin + S2 * 0.5f)) / S2), 0, lim);
            a1 = std::clamp((int)ceilf((b1 - (origin + S2 * 0.5f)) / S2), 0, lim);
            while (a0 < lim && (int)floorf((origin + a0 * S2 + S2 * 0.5f - worldOrigin) / CHUNK) < c) a0++;
            while (a0 > 0 && (int)floorf((origin + (a0 - 1) * S2 + S2 * 0.5f - worldOrigin) / CHUNK) >= c) a0--;
            while (a1 < lim && (int)floorf((origin + a1 * S2 + S2 * 0.5f - worldOrigin) / CHUNK) <= c) a1++;
            while (a1 > a0 && (int)floorf((origin + (a1 - 1) * S2 + S2 * 0.5f - worldOrigin) / CHUNK) > c) a1--;
        };
        int cxMin = (int)floorf((X0 + S2 * 0.5f - WX0) / CHUNK);
        int cxMax = (int)floorf((X0 + (mx - 1) * S2 + S2 * 0.5f - WX0) / CHUNK);
        int czMin = (int)floorf((Z0 + S2 * 0.5f - WZ0) / CHUNK);
        int czMax = (int)floorf((Z0 + (mz - 1) * S2 + S2 * 0.5f - WZ0) / CHUNK);
        std::vector<GridJob> jobs2;
        for (int cz = czMin; cz <= czMax; cz++) {
            int j0, j1;
            clampAxisRange(cz, Z0, WZ0, mz, j0, j1);
            if (j0 >= j1) continue;
            for (int cx = cxMin; cx <= cxMax; cx++) {
                int i0, i1;
                clampAxisRange(cx, X0, WX0, mx, i0, i1);
                if (i0 >= i1) continue;
                jobs2.push_back({&mb(X0 + i0 * S2 + S2 * 0.5f, Z0 + j0 * S2 + S2 * 0.5f), i0, i1, j0, j1,
                                 (size_t)(i1 - i0) * (j1 - j0)});
            }
        }
        emitGridJobs(mpGrid, jobs2, false, [](float, float) { return false; });
    }

    // Deep bay floor under everything
    mbKey(900020).quad({-40000, -14.5f, -40000}, {40000, -14.5f, -40000}, {40000, -14.5f, 40000}, {-40000, -14.5f, 40000},
                       col(150, 140, 112, M_GROUND));

    // Sea surface mesh at y = 0 with seabed depth encoded in vertex red channel
    {
        constexpr int BL = 16;
        constexpr float FAR_XZ = 40000.f, DEEP = 3.f, DRY = 0.05f;
        auto code = [&](float depth) {
            float u = (clampf(depth, SEA_D0, SEA_D1) - SEA_D0) / (SEA_D1 - SEA_D0);
            return col((int)(u * 255.f + 0.5f), 78, 98, M_SEA);
        };
        auto hAt = [&](int i, int j) { return sfGrid.H[(size_t)j * (nx + 1) + i]; };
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
                    for (int i = bi * BL; i <= std::min(bi * BL + BL, nx); i++) {
                        lo = std::min(lo, hAt(i, j)); hi = std::max(hi, hAt(i, j));
                    }
                kind[(size_t)bj * bx + bi] = hi < -DEEP ? DEEP_B : lo > DRY ? LAND_B : SHORE_B;
            }
        waterX0 = WX0; waterZ0 = WZ0; waterBlk = BL * S;
        waterBx = bx; waterBz = bz;
        waterHas.resize((size_t)bx * bz);
        for (size_t idx = 0; idx < kind.size(); idx++) waterHas[idx] = (kind[idx] != LAND_B) ? 1 : 0;
        auto kindAt = [&](int bi, int bj) { return bi < 0 || bj < 0 || bi >= bx || bj >= bz ? -1 : (int)kind[(size_t)bj * bx + bi]; };
        auto cell = [](MeshBuilder& wb, Vector3 a, Vector3 b, Vector3 d, Vector3 c, Color ka, Color kb, Color kd, Color kc) {
            wb.vert(a, ka); wb.vert(b, kb); wb.vert(d, kd);
            wb.vert(a, ka); wb.vert(d, kd); wb.vert(c, kc);
        };
        for (int bj = 0; bj < bz; bj++)
            for (int bi = 0; bi < bx; bi++) {
                int k = kind[(size_t)bj * bx + bi];
                int i0 = bi * BL, i1 = std::min(i0 + BL, nx), j0 = bj * BL, j1 = std::min(j0 + BL, nz);
                if (k == LAND_B) continue;
                int gx = std::min(WATER_GRID - 1, bi * WATER_GRID / bx);
                int gz = std::min(WATER_GRID - 1, bj * WATER_GRID / bz);
                MeshBuilder& wb = waterB[gz * WATER_GRID + gx];
                if (k == SHORE_B) {
                    for (int j = j0; j < j1; j++)
                        for (int i = i0; i < i1; i++) {
                            float ha = hAt(i, j), hb = hAt(i + 1, j), hc = hAt(i, j + 1), hd = hAt(i + 1, j + 1);
                            if (std::min(std::min(ha, hb), std::min(hc, hd)) > DRY) continue;
                            cell(wb, {X(i), 0, Z(j)}, {X(i + 1), 0, Z(j)}, {X(i + 1), 0, Z(j + 1)}, {X(i), 0, Z(j + 1)},
                                 code(-ha), code(-hb), code(-hd), code(-hc));
                        }
                    continue;
                }
                std::vector<Vector3> rim;
                auto side = [&](int ia, int ja, int ib, int jb, int nbi, int nbj) {
                    bool split = kindAt(nbi, nbj) == SHORE_B;
                    int steps = std::max(abs(ib - ia), abs(jb - ja));
                    int di = (ib > ia) - (ib < ia), dj = (jb > ja) - (jb < ja);
                    if (!split) { rim.push_back({X(ia), 0, Z(ja)}); return; }
                    for (int s = 0; s < steps; s++) rim.push_back({X(ia + di * s), 0, Z(ja + dj * s)});
                };
                side(i0, j0, i1, j0, bi, bj - 1);
                side(i1, j0, i1, j1, bi + 1, bj);
                side(i1, j1, i0, j1, bi, bj + 1);
                side(i0, j1, i0, j0, bi - 1, bj);
                Vector3 mid = {(X(i0) + X(i1)) / 2, 0, (Z(j0) + Z(j1)) / 2};
                for (size_t r = 0; r < rim.size(); r++) {
                    wb.vert(mid, deepC);
                    wb.vert(rim[r], deepC);
                    wb.vert(rim[(r + 1) % rim.size()], deepC);
                }
            }
        float xa = X(0), xb = X(nx), za = Z(0), zb = Z(nz), F = FAR_XZ;
        MeshBuilder& wNorth = waterB[WATER_GRID * WATER_GRID + 0];
        MeshBuilder& wSouth = waterB[WATER_GRID * WATER_GRID + 1];
        MeshBuilder& wWest  = waterB[WATER_GRID * WATER_GRID + 2];
        MeshBuilder& wEast  = waterB[WATER_GRID * WATER_GRID + 3];
        for (int bi = 0; bi < bx; bi++) {
            int k = kind[(size_t)bi], k2 = kind[(size_t)(bz - 1) * bx + bi];
            int i0 = bi * BL, i1 = std::min(i0 + BL, nx);
            for (int i = i0; i < i1; i += (k == SHORE_B ? 1 : BL))
                cell(wNorth, {X(i), 0, -F}, {X(std::min(i + (k == SHORE_B ? 1 : BL), i1)), 0, -F},
                     {X(std::min(i + (k == SHORE_B ? 1 : BL), i1)), 0, za}, {X(i), 0, za}, deepC, deepC, deepC, deepC);
            for (int i = i0; i < i1; i += (k2 == SHORE_B ? 1 : BL))
                cell(wSouth, {X(i), 0, zb}, {X(std::min(i + (k2 == SHORE_B ? 1 : BL), i1)), 0, zb},
                     {X(std::min(i + (k2 == SHORE_B ? 1 : BL), i1)), 0, F}, {X(i), 0, F}, deepC, deepC, deepC, deepC);
        }
        for (int bj = 0; bj < bz; bj++) {
            int k = kind[(size_t)bj * bx], k2 = kind[(size_t)bj * bx + bx - 1];
            int j0 = bj * BL, j1 = std::min(j0 + BL, nz);
            for (int j = j0; j < j1; j += (k == SHORE_B ? 1 : BL))
                cell(wWest, {-F, 0, Z(j)}, {xa, 0, Z(j)}, {xa, 0, Z(std::min(j + (k == SHORE_B ? 1 : BL), j1))},
                     {-F, 0, Z(std::min(j + (k == SHORE_B ? 1 : BL), j1))}, deepC, deepC, deepC, deepC);
            for (int j = j0; j < j1; j += (k2 == SHORE_B ? 1 : BL))
                cell(wEast, {xb, 0, Z(j)}, {F, 0, Z(j)}, {F, 0, Z(std::min(j + (k2 == SHORE_B ? 1 : BL), j1))},
                     {xb, 0, Z(std::min(j + (k2 == SHORE_B ? 1 : BL), j1))}, deepC, deepC, deepC, deepC);
        }
        cell(wNorth, {-F, 0, -F}, {xa, 0, -F}, {xa, 0, za}, {-F, 0, za}, deepC, deepC, deepC, deepC);
        cell(wNorth, {xb, 0, -F}, {F, 0, -F}, {F, 0, za}, {xb, 0, za}, deepC, deepC, deepC, deepC);
        cell(wSouth, {-F, 0, zb}, {xa, 0, zb}, {xa, 0, F}, {-F, 0, F}, deepC, deepC, deepC, deepC);
        cell(wSouth, {xb, 0, zb}, {F, 0, zb}, {F, 0, F}, {xb, 0, F}, deepC, deepC, deepC, deepC);
    }
}

void World::buildBackdrop() {
    const float S = 80.f, X0 = -16000, X1 = 20000, Z0 = -16000, Z1 = 16000;
    int nx = (int)((X1 - X0) / S), nz = (int)((Z1 - Z0) / S);
    HeightGrid bgGrid;
    bgGrid.sample(*this, X0, Z0, S, nx, nz, [&](float x, float z) {
        bool inside = z > WZ0 + S && z < WZ1 - S && x > WX0 + S && x < WX1 - S;
        return inside ? terrain(x, z) : terrainRaw(x, z);
    });
    auto skipQuad = [&](float x0, float z0) {
        if (x0 >= WX0 && x0 + S <= WX1 && z0 >= WZ0 && z0 + S <= WZ1) return true;
        if (x0 >= MX0 - 390 && x0 + S <= MX1 + 390 && z0 >= MZ0 - 390 && z0 + S <= MZ1 + 390) return true;
        return false;
    };
    std::vector<GridJob> jobs;
    for (int cj = 0; cj * 25 < nz; cj++) {
        int j0 = cj * 25, j1 = std::min(j0 + 25, nz);
        for (int ci = 0; ci * 25 < nx; ci++) {
            int i0 = ci * 25, i1 = std::min(i0 + 25, nx);
            size_t qcnt = 0;
            for (int j = j0; j < j1; j++) {
                float z0 = Z0 + j * S;
                for (int i = i0; i < i1; i++)
                    if (!skipQuad(X0 + i * S, z0) && bgGrid.maxQuadH(i, j) >= SEABED_MIN) qcnt++;
            }
            if (qcnt > 0) jobs.push_back({&mbKey(800000 + cj * 1000 + ci), i0, i1, j0, j1, qcnt});
        }
    }
    emitGridJobs(bgGrid, jobs, true, skipQuad);
}

// ---------------------------------------------------------------- minimap texture
static void fillRect(Color* px, int W, int H, int x0, int y0, int x1, int y1, Color c) {
    x0 = std::max(x0, 0); y0 = std::max(y0, 0); x1 = std::min(x1, W - 1); y1 = std::min(y1, H - 1);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) px[y * W + x] = c;
}

constexpr float MAP_X0 = -1700, MAP_Z0 = -3300, MAP_RES = 4.f;

void World::buildMapPixels565(bool peninsula, BigVec<uint16_t>& px565, int& outW, int& outH) {
    float X0 = peninsula ? 1000.f : MAP_X0, Z0 = peninsula ? 8500.f : MAP_Z0;
    float X1 = peninsula ? 3900.f : 4800.f, Z1 = peninsula ? 11000.f : 2600.f;
    float RES = peninsula ? 4.f : MAP_RES;
    int W = (int)((X1 - X0) / RES), H = (int)((Z1 - Z0) / RES);
    outW = W; outH = H;
    size_t nPx = (size_t)W * H;
    px565.resize(nPx);
    const char* name = peninsula ? "peninsula565.bin" : "city565.bin";
    auto blocks = {worldCache::Block{px565.data(), px565.size() * sizeof(uint16_t)}};
    // Cached maps are keyed by SKATE_WORLD_KEY and written only after hfCompacted, so reading a cache hit is always exact.
    if (worldCache::read(name, blocks)) {
        TraceLog(LOG_INFO, "SFSKATE: map cache hit %s", name);
        return;
    }
    std::lock_guard<std::mutex> lk(genLocks->hfM);
    BigVec<Color> px(nPx);
    renderMapPixels(px.data(), W, H, X0, Z0, RES);
    for (size_t i = 0; i < nPx; i++) {
        const Color& c = px[i];
        px565[i] = (uint16_t)(((c.r >> 3) << 11) | ((c.g >> 2) << 5) | (c.b >> 3));
    }
    if (hfCompacted) worldCache::write(name, blocks);
}

Texture2D World::loadMapTexture(bool peninsula) {
    BigVec<uint16_t> px565;
    int W = 0, H = 0;
    buildMapPixels565(peninsula, px565, W, H);
    Image img{};
    img.data = px565.data();
    img.width = W;
    img.height = H;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_R5G6B5;
    return LoadTextureFromImage(img);
}

void World::renderMapPixels(Color* px, int W, int H, float X0, float Z0, float RES) {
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
                g = scaleC(g, 0.85f + 0.15f * clampf(h / 120.f, 0, 1));
                c = Color{g.r, g.g, g.b, 255};
                if (h > 40) c = scaleC(c, 1.0f + 0.002f * ((int)h % 20 < 2 ? -30 : 0));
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
    for (int k = 0; k <= 400; k++) {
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
    for (auto& P : tramPaths)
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
    for (float s = 0; s < railLen(); s += 3) {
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
}
