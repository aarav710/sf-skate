#include "instance_internal.h"
#include "models.h"
#include <algorithm>
#include <cmath>

namespace inst {

namespace {
static void disk(MeshBuilder& m, Vector3 c, Vector3 a, Vector3 b, float r, int n, Color k) {
    for (int i = 0; i < n; i++) {
        float a0 = TAU_F * i / n, a1 = TAU_F * (i + 1) / n;
        auto P = [&](float t) { return Vector3Add(c, Vector3Add(Vector3Scale(a, cosf(t) * r), Vector3Scale(b, sinf(t) * r))); };
        m.tri(c, P(a0), P(a1), k);
    }
}

static void addTintedLimb(PrefBuilder& pb, const TreeLimb& L) {
    Vector3 d = Vector3Subtract(L.b, L.a);
    float len = Vector3Length(d);
    if (len < 1e-4f) return;
    Vector3 f = Vector3Scale(d, 1.f / len);
    Vector3 ref = fabsf(f.y) > 0.95f ? V3(1, 0, 0) : V3(0, 1, 0);
    Vector3 u = Vector3CrossProduct(f, ref);
    float ul = Vector3Length(u);
    u = ul > 1e-5f ? Vector3Scale(u, 1.f / ul) : V3(1, 0, 0);
    Vector3 w = Vector3CrossProduct(f, u);
    Vector3 nr0 = u;
    signed char nx0 = (signed char)(nr0.x * 126.f), ny0 = (signed char)(nr0.y * 126.f), nz0 = (signed char)(nr0.z * 126.f);
    for (int i = 0; i < L.sides; i++) {
        float a1 = TAU_F * (i + 1) / L.sides;
        float c1 = (i + 1 == L.sides) ? 1.f : cosf(a1), s1 = (i + 1 == L.sides) ? 0.f : sinf(a1);
        Vector3 nr1 = {u.x * c1 + w.x * s1, u.y * c1 + w.y * s1, u.z * c1 + w.z * s1};
        signed char nx1 = (signed char)(nr1.x * 126.f), ny1 = (signed char)(nr1.y * 126.f), nz1 = (signed char)(nr1.z * 126.f);
        Vector3 p0 = {L.a.x + nr0.x * L.r0, L.a.y + nr0.y * L.r0, L.a.z + nr0.z * L.r0};
        Vector3 p1 = {L.a.x + nr1.x * L.r0, L.a.y + nr1.y * L.r0, L.a.z + nr1.z * L.r0};
        Vector3 q1 = {L.b.x + nr1.x * L.r1, L.b.y + nr1.y * L.r1, L.b.z + nr1.z * L.r1};
        Vector3 q0 = {L.b.x + nr0.x * L.r1, L.b.y + nr0.y * L.r1, L.b.z + nr0.z * L.r1};
        float ts = (i & 1) ? 0.88f : 1.0f;
        float tsb = ts * 0.85f;
        size_t v0 = pb.mb.count();
        pb.mb.vertNGiven(p0, WHITE, nx0, ny0, nz0);
        pb.mb.vertNGiven(p1, WHITE, nx1, ny1, nz1);
        pb.mb.vertNGiven(q1, WHITE, nx1, ny1, nz1);
        pb.mb.vertNGiven(p0, WHITE, nx0, ny0, nz0);
        pb.mb.vertNGiven(q1, WHITE, nx1, ny1, nz1);
        pb.mb.vertNGiven(q0, WHITE, nx0, ny0, nz0);
        pb.sync();
        pb.tint[v0 + 0] = tsb; pb.tint[v0 + 1] = tsb; pb.tint[v0 + 2] = ts;
        pb.tint[v0 + 3] = tsb; pb.tint[v0 + 4] = ts;  pb.tint[v0 + 5] = ts;
        nr0 = nr1; nx0 = nx1; ny0 = ny1; nz0 = nz1;
    }
}

struct PrefabCtx {
    PrefabTable& tbl;
    BigVec<PrefVert>& verts;
    void beginKind(StaticPropKind k) { tbl.kindOff[k] = (int)tbl.prefabs.size(); }
    void endKind(StaticPropKind k) { tbl.kindCnt[k] = (int)tbl.prefabs.size() - tbl.kindOff[k]; }
};

static void buildCoreAndTreePrefabs(PrefabCtx& ctx) {
    PrefabTable& tbl = ctx.tbl;
    BigVec<PrefVert>& verts = ctx.verts;
    auto beginKind = [&](StaticPropKind k) { ctx.beginKind(k); };
    auto endKind = [&](StaticPropKind k) { ctx.endKind(k); };

    // SP_LAMP: pole + arm + emissive lamp head
    beginKind(SP_LAMP);
    {
        PrefBuilder pb;
        Color pole = col(56, 66, 60, M_METAL);
        pb.mb.beam({0, -0.2f, 0}, {0, 6.5f, 0}, 0.18f, 0.18f, pole);
        pb.mb.beam({0, 6.4f, 0}, {1.4f, 6.6f, 0}, 0.1f, 0.1f, pole);
        pb.mb.box({1.1f, 6.35f, -0.3f}, {1.7f, 6.65f, 0.3f}, col(255, 222, 160, M_EMISSIVE));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 550.f, true, false));
    }
    endKind(SP_LAMP);

    // SP_CAR: variants 0..2 = CT_SEDAN, CT_SUV, CT_VAN (body slot 1 -> tint 1.0, slot 2 -> tint 0.75, lights off)
    beginKind(SP_CAR);
    for (int type = CT_SEDAN; type <= CT_VAN; type++) {
        PrefBuilder pb;
        const CarModel& cm = carModel(type);
        for (const auto& b : cm.boxes) {
            Color k = b.k;
            if (k.a == M_EMISSIVE) k.a = M_PLAIN;
            float tk = (b.slot == 1) ? 1.0f : (b.slot == 2) ? 0.75f : 0.0f;
            if (tk > 0.f) k = withMat(WHITE, k.a);
            Vector3 half = Vector3Scale(b.s, 0.5f);
            size_t v0 = pb.mb.count();
            if (b.wheel) bakeWheel(pb.mb, b.c, {0, 0, b.c.z > 0 ? 1.f : -1.f}, half.y, half.z);
            else if (b.rake != 0) pb.mb.obox(b.c, half, 0, b.rake, k);
            else pb.mb.box(Vector3Subtract(b.c, half), Vector3Add(b.c, half), k, k, 1.f, true);
            pb.setTint(v0, tk);
        }
        tbl.prefabs.push_back(bakePrefab(pb, verts, 600.f, true, false));
    }
    endKind(SP_CAR);

    // SP_PALM: 8 deterministic palm tree variants (matches emitTreeMesh case 2)
    beginKind(SP_PALM);
    for (int v = 0; v < 8; v++) {
        PrefBuilder pb;
        RNG r(hashu(v, 222, 7));
        Color tr = jitterC(col(134, 108, 80), r, 0.08f);
        float h = 8.5f;
        Vector3 prev = {0, -0.2f, 0};
        for (int k = 1; k <= 5; k++) {
            float t = k / 5.f;
            Vector3 q = {0.3f * t * t, h * t, 0};
            pb.mb.limb(prev, q, 0.26f - 0.08f * (t - 0.2f), 0.26f - 0.08f * t, (k & 1) ? tr : scaleC(tr, 0.86f), 7);
            prev = q;
        }
        Vector3 t = prev;
        for (int k = 0; k < 11; k++) {
            // Spiral phyllotaxis. Young fronds stand upright above drooping older leaves.
            float age = k / 10.f;
            float a = 2.399963f * k + v * 0.56f + r.range(-0.11f, 0.11f);
            float len = 2.75f + 1.20f * age + r.range(-0.22f, 0.22f);
            float droop = 0.21f + 1.00f * age + r.range(-0.08f, 0.08f);
            Color frond = jitterC(col(78 + 8 * age, 143 - 41 * age, 48 - 9 * age), r, 0.10f);
            pb.mb.frond({t.x, t.y - 0.36f * age, t.z}, {cosf(a), 0, sinf(a)}, len, droop, frond, r);
        }
        for (int k = 0; k < 6; k++)
            pb.mb.sphere({t.x + r.range(-0.3f, 0.3f), t.y - 0.5f - 0.05f * k, t.z + r.range(-0.3f, 0.3f)},
                         0.16f, 3, 4, col(176, 110, 40));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 2000.f, true, true));
    }
    endKind(SP_PALM);

    // SP_TREE0..5: non-palm tree trunks & limbs (per-tree jittered bark tint via instCol, exact paired canopy tips)
    const struct { StaticPropKind kind; int type; int nVar; } TREE_SPECS[5] = {
        {SP_TREE0, 0, 8}, {SP_TREE1, 1, 8}, {SP_TREE3, 3, 8}, {SP_TREE4, 4, 8}, {SP_TREE5, 5, 1}};
    for (const auto& ts : TREE_SPECS) {
        beginKind(ts.kind);
        for (int v = 0; v < ts.nVar; v++) {
            TreeSpec spec;
            treeVariantLayout(ts.type, v, spec);
            PrefBuilder pb;
            for (int l = 0; l < spec.nLimbs; l++) {
                const TreeLimb& limb = spec.limbs[l];
                addTintedLimb(pb, limb);
                // Fork the outermost limbs inside the existing canopy volume.
                // No extra instances, and the main branch still meets its crown.
                if (l == 0 || limb.r1 > 0.055f) continue;
                Vector3 axis = Vector3Subtract(limb.b, limb.a);
                Vector3 side = Vector3CrossProduct(axis, V3(0, 1, 0));
                if (Vector3LengthSqr(side) < 0.1f) continue;
                float offset = ((v + l) & 1 ? -0.36f : 0.36f) * Vector3Length(axis);
                Vector3 tip = Vector3Add(limb.b, Vector3Scale(Vector3Normalize(side), offset));
                tip.y -= 0.16f;
                addTintedLimb(pb, {Vector3Add(limb.a, Vector3Scale(axis, 0.44f)), tip,
                                   limb.r0 * 0.49f, limb.r1 * 0.39f, 3});
            }
            tbl.prefabs.push_back(bakePrefab(pb, verts, 900.f, true, false));
        }
        endKind(ts.kind);
    }

    // SP_FLOWER: 8 deterministic flower variants scaled to height = 1.0 (instance scale = fh ~ 0.28..0.55)
    beginKind(SP_FLOWER);
    for (int v = 0; v < 8; v++) {
        PrefBuilder pb;
        RNG r(hashu(v, 333, 11));
        pb.mb.smooth = SMOOTH_FLAT;
        Color stem = col(58, 112, 46);
        Vector3 top = {r.range(-0.05f, 0.05f), 1.0f, r.range(-0.05f, 0.05f)};
        pb.mb.beam({0, 0, 0}, top, 0.048f, 0.048f, stem);
        for (int i = 0; i < 2; i++) {
            float a = r.range(0, TAU_F), y = 0.25f + 0.25f * i;
            pb.mb.leaf({0, y, 0}, V3(0, 1, 0), 0.35f, 0.12f, a, stem);
        }
        pb.sync();
        int np = 5 + (r.next() & 1);
        float pr = 0.2f;
        for (int i = 0; i < np; i++) {
            float a = TAU_F * i / np + r.range(0, 0.3f);
            Vector3 e = {top.x + cosf(a) * pr, top.y + pr * 0.15f, top.z + sinf(a) * pr};
            Vector3 s1 = {top.x + cosf(a - 0.35f) * pr * 0.6f, top.y, top.z + sinf(a - 0.35f) * pr * 0.6f};
            Vector3 s2 = {top.x + cosf(a + 0.35f) * pr * 0.6f, top.y, top.z + sinf(a + 0.35f) * pr * 0.6f};
            size_t v0 = pb.mb.count();
            pb.mb.tri(top, s1, e, WHITE);
            pb.setTint(v0, 1.0f);
            v0 = pb.mb.count();
            pb.mb.tri(top, e, s2, WHITE);
            pb.setTint(v0, 0.92f);
        }
        pb.mb.box({top.x - 0.048f, top.y, top.z - 0.048f}, {top.x + 0.048f, top.y + 0.07f, top.z + 0.048f}, col(250, 220, 90));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 160.f, false, false));
    }
    endKind(SP_FLOWER);
}

static void buildStreetClutterPrefabs(PrefabCtx& ctx) {
    PrefabTable& tbl = ctx.tbl;
    BigVec<PrefVert>& verts = ctx.verts;
    auto beginKind = [&](StaticPropKind k) { ctx.beginKind(k); };
    auto endKind = [&](StaticPropKind k) { ctx.endKind(k); };

    // SP_HYDRANT (clutter kind 0): body fixed, cap + nozzles tinted
    beginKind(SP_HYDRANT);
    {
        PrefBuilder pb;
        Color body = col(232, 230, 222);
        pb.mb.prism({0, -0.05f, 0}, 8, 0.2f, 0.2f, 0.12f, body, body);
        pb.mb.prism({0, 0.07f, 0}, 8, 0.14f, 0.13f, 0.5f, body, body);
        pb.sync();
        size_t v0 = pb.mb.count();
        pb.mb.prism({0, 0.57f, 0}, 8, 0.16f, 0.05f, 0.16f, WHITE, WHITE);
        pb.mb.beam({-0.2f, 0.36f, 0}, {0.2f, 0.36f, 0}, 0.1f, 0.1f, WHITE);
        pb.mb.beam({0, 0.36f, 0}, {0, 0.36f, 0.2f}, 0.13f, 0.13f, WHITE);
        pb.setTint(v0, 1.0f);
        tbl.prefabs.push_back(bakePrefab(pb, verts, 180.f, true, false));
    }
    endKind(SP_HYDRANT);

    // SP_TRASHCAN (clutter kind 1)
    beginKind(SP_TRASHCAN);
    {
        PrefBuilder pb;
        Color g = col(42, 74, 54), dk = col(28, 44, 34);
        pb.mb.prism({0, -0.05f, 0}, 10, 0.3f, 0.29f, 0.98f, g, dk);
        pb.mb.prism({0, 0.93f, 0}, 10, 0.33f, 0.28f, 0.1f, dk, dk);
        pb.mb.obox({0, 0.78f, -0.27f}, {0.04f, 0.09f, 0.18f}, PI / 2, 0, col(16, 18, 18));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 200.f, true, false));
    }
    endKind(SP_TRASHCAN);

    // SP_NEWSBOX (clutter kind 2, single box with tinted body)
    beginKind(SP_NEWSBOX);
    {
        PrefBuilder pb;
        size_t v0 = pb.mb.count();
        pb.mb.obox({0, 0.62f, 0}, {0.24f, 0.42f, 0.22f}, 0, 0, WHITE);
        pb.setTint(v0, 1.0f);
        pb.mb.obox({0, 0.75f, -0.225f}, {0.18f, 0.14f, 0.01f}, 0, 0, col(200, 205, 200));
        for (int l = -1; l <= 1; l += 2)
            pb.mb.beam({l * 0.18f, -0.05f, 0}, {l * 0.18f, 0.22f, 0}, 0.05f, 0.05f, col(60, 60, 64, M_METAL));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 200.f, true, false));
    }
    endKind(SP_NEWSBOX);

    // SP_BIKERACK (clutter kind 3, steel U-loops)
    beginKind(SP_BIKERACK);
    {
        PrefBuilder pb;
        Color steel = col(140, 142, 148, M_METAL);
        for (int k = 0; k < 2; k++) {
            float a = k ? 0.45f : -0.45f;
            pb.mb.beam({a, -0.05f, -0.35f}, {a, 0.82f, -0.35f}, 0.05f, 0.05f, steel);
            pb.mb.beam({a, -0.05f, 0.35f}, {a, 0.82f, 0.35f}, 0.05f, 0.05f, steel);
            pb.mb.beam({a, 0.82f, -0.37f}, {a, 0.82f, 0.37f}, 0.05f, 0.05f, steel);
        }
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 180.f, true, false));
    }
    endKind(SP_BIKERACK);

    // SP_BIKE (clutter kind 3, individual bike with tinted frame)
    beginKind(SP_BIKE);
    {
        PrefBuilder pb;
        Vector3 O = {0, 0, 1}, U = {0, 1, 0};
        Color tire = col(22, 22, 24);
        Vector3 rear = {0, 0.34f, -0.52f}, front = {0, 0.34f, 0.52f};
        disk(pb.mb, rear, O, U, 0.34f, 8, tire);
        disk(pb.mb, front, O, U, 0.34f, 8, tire);
        disk(pb.mb, rear, O, U, 0.07f, 6, col(170, 170, 175, M_METAL));
        disk(pb.mb, front, O, U, 0.07f, 6, col(170, 170, 175, M_METAL));
        pb.sync();
        Vector3 bb = {0, 0.3f, -0.05f}, seat = {0, 0.88f, -0.2f}, head = {0, 0.85f, 0.38f};
        size_t v0 = pb.mb.count();
        pb.mb.beam(rear, bb, 0.035f, 0.035f, WHITE);
        pb.mb.beam(bb, seat, 0.04f, 0.04f, WHITE);
        pb.mb.beam(seat, head, 0.04f, 0.04f, WHITE);
        pb.mb.beam(bb, head, 0.045f, 0.045f, WHITE);
        pb.mb.beam(rear, seat, 0.03f, 0.03f, WHITE);
        pb.setTint(v0, 1.0f);
        pb.mb.beam(head, front, 0.035f, 0.035f, col(150, 150, 155, M_METAL));
        pb.mb.obox({seat.x, seat.y + 0.05f, seat.z}, {0.12f, 0.03f, 0.06f}, PI / 2, 0, col(25, 25, 25));
        Vector3 hb = {head.x, head.y + 0.12f, head.z};
        pb.mb.beam({hb.x - 0.25f, hb.y, hb.z}, {hb.x + 0.25f, hb.y, hb.z}, 0.03f, 0.03f, col(40, 40, 42, M_METAL));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 200.f, true, false));
    }
    endKind(SP_BIKE);

    // SP_SCOOTER (clutter kind 4, 2 variants for left/right-handed sidewalk F vs O)
    beginKind(SP_SCOOTER);
    for (int v = 0; v < 2; v++) {
        PrefBuilder pb;
        float fs = (v == 0) ? 1.f : -1.f;
        Vector3 O = {0, 0, 1}, U = {0, 1, 0};
        size_t v0 = pb.mb.count();
        pb.mb.beam({0, 0.1f, -0.38f}, {0, 0.1f, 0.38f}, 0.14f, 0.06f, WHITE);
        pb.setTint(v0, 1.0f);
        disk(pb.mb, {0, 0.1f, -0.42f}, O, U, 0.1f, 6, col(22, 22, 24));
        disk(pb.mb, {0, 0.1f, 0.42f}, O, U, 0.1f, 6, col(22, 22, 24));
        Vector3 top = {fs * 0.08f, 1.0f, 0.36f};
        pb.mb.beam({0, 0.1f, 0.4f}, top, 0.045f, 0.045f, col(60, 60, 64, M_METAL));
        pb.mb.beam({top.x - 0.24f, top.y, top.z}, {top.x + 0.24f, top.y, top.z}, 0.035f, 0.035f, col(40, 40, 42, M_METAL));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 180.f, true, false));
    }
    endKind(SP_SCOOTER);

    // SP_SHELTER (clutter kind 5, 2 variants for left/right-handed sidewalk F vs O)
    beginKind(SP_SHELTER);
    for (int v = 0; v < 2; v++) {
        PrefBuilder pb;
        float fs = (v == 0) ? 1.f : -1.f;
        auto at = [&](float alongF, float up, float outO) { return V3(fs * alongF, up, outO); };
        Color frame = col(70, 74, 80, M_METAL), glass = col(150, 175, 190), roof = col(90, 94, 100, M_METAL);
        float L = 1.9f;
        for (int a = -1; a <= 1; a += 2)
            for (int b = 0; b < 2; b++)
                pb.mb.beam(at(a * L, -0.05f, b ? -0.6f : 0.55f), at(a * L, 2.45f, b ? -0.6f : 0.55f), 0.08f, 0.08f, frame);
        pb.mb.obox(at(0, 2.5f, -0.02f), {L + 0.15f, 0.06f, 0.75f}, 0, 0, roof);
        pb.mb.obox(at(0, 1.3f, 0.55f), {L - 0.05f, 1.0f, 0.02f}, 0, 0, glass);
        pb.mb.obox(at(-L, 1.25f, 0), {0.03f, 0.9f, 0.55f}, 0, 0, glass);
        pb.mb.obox(at(L, 1.25f, 0), {0.06f, 0.95f, 0.55f}, 0, 0, col(250, 236, 200, M_EMISSIVE));
        pb.mb.obox(at(0, 0.45f, 0.32f), {1.3f, 0.04f, 0.2f}, 0, 0, col(150, 120, 90, M_WOOD));
        pb.mb.beam(at(-L - 0.4f, -0.05f, 0.75f), at(-L - 0.4f, 2.9f, 0.75f), 0.06f, 0.06f, frame);
        pb.mb.obox(at(-L - 0.4f, 2.75f, 0.75f), {0.25f, 0.18f, 0.02f}, 0, 0, col(200, 40, 40));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 550.f, true, false));
    }
    endKind(SP_SHELTER);

    // SP_SIGNAL (intersection traffic signal: local +X = face, local +Z = -right)
    beginKind(SP_SIGNAL);
    {
        PrefBuilder pb;
        Color pole = col(70, 76, 72, M_METAL), dark = col(36, 38, 36);
        pb.mb.prism({0, -0.2f, 0}, 8, 0.13f, 0.1f, 6.4f, pole, pole);
        pb.mb.beam({0, 6.1f, 0}, {0, 6.1f, 5.2f}, 0.12f, 0.12f, pole);
        for (int k = 0; k < 2; k++) {
            Vector3 hp = k ? V3(0.18f, 3.1f, 0) : V3(0, 5.35f, 5.2f);
            pb.mb.obox(hp, {0.15f, 0.55f, 0.2f}, 0, 0, dark);
            pb.mb.obox({hp.x - 0.02f, hp.y, hp.z}, {0.17f, 0.6f, 0.24f}, 0, 0, col(30, 30, 30));
        }
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 500.f, true, false));
    }
    endKind(SP_SIGNAL);

    // SP_STOPSIGN (intersection stop sign: local +X = face, local +Z = side)
    beginKind(SP_STOPSIGN);
    {
        PrefBuilder pb;
        Color stopRed = col(196, 30, 36), white = col(240, 240, 236);
        pb.mb.beam({0, -0.2f, 0}, {0, 2.6f, 0}, 0.07f, 0.07f, col(150, 150, 154, M_METAL));
        Vector3 sc = {0.05f, 2.45f, 0};
        disk(pb.mb, sc, {0, 0, 1}, {0, 1, 0}, 0.4f, 8, white);
        disk(pb.mb, {sc.x + 0.012f, sc.y, sc.z}, {0, 0, 1}, {0, 1, 0}, 0.36f, 8, stopRed);
        pb.mb.obox({sc.x + 0.02f, sc.y, sc.z}, {0.008f, 0.035f, 0.16f}, 0, 0, white);
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 240.f, true, false));
    }
    endKind(SP_STOPSIGN);

    // SP_MANHOLE
    beginKind(SP_MANHOLE);
    {
        PrefBuilder pb;
        pb.mb.prism({0, 0, 0}, 10, 0.36f, 0.36f, 0.015f, col(46, 44, 42, M_GROUND), col(40, 38, 36, M_GROUND));
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 150.f, false, false));
    }
    endKind(SP_MANHOLE);

    // SP_PICKET: 2 m Menlo Park white picket fence segment (1 rail + 5 pickets)
    beginKind(SP_PICKET);
    {
        PrefBuilder pb;
        Color white = col(246, 246, 242);
        pb.mb.box({0.f, 0.5f, -0.05f}, {2.f, 0.65f, 0.05f}, white);
        for (int i = 0; i < 5; i++) {
            float px = i * 0.4f;
            pb.mb.box({px, -0.1f, -0.04f}, {px + 0.12f, 1.0f, 0.04f}, white);
        }
        pb.sync();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 240.f, true, false));
    }
    endKind(SP_PICKET);

    // SP_FAR_BLOB (5-sided canopy blob matching MeshBuilder::leafCloud & FarBlobLut exactly)
    beginKind(SP_FAR_BLOB);
    {
        Prefab pf;
        pf.firstVert = (int)verts.size();
        pf.vertCount = 30;
        pf.maxRadius = 1.15f;
        pf.minY = -0.8f;
        pf.maxY = 1.0f;
        pf.maxDist = 3000.f;
        pf.castNear = true;
        pf.castFar = true;

        float cx[6], cz[6];
        signed char qx[6], qy[6], qz[6];
        for (int j = 0; j < 6; j++) {
            float a = TAU_F * (j % 5) / 5.f;
            float x = cosf(a), y = 0.1f, z = sinf(a);
            cx[j] = x; cz[j] = z;
            float l = sqrtf(x * x + y * y + z * z);
            qx[j] = (signed char)(x / l * 126);
            qy[j] = (signed char)(y / l * 126);
            qz[j] = (signed char)(z / l * 126);
        }
        auto pushV = [&](float px, float py, float pz, float tk, signed char nx, signed char ny, signed char nz) {
            verts.push_back({px, py, pz, 4.0f, tk, nx, ny, nz, NRM_EXPLICIT, 255, 255, 255, M_FOLIAGE});
        };
        for (int j = 0; j < 5; j++) {
            pushV(0, 1.0f, 0, 0.99f, 0, 126, 0);
            pushV(cx[j], 0.1f, cz[j], 0.9f, qx[j], qy[j], qz[j]);
            pushV(cx[j + 1], 0.1f, cz[j + 1], 0.9f, qx[j + 1], qy[j + 1], qz[j + 1]);
            pushV(0, -0.8f, 0, 0.63f, 0, -126, 0);
            pushV(cx[j + 1], 0.1f, cz[j + 1], 0.9f, qx[j + 1], qy[j + 1], qz[j + 1]);
            pushV(cx[j], 0.1f, cz[j], 0.9f, qx[j], qy[j], qz[j]);
        }
        tbl.farBlobPrefab = (int)tbl.prefabs.size();
        tbl.prefabs.push_back(pf);
    }
    endKind(SP_FAR_BLOB);
}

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

static void buildDiningPrefabs(PrefabCtx& ctx) {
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
            disk(pb.mb, {0, 0.72f, 0}, {1, 0, 0}, {0, 0, 1}, 0.42f, 12, col(180, 174, 166, M_PLAIN));
        } else {
            pb.mb.prism({0, 0.72f, 0}, 12, 0.42f, 0.42f, 0.045f, col(116, 78, 46, M_WOOD), col(162, 114, 70, M_WOOD));
            disk(pb.mb, {0, 0.72f, 0}, {1, 0, 0}, {0, 0, 1}, 0.42f, 12, col(110, 74, 44, M_WOOD));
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

static void buildShopDecorPrefabs(PrefabCtx& ctx) {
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
        disk(pb.mb, {0.f, -0.635f, 0.f}, {1, 0, 0}, {0, 0, 1}, 0.085f, 8, goldDk);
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

} // namespace

void buildStaticPrefabs(PrefabTable& tbl, BigVec<PrefVert>& verts) {
    tbl.prefabs.clear();
    for (int k = 0; k < SP_COUNT; k++) { tbl.kindOff[k] = 0; tbl.kindCnt[k] = 0; }
    PrefabCtx ctx{tbl, verts};
    buildCoreAndTreePrefabs(ctx);
    buildStreetClutterPrefabs(ctx);
    buildDiningPrefabs(ctx);
    buildShopDecorPrefabs(ctx);
}

} // namespace inst
