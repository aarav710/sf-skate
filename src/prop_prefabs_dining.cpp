#include "instance_internal.h"
#include "models.h"
#include <algorithm>
#include <cmath>

namespace inst {

namespace {

// Helper functions for outdoor dining & storefront street-life props
static void addPlanterGreenery(PrefBuilder& pb, Vector3 c, float rx, float ry, float rz,
                               int nLeaves, int nBlossoms, uint32_t seed) {
    RNG gr(seed);
    Color coreDark = col(36, 78, 34, M_FOLIAGE);
    Color leafA = col(54, 108, 44, M_FOLIAGE);
    Color leafB = col(74, 130, 54, M_FOLIAGE);
    // Sculpted low-poly foliage ellipsoid with smooth outward normals
    constexpr int RINGS = 3, SEGS = 6;
    for (int i = 0; i < RINGS; i++) {
        float t0 = PI * i / RINGS - PI * 0.5f, t1 = PI * (i + 1) / RINGS - PI * 0.5f;
        float ct0 = cosf(t0), st0 = sinf(t0), ct1 = cosf(t1), st1 = sinf(t1);
        for (int j = 0; j < SEGS; j++) {
            float p0 = TAU_F * j / SEGS, p1 = TAU_F * (j + 1) / SEGS;
            auto emit = [&](float ct, float st, float ang) {
                float ca = cosf(ang), sa = sinf(ang);
                float nx = ct * ca, ny = st, nz = ct * sa;
                Color ck = (ny > 0.15f) ? leafA : coreDark;
                pb.mb.vertNGiven({c.x + rx * nx, c.y + ry * ny, c.z + rz * nz}, ck,
                                 (signed char)(nx * 126.f), (signed char)(ny * 126.f), (signed char)(nz * 126.f));
            };
            emit(ct0, st0, p0); emit(ct0, st0, p1); emit(ct1, st1, p1);
            emit(ct0, st0, p0); emit(ct1, st1, p1); emit(ct1, st1, p0);
        }
    }
    // Radiating angled botanical leaves fanning upward & outward
    signed char was = pb.mb.smooth;
    pb.mb.smooth = SMOOTH_FLAT;
    for (int i = 0; i < nLeaves; i++) {
        float a = TAU_F * i / (float)nLeaves + gr.range(-0.22f, 0.22f);
        float radFrac = gr.range(0.25f, 0.85f);
        float lift = gr.range(-0.15f, 0.65f);
        Vector3 root = {c.x + cosf(a) * rx * radFrac, c.y + ry * lift, c.z + sinf(a) * rz * radFrac};
        Vector3 nrm = Vector3Normalize({cosf(a) * 0.72f, gr.range(0.55f, 1.15f), sinf(a) * 0.72f});
        Color lk = jitterC((i & 1) ? leafB : leafA, gr, 0.10f);
        pb.mb.leaf(root, nrm, gr.range(0.22f, 0.36f), gr.range(0.08f, 0.13f), gr.range(-0.55f, 0.55f), lk);
    }
    pb.mb.smooth = was;
    pb.sync();
    // Subtle floral buds tinted via instCol
    for (int i = 0; i < nBlossoms; i++) {
        float a = TAU_F * i / (float)std::max(1, nBlossoms) + gr.range(-0.3f, 0.3f);
        float fr = gr.range(0.25f, 0.78f);
        Vector3 bp = {c.x + cosf(a) * rx * fr, c.y + ry * gr.range(0.55f, 0.98f), c.z + sinf(a) * rz * fr};
        size_t v0 = pb.mb.count();
        pb.mb.sphere(bp, 0.042f, 3, 5, WHITE);
        pb.setTint(v0, 0.95f);
    }
}

static void addEdisonBulb(PrefBuilder& pb, Vector3 top) {
    // Dark socket + 6-sided teardrop warm emissive bulb hanging from top
    pb.mb.box({top.x - 0.016f, top.y - 0.028f, top.z - 0.016f},
              {top.x + 0.016f, top.y + 0.004f, top.z + 0.016f}, col(34, 36, 40, M_METAL));
    Color bulb = col(255, 224, 152, M_EMISSIVE);
    float r = 0.044f;
    float yTop = top.y - 0.026f, yMid = top.y - 0.068f, yBot = top.y - 0.112f;
    constexpr int N = 6;
    for (int i = 0; i < N; i++) {
        float a0 = TAU_F * i / N, a1 = TAU_F * (i + 1) / N;
        float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
        Vector3 p0 = {top.x + c0 * r, yMid, top.z + s0 * r};
        Vector3 p1 = {top.x + c1 * r, yMid, top.z + s1 * r};
        signed char nx0 = (signed char)(c0 * 126.f), nz0 = (signed char)(s0 * 126.f);
        signed char nx1 = (signed char)(c1 * 126.f), nz1 = (signed char)(s1 * 126.f);
        pb.mb.vertNGiven({top.x, yTop, top.z}, bulb, 0, 126, 0);
        pb.mb.vertNGiven(p0, bulb, nx0, 0, nz0);
        pb.mb.vertNGiven(p1, bulb, nx1, 0, nz1);
        pb.mb.vertNGiven({top.x, yBot, top.z}, bulb, 0, -126, 0);
        pb.mb.vertNGiven(p1, bulb, nx1, 0, nz1);
        pb.mb.vertNGiven(p0, bulb, nx0, 0, nz0);
    }
}

} // namespace

void buildDiningPrefabs(PrefabCtx& ctx) {
    PrefabTable& tbl = ctx.tbl;
    BigVec<PrefVert>& verts = ctx.verts;
    auto beginKind = [&](StaticPropKind k) { ctx.beginKind(k); };
    auto endKind = [&](StaticPropKind k) { ctx.endKind(k); };

    // SP_CAFETABLE: Parisian/SF bistro outdoor dining set (2 variants: 0 = striped umbrella + marble top,
    // 1 = solid tinted umbrella + wood top). Chairs at local x = +/-BISTRO_CHAIR_X facing inward.
    beginKind(SP_CAFETABLE);
    for (int v = 0; v < 2; v++) {
        PrefBuilder pb;
        bool striped = (v == 0);
        Color metal = striped ? col(44, 46, 52, M_METAL) : col(124, 130, 136, M_METAL);
        Color metalDk = col(36, 38, 42, M_METAL);
        Color seatWood = striped ? col(190, 148, 96, M_WOOD) : col(156, 108, 66, M_WOOD);
        Color cupWhite = col(246, 244, 238, M_PLAIN);

        // Weighted cast pedestal foot + tapered central stem + under-table flange
        pb.mb.prism({0, -0.04f, 0}, 10, 0.28f, 0.24f, 0.07f, metal, metal);
        pb.mb.prism({0, 0.03f, 0}, 8, 0.13f, 0.055f, 0.06f, metal, metal);
        pb.mb.prism({0, 0.09f, 0}, 8, 0.042f, 0.036f, 0.61f, metal, metal, 0.f, false);
        pb.mb.prism({0, 0.67f, 0}, 8, 0.055f, 0.19f, 0.05f, metal, metal, 0.f, false);

        // Round marble (v0) or warm bistro wood (v1) tabletop at y = 0.72..0.765 m, r = 0.42 m
        if (striped) {
            pb.mb.prism({0, 0.72f, 0}, 12, 0.42f, 0.42f, 0.045f, col(158, 130, 82, M_METAL), col(238, 234, 226, M_PLAIN));
            addDisk(pb.mb, {0, 0.72f, 0}, {1, 0, 0}, {0, 0, 1}, 0.42f, 12, col(180, 174, 166, M_PLAIN));
        } else {
            pb.mb.prism({0, 0.72f, 0}, 12, 0.42f, 0.42f, 0.045f, col(116, 78, 46, M_WOOD), col(162, 114, 70, M_WOOD));
            addDisk(pb.mb, {0, 0.72f, 0}, {1, 0, 0}, {0, 0, 1}, 0.42f, 12, col(110, 74, 44, M_WOOD));
        }

        // Pair of tiny porcelain espresso cups on saucers for close-up charm
        for (int ci = 0; ci < 2; ci++) {
            float cx = ci ? 0.19f : -0.18f, cz = ci ? 0.13f : -0.14f;
            pb.mb.prism({cx, 0.765f, cz}, 8, 0.068f, 0.072f, 0.012f, cupWhite, cupWhite);
            pb.mb.prism({cx, 0.777f, cz}, 8, 0.030f, 0.036f, 0.064f, cupWhite, col(78, 48, 28, M_PLAIN));
        }

        // 2 stylized cafe chairs at x = -BISTRO_CHAIR_X (facing +X) and x = +BISTRO_CHAIR_X (facing -X)
        for (int side = -1; side <= 1; side += 2) {
            float sx = side * BISTRO_CHAIR_X;
            float dir = -side;   // points inward toward table center
            // Seat pad (0.38 x 0.036 x 0.38, top at y = 0.465 m)
            pb.mb.box({sx - 0.19f, 0.429f, -0.19f}, {sx + 0.19f, 0.465f, 0.19f}, seatWood, seatWood, 0.94f, true);
            // 4 gently flared metal legs + continuous raked backrest posts
            for (int lz = -1; lz <= 1; lz += 2) {
                float zBot = lz * 0.18f, zTop = lz * 0.16f;
                // Front leg
                pb.mb.beam({sx + dir * 0.18f, -0.04f, zBot}, {sx + dir * 0.155f, 0.43f, zTop}, 0.026f, 0.026f, metalDk, false);
                // Rear leg continuing up with a gentle 5 deg backrest rake
                pb.mb.beam({sx - dir * 0.19f, -0.04f, zBot}, {sx - dir * 0.165f, 0.44f, zTop}, 0.026f, 0.026f, metalDk, false);
                pb.mb.beam({sx - dir * 0.165f, 0.44f, zTop}, {sx - dir * 0.215f, 0.88f, zTop}, 0.026f, 0.026f, metalDk, true);
                // Side cross-stretcher
                pb.mb.beam({sx - dir * 0.178f, 0.18f, lz * 0.17f}, {sx + dir * 0.168f, 0.18f, lz * 0.17f}, 0.018f, 0.018f, metalDk, false);
            }
            // Front stretcher + 2 curved-profile horizontal backrest slats
            pb.mb.beam({sx + dir * 0.168f, 0.18f, -0.17f}, {sx + dir * 0.168f, 0.18f, 0.17f}, 0.018f, 0.018f, metalDk, false);
            float bxLo = sx - dir * 0.192f, bxHi = sx - dir * 0.208f;
            pb.mb.box({bxLo - 0.012f, 0.62f, -0.165f}, {bxLo + 0.012f, 0.695f, 0.165f}, seatWood, seatWood, 0.96f, true);
            pb.mb.box({bxHi - 0.012f, 0.76f, -0.165f}, {bxHi + 0.012f, 0.855f, 0.165f}, seatWood, seatWood, 0.98f, true);
        }

        // Umbrella pole + brass finial + 4 under-canopy support ribs
        Color poleC = striped ? col(142, 104, 66, M_WOOD) : col(146, 150, 156, M_METAL);
        pb.mb.prism({0, 0.76f, 0}, 8, 0.022f, 0.022f, 1.67f, poleC, poleC, 0.f, false);
        pb.mb.prism({0, 2.42f, 0}, 8, 0.045f, 0.014f, 0.10f, col(214, 176, 70, M_METAL), col(214, 176, 70, M_METAL));
        for (int k = 0; k < 4; k++) {
            float a = TAU_F * k / 4.f + PI * 0.25f;
            pb.mb.beam({0, 1.97f, 0}, {cosf(a) * 0.88f, 2.13f, sinf(a) * 0.88f}, 0.016f, 0.016f, poleC, false);
        }
        pb.sync();

        // 8-panel arched market umbrella canopy (r = 0 -> 0.56 -> 1.05 m, y = 2.42 -> 2.29 -> 2.08 m) + valance skirt
        constexpr int PANELS = 8;
        const float rRing[3] = {0.f, 0.56f, 1.05f};
        const float yRing[3] = {2.42f, 2.29f, 2.08f};
        const float nySlope[3] = {1.0f, 0.96f, 0.89f};
        const float nrSlope[3] = {0.0f, 0.28f, 0.45f};
        Color cream = col(246, 240, 228, M_PLAIN);
        Color creamVal = col(232, 226, 214, M_PLAIN);
        for (int i = 0; i < PANELS; i++) {
            float a0 = TAU_F * i / PANELS, a1 = TAU_F * (i + 1) / PANELS;
            float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
            bool tintedPanel = !striped || ((i & 1) == 0);
            float tkMain = tintedPanel ? ((i & 1) ? 0.91f : 1.0f) : 0.f;
            float tkVal = tintedPanel ? (tkMain * 0.88f) : 0.f;
            Color panelC = tintedPanel ? WHITE : cream;
            Color valC = tintedPanel ? WHITE : creamVal;

            auto emitRing = [&](int ri, float ca, float sa, Color ck) {
                float nx = ca * nrSlope[ri], ny = nySlope[ri], nz = sa * nrSlope[ri];
                pb.mb.vertNGiven({ca * rRing[ri], yRing[ri], sa * rRing[ri]}, ck,
                                 (signed char)(nx * 126.f), (signed char)(ny * 126.f), (signed char)(nz * 126.f));
            };
            size_t v0 = pb.mb.count();
            // Inner cap triangle (apex -> ring 1)
            emitRing(0, c0, s0, panelC);
            emitRing(1, c0, s0, panelC);
            emitRing(1, c1, s1, panelC);
            // Outer arched panel (ring 1 -> ring 2)
            emitRing(1, c0, s0, panelC);
            emitRing(2, c0, s0, panelC);
            emitRing(2, c1, s1, panelC);
            emitRing(1, c0, s0, panelC);
            emitRing(2, c1, s1, panelC);
            emitRing(1, c1, s1, panelC);
            pb.setTint(v0, tkMain);

            // Hanging scalloped valance flap (y = 2.08 -> 1.94 m)
            v0 = pb.mb.count();
            signed char nx0 = (signed char)(c0 * 126.f), nz0 = (signed char)(s0 * 126.f);
            signed char nx1 = (signed char)(c1 * 126.f), nz1 = (signed char)(s1 * 126.f);
            Vector3 t0 = {c0 * 1.05f, 2.08f, s0 * 1.05f}, t1 = {c1 * 1.05f, 2.08f, s1 * 1.05f};
            Vector3 b0 = {c0 * 1.06f, 1.94f, s0 * 1.06f}, b1 = {c1 * 1.06f, 1.94f, s1 * 1.06f};
            pb.mb.vertNGiven(t0, valC, nx0, 0, nz0);
            pb.mb.vertNGiven(b0, valC, nx0, 0, nz0);
            pb.mb.vertNGiven(b1, valC, nx1, 0, nz1);
            pb.mb.vertNGiven(t0, valC, nx0, 0, nz0);
            pb.mb.vertNGiven(b1, valC, nx1, 0, nz1);
            pb.mb.vertNGiven(t1, valC, nx1, 0, nz1);
            pb.setTint(v0, tkVal);
        }
        tbl.prefabs.push_back(bakePrefab(pb, verts, 450.f, true, false));
    }
    endKind(SP_CAFETABLE);

    // SP_PARKLET: Authentic SF "Shared Spaces" curbside dining parklet (5.4 m X along curb x 2.0 m Z curb-to-street;
    // -Z = wide open sidewalk entrance, +Z = traffic-side slatted cedar railing; 2 dining tables + 4 benches at
    // x = -1.66, -0.50, +0.50, +1.66, z = 0.12, seat top y = 0.59 m; end planters + overhead warm M_EMISSIVE bulbs).
    beginKind(SP_PARKLET);
    for (int v = 0; v < 2; v++) {
        PrefBuilder pb;
        Color cedar = (v == 0) ? col(166, 112, 68, M_WOOD) : col(176, 128, 76, M_WOOD);
        Color cedarLt = scaleC(cedar, 1.08f);
        Color cedarDk = scaleC(cedar, 0.80f);
        Color steel = col(46, 50, 56, M_METAL);
        Color postC = (v == 0) ? cedarDk : steel;

        // Warm cedar platform deck (buried to y = -0.18 m so it never floats on SF hills) + steel perimeter fascia
        pb.mb.box({-2.70f, -0.18f, -1.00f}, {2.70f, 0.14f, 1.00f}, cedarDk, cedar, 0.88f);
        pb.mb.box({-2.72f, -0.18f, 0.98f}, {2.72f, 0.16f, 1.02f}, steel);
        pb.mb.box({-2.72f, -0.18f, -1.02f}, {-2.68f, 0.16f, 1.02f}, steel);
        pb.mb.box({2.68f, -0.18f, -1.02f}, {2.72f, 0.16f, 1.02f}, steel);
        pb.mb.box({-2.70f, 0.12f, -1.01f}, {2.70f, 0.145f, -0.95f}, steel);

        // Traffic-side (+Z) slatted perimeter railing + drink-ledge cap rail
        pb.mb.box({-2.66f, 0.14f, 0.92f}, {2.66f, 0.28f, 0.98f}, cedarDk);
        const float slatY[3] = {0.36f, 0.56f, 0.76f};
        for (int si = 0; si < 3; si++)
            pb.mb.box({-2.66f, slatY[si], 0.925f}, {2.66f, slatY[si] + 0.115f, 0.975f}, (si & 1) ? cedarLt : cedar);
        pb.mb.box({-2.70f, 0.95f, 0.82f}, {2.70f, 1.03f, 1.02f}, cedarLt, cedarLt, 0.95f, true);
        for (float mx : {-1.32f, 0.f, 1.32f})
            pb.mb.box({mx - 0.03f, 0.14f, 0.90f}, {mx + 0.03f, 0.95f, 0.99f}, steel);

        // Sidewalk-side (-Z) slatted return wings flanking a generous 2.36 m center entrance (x in [-1.18, +1.18])
        for (int side = -1; side <= 1; side += 2) {
            float x0 = (side < 0) ? -2.16f : 1.18f;
            float x1 = (side < 0) ? -1.18f : 2.16f;
            pb.mb.box({x0, 0.14f, -0.98f}, {x1, 0.28f, -0.92f}, cedarDk);
            for (int si = 0; si < 3; si++)
                pb.mb.box({x0, slatY[si], -0.975f}, {x1, slatY[si] + 0.115f, -0.925f}, (si & 1) ? cedarLt : cedar);
            pb.mb.box({x0 - 0.02f, 0.95f, -1.01f}, {x1 + 0.02f, 1.03f, -0.84f}, cedarLt, cedarLt, 0.95f, true);
            float endX = side * 1.18f;
            pb.mb.box({endX - 0.035f, 0.14f, -0.99f}, {endX + 0.035f, 0.95f, -0.90f}, steel);
        }

        // Built-in cedar end planter boxes (x in [-2.70, -2.14] and [+2.14, +2.70]) with lush M_FOLIAGE greenery
        for (int side = -1; side <= 1; side += 2) {
            float x0 = (side < 0) ? -2.70f : 2.14f;
            float x1 = (side < 0) ? -2.14f : 2.70f;
            float cx = 0.5f * (x0 + x1);
            pb.mb.box({x0, 0.14f, -0.98f}, {x1, 0.76f, 0.98f}, cedar, col(46, 35, 26, M_PLAIN), 0.90f);
            // Rim border around soil
            pb.mb.box({x0 - 0.02f, 0.74f, -1.00f}, {x1 + 0.02f, 0.80f, -0.90f}, cedarLt);
            pb.mb.box({x0 - 0.02f, 0.74f, 0.90f}, {x1 + 0.02f, 0.80f, 1.00f}, cedarLt);
            pb.mb.box({x0 - 0.02f, 0.74f, -0.90f}, {x0 + 0.08f, 0.80f, 0.90f}, cedarLt);
            pb.mb.box({x1 - 0.08f, 0.74f, -0.90f}, {x1 + 0.02f, 0.80f, 0.90f}, cedarLt);
            // 3 foliage shrubs spanning the planter length
            for (int gi = 0; gi < 3; gi++) {
                float gz = (gi - 1) * 0.55f;
                addPlanterGreenery(pb, {cx, 0.88f, gz}, 0.22f, 0.19f, 0.26f, 7, 2,
                                   hashu(v * 17 + (side > 0 ? 1 : 0), gi + 31, 901));
            }
        }

        // 2 wooden dining tables (x = +/-1.08, z = 0.12) + 4 benches (x = -1.66, -0.50, +0.50, +1.66, seat y = 0.59 m)
        for (float tx : {-1.08f, 1.08f}) {
            // Tabletop at y = 0.855..0.90 m
            pb.mb.box({tx - 0.32f, 0.855f, -0.36f}, {tx + 0.32f, 0.90f, 0.60f}, cedarDk, cedarLt, 0.95f, true);
            // 2 dark steel table leg frames
            for (float tz : {-0.26f, 0.50f}) {
                pb.mb.beam({tx - 0.24f, 0.14f, tz}, {tx - 0.24f, 0.855f, tz}, 0.04f, 0.04f, steel, false);
                pb.mb.beam({tx + 0.24f, 0.14f, tz}, {tx + 0.24f, 0.855f, tz}, 0.04f, 0.04f, steel, false);
                pb.mb.beam({tx - 0.26f, 0.22f, tz}, {tx + 0.26f, 0.22f, tz}, 0.032f, 0.032f, steel, false);
            }
            // Tiny warm tabletop candle jar (subtle table glow at night)
            pb.mb.prism({tx, 0.90f, PARKLET_SEAT_Z}, 6, 0.042f, 0.036f, 0.075f,
                        col(255, 218, 138, M_EMISSIVE), col(255, 232, 168, M_EMISSIVE));
            // Paired wooden benches aligned to PARKLET_SEAT_X / PARKLET_SEAT_Y
            for (int bs = -1; bs <= 1; bs += 2) {
                float bx = (tx < 0.f) ? PARKLET_SEAT_X[bs < 0 ? 0 : 1] : PARKLET_SEAT_X[bs < 0 ? 2 : 3];
                pb.mb.box({bx - 0.14f, PARKLET_SEAT_Y - 0.04f, PARKLET_SEAT_Z - 0.44f},
                          {bx + 0.14f, PARKLET_SEAT_Y, PARKLET_SEAT_Z + 0.44f}, cedarDk, cedar, 0.95f, true);
                for (float bz : {-0.22f, 0.46f}) {
                    pb.mb.beam({bx - 0.09f, 0.14f, bz}, {bx - 0.09f, 0.55f, bz}, 0.034f, 0.034f, steel, false);
                    pb.mb.beam({bx + 0.09f, 0.14f, bz}, {bx + 0.09f, 0.55f, bz}, 0.034f, 0.034f, steel, false);
                }
            }
        }

        // 4 corner pergola posts (y = 0.14..2.58 m) + perimeter top beams + 3 overhead rafters
        for (float px : {-2.58f, 2.58f})
            for (float pz : {-0.92f, 0.92f})
                pb.mb.box({px - 0.055f, 0.14f, pz - 0.055f}, {px + 0.055f, 2.58f, pz + 0.055f}, postC);
        pb.mb.box({-2.66f, 2.48f, -0.97f}, {2.66f, 2.60f, -0.87f}, postC, postC, 0.96f, true);
        pb.mb.box({-2.66f, 2.48f, 0.87f}, {2.66f, 2.60f, 0.97f}, postC, postC, 0.96f, true);
        pb.mb.box({-2.64f, 2.48f, -0.87f}, {-2.52f, 2.60f, 0.87f}, postC, postC, 0.96f, true);
        pb.mb.box({2.52f, 2.48f, -0.87f}, {2.64f, 2.60f, 0.87f}, postC, postC, 0.96f, true);
        for (float rx : {-1.30f, 0.f, 1.30f})
            pb.mb.box({rx - 0.032f, 2.53f, -0.88f}, {rx + 0.032f, 2.62f, 0.88f}, cedar, cedar, 0.96f, true);
        pb.sync();

        // Subtle instCol-tinted accent fascia trim along street & sidewalk header beams
        {
            size_t v0 = pb.mb.count();
            pb.mb.box({-2.64f, 2.51f, 0.97f}, {2.64f, 2.59f, 0.995f}, WHITE);
            pb.mb.box({-2.64f, 2.51f, -0.995f}, {2.64f, 2.59f, -0.97f}, WHITE);
            pb.setTint(v0, 1.0f);
        }

        // 4 catenary string-light wires + 16 warm glowing M_EMISSIVE Edison bulbs across the top
        auto addStringStrand = [&](Vector3 a, Vector3 b, float sag, int nBulbs) {
            constexpr int SEGS = 4;
            Vector3 prev = a;
            for (int s = 1; s <= SEGS; s++) {
                float t = (float)s / SEGS;
                Vector3 q = Vector3Lerp(a, b, t);
                q.y -= sag * 4.f * t * (1.f - t);
                pb.mb.beam(prev, q, 0.012f, 0.012f, steel, false);
                prev = q;
            }
            for (int bi = 1; bi <= nBulbs; bi++) {
                float t = (float)bi / (float)(nBulbs + 1);
                Vector3 bp = Vector3Lerp(a, b, t);
                bp.y -= sag * 4.f * t * (1.f - t);
                addEdisonBulb(pb, bp);
            }
        };
        addStringStrand({-2.54f, 2.49f, -0.88f}, {2.54f, 2.49f, -0.88f}, 0.16f, 4);
        addStringStrand({-2.54f, 2.49f, 0.88f}, {2.54f, 2.49f, 0.88f}, 0.16f, 4);
        addStringStrand({-2.54f, 2.49f, -0.88f}, {2.54f, 2.49f, 0.88f}, 0.22f, 4);
        addStringStrand({-2.54f, 2.49f, 0.88f}, {2.54f, 2.49f, -0.88f}, 0.22f, 4);
        pb.sync();

        tbl.prefabs.push_back(bakePrefab(pb, verts, 500.f, true, false));
    }
    endKind(SP_PARKLET);
}

void buildShopDecorPrefabs(PrefabCtx& ctx) {
    PrefabTable& tbl = ctx.tbl;
    BigVec<PrefVert>& verts = ctx.verts;
    auto beginKind = [&](StaticPropKind k) { ctx.beginKind(k); };
    auto endKind = [&](StaticPropKind k) { ctx.endKind(k); };

    // SP_MENU_AFRAME: Double-sided wooden A-frame sidewalk chalkboard menu sign (faces +/-X, 0.58 m Z x 0.56 m X x 0.98 m tall)
    beginKind(SP_MENU_AFRAME);
    for (int v = 0; v < 2; v++) {
        PrefBuilder pb;
        Color frameWood = (v == 0) ? col(164, 114, 68, M_WOOD) : col(66, 48, 36, M_WOOD);
        Color slate = col(26, 30, 34, M_PLAIN);
        Color chalk = col(232, 228, 214, M_PLAIN);
        Color brass = col(176, 148, 74, M_METAL);

        const float footX = 0.26f, topX = 0.032f, footY = -0.02f, topY = 0.96f;
        const float tilt = atan2f(footX - topX, topY - footY);
        const float ct = cosf(tilt), st = sinf(tilt);

        for (int side = -1; side <= 1; side += 2) {
            float s = (float)side;
            Vector3 nrm = {s * ct, st, 0.f};
            auto pt = [&](float u, float z, float off) -> Vector3 {
                float x = lerpf(s * footX, s * topX, u);
                float y = lerpf(footY, topY, u);
                return {x + nrm.x * off, y + nrm.y * off, z};
            };
            // Left & right angled wooden stiles + top & bottom cross-rails
            pb.mb.beam(pt(0.f, -0.265f, 0.f), pt(1.f, -0.265f, 0.f), 0.048f, 0.036f, frameWood);
            pb.mb.beam(pt(0.f, 0.265f, 0.f), pt(1.f, 0.265f, 0.f), 0.048f, 0.036f, frameWood);
            pb.mb.beam(pt(0.96f, -0.29f, 0.f), pt(0.96f, 0.29f, 0.f), 0.048f, 0.036f, frameWood);
            pb.mb.beam(pt(0.16f, -0.29f, 0.f), pt(0.16f, 0.29f, 0.f), 0.048f, 0.036f, frameWood);

            // Recessed dark slate chalkboard panel
            Vector3 p00 = pt(0.19f, -0.24f, 0.006f), p10 = pt(0.19f, 0.24f, 0.006f);
            Vector3 p11 = pt(0.93f, 0.24f, 0.006f), p01 = pt(0.93f, -0.24f, 0.006f);
            Vector3 b00 = pt(0.19f, -0.24f, -0.010f), b10 = pt(0.19f, 0.24f, -0.010f);
            Vector3 b11 = pt(0.93f, 0.24f, -0.010f), b01 = pt(0.93f, -0.24f, -0.010f);
            signed char was = pb.mb.smooth;
            pb.mb.smooth = SMOOTH_FLAT;
            pb.mb.quad(p00, p10, p11, p01, slate);
            pb.mb.quad(b00, b01, b11, b10, slate);
            pb.sync();

            // Subtle chalk header banner (instCol-tinted) + decorative chalk rule + 4 handwritten-style menu rows
            auto chalkRect = [&](float u0, float u1, float z0, float z1, Color ck, float tk) {
                size_t v0 = pb.mb.count();
                pb.mb.quad(pt(u0, z0, 0.015f), pt(u0, z1, 0.015f), pt(u1, z1, 0.015f), pt(u1, z0, 0.015f), ck);
                pb.setTint(v0, tk);
            };
            chalkRect(0.80f, 0.875f, -0.185f, 0.185f, WHITE, 1.0f);
            chalkRect(0.755f, 0.770f, -0.20f, 0.20f, chalk, 0.f);
            const struct { float u, zEnd; } LINES[4] = {
                {0.65f, 0.16f}, {0.55f, 0.11f}, {0.45f, 0.18f}, {0.35f, 0.08f}};
            for (const auto& ln : LINES) {
                chalkRect(ln.u, ln.u + 0.032f, -0.19f, -0.155f, chalk, 0.f);
                chalkRect(ln.u + 0.004f, ln.u + 0.028f, -0.135f, ln.zEnd, chalk, 0.f);
            }
            pb.mb.smooth = was;
        }
        // Brass top hinge bar & thin metal side stay arms
        pb.mb.beam({0.f, 0.965f, -0.29f}, {0.f, 0.965f, 0.29f}, 0.032f, 0.028f, brass);
        for (int lz = -1; lz <= 1; lz += 2) {
            float sz = lz * 0.27f;
            pb.mb.beam({-0.185f, 0.32f, sz}, {0.185f, 0.32f, sz}, 0.014f, 0.014f, brass, false);
        }
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 200.f, true, false));
    }
    endKind(SP_MENU_AFRAME);

    // SP_PLANTER: Sidewalk planter box with lush layered M_FOLIAGE greenery (v0 = cedar trough 0.96x0.48 m,
    // v1 = octagonal terracotta Mediterranean pot r = 0.34 m). instCol tints subtle blossom accents.
    beginKind(SP_PLANTER);
    {
        // Variant 0: Slatted cedar sidewalk trough planter
        PrefBuilder pb;
        Color cedar = col(162, 112, 68, M_WOOD);
        Color cedarLt = col(178, 126, 78, M_WOOD);
        Color cedarDk = col(102, 68, 42, M_WOOD);
        Color steel = col(48, 52, 58, M_METAL);
        Color soil = col(48, 36, 26, M_PLAIN);

        pb.mb.box({-0.44f, -0.04f, -0.20f}, {0.44f, 0.05f, 0.20f}, cedarDk);
        pb.mb.box({-0.48f, 0.05f, -0.24f}, {0.48f, 0.51f, 0.24f}, cedar, soil, 0.90f);
        // Horizontal dark metal strap bands
        pb.mb.box({-0.49f, 0.14f, -0.25f}, {0.49f, 0.18f, 0.25f}, steel);
        pb.mb.box({-0.49f, 0.38f, -0.25f}, {0.49f, 0.42f, 0.25f}, steel);
        // Mitered top wooden lip framing the soil bed
        pb.mb.box({-0.50f, 0.50f, -0.26f}, {0.50f, 0.555f, -0.20f}, cedarLt);
        pb.mb.box({-0.50f, 0.50f, 0.20f}, {0.50f, 0.555f, 0.26f}, cedarLt);
        pb.mb.box({-0.50f, 0.50f, -0.20f}, {-0.43f, 0.555f, 0.20f}, cedarLt);
        pb.mb.box({0.43f, 0.50f, -0.20f}, {0.50f, 0.555f, 0.20f}, cedarLt);
        // 3 lush overlapping foliage clusters + radiating leaves + blossoms
        addPlanterGreenery(pb, {-0.26f, 0.65f, 0.0f}, 0.22f, 0.18f, 0.20f, 7, 2, 4101u);
        addPlanterGreenery(pb, {0.0f, 0.70f, 0.02f}, 0.24f, 0.22f, 0.21f, 8, 3, 4102u);
        addPlanterGreenery(pb, {0.26f, 0.64f, -0.01f}, 0.22f, 0.18f, 0.20f, 7, 2, 4103u);
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 240.f, true, false));
    }
    {
        // Variant 1: Octagonal terracotta Mediterranean planter pot
        PrefBuilder pb;
        Color clay = col(188, 98, 62, M_PLAIN);
        Color clayRim = col(202, 110, 72, M_PLAIN);
        Color clayDk = col(152, 76, 48, M_PLAIN);
        Color soil = col(48, 36, 26, M_PLAIN);

        pb.mb.prism({0, -0.04f, 0}, 8, 0.21f, 0.23f, 0.08f, clayDk, clayDk);
        pb.mb.prism({0, 0.04f, 0}, 8, 0.22f, 0.31f, 0.46f, clay, soil, 0.f, true, 0.86f);
        pb.mb.prism({0, 0.47f, 0}, 8, 0.335f, 0.34f, 0.095f, clayRim, clayDk, 0.f, false);
        // Hollow top rim lip ring above soil
        constexpr int N = 8;
        for (int i = 0; i < N; i++) {
            float a0 = TAU_F * i / N, a1 = TAU_F * (i + 1) / N;
            float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
            Vector3 o0 = {c0 * 0.34f, 0.565f, s0 * 0.34f}, o1 = {c1 * 0.34f, 0.565f, s1 * 0.34f};
            Vector3 i0 = {c0 * 0.27f, 0.565f, s0 * 0.27f}, i1 = {c1 * 0.27f, 0.565f, s1 * 0.27f};
            pb.mb.vertNGiven(o0, clayRim, 0, 126, 0);
            pb.mb.vertNGiven(o1, clayRim, 0, 126, 0);
            pb.mb.vertNGiven(i1, clayRim, 0, 126, 0);
            pb.mb.vertNGiven(o0, clayRim, 0, 126, 0);
            pb.mb.vertNGiven(i1, clayRim, 0, 126, 0);
            pb.mb.vertNGiven(i0, clayRim, 0, 126, 0);
        }
        addPlanterGreenery(pb, {0.0f, 0.72f, 0.0f}, 0.26f, 0.24f, 0.26f, 18, 5, 4201u);
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 240.f, true, false));
    }
    endKind(SP_PLANTER);

    // SP_LANTERN: Classic Chinatown red & gold hanging silk lantern. Origin = top hanging attachment point (0,0,0),
    // hangs downward to y = -0.82 m, max r = 0.26 m. Warm M_EMISSIVE silk body tinted via instCol with subtle vertical
    // ribs, gold M_METAL end caps, and bottom silk tassel. fixedH = 4.0f prevents ground contact-AO darkening.
    beginKind(SP_LANTERN);
    for (int v = 0; v < 2; v++) {
        PrefBuilder pb;
        Color gold = col(234, 188, 58, M_METAL);
        Color goldDk = col(182, 138, 38, M_METAL);
        Color ribC = col(154, 42, 22, M_METAL);

        // Top hanging cord + ornate flared gold top cap
        pb.mb.beam({0.f, 0.02f, 0.f}, {0.f, -0.145f, 0.f}, 0.018f, 0.018f, goldDk);
        pb.mb.prism({0.f, -0.19f, 0.f}, 8, 0.135f, 0.085f, 0.052f, gold, gold);

        // Sculpted 8-sided silk lantern body (y = -0.19 down to -0.58 m) with analytical smooth normals
        constexpr int SEGS = 8, BANDS = 4;
        const float yLvl[BANDS + 1] = {-0.19f, -0.27f, -0.385f, -0.50f, -0.58f};
        const float rLvl0[BANDS + 1] = {0.13f, 0.23f, 0.26f, 0.23f, 0.13f};
        const float rLvl1[BANDS + 1] = {0.11f, 0.185f, 0.21f, 0.185f, 0.11f};
        const float* rLvl = (v == 0) ? rLvl0 : rLvl1;
        const float nyLvl[BANDS + 1] = {0.70f, 0.36f, 0.0f, -0.36f, -0.70f};
        const float nrLvl[BANDS + 1] = {0.71f, 0.93f, 1.0f, 0.93f, 0.71f};
        const float tkLvl[BANDS + 1] = {0.82f, 0.96f, 1.0f, 0.96f, 0.82f};
        Color silkEmis = col(255, 255, 255, M_EMISSIVE);

        pb.sync();
        for (int b = 0; b < BANDS; b++) {
            for (int j = 0; j < SEGS; j++) {
                float a0 = TAU_F * j / SEGS, a1 = TAU_F * (j + 1) / SEGS;
                float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
                auto emitSilk = [&](int bi, float ca, float sa) {
                    float nx = ca * nrLvl[bi], ny = nyLvl[bi], nz = sa * nrLvl[bi];
                    pb.mb.vertNGiven({ca * rLvl[bi], yLvl[bi], sa * rLvl[bi]}, silkEmis,
                                     (signed char)(nx * 126.f), (signed char)(ny * 126.f), (signed char)(nz * 126.f));
                    pb.tint.push_back(tkLvl[bi]);
                };
                emitSilk(b, c0, s0);     emitSilk(b + 1, c0, s0); emitSilk(b + 1, c1, s1);
                emitSilk(b, c0, s0);     emitSilk(b + 1, c1, s1); emitSilk(b, c1, s1);
            }
        }
        // Subtle vertical silk ribs along the 8 meridians (slim outer ribbon strips)
        for (int j = 0; j < SEGS; j++) {
            float a = TAU_F * j / SEGS;
            float ca = cosf(a), sa = sinf(a);
            float tx = -sa * 0.011f, tz = ca * 0.011f;
            for (int b = 0; b < BANDS; b++) {
                float r0 = rLvl[b] * 1.025f, r1 = rLvl[b + 1] * 1.025f;
                Vector3 p0 = {ca * r0 - tx, yLvl[b], sa * r0 - tz};
                Vector3 p1 = {ca * r0 + tx, yLvl[b], sa * r0 + tz};
                Vector3 q1 = {ca * r1 + tx, yLvl[b + 1], sa * r1 + tz};
                Vector3 q0 = {ca * r1 - tx, yLvl[b + 1], sa * r1 - tz};
                signed char nx0 = (signed char)(ca * nrLvl[b] * 126.f), ny0 = (signed char)(nyLvl[b] * 126.f), nz0 = (signed char)(sa * nrLvl[b] * 126.f);
                signed char nx1 = (signed char)(ca * nrLvl[b + 1] * 126.f), ny1 = (signed char)(nyLvl[b + 1] * 126.f), nz1 = (signed char)(sa * nrLvl[b + 1] * 126.f);
                pb.mb.vertNGiven(p0, ribC, nx0, ny0, nz0);
                pb.mb.vertNGiven(q0, ribC, nx1, ny1, nz1);
                pb.mb.vertNGiven(q1, ribC, nx1, ny1, nz1);
                pb.mb.vertNGiven(p0, ribC, nx0, ny0, nz0);
                pb.mb.vertNGiven(q1, ribC, nx1, ny1, nz1);
                pb.mb.vertNGiven(p1, ribC, nx0, ny0, nz0);
            }
        }

        // Bottom flared gold cap (closed underside for street-level upward views) + gold bead ring + hanging silk tassel
        pb.mb.prism({0.f, -0.635f, 0.f}, 8, 0.085f, 0.135f, 0.056f, gold, gold);
        addDisk(pb.mb, {0.f, -0.635f, 0.f}, {1, 0, 0}, {0, 0, 1}, 0.085f, 8, goldDk);
        pb.mb.prism({0.f, -0.665f, 0.f}, 8, 0.036f, 0.044f, 0.030f, gold, gold);
        pb.sync();
        size_t v0 = pb.mb.count();
        pb.mb.prism({0.f, -0.82f, 0.f}, 6, 0.044f, 0.018f, 0.155f, WHITE, WHITE);
        pb.setTint(v0, 0.82f);

        tbl.prefabs.push_back(bakePrefab(pb, verts, 260.f, false, false, 4.0f));
    }
    endKind(SP_LANTERN);

    // Low-poly palm shadow proxy for the 1.42 m texel far cascade only (~75 verts vs 2,600 verts: -97% far-shadow TBDR verts)
    {
        PrefBuilder pb;
        Color tr = col(134, 108, 80), lf = col(66, 124, 48, M_FOLIAGE);
        pb.mb.prism({0, -0.2f, 0}, 5, 0.26f, 0.18f, 8.5f, tr, tr);
        Vector3 c = {0.3f, 8.4f, 0};
        float r = 3.5f;
        for (int j = 0; j < 5; j++) {
            float a0 = TAU_F * j / 5.f, a1 = TAU_F * (j + 1) / 5.f;
            Vector3 p0 = {c.x + cosf(a0) * r, c.y, c.z + sinf(a0) * r};
            Vector3 p1 = {c.x + cosf(a1) * r, c.y, c.z + sinf(a1) * r};
            pb.mb.tri({c.x, c.y + 1.0f, c.z}, p0, p1, lf);
            pb.mb.tri({c.x, c.y - 1.2f, c.z}, p1, p0, lf);
        }
        pb.sync();
        tbl.palmFarShadowPrefab = (int)tbl.prefabs.size();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 1e9f, false, true));
    }
}

} // namespace inst
