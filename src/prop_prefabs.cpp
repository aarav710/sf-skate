#include "instance_internal.h"
#include "models.h"
#include <algorithm>
#include <cmath>

namespace inst {

namespace {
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
        tbl.prefabs.push_back(bakePrefab(pb, verts, 360.f, true, false));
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
        tbl.prefabs.push_back(bakePrefab(pb, verts, 420.f, true, false));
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
        tbl.prefabs.push_back(bakePrefab(pb, verts, 1200.f, true, true));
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
            tbl.prefabs.push_back(bakePrefab(pb, verts, 500.f, true, false));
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
        addDisk(pb.mb, rear, O, U, 0.34f, 8, tire);
        addDisk(pb.mb, front, O, U, 0.34f, 8, tire);
        addDisk(pb.mb, rear, O, U, 0.07f, 6, col(170, 170, 175, M_METAL));
        addDisk(pb.mb, front, O, U, 0.07f, 6, col(170, 170, 175, M_METAL));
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
        addDisk(pb.mb, {0, 0.1f, -0.42f}, O, U, 0.1f, 6, col(22, 22, 24));
        addDisk(pb.mb, {0, 0.1f, 0.42f}, O, U, 0.1f, 6, col(22, 22, 24));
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
        tbl.prefabs.push_back(bakePrefab(pb, verts, 240.f, true, false));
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
        tbl.prefabs.push_back(bakePrefab(pb, verts, 240.f, true, false));
    }
    endKind(SP_SIGNAL);

    // SP_STOPSIGN (intersection stop sign: local +X = face, local +Z = side)
    beginKind(SP_STOPSIGN);
    {
        PrefBuilder pb;
        Color stopRed = col(196, 30, 36), white = col(240, 240, 236);
        pb.mb.beam({0, -0.2f, 0}, {0, 2.6f, 0}, 0.07f, 0.07f, col(150, 150, 154, M_METAL));
        Vector3 sc = {0.05f, 2.45f, 0};
        addDisk(pb.mb, sc, {0, 0, 1}, {0, 1, 0}, 0.4f, 8, white);
        addDisk(pb.mb, {sc.x + 0.012f, sc.y, sc.z}, {0, 0, 1}, {0, 1, 0}, 0.36f, 8, stopRed);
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

    // Visual Far LOD prefabs (near > 110..150 m and far pass, merging all variants of a kind per cell into 1 draw call).
    // SP_PALM far LOD (~144 verts vs 2,600 verts: 2-segment 5-sided curved trunk + 7 arched frond blades)
    {
        PrefBuilder pb;
        Color tr = col(134, 108, 80);
        pb.mb.limb({0, -0.2f, 0}, {0.10f, 4.2f, 0}, 0.26f, 0.22f, tr, 5);
        pb.mb.limb({0.10f, 4.2f, 0}, {0.30f, 8.5f, 0}, 0.22f, 0.18f, scaleC(tr, 0.90f), 5);
        Vector3 c = {0.30f, 8.35f, 0};
        for (int k = 0; k < 7; k++) {
            float a = TAU_F * k / 7.f + 0.21f;
            float ca = cosf(a), sa = sinf(a);
            Vector3 dir = {ca, 0.f, sa};
            Vector3 side = {-sa, 0.f, ca};
            Color lf = (k & 1) ? col(76, 134, 48, M_FOLIAGE) : col(66, 118, 44, M_FOLIAGE);
            Vector3 p0 = c;
            Vector3 p1 = {c.x + dir.x * 1.85f, c.y + 0.52f - (k & 1) * 0.22f, c.z + dir.z * 1.85f};
            Vector3 p2 = {c.x + dir.x * 3.45f, c.y - 0.55f - (k & 1) * 0.35f, c.z + dir.z * 3.45f};
            float w0 = 0.26f, w1 = 0.42f;
            Vector3 a0 = Vector3Add(p0, Vector3Scale(side, -w0)), b0 = Vector3Add(p0, Vector3Scale(side, w0));
            Vector3 a1 = Vector3Add(p1, Vector3Scale(side, -w1)), b1 = Vector3Add(p1, Vector3Scale(side, w1));
            pb.mb.tri(a0, b0, b1, lf);
            pb.mb.tri(a0, b1, a1, lf);
            pb.mb.tri(a1, b1, p2, scaleC(lf, 0.92f));
        }
        pb.sync();
        tbl.kindFarLod[SP_PALM] = (int)tbl.prefabs.size();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 1200.f, true, true));
    }

    // SP_CAR far LOD (3 boxes = 108 verts vs ~900 verts, merges Sedan/SUV/Van into 1 draw per cell)
    {
        PrefBuilder pb;
        size_t v0 = pb.mb.count();
        pb.mb.box({-2.25f, 0.28f, -0.92f}, {2.25f, 1.05f, 0.92f}, withMat(WHITE, M_CARPAINT), withMat(WHITE, M_CARPAINT), 1.f, true);
        pb.mb.box({-1.30f, 1.50f, -0.82f}, {0.95f, 1.62f, 0.82f}, withMat(WHITE, M_CARPAINT), withMat(WHITE, M_CARPAINT), 1.f, true);
        pb.setTint(v0, 1.0f);
        pb.mb.box({-1.32f, 1.05f, -0.83f}, {0.97f, 1.50f, 0.83f}, col(40, 50, 62, M_CARGLASS), col(40, 50, 62, M_CARGLASS), 1.f, true);
        pb.sync();
        tbl.kindFarLod[SP_CAR] = (int)tbl.prefabs.size();
        tbl.prefabs.push_back(bakePrefab(pb, verts, 420.f, true, false));
    }

    // SP_TREE0..5 far LOD (single 4-sided tapered trunk = 24 verts, merges all 8 variants per species into 1 draw)
    {
        const struct { StaticPropKind kind; int type; } TREE_FAR[5] = {
            {SP_TREE0, 0}, {SP_TREE1, 1}, {SP_TREE3, 3}, {SP_TREE4, 4}, {SP_TREE5, 5}};
        for (const auto& tf : TREE_FAR) {
            TreeSpec spec;
            treeVariantLayout(tf.type, 0, spec);
            PrefBuilder pb;
            if (spec.nLimbs > 0) {
                TreeLimb mainTrunk = spec.limbs[0];
                mainTrunk.sides = 4;
                addTintedLimb(pb, mainTrunk);
            }
            tbl.kindFarLod[tf.kind] = (int)tbl.prefabs.size();
            tbl.prefabs.push_back(bakePrefab(pb, verts, tf.type == 5 ? 650.f : 480.f, true, false));
        }
    }
}

} // namespace

void buildStaticPrefabs(PrefabTable& tbl, BigVec<PrefVert>& verts) {
    tbl.prefabs.clear();
    for (int k = 0; k < SP_COUNT; k++) { tbl.kindOff[k] = 0; tbl.kindCnt[k] = 0; tbl.kindFarLod[k] = -1; }
    PrefabCtx ctx{tbl, verts};
    buildCoreAndTreePrefabs(ctx);
    buildStreetClutterPrefabs(ctx);
    buildDiningPrefabs(ctx);
    buildShopDecorPrefabs(ctx);
}

} // namespace inst
