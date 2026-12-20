// Lombard Street crooked block generator and unified analytic retaining-wall/planter collider.
#include "world_internal.h"
#include "instance.h"
#include <algorithm>
#include <cmath>

namespace {
struct LombardCollider {
    static constexpr float CURB_EDGE = LOMBARD_ROAD_HALF + LOMBARD_GUTTER_W;
    static constexpr float WALL_OUTER = CURB_EDGE + LOMBARD_CURB_T;
    static constexpr float CURB_H = 0.60f;
    static constexpr float BED_H = 1.08f;

    static bool inBounds(const World& w, float x, float z) {
        return w.lombardReady && x >= LOMBARD_X0 && x <= LOMBARD_X1 && fabsf(z - LOMBARD_ZC) <= LOMBARD_WALL_Z;
    }
    static float heightOffset(float d) {
        return d >= WALL_OUTER ? BED_H : CURB_H;
    }
};
} // namespace

bool World::lombardClosest(float x, float z, float& outD, Vector2* outN) const {
    if (!lombardReady || x < LOMBARD_X0 - 1.5f || x > LOMBARD_X1 + 1.5f || fabsf(z - LOMBARD_ZC) > LOMBARD_WALL_Z + 1.5f)
        return false;
    int iApprox = (int)clampf((x - LOMBARD_X0) / (LOMBARD_X1 - LOMBARD_X0) * LOMBARD_CURVE_N, 0.f, (float)LOMBARD_CURVE_N);
    int i0 = std::max(0, iApprox - 16), i1 = std::min(LOMBARD_CURVE_N - 1, iApprox + 16);
    float best2 = 1e9f, bestX = x, bestZ = z;
    for (int i = i0; i <= i1; i++) {
        Vector2 a = lombardCurve[i], b = lombardCurve[i + 1];
        float dx = b.x - a.x, dz = b.y - a.y, l2 = dx * dx + dz * dz;
        float t = l2 > 1e-8f ? clampf(((x - a.x) * dx + (z - a.y) * dz) / l2, 0.f, 1.f) : 0.f;
        float cx = a.x + dx * t, cz = a.y + dz * t;
        float d2 = (x - cx) * (x - cx) + (z - cz) * (z - cz);
        if (d2 < best2) { best2 = d2; bestX = cx; bestZ = cz; }
    }
    float d = sqrtf(best2);
    outD = d;
    if (outN) {
        if (d > 1e-5f) *outN = {(bestX - x) / d, (bestZ - z) / d};
        else *outN = {0.f, 1.f};
    }
    return true;
}

float World::lombardGround(float x, float z, float baseH, float yRef, float stepUp, const Vector2* lipAt) const {
    if (!LombardCollider::inBounds(*this, x, z)) return baseH;
    float d = 0.f;
    if (!lombardClosest(x, z, d) || d < LombardCollider::CURB_EDGE) return baseH;
    float hOff = LombardCollider::heightOffset(d);
    float t = baseH + hOff;
    float lip = lipAt ? terrain(lipAt->x, lipAt->y) + hOff : t;
    return (lip <= yRef + stepUp && t > baseH) ? t : baseH;
}

bool World::lombardCollide(Vector3& p, float r, float feetY, float height, Vector2* nrm, float* size,
                           float stepUp, const Vector2* lipAt) const {
    if (!LombardCollider::inBounds(*this, p.x, p.z)) return false;
    float d = 0.f;
    Vector2 n{};
    if (!lombardClosest(p.x, p.z, d, &n)) return false;
    float gy = lipAt ? terrain(lipAt->x, lipAt->y) : terrain(p.x, p.z);
    if (gy - 1.2f >= feetY + height) return false;
    float edge = 0.f;
    if (d + r > LombardCollider::CURB_EDGE && gy + LombardCollider::CURB_H > feetY + stepUp)
        edge = LombardCollider::CURB_EDGE;
    else if (d + r > LombardCollider::WALL_OUTER && gy + LombardCollider::BED_H > feetY + stepUp)
        edge = LombardCollider::WALL_OUTER;
    else
        return false;

    float penWall = (d + r) - edge;
    float penOuter = (LOMBARD_WALL_Z - fabsf(p.z - LOMBARD_ZC)) + r;
    float outSign = p.z >= LOMBARD_ZC ? 1.f : -1.f;
    if (penWall <= penOuter) {
        p.x += n.x * penWall;
        p.z += n.y * penWall;
        if (nrm) *nrm = n;
    } else {
        p.z += outSign * penOuter;
        if (nrm) *nrm = {0.f, outSign};
    }
    if (size) *size = std::max(*size, 4.f);
    return true;
}

bool World::lombardSolidAt(Vector3 p) const {
    if (!LombardCollider::inBounds(*this, p.x, p.z)) return false;
    float d = 0.f;
    if (!lombardClosest(p.x, p.z, d) || d < LombardCollider::CURB_EDGE) return false;
    float topY = terrain(p.x, p.z) + LombardCollider::heightOffset(d);
    return p.y < topY + 0.25f;
}

namespace {
const Color LOM_BRICK_ROAD = col(158, 70, 56, M_GROUND);
const Color LOM_BRICK_WALL = col(154, 68, 54, M_GROUND);
const Color LOM_BRICK_CAP  = col(192, 174, 152, M_PLAIN);
const Color LOM_GUTTER     = col(172, 168, 160, M_GROUND);
const Color LOM_WHITE      = col(232, 232, 226, M_GROUND);
const Color LOM_STAIR_TOP  = col(180, 176, 168, M_GROUND);
const Color LOM_STAIR_NOSE = col(154, 68, 54, M_GROUND);
const Color LOM_STAIR_RISE = col(142, 138, 132, M_PLAIN);
const Color LOM_IRON       = col(28, 30, 34, M_METAL);

const Color HYDRANGEA_PAL[4][3] = {
    {col(108, 158, 232, M_FOLIAGE), col(146, 184, 244, M_FOLIAGE), col(242, 240, 234, M_FOLIAGE)},
    {col(162, 138, 224, M_FOLIAGE), col(206, 148, 212, M_FOLIAGE), col(242, 238, 236, M_FOLIAGE)},
    {col(224, 122, 166, M_FOLIAGE), col(240, 166, 196, M_FOLIAGE), col(246, 240, 236, M_FOLIAGE)},
    {col(92, 142, 224, M_FOLIAGE),  col(152, 146, 228, M_FOLIAGE), col(182, 210, 246, M_FOLIAGE)},
};

void emitLombardWallStrip(World& w, Vector2 a0, Vector2 a1, Vector2 b0, Vector2 b1,
                          float hWall, float capOverhang, bool capStart, bool capEnd) {
    Vector2 mid = {(a0.x + a1.x + b0.x + b1.x) * 0.25f, (a0.y + a1.y + b0.y + b1.y) * 0.25f};
    MeshBuilder& m = w.mb(mid.x, mid.y);
    signed char was = m.smooth;
    m.smooth = SMOOTH_FLAT;
    float ya0 = w.terrain(a0.x, a0.y), ya1 = w.terrain(a1.x, a1.y);
    float yb0 = w.terrain(b0.x, b0.y), yb1 = w.terrain(b1.x, b1.y);
    float bot = -0.40f;
    Color sideBot = scaleC(LOM_BRICK_WALL, 0.84f);
    Vector3 A0b = {a0.x, ya0 + bot, a0.y}, A1b = {a1.x, ya1 + bot, a1.y};
    Vector3 A0t = {a0.x, ya0 + hWall, a0.y}, A1t = {a1.x, ya1 + hWall, a1.y};
    Vector3 B0b = {b0.x, yb0 + bot, b0.y}, B1b = {b1.x, yb1 + bot, b1.y};
    Vector3 B0t = {b0.x, yb0 + hWall, b0.y}, B1t = {b1.x, yb1 + hWall, b1.y};
    m.quadC(A0b, A1b, A1t, A0t, sideBot, sideBot, LOM_BRICK_WALL, LOM_BRICK_WALL);
    m.quadC(B1b, B0b, B0t, B1t, sideBot, sideBot, LOM_BRICK_WALL, LOM_BRICK_WALL);
    if (capStart) m.quadC(B0b, A0b, A0t, B0t, sideBot, sideBot, LOM_BRICK_WALL, LOM_BRICK_WALL);
    if (capEnd)   m.quadC(A1b, B1b, B1t, A1t, sideBot, sideBot, LOM_BRICK_WALL, LOM_BRICK_WALL);
    Vector2 dir0 = Vector2Normalize(Vector2Subtract(b0, a0));
    Vector2 dir1 = Vector2Normalize(Vector2Subtract(b1, a1));
    Vector2 ca0 = Vector2Subtract(a0, Vector2Scale(dir0, capOverhang));
    Vector2 ca1 = Vector2Subtract(a1, Vector2Scale(dir1, capOverhang));
    Vector2 cb0 = Vector2Add(b0, Vector2Scale(dir0, capOverhang));
    Vector2 cb1 = Vector2Add(b1, Vector2Scale(dir1, capOverhang));
    float capH = 0.075f;
    Color capSide = scaleC(LOM_BRICK_CAP, 0.88f);
    Vector3 C0b = {ca0.x, ya0 + hWall, ca0.y}, C1b = {ca1.x, ya1 + hWall, ca1.y};
    Vector3 C0t = {ca0.x, ya0 + hWall + capH, ca0.y}, C1t = {ca1.x, ya1 + hWall + capH, ca1.y};
    Vector3 D0b = {cb0.x, yb0 + hWall, cb0.y}, D1b = {cb1.x, yb1 + hWall, cb1.y};
    Vector3 D0t = {cb0.x, yb0 + hWall + capH, cb0.y}, D1t = {cb1.x, yb1 + hWall + capH, cb1.y};
    m.quad(C0b, C1b, C1t, C0t, capSide);
    m.quad(D1b, D0b, D0t, D1t, capSide);
    m.quad(C0t, C1t, D1t, D0t, LOM_BRICK_CAP);
    if (capStart) m.quad(D0b, C0b, C0t, D0t, capSide);
    if (capEnd)   m.quad(C1b, D1b, D1t, C1t, capSide);
    m.smooth = was;
}

void emitLombardRoadAndPlanters(World& w) {
    const float x0 = LOMBARD_X0, x1 = LOMBARD_X1, zc = LOMBARD_ZC;
    const float roadHalf = LOMBARD_ROAD_HALF, wallZ = LOMBARD_WALL_Z;
    const float curbEdge = LOMBARD_ROAD_HALF + LOMBARD_GUTTER_W;
    const float wallOuter = curbEdge + LOMBARD_CURB_T;
    auto emitRoadQuad = [&](const Vector2 q[4], float off, Color c) {
        Vector2 mid = {(q[0].x + q[1].x + q[2].x + q[3].x) * 0.25f, (q[0].y + q[1].y + q[2].y + q[3].y) * 0.25f};
        if (!cityBatchRoad(w, mid, q, off, c)) drapePoly(w, w.mb(mid.x, mid.y), q, 4, off, c);
    };
    // 1. Aprons, crosswalks, and stone threshold bands
    roadStrip(w, {gx(16) + 6.8f, zc}, {x0 + 0.15f, zc}, 3.1f, 3.1f, 0.f, 0.085f, C_ASPHALT, 4.f);
    roadStrip(w, {x1 - 0.15f, zc}, {gx(17) - 6.8f, zc}, 3.1f, 3.1f, 0.f, 0.085f, C_ASPHALT, 4.f);
    for (float l = -2.4f; l <= 2.41f; l += 1.2f) {
        roadStrip(w, {gx(16) + 7.7f, zc + l}, {gx(16) + 10.1f, zc + l}, 0.26f, 0.26f, 0.f, 0.13f, LOM_WHITE, 3.f);
        roadStrip(w, {gx(17) - 10.1f, zc + l}, {gx(17) - 7.7f, zc + l}, 0.26f, 0.26f, 0.f, 0.13f, LOM_WHITE, 3.f);
    }
    roadStrip(w, {x0 - 0.25f, zc}, {x0 + 0.15f, zc}, roadHalf + 0.35f, roadHalf + 0.35f, 0.f, 0.11f, LOM_GUTTER, 3.f);
    roadStrip(w, {x1 - 0.15f, zc}, {x1 + 0.25f, zc}, roadHalf + 0.35f, roadHalf + 0.35f, 0.f, 0.11f, LOM_GUTTER, 3.f);

    // 2. Sample smooth C2 phase-eased 8-hairpin S-curve centerline, road edges, and curb edges
    constexpr int N = LOMBARD_CURVE_N;
    Vector2 P[N + 1], R[N + 1], L[N + 1], Rg[N + 1];
    Vector2 curbIn[2][N + 1], curbOut[2][N + 1];
    for (int i = 0; i <= N; i++) {
        float x = lerpf(x0, x1, (float)i / N);
        float z = lombardCenterZ(x);
        P[i] = {x, z};
        w.lombardCurve[i] = P[i];
        float eps = 0.06f;
        float dz = (i == 0 || i == N) ? 0.f : (lombardCenterZ(std::min(x1, x + eps)) - lombardCenterZ(std::max(x0, x - eps))) /
                                              (std::min(x1, x + eps) - std::max(x0, x - eps));
        float invL = 1.f / sqrtf(1.f + dz * dz);
        Vector2 t = {invL, dz * invL};
        R[i] = {-t.y, t.x};
        L[i] = Vector2Subtract(P[i], Vector2Scale(R[i], roadHalf));
        Rg[i] = Vector2Add(P[i], Vector2Scale(R[i], roadHalf));
        for (int si = 0; si < 2; si++) {
            float s = si == 0 ? -1.f : 1.f;
            Vector2 ci = Vector2Add(P[i], Vector2Scale(R[i], s * curbEdge));
            Vector2 co = Vector2Add(P[i], Vector2Scale(R[i], s * wallOuter));
            float zLim = zc + s * (wallZ - 0.04f);
            if (s < 0.f) { ci.y = std::max(ci.y, zLim + 0.02f); co.y = std::max(co.y, zLim); }
            else         { ci.y = std::min(ci.y, zLim - 0.02f); co.y = std::min(co.y, zLim); }
            curbIn[si][i] = ci;
            curbOut[si][i] = co;
        }
    }
    w.lombardReady = true;

    for (int i = 0; i < N; i++) {
        Vector2 q[4] = {L[i], L[i + 1], Rg[i + 1], Rg[i]};
        emitRoadQuad(q, 0.105f, LOM_BRICK_ROAD);
        Vector2 gL[4] = {curbIn[0][i], curbIn[0][i + 1], L[i + 1], L[i]};
        Vector2 gR[4] = {Rg[i], Rg[i + 1], curbIn[1][i + 1], curbIn[1][i]};
        emitRoadQuad(gL, 0.10f, LOM_GUTTER);
        emitRoadQuad(gR, 0.10f, LOM_GUTTER);
    }

    // 3. Curved red-brick retaining walls, garden canopy-base fill, end caps, and gateway corner piers
    for (int si = 0; si < 2; si++) {
        float s = si == 0 ? -1.f : 1.f;
        float zW = zc + s * wallZ;
        for (int i = 0; i < N; i++) {
            emitLombardWallStrip(w, curbIn[si][i], curbIn[si][i + 1], curbOut[si][i], curbOut[si][i + 1],
                                 0.52f, 0.032f, i == 0, i == N - 1);
            Vector2 o0 = curbOut[si][i], o1 = curbOut[si][i + 1];
            Vector2 w0 = {o0.x, zW}, w1 = {o1.x, zW};
            Vector2 mid = {(o0.x + o1.x) * 0.5f, (o0.y + o1.y + 2.f * zW) * 0.25f};
            MeshBuilder& m = w.mb(mid.x, mid.y);
            signed char was = m.smooth;
            m.smooth = SMOOTH_FLAT;
            Vector3 q0 = {o0.x, w.terrain(o0.x, o0.y) + 0.45f, o0.y};
            Vector3 q1 = {o1.x, w.terrain(o1.x, o1.y) + 0.45f, o1.y};
            Vector3 q2 = {w1.x, w.terrain(w1.x, w1.y) + 0.45f, w1.y};
            Vector3 q3 = {w0.x, w.terrain(w0.x, w0.y) + 0.45f, w0.y};
            int tier = std::clamp((int)floorf((mid.x - x0) / ((x1 - x0) / 8.f)), 0, 7);
            int palIdx = (tier + (s > 0.f ? 2 : 0)) & 3;
            Color fl = HYDRANGEA_PAL[palIdx][(i / 3 + si) % 3];
            Color leafBase = (i & 1) ? col(46, 102, 42, M_FOLIAGE) : col(54, 112, 48, M_FOLIAGE);
            float kFl = ((i % 3) == 1) ? 0.36f : 0.14f;
            Color bedC = col((int)lerpf((float)leafBase.r, (float)fl.r, kFl),
                             (int)lerpf((float)leafBase.g, (float)fl.g, kFl),
                             (int)lerpf((float)leafBase.b, (float)fl.b, kFl), M_FOLIAGE);
            if (s > 0.f) m.quadC(q0, q1, q2, q3, leafBase, leafBase, bedC, bedC);
            else m.quadC(q3, q2, q1, q0, bedC, bedC, leafBase, leafBase);
            m.smooth = was;
        }
        float zEndIn = zc + s * curbEdge;
        float ez0 = std::min(zEndIn, zW), ez1 = std::max(zEndIn, zW);
        emitLombardWallStrip(w, {x0, zEndIn}, {x0, zW}, {x0 + 0.34f, zEndIn}, {x0 + 0.34f, zW}, 0.54f, 0.032f, true, true);
        emitLombardWallStrip(w, {x1 - 0.34f, zEndIn}, {x1 - 0.34f, zW}, {x1, zEndIn}, {x1, zW}, 0.54f, 0.032f, true, true);
        float yTopE0 = w.terrain(x0, (ez0 + ez1) * 0.5f), yTopE1 = w.terrain(x0 + 0.34f, (ez0 + ez1) * 0.5f);
        w.addPlat({x0, x0 + 0.34f, ez0, ez1, yTopE0 + 0.62f, yTopE1 + 0.62f, std::min(yTopE0, yTopE1) - 1.0f, 0, PK_PROP});
        float yBotE0 = w.terrain(x1 - 0.34f, (ez0 + ez1) * 0.5f), yBotE1 = w.terrain(x1, (ez0 + ez1) * 0.5f);
        w.addPlat({x1 - 0.34f, x1, ez0, ez1, yBotE0 + 0.62f, yBotE1 + 0.62f, std::min(yBotE0, yBotE1) - 1.0f, 0, PK_PROP});
        for (int endK = 0; endK < 2; endK++) {
            float px = endK == 0 ? (x0 + 0.32f) : (x1 - 0.32f);
            float pz = zc + s * (curbEdge + 0.34f);
            float py = w.terrain(px, pz);
            MeshBuilder& m = w.mb(px, pz);
            m.box({px - 0.34f, py - 0.4f, pz - 0.34f}, {px + 0.34f, py + 0.78f, pz + 0.34f}, LOM_BRICK_WALL, LOM_BRICK_WALL, 0.86f);
            m.box({px - 0.39f, py + 0.78f, pz - 0.39f}, {px + 0.39f, py + 0.88f, pz + 0.39f}, scaleC(LOM_BRICK_CAP, 0.90f), LOM_BRICK_CAP, 0.95f);
            w.addPlat({px - 0.36f, px + 0.36f, pz - 0.36f, pz + 0.36f, py + 0.88f, py + 0.88f, py - 0.5f, 0, PK_PROP});
        }
    }
}

void emitLombardLeafShrub(MeshBuilder& m, Vector3 c, float rx, float ry, float rz, float ph0, Color k) {
    constexpr int SEGS = 7;
    static const float T[3] = {0.f, 0.56f, PI * 0.5f};
    float ct0 = cosf(T[0]), st0 = sinf(T[0]), ct1 = cosf(T[1]), st1 = sinf(T[1]);
    Color crownC = scaleC(k, 1.02f);
    auto emit = [&](float ct, float st, float pAng, float cp, float sp) {
        float w1 = sinf(3.f * pAng + ph0), w2 = cosf(5.f * pAng - ph0 * 1.6f);
        float rMul = 1.f + (0.12f * w1 + 0.06f * w2) * ct;
        float yMul = 1.f + 0.09f * sinf(4.f * pAng + ph0 * 0.7f) * ct;
        float nx = ct * cp, ny = st, nz = ct * sp;
        float pnx = nx + 0.16f * w2 * cp, pny = ny + 0.10f * w1, pnz = nz + 0.16f * w2 * sp;
        float nl = 1.f / sqrtf(pnx * pnx + pny * pny + pnz * pnz + 1e-6f);
        float shade = clampf((0.68f + 0.34f * st) * (0.94f + 0.09f * w1), 0.55f, 1.12f);
        Color vc = scaleC(k, shade);
        m.vertNGiven({c.x + rx * rMul * nx, c.y + ry * yMul * ny, c.z + rz * rMul * nz}, vc,
                     (signed char)(pnx * nl * 126.f), (signed char)(pny * nl * 126.f), (signed char)(pnz * nl * 126.f));
    };
    for (int j = 0; j < SEGS; j++) {
        float p0 = TAU_F * j / SEGS, p1 = (j + 1 == SEGS) ? 0.f : TAU_F * (j + 1) / SEGS;
        float cp0 = cosf(p0), sp0 = sinf(p0);
        float cp1 = (j + 1 == SEGS) ? 1.f : cosf(p1), sp1 = (j + 1 == SEGS) ? 0.f : sinf(p1);
        emit(ct0, st0, p0, cp0, sp0); emit(ct0, st0, p1, cp1, sp1); emit(ct1, st1, p1, cp1, sp1);
        emit(ct0, st0, p0, cp0, sp0); emit(ct1, st1, p1, cp1, sp1); emit(ct1, st1, p0, cp0, sp0);
        emit(ct1, st1, p0, cp0, sp0); emit(ct1, st1, p1, cp1, sp1);
        m.vertNGiven({c.x, c.y + ry, c.z}, crownC, 0, 126, 0);
    }
}

void emitLombardFloretPuff(MeshBuilder& m, Vector3 c, float rad, Color k) {
    constexpr int SEGS = 5;
    static const float T[3] = {-0.26f, 0.48f, PI * 0.5f};
    float ct0 = cosf(T[0]), st0 = sinf(T[0]), ct1 = cosf(T[1]), st1 = sinf(T[1]);
    Color k0 = scaleC(k, 0.84f + 0.18f * (st0 * 0.5f + 0.5f));
    Color k1 = scaleC(k, 0.84f + 0.18f * (st1 * 0.5f + 0.5f));
    Color kTop = scaleC(k, 1.02f);
    auto v = [&](float ct, float st, float ca, float sa, Color vc) {
        float nx = ct * ca, ny = st, nz = ct * sa;
        m.vertNGiven({c.x + rad * nx, c.y + rad * ny, c.z + rad * nz}, vc,
                     (signed char)(nx * 126.f), (signed char)(ny * 126.f), (signed char)(nz * 126.f));
    };
    for (int j = 0; j < SEGS; j++) {
        float a0 = TAU_F * j / SEGS, a1 = TAU_F * (j + 1) / SEGS;
        float c0 = cosf(a0), s0 = sinf(a0), c1 = (j + 1 == SEGS) ? 1.f : cosf(a1), s1 = (j + 1 == SEGS) ? 0.f : sinf(a1);
        v(ct0, st0, c0, s0, k0); v(ct0, st0, c1, s1, k0); v(ct1, st1, c1, s1, k1);
        v(ct0, st0, c0, s0, k0); v(ct1, st1, c1, s1, k1); v(ct1, st1, c0, s0, k1);
        v(ct1, st1, c0, s0, k1); v(ct1, st1, c1, s1, k1); v(0.f, 1.f, 0.f, 0.f, kTop);
    }
}

void emitLombardHydrangeas(World& w) {
    const float x0 = LOMBARD_X0, x1 = LOMBARD_X1, zc = LOMBARD_ZC, wallZ = LOMBARD_WALL_Z;
    const float wallOuter = LOMBARD_ROAD_HALF + LOMBARD_GUTTER_W + LOMBARD_CURB_T;
    auto curveDist = [&](float px, float pz) { float d = 99.f; w.lombardClosest(px, pz, d); return d; };
    RNG r(99);
    for (float gxP = x0 + 0.65f; gxP <= x1 - 0.65f; gxP += 0.90f) {
        for (float gzP = zc - wallZ + 0.30f; gzP <= zc + wallZ - 0.30f; gzP += 0.88f) {
            float px = gxP + r.range(-0.18f, 0.18f);
            float pz = gzP + r.range(-0.16f, 0.16f);
            if (px < x0 + 0.52f || px > x1 - 0.52f || fabsf(pz - zc) > wallZ - 0.24f) continue;
            float dRoad = curveDist(px, pz);
            float clearance = std::min(dRoad - wallOuter, wallZ - fabsf(pz - zc));
            if (clearance < 0.20f) continue;
            float gy = w.terrain(px, pz);
            w.layer = LAYER_DETAIL_STATIC;
            MeshBuilder& m = w.mb(px, pz);
            float maxR = clampf(clearance * 0.96f, 0.22f, 0.68f);
            float room = clampf((clearance - 0.20f) * 0.85f, 0.25f, 1.0f);
            float rx = std::min(maxR, r.range(0.46f, 0.62f) * (0.62f + 0.38f * room));
            float ry = r.range(0.28f, 0.42f) * (0.68f + 0.32f * room);
            Color leafC = jitterC(r.chance(0.5f) ? col(44, 98, 42, M_FOLIAGE) : col(58, 116, 52, M_FOLIAGE), r, 0.08f);
            emitLombardLeafShrub(m, {px, gy + 0.42f, pz}, rx, ry, rx * r.range(0.88f, 1.08f), r.range(0.f, TAU_F), leafC);
            if (clearance > 0.72f) {
                float la = r.range(0, TAU_F);
                float ldx = cosf(la) * rx * 0.46f, ldz = sinf(la) * rx * 0.46f;
                float subClear = std::min(curveDist(px + ldx, pz + ldz) - wallOuter, wallZ - fabsf(pz + ldz - zc));
                if (subClear > 0.34f) {
                    float srx = std::min(subClear * 0.92f, rx * 0.76f);
                    emitLombardLeafShrub(m, {px + ldx, w.terrain(px + ldx, pz + ldz) + 0.41f, pz + ldz},
                                         srx, ry * 0.86f, srx, r.range(0.f, TAU_F), scaleC(leafC, 0.88f));
                }
            }
            w.layer = LAYER_DETAIL_NOSHADOW;
            int tier = (int)floorf((px - x0) / ((x1 - x0) / 8.f));
            int palIdx = (tier + (pz > zc ? 2 : 0)) & 3;
            int nHeads = clearance > 0.72f ? r.irange(2, 3) : (clearance > 0.34f ? 1 : 0);
            for (int b = 0; b < nHeads; b++) {
                float ba = r.range(0, TAU_F), br = r.range(0.04f, rx * 0.48f);
                float bx = px + cosf(ba) * br + 0.06f, bz = pz + sinf(ba) * br;
                float bClear = std::min(curveDist(bx, bz) - wallOuter, wallZ - fabsf(bz - zc));
                if (bClear < 0.24f) continue;
                float by = w.terrain(bx, bz) + 0.42f + ry * r.range(0.72f, 0.96f);
                Color baseB = HYDRANGEA_PAL[palIdx][r.irange(0, 2)];
                float baseRad = r.range(0.082f, 0.105f) * (0.85f + 0.15f * room);
                float ca = r.range(0, TAU_F);
                MeshBuilder& mf = w.mb(bx, bz);
                emitLombardFloretPuff(mf, {bx, by + 0.025f, bz}, baseRad * 1.05f, jitterC(baseB, r, 0.04f));
                for (int pf = 0; pf < 2; pf++) {
                    float pa = ca + pf * 2.2f + r.range(-0.3f, 0.3f), pd = baseRad * 0.72f;
                    emitLombardFloretPuff(mf, {bx + cosf(pa) * pd, by - 0.01f, bz + sinf(pa) * pd},
                                          baseRad * 0.86f, jitterC(scaleC(baseB, pf == 0 ? 0.94f : 1.05f), r, 0.04f));
                }
            }
        }
    }
    w.layer = LAYER_MAIN;
}

void emitLombardStairsAndRails(World& w) {
    const float x0 = LOMBARD_X0, x1 = LOMBARD_X1, zc = LOMBARD_ZC, wallZ = LOMBARD_WALL_Z, stairOut = LOMBARD_STAIR_OUT;
    constexpr int N_STEPS = 160, N_STAIR_PLATS = 24, N_PAR = 24, N_RAIL = 24;
    for (int si = 0; si < 2; si++) {
        float s = si == 0 ? -1.f : 1.f;
        float zParIn = zc + s * wallZ, zParOut = zc + s * (wallZ + 0.27f);
        float zStOut = zc + s * stairOut, zCurbOut = zc + s * (stairOut + 0.12f);
        float zStMid = (zParOut + zStOut) * 0.5f, zRail = (zParIn + zParOut) * 0.5f;
        for (int k = 0; k < N_PAR; k++) {
            float xa = lerpf(x0, x1, (float)k / N_PAR), xb = lerpf(x0, x1, (float)(k + 1) / N_PAR);
            emitLombardWallStrip(w, {xa, zParIn}, {xb, zParIn}, {xa, zParOut}, {xb, zParOut}, 0.52f, 0.03f, k == 0, k == N_PAR - 1);
            float ya = w.terrain(xa, zRail), yb = w.terrain(xb, zRail);
            w.addPlat({xa, xb, std::min(zParIn, zParOut), std::max(zParIn, zParOut),
                       ya + 0.59f, yb + 0.59f, std::min(ya, yb) - 1.0f, 0, PK_PROP});
            MeshBuilder& m = w.mb((xa + xb) * 0.5f, zStOut);
            signed char was = m.smooth; m.smooth = SMOOTH_FLAT;
            float yba = w.terrain(xa, zStOut), ybb = w.terrain(xb, zStOut);
            float zaB = std::min(zStOut, zCurbOut), zbB = std::max(zStOut, zCurbOut);
            float hA = k == 0 ? 0.04f : 0.11f, hB = k == N_PAR - 1 ? 0.04f : 0.11f;
            Vector3 p0 = {xa, yba + hA, zaB}, p1 = {xb, ybb + hB, zaB}, p2 = {xb, ybb + hB, zbB}, p3 = {xa, yba + hA, zbB};
            Vector3 b0 = {xa, yba - 0.25f, zaB}, b1 = {xb, ybb - 0.25f, zaB}, b2 = {xb, ybb - 0.25f, zbB}, b3 = {xa, yba - 0.25f, zbB};
            m.quad(p0, p1, p2, p3, LOM_BRICK_WALL);
            m.quad(b0, b1, p1, p0, scaleC(LOM_BRICK_WALL, 0.86f));
            m.quad(b3, b2, p2, p3, scaleC(LOM_BRICK_WALL, 0.86f));
            m.smooth = was;
        }
        float za = std::min(zParOut, zStOut), zb = std::max(zParOut, zStOut);
        for (int k = 0; k < N_STEPS; k++) {
            float xs0 = lerpf(x0, x1, (float)k / N_STEPS), xs1 = lerpf(x0, x1, (float)(k + 1) / N_STEPS);
            if (k % 20 == 10 && k + 1 < N_STEPS) { xs1 = lerpf(x0, x1, (float)(k + 2) / N_STEPS); k++; }
            float endBlend = smooth01(0.f, 2.f, (float)k) * smooth01(0.f, 2.f, (float)(N_STEPS - 1 - k));
            float yTop = w.terrain(xs0, zStMid) + lerpf(0.04f, 0.13f, endBlend);
            float yBot = w.terrain(xs1, zStMid) + 0.03f;
            MeshBuilder& m = w.mb((xs0 + xs1) * 0.5f, zStMid);
            signed char was = m.smooth; m.smooth = SMOOTH_FLAT;
            float noseX = std::max(xs0, xs1 - 0.11f);
            m.quad({xs0, yTop, za}, {noseX, yTop, za}, {noseX, yTop, zb}, {xs0, yTop, zb}, LOM_STAIR_TOP);
            m.quad({noseX, yTop, za}, {xs1, yTop, za}, {xs1, yTop, zb}, {noseX, yTop, zb}, LOM_STAIR_NOSE);
            m.quad({xs1, yBot - 0.22f, za}, {xs1, yBot - 0.22f, zb}, {xs1, yTop, zb}, {xs1, yTop, za}, LOM_STAIR_RISE);
            m.smooth = was;
        }
        for (int k = 0; k < N_STAIR_PLATS; k++) {
            float xa = lerpf(x0, x1, (float)k / N_STAIR_PLATS), xb = lerpf(x0, x1, (float)(k + 1) / N_STAIR_PLATS);
            float ya = w.terrain(xa, zStMid) + (k == 0 ? 0.02f : 0.13f);
            float yb = w.terrain(xb, zStMid) + (k == N_STAIR_PLATS - 1 ? 0.02f : 0.13f);
            w.addPlat({xa, xb, za, zb, ya, yb, std::min(ya, yb) - 0.8f, 0, PK_PROP});
        }
        for (int k = 0; k < N_RAIL; k++) {
            float xa = lerpf(x0, x1, (float)k / N_RAIL), xb = lerpf(x0, x1, (float)(k + 1) / N_RAIL);
            float ya = w.terrain(xa, zRail), yb = w.terrain(xb, zRail);
            MeshBuilder& m = w.mb((xa + xb) * 0.5f, zRail);
            m.beam({xa, ya + 1.08f, zRail}, {xb, yb + 1.08f, zRail}, 0.052f, 0.048f, LOM_IRON);
            m.beam({xa, ya + 0.83f, zRail}, {xb, yb + 0.83f, zRail}, 0.032f, 0.030f, LOM_IRON);
            for (int p = 0; p < 2; p++) {
                float xp = lerpf(xa, xb, p * 0.5f), yp = w.terrain(xp, zRail);
                m.beam({xp, yp + 0.56f, zRail}, {xp, yp + 1.09f, zRail}, 0.048f, 0.048f, LOM_IRON);
            }
            if (k == N_RAIL - 1) m.beam({xb, yb + 0.56f, zRail}, {xb, yb + 1.09f, zRail}, 0.048f, 0.048f, LOM_IRON);
            if (k % 2 == 0) {
                float xr1 = lerpf(x0, x1, (float)std::min(N_RAIL, k + 2) / N_RAIL);
                w.rails.push_back({{xa, ya + 1.08f, zRail}, {xr1, w.terrain(xr1, zRail) + 1.08f, zRail}, "Lombard Handrail"});
            }
        }
    }
}

void emitLombardLampsAndSigns(World& w) {
    const float x0 = LOMBARD_X0, x1 = LOMBARD_X1, zc = LOMBARD_ZC;
    const float curbEdge = LOMBARD_ROAD_HALF + LOMBARD_GUTTER_W;
    const float wallOuter = curbEdge + LOMBARD_CURB_T;
    auto curveDist = [&](float px, float pz) { float d = 99.f; w.lombardClosest(px, pz, d); return d; };
    auto addVintageLamp = [&](float lx, float lz, float baseOff, float shaftH, bool gardenPlinth) {
        float gy = w.terrain(lx, lz), y0 = gy + baseOff;
        MeshBuilder& m = w.mb(lx, lz);
        if (gardenPlinth) {
            m.box({lx - 0.22f, gy - 0.20f, lz - 0.22f}, {lx + 0.22f, y0 - 0.04f, lz + 0.22f}, LOM_BRICK_WALL, LOM_BRICK_WALL, 0.86f);
            m.box({lx - 0.25f, y0 - 0.04f, lz - 0.25f}, {lx + 0.25f, y0 + 0.03f, lz + 0.25f}, scaleC(LOM_BRICK_CAP, 0.90f), LOM_BRICK_CAP, 0.95f);
        }
        m.prism({lx, y0 - 0.05f, lz}, 8, 0.20f, 0.15f, 0.30f, LOM_IRON, LOM_IRON, 0.f, true, 0.85f);
        m.prism({lx, y0 + 0.25f, lz}, 8, 0.135f, 0.082f, 0.44f, LOM_IRON, LOM_IRON, 0.f, true, 0.90f);
        m.prism({lx, y0 + 0.69f, lz}, 8, 0.068f, 0.048f, shaftH, LOM_IRON, LOM_IRON, 0.f, true, 0.95f);
        float collarY = y0 + 0.69f + shaftH;
        m.prism({lx, collarY, lz}, 8, 0.085f, 0.165f, 0.16f, LOM_IRON, LOM_IRON, 0.f, true, 0.92f);
        float globeY = collarY + 0.34f;
        m.sphere({lx, globeY, lz}, 0.22f, 5, 8, col(255, 228, 172, M_EMISSIVE), false);
        m.prism({lx, globeY + 0.19f, lz}, 8, 0.14f, 0.02f, 0.18f, LOM_IRON, LOM_IRON, 0.f, true, 0.95f);
        w.lamps.push_back({lx, globeY, lz});
        w.addPlat({lx - 0.15f, lx + 0.15f, lz - 0.15f, lz + 0.15f, globeY + 0.3f, globeY + 0.3f, gy - 0.4f, 0, PK_POLE});
    };
    for (int k = 0; k < 8; k++) {
        float targetP = (2 * k + 1) / 16.f, lo = 0.f, hi = 1.f;
        for (int it = 0; it < 14; it++) {
            float mid = (lo + hi) * 0.5f;
            if (lombardPhaseU(mid) < targetP) lo = mid; else hi = mid;
        }
        float lx = lerpf(x0, x1, (lo + hi) * 0.5f), s = (k % 2 == 0) ? 1.f : -1.f;
        float lz = zc + s * 0.85f;
        if (curveDist(lx, lz) < wallOuter + 0.65f) lz = zc - s * 5.2f;
        addVintageLamp(lx, lz, 0.58f, 2.25f, true);
    }
    for (int endK = 0; endK < 2; endK++) {
        float px = endK == 0 ? (x0 + 0.32f) : (x1 - 0.32f);
        for (int si = 0; si < 2; si++) addVintageLamp(px, zc + (si == 0 ? -1.f : 1.f) * (curbEdge + 0.34f), 0.88f, 1.85f, false);
    }

    // Packed vertices round to a 1/128 m grid. Keep successive colours at
    // least one full step apart so the border, face and symbols never coincide.
    constexpr float layer = 1.f / 128.f;
    constexpr float plate = 5 * layer, rim = 2 * layer, fill = 3 * layer;
    constexpr float symbol = plate + fill + layer;
    // Lettering is unquantized. Allow half a step for the face rounding out.
    constexpr float lettering = symbol + 0.5f * layer;
    auto addSignText = [&](float sx, float yMid, float sz, float faceDir, float maxW, float charH, Color c, const char* txt) {
        emitHorizontalSign(w, {sx + faceDir * lettering, yMid, sz}, {0.f, 0.f, faceDir < 0.f ? 1.f : -1.f}, maxW, charH, c, txt, SIGN_SANS);
    };
    auto addSignPost = [&](float sx, float sz, float postH) {
        float sy = w.terrain(sx, sz);
        w.mb(sx, sz).beam({sx, sy - 0.2f, sz}, {sx, sy + postH, sz}, 0.06f, 0.06f, LOM_IRON);
        w.addPlat({sx - 0.09f, sx + 0.09f, sz - 0.09f, sz + 0.09f, sy + postH, sy + postH, sy - 0.5f, 0, PK_POLE});
        return sy;
    };
    auto signPlate = [&](float sx, float sy, float sz, float faceDir, float wZ, float hY, Color bg, Color border) {
        float px = sx + faceDir * plate;
        MeshBuilder& m = w.mb(sx, sz);
        m.box({px - rim, sy - hY * 0.5f, sz - wZ * 0.5f}, {px + rim, sy + hY * 0.5f, sz + wZ * 0.5f}, border, border, 0.95f);
        m.box({px - fill, sy - hY * 0.5f + 0.03f, sz - wZ * 0.5f + 0.03f},
              {px + fill, sy + hY * 0.5f - 0.03f, sz + wZ * 0.5f - 0.03f}, bg, bg, 1.f);
    };
    const Color signBlack = col(24, 26, 30), signWhite = col(242, 242, 236), signYellow = col(244, 194, 34);
    const Color signGreen = col(24, 114, 68), signRed = col(196, 32, 36), signSteel = col(146, 150, 154, M_METAL);

    { // Top-right (south) post at Hyde St: ONE WAY + SPEED LIMIT 5 MPH
        float sx = x0 - 0.12f, sz = zc + 3.45f, sy = addSignPost(sx, sz, 3.55f);
        signPlate(sx, sy + 3.16f, sz, -1.f, 0.90f, 0.54f, signBlack, signWhite);
        addSignText(sx, sy + 3.04f, sz, -1.f, 0.78f, 0.145f, signWhite, "ONE WAY");
        MeshBuilder& m = w.mb(sx, sz);
        signed char was = m.smooth; m.smooth = SMOOTH_FLAT;
        float ax = sx - symbol, ay = sy + 3.24f;
        m.quad({ax, ay - 0.055f, sz - 0.022f}, {ax, ay - 0.055f, sz + 0.022f},
               {ax, ay + 0.055f, sz + 0.022f}, {ax, ay + 0.055f, sz - 0.022f}, signWhite);
        m.tri({ax, ay + 0.045f, sz - 0.068f}, {ax, ay + 0.045f, sz + 0.068f}, {ax, ay + 0.145f, sz}, signWhite);
        m.smooth = was;
        signPlate(sx, sy + 2.34f, sz, -1.f, 0.72f, 0.86f, signWhite, signBlack);
        addSignText(sx, sy + 2.60f, sz, -1.f, 0.56f, 0.12f, signBlack, "SPEED");
        addSignText(sx, sy + 2.43f, sz, -1.f, 0.56f, 0.12f, signBlack, "LIMIT");
        addSignText(sx, sy + 2.13f, sz, -1.f, 0.58f, 0.22f, signBlack, "5 MPH");
    }
    { // Top-left (north) post at Hyde St: LOMBARD ST + crooked-road diamond + 5 MPH advisory
        float sx = x0 - 0.12f, sz = zc - 3.45f, sy = addSignPost(sx, sz, 3.45f);
        signPlate(sx, sy + 3.22f, sz, -1.f, 1.18f, 0.28f, signGreen, signWhite);
        addSignText(sx, sy + 3.22f, sz, -1.f, 1.02f, 0.14f, signWhite, "LOMBARD ST");
        float dy = sy + 2.52f, dR = 0.42f, dx = sx - plate;
        MeshBuilder& m = w.mb(sx, sz);
        signed char was = m.smooth; m.smooth = SMOOTH_FLAT;
        auto diamond = [&](float xFace, float rad, Color c) {
            m.quad({xFace, dy - rad, sz}, {xFace, dy, sz + rad}, {xFace, dy + rad, sz}, {xFace, dy, sz - rad}, c);
        };
        diamond(dx - rim, dR, signBlack);
        diamond(dx + rim, dR, signSteel);
        diamond(dx - fill, dR - 0.032f, signYellow);
        const Vector2 sqPts[5] = {{0.f, -0.22f}, {-0.10f, -0.09f}, {0.10f, 0.04f}, {-0.08f, 0.16f}, {0.f, 0.24f}};
        for (int k = 0; k < 4; k++)
            m.beam({sx - symbol, dy + sqPts[k].y, sz + sqPts[k].x},
                   {sx - symbol, dy + sqPts[k + 1].y, sz + sqPts[k + 1].x}, 0.016f, 0.042f, signBlack);
        m.smooth = was;
        signPlate(sx, sy + 1.84f, sz, -1.f, 0.64f, 0.34f, signYellow, signBlack);
        addSignText(sx, sy + 1.84f, sz, -1.f, 0.50f, 0.15f, signBlack, "5 MPH");
    }
    { // Bottom posts at Leavenworth St: LOMBARD ST + DO NOT ENTER + WRONG WAY
        float sx = x1 + 0.12f, szN = zc - 3.45f, szS = zc + 3.45f;
        float syN = addSignPost(sx, szN, 3.35f);
        signPlate(sx, syN + 3.12f, szN, +1.f, 1.18f, 0.28f, signGreen, signWhite);
        addSignText(sx, syN + 3.12f, szN, +1.f, 1.02f, 0.14f, signWhite, "LOMBARD ST");
        float dey = syN + 2.45f, dex = sx + symbol;
        signPlate(sx, dey, szN, +1.f, 0.66f, 0.66f, signWhite, signBlack);
        MeshBuilder& m = w.mb(sx, szN);
        signed char was = m.smooth; m.smooth = SMOOTH_FLAT;
        constexpr int DSEG = 14;
        for (int k = 0; k < DSEG; k++) {
            float a0 = TAU_F * k / DSEG, a1 = TAU_F * (k + 1) / DSEG;
            m.tri({dex, dey, szN},
                  {dex, dey + sinf(a0) * 0.27f, szN + cosf(a0) * 0.27f},
                  {dex, dey + sinf(a1) * 0.27f, szN + cosf(a1) * 0.27f}, signRed);
        }
        m.quad({dex + layer, dey - 0.055f, szN - 0.21f}, {dex + layer, dey - 0.055f, szN + 0.21f},
               {dex + layer, dey + 0.055f, szN + 0.21f}, {dex + layer, dey + 0.055f, szN - 0.21f}, signWhite);
        m.smooth = was;
        float syS = addSignPost(sx, szS, 3.05f);
        signPlate(sx, syS + 2.66f, szS, +1.f, 0.90f, 0.56f, signRed, signWhite);
        addSignText(sx, syS + 2.79f, szS, +1.f, 0.76f, 0.16f, signWhite, "WRONG");
        addSignText(sx, syS + 2.53f, szS, +1.f, 0.76f, 0.16f, signWhite, "WAY");
    }
}
} // namespace

void World::buildLombard() {
    emitLombardRoadAndPlanters(*this);
    emitLombardHydrangeas(*this);
    emitLombardStairsAndRails(*this);
    emitLombardLampsAndSigns(*this);
}

