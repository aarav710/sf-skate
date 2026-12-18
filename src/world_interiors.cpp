// Enterable residential house and commercial shop interior mesh + collision generators (no const_cast).
#include "world_internal.h"
#include <algorithm>
#include <cmath>

namespace {

struct WallBand {
    float y0, y1;
    Color sideC, backC;
};

// Shared room coordinate frame and mesh/collision emitter used by both shop and residential interiors.
struct RoomCtx {
    const House& h;
    float base, top, doorU;
    float t = WALL_T, Y, Yc;
    float fu0, fu1, D, iu0, iu1, d0, d1, du0, du1;
    MeshBuilder* geo;
    std::vector<Platform>* outPlats;

    RoomCtx(const House& house, float b, float tp, float dU, MeshBuilder* g, std::vector<Platform>* plats)
        : h(house), base(b), top(tp), doorU(dU), Y(house.floorY), Yc(house.floorY + CEIL_H),
          fu0(house.facing < 2 ? house.x0 : house.z0), fu1(house.facing < 2 ? house.x1 : house.z1),
          D(house.facing < 2 ? house.z1 - house.z0 : house.x1 - house.x0),
          iu0(fu0 + WALL_T), iu1(fu1 - WALL_T), d0(WALL_T), d1(D - WALL_T),
          du0(dU - DOOR_HW), du1(dU + DOOR_HW), geo(g), outPlats(plats) {}

    Vector3 I(float u, float y, float d) const {
        switch (h.facing) {
        case 0: return {u, y, h.z0 + d};
        case 1: return {u, y, h.z1 - d};
        case 2: return {h.x0 + d, y, u};
        default: return {h.x1 - d, y, u};
        }
    }

    void plat(const Platform& p) const {
        if (outPlats) outPlats->push_back(p);
    }

    void aabb(float u0, float u1, float dd0, float dd1, float y0, float y1, Color c, bool solid,
              uint8_t kind = PK_PROP) const {
        if (!geo && !solid) return;
        float vu0 = u0, vu1 = u1, vd0 = dd0, vd1 = dd1, vy0 = y0, vy1 = y1;
        if (geo) {
            // Keep visual boxes strictly inside the room shell so no box face is coplanar with walls, floor, or ceiling.
            constexpr float INSET = 0.015f;
            if (vu0 < iu0 + INSET && vu1 > iu0 + INSET + 0.02f) vu0 = iu0 + INSET;
            if (vu1 > iu1 - INSET && vu0 < iu1 - INSET - 0.02f) vu1 = iu1 - INSET;
            if (vd0 < d0 + INSET && vd1 > d0 + INSET + 0.02f) vd0 = d0 + INSET;
            if (vd1 > d1 - INSET && vd0 < d1 - INSET - 0.02f) vd1 = d1 - INSET;
            if (vy0 < Y + 0.018f && vy1 > Y + 0.038f) vy0 = Y + 0.018f;
            if (vy1 > Yc - 0.024f && vy0 < Yc - 0.044f) vy1 = Yc - 0.024f;
        }
        Vector3 a = I(vu0, vy0, vd0), b = I(vu1, vy1, vd1);
        Vector3 mn = {std::min(a.x, b.x), vy0, std::min(a.z, b.z)}, mx = {std::max(a.x, b.x), vy1, std::max(a.z, b.z)};
        if (geo) geo->box(mn, mx, (c.a == M_EMISSIVE || c.a == M_METAL) ? c : withMat(c, M_INTERIOR), 1.f);
        else plat({mn.x, mx.x, mn.z, mx.z, y1, y1, y0, 0, kind});
    }

    // Shared building shell collision: back/side/front walls around doorway, header, ceiling, and floor slab.
    void emitShellCollision() const {
        auto wallPlat = [&](float u0, float u1, float dd0, float dd1) {
            Vector3 a = I(u0, 0, dd0), b = I(u1, 0, dd1);
            plat({std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.z, b.z), std::max(a.z, b.z), top, top, base, 0, PK_BUILDING});
        };
        wallPlat(fu0, fu1, D - t, D);
        wallPlat(fu0, fu0 + t, 0, D);
        wallPlat(fu1 - t, fu1, 0, D);
        wallPlat(fu0, du0, 0, t);
        wallPlat(du1, fu1, 0, t);
        Vector3 a = I(du0, 0, 0), b = I(du1, 0, t);
        plat({std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.z, b.z), std::max(a.z, b.z), top, top, Y + OPEN_H, 0, PK_BUILDING});
        a = I(fu0, 0, 0); b = I(fu1, 0, D);
        plat({std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.z, b.z), std::max(a.z, b.z), top, top, Yc, 0, PK_BUILDING});
        plat({std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.z, b.z), std::max(a.z, b.z), Y, Y, Y - 0.4f, 0, PK_DECK});
    }

    // Non-overlapping wood floor planks + narrow dark seam strips at a single height (zero coplanar overlap).
    void emitPlankFloor(float pitch, Color plankC, Color seamC) const {
        if (!geo) return;
        MeshBuilder& m = *geo;
        float fy = Y + 0.01f;
        float uCur = iu0;
        constexpr float SEAM_HW = 0.015f;
        for (float s = iu0 + pitch; s < iu1 - 0.25f; s += pitch) {
            float s0 = std::max(uCur, s - SEAM_HW);
            float s1 = std::min(iu1, s + SEAM_HW);
            if (s0 > uCur + 1e-4f)
                m.quad(I(uCur, fy, d0), I(s0, fy, d0), I(s0, fy, d1), I(uCur, fy, d1), plankC);
            if (s1 > s0 + 1e-4f)
                m.quad(I(s0, fy, d0), I(s1, fy, d0), I(s1, fy, d1), I(s0, fy, d1), seamC);
            uCur = s1;
        }
        if (iu1 > uCur + 1e-4f)
            m.quad(I(uCur, fy, d0), I(iu1, fy, d0), I(iu1, fy, d1), I(uCur, fy, d1), plankC);
    }

    // Shared 5-segment room wall lining built from strictly non-overlapping vertical bands (zero z-fighting).
    void emitWallBands(const WallBand* bands, int nBands) const {
        if (!geo) return;
        MeshBuilder& m = *geo;
        auto run = [&](Vector3 a, Vector3 b, bool isBack) {
            for (int k = 0; k < nBands; k++) {
                const WallBand& wb = bands[k];
                if (wb.y1 <= wb.y0 + 1e-4f) continue;
                Color c = isBack ? wb.backC : wb.sideC;
                m.quad({a.x, wb.y0, a.z}, {b.x, wb.y0, b.z}, {b.x, wb.y1, b.z}, {a.x, wb.y1, a.z}, c);
            }
        };
        run(I(iu0, Y, d1), I(iu1, Y, d1), true);
        run(I(iu0, Y, d0), I(iu0, Y, d1), false);
        run(I(iu1, Y, d0), I(iu1, Y, d1), false);
        run(I(iu0, Y, d0), I(du0, Y, d0), false);
        run(I(du1, Y, d0), I(iu1, Y, d0), false);
        // Doorway header above Y + OPEN_H using the matching upper bands
        float hMin = Y + OPEN_H;
        Vector3 ha = I(du0, hMin, d0), hb = I(du1, hMin, d0);
        for (int k = 0; k < nBands; k++) {
            float y0 = std::max(bands[k].y0, hMin), y1 = bands[k].y1;
            if (y1 <= y0 + 1e-4f) continue;
            m.quad({ha.x, y0, ha.z}, {hb.x, y0, hb.z}, {hb.x, y1, hb.z}, {ha.x, y1, ha.z}, bands[k].sideC);
        }
    }
};

void emitShopInterior(const RoomCtx& r) {
    Color wall{}, accent{}, wood{}, tileA{}, tileB{};
    if (r.geo) {
        switch (r.h.shopKind) {
        case SHOP_CAFE:
            wall = col(236, 224, 204); accent = col(56, 84, 68); wood = col(118, 78, 48);
            tileA = col(234, 226, 210); tileB = col(74, 78, 84); break;
        case SHOP_BAKERY:
            wall = col(244, 232, 206); accent = col(164, 68, 52); wood = col(146, 102, 62);
            tileA = col(240, 230, 210); tileB = col(186, 126, 94); break;
        case SHOP_BOOKSTORE:
            wall = col(224, 214, 194); accent = col(46, 66, 92); wood = col(96, 62, 38);
            tileA = col(154, 114, 74); tileB = col(138, 100, 64); break;
        case SHOP_RECORD:
            wall = col(214, 208, 200); accent = col(148, 44, 64); wood = col(78, 56, 44);
            tileA = col(142, 108, 76); tileB = col(126, 94, 66); break;
        default: // SHOP_SKATE
            wall = col(222, 220, 214); accent = col(36, 78, 118); wood = col(158, 122, 82);
            tileA = col(166, 134, 94); tileB = col(152, 120, 82); break;
        }
        MeshBuilder& m = *r.geo;
        Color W_ = withMat(wall, M_INTERIOR), backW = withMat(mixC(wall, accent, 0.35f), M_INTERIOR);
        Color wain = withMat(scaleC(accent, 0.85f), M_INTERIOR);
        Color ceilC = withMat(col(242, 238, 228), M_INTERIOR), beamC = withMat(scaleC(wood, 0.8f), M_INTERIOR);
        if (r.h.shopKind <= SHOP_BAKERY) {
            float ts = 1.15f;
            int nu = std::max(1, (int)ceilf((r.iu1 - r.iu0) / ts));
            int nd = std::max(1, (int)ceilf((r.d1 - r.d0) / ts));
            Color cA = withMat(tileA, M_INTERIOR), cB = withMat(tileB, M_INTERIOR);
            for (int jd = 0; jd < nd; jd++) {
                float dd0 = lerpf(r.d0, r.d1, (float)jd / nd), dd1 = lerpf(r.d0, r.d1, (float)(jd + 1) / nd);
                for (int iu = 0; iu < nu; iu++) {
                    float uu0 = lerpf(r.iu0, r.iu1, (float)iu / nu), uu1 = lerpf(r.iu0, r.iu1, (float)(iu + 1) / nu);
                    m.quad(r.I(uu0, r.Y + 0.01f, dd0), r.I(uu1, r.Y + 0.01f, dd0),
                           r.I(uu1, r.Y + 0.01f, dd1), r.I(uu0, r.Y + 0.01f, dd1), ((iu + jd) & 1) ? cB : cA);
                }
            }
        } else {
            Color fl = withMat(tileA, M_INTERIOR);
            r.emitPlankFloor(0.75f, fl, scaleC(fl, 0.82f));
        }
        m.quad(r.I(r.iu0, r.Yc - 0.01f, r.d0), r.I(r.iu1, r.Yc - 0.01f, r.d0),
               r.I(r.iu1, r.Yc - 0.01f, r.d1), r.I(r.iu0, r.Yc - 0.01f, r.d1), ceilC);
        for (float bd = r.d0 + 2.5f; bd < r.d1 - 1.0f; bd += 2.8f)
            r.aabb(r.iu0, r.iu1, bd - 0.12f, bd + 0.12f, r.Yc - 0.20f, r.Yc - 0.025f, beamC, false);
        const WallBand shopBands[2] = {
            {r.Y, r.Y + 1.02f, wain, wain},
            {r.Y + 1.02f, r.Yc, W_, backW},
        };
        r.emitWallBands(shopBands, 2);

        Color winPane = col(214, 228, 240, M_EMISSIVE), winFr = withMat(col(44, 46, 52), M_INTERIOR);
        auto intWin = [&](float wa, float wb) {
            if (wb - wa < 1.2f) return;
            float df = r.d0 + 0.025f, dp = r.d0 + 0.048f;
            m.quad(r.I(wa, r.Y + 0.68f, df), r.I(wb, r.Y + 0.68f, df),
                   r.I(wb, r.Y + 2.95f, df), r.I(wa, r.Y + 2.95f, df), winFr);
            m.quad(r.I(wa + 0.1f, r.Y + 0.78f, dp), r.I(wb - 0.1f, r.Y + 0.78f, dp),
                   r.I(wb - 0.1f, r.Y + 2.85f, dp), r.I(wa + 0.1f, r.Y + 2.85f, dp), winPane);
        };
        intWin(r.iu0 + 0.4f, r.du0 - 0.35f);
        intWin(r.du1 + 0.35f, r.iu1 - 0.4f);
    }

    bool doorLeft = r.doorU < (r.iu0 + r.iu1) * 0.5f;
    float W = r.iu1 - r.iu0;
    float cLen = std::min(5.2f, W - 2.2f);
    float cu0 = doorLeft ? (r.iu1 - 0.6f - cLen) : (r.iu0 + 0.6f);
    float cu1 = cu0 + cLen;
    float cd0 = r.d1 - 2.45f, cd1 = r.d1 - 1.60f;
    r.aabb(cu0, cu1, cd0, cd1, r.Y, r.Y + 0.99f, wood, true);
    r.aabb(cu0 - 0.06f, cu1 + 0.06f, cd0 - 0.06f, cd1 + 0.06f, r.Y + 0.98f, r.Y + 1.05f, col(236, 232, 224), false);
    r.aabb(cu0, cu1, r.d1 - 0.58f, r.d1, r.Y, r.Y + 0.94f, scaleC(wood, 0.85f), true);
    if (r.geo) {
        Color menuBg = col(32, 34, 38), menuGlow = col(252, 230, 178, M_EMISSIVE), steelC = col(182, 188, 194, M_METAL);
        float cm = (cu0 + cu1) * 0.5f, mw = std::min(2.6f, cLen * 0.65f);
        r.aabb(cm - mw * 0.5f, cm + mw * 0.5f, r.d1 - 0.085f, r.d1 - 0.02f, r.Y + 1.85f, r.Y + 2.80f, menuBg, false);
        r.aabb(cm - mw * 0.44f, cm + mw * 0.44f, r.d1 - 0.11f, r.d1 - 0.095f, r.Y + 2.48f, r.Y + 2.66f, menuGlow, false);
        r.aabb(cm - mw * 0.42f, cm + mw * 0.42f, r.d1 - 0.11f, r.d1 - 0.095f, r.Y + 2.18f, r.Y + 2.26f, col(225, 220, 206), false);
        r.aabb(cm - mw * 0.42f, cm + mw * 0.42f, r.d1 - 0.11f, r.d1 - 0.095f, r.Y + 1.98f, r.Y + 2.06f, col(225, 220, 206), false);
        float topBase = r.Y + 1.06f;
        if (r.h.shopKind == SHOP_CAFE) {
            r.aabb(cu0 + 0.4f, cu0 + 1.25f, cd0 + 0.15f, cd1 - 0.12f, topBase, r.Y + 1.56f, steelC, false);
            r.aabb(cu0 + 0.5f, cu0 + 1.15f, cd0 + 0.09f, cd0 + 0.135f, r.Y + 1.44f, r.Y + 1.52f, col(255, 196, 100, M_EMISSIVE), false);
            r.aabb(cu1 - 1.3f, cu1 - 0.3f, cd0 + 0.12f, cd1 - 0.12f, topBase, r.Y + 1.46f, col(218, 232, 240), false);
        } else if (r.h.shopKind == SHOP_BAKERY) {
            r.aabb(cu0 + 0.3f, cu1 - 0.8f, cd0 + 0.10f, cd1 - 0.10f, topBase, r.Y + 1.52f, col(224, 234, 240), false);
            for (float bx = cu0 + 0.55f; bx < cu1 - 1.1f; bx += 0.55f)
                r.aabb(bx, bx + 0.36f, cd0 + 0.22f, cd1 - 0.22f, r.Y + 1.09f, r.Y + 1.26f, col(214, 152, 74), false);
        } else if (r.h.shopKind == SHOP_RECORD) {
            r.aabb(cu0 + 0.4f, cu0 + 1.05f, cd0 + 0.15f, cd1 - 0.15f, topBase, r.Y + 1.18f, col(32, 34, 38), false);
            r.aabb(cu0 + 1.25f, cu0 + 1.90f, cd0 + 0.15f, cd1 - 0.15f, topBase, r.Y + 1.18f, col(32, 34, 38), false);
            r.aabb(cu0 + 1.08f, cu0 + 1.22f, cd0 + 0.25f, cd1 - 0.25f, topBase, r.Y + 1.16f, col(90, 230, 255, M_EMISSIVE), false);
        } else {
            r.aabb(cu0 + 0.5f, cu0 + 1.0f, cd0 + 0.2f, cd1 - 0.2f, topBase, r.Y + 1.38f, col(40, 44, 50), false);
        }
    }

    float su0 = doorLeft ? (r.iu1 - 0.55f) : r.iu0;
    float su1 = su0 + 0.55f;
    float sd0 = r.d0 + 1.6f, sd1 = r.d1 - 3.0f;
    if (sd1 - sd0 >= 2.0f) {
        float shelfH = (r.h.shopKind == SHOP_BOOKSTORE) ? 2.35f : (r.h.shopKind == SHOP_RECORD ? 1.08f : 1.85f);
        r.aabb(su0, su1, sd0, sd1, r.Y, r.Y + shelfH, scaleC(wood, 0.85f), true);
        if (r.geo) {
            static const Color MERCH[] = {col(210, 62, 54), col(54, 138, 186), col(236, 182, 54), col(66, 154, 92), col(164, 72, 142), col(232, 118, 52)};
            float faceU0 = doorLeft ? (su0 - 0.07f) : (su1 + 0.01f);
            float faceU1 = doorLeft ? (su0 - 0.01f) : (su1 + 0.07f);
            if (r.h.shopKind == SHOP_SKATE) {
                int idx = 0;
                for (float dd = sd0 + 0.35f; dd < sd1 - 0.35f; dd += 0.52f, idx++)
                    r.aabb(faceU0, faceU1, dd - 0.14f, dd + 0.14f, r.Y + 1.25f, r.Y + 2.25f, MERCH[idx % 6], false);
            } else {
                int rows = (r.h.shopKind == SHOP_RECORD) ? 2 : 4;
                int idx = 0;
                for (int row = 0; row < rows; row++) {
                    float ry = r.Y + 0.32f + row * 0.44f;
                    for (float dd = sd0 + 0.25f; dd < sd1 - 0.35f; dd += 0.36f, idx++)
                        r.aabb(faceU0, faceU1, dd, dd + 0.26f, ry, ry + 0.30f, MERCH[(idx + row) % 6], false);
                }
            }
        }
    }

    float tu = doorLeft ? (r.iu1 - 2.15f) : (r.iu0 + 2.15f);
    if (W >= 6.8f && fabsf(tu - r.doorU) >= 2.3f) {
        for (int k = 0; k < 2; k++) {
            float td = r.d0 + 3.0f + k * 2.9f;
            if (td + 1.3f >= cd0) break;
            r.aabb(tu - 0.42f, tu + 0.42f, td - 0.42f, td + 0.42f, r.Y, r.Y + 0.76f, wood, true);
            r.aabb(tu - 0.20f, tu + 0.20f, td - 0.88f, td - 0.48f, r.Y, r.Y + 0.46f, scaleC(wood, 0.8f), true);
            r.aabb(tu - 0.20f, tu + 0.20f, td + 0.48f, td + 0.88f, r.Y, r.Y + 0.46f, scaleC(wood, 0.8f), true);
            r.aabb(tu - 0.08f, tu + 0.08f, td - 0.08f, td + 0.08f, r.Y + 0.77f, r.Y + 0.90f, col(255, 218, 136, M_EMISSIVE), false);
        }
    }

    if (r.geo) {
        Color cord = col(36, 38, 42, M_METAL), shade = col(196, 154, 72, M_METAL), bulb = col(255, 224, 152, M_EMISSIVE);
        int np = std::clamp((int)((r.d1 - r.d0) / 3.4f), 2, 4);
        float uMid = (r.iu0 + r.iu1) * 0.5f;
        auto avoidBeam = [&](float d) {
            for (float bd = r.d0 + 2.5f; bd < r.d1 - 1.0f; bd += 2.8f) {
                if (fabsf(d - (bd - 0.12f)) < 0.05f) d = bd - 0.17f;
                if (fabsf(d - (bd + 0.12f)) < 0.05f) d = bd + 0.17f;
            }
            return d;
        };
        for (int k = 0; k < np; k++) {
            float pd = avoidBeam(lerpf(r.d0 + 1.8f, cd0 - 0.4f, np == 1 ? 0.5f : (float)k / (np - 1)));
            r.aabb(uMid - 0.02f, uMid + 0.02f, pd - 0.02f, pd + 0.02f, r.Yc - 0.62f, r.Yc - 0.042f, cord, false);
            r.aabb(uMid - 0.20f, uMid + 0.20f, pd - 0.20f, pd + 0.20f, r.Yc - 0.72f, r.Yc - 0.56f, shade, false);
            r.aabb(uMid - 0.14f, uMid + 0.14f, pd - 0.14f, pd + 0.14f, r.Yc - 0.80f, r.Yc - 0.70f, bulb, false);
        }
        for (int k = 0; k < 2; k++) {
            float pu = lerpf(cu0 + 0.8f, cu1 - 0.8f, (float)k);
            float pd = avoidBeam((cd0 + cd1) * 0.5f);
            r.aabb(pu - 0.02f, pu + 0.02f, pd - 0.02f, pd + 0.02f, r.Yc - 0.75f, r.Yc - 0.042f, cord, false);
            r.aabb(pu - 0.16f, pu + 0.16f, pd - 0.16f, pd + 0.16f, r.Yc - 0.88f, r.Yc - 0.73f, bulb, false);
        }
    }
}

void emitResidentialInterior(const RoomCtx& r, RNG& hr) {
    static const Color PLASTER[] = {col(236, 224, 200), col(224, 214, 190), col(214, 226, 214), col(226, 214, 218), col(232, 222, 176)};
    static const Color WOOD[] = {col(150, 108, 70), col(126, 90, 60), col(168, 130, 88)};
    static const Color FAB[] = {col(120, 62, 58), col(58, 86, 110), col(96, 110, 78), col(150, 120, 80)};
    Color wall{}, floorWood{}, ceil{}, wood{};
    if (r.geo) {
        wall = PLASTER[hr.irange(0, 4)];
        floorWood = WOOD[hr.irange(0, 2)];
        ceil = col(244, 240, 230);
        wood = scaleC(col(112, 74, 48), hr.range(0.8f, 1.15f));
        MeshBuilder& m = *r.geo;
        Color W_ = withMat(wall, M_INTERIOR), baseb = withMat(scaleC(wall, 0.6f), M_INTERIOR);
        Color trimW = withMat(col(246, 242, 232), M_INTERIOR), panel = withMat(scaleC(wall, 0.84f), M_INTERIOR);
        Color floorC = withMat(floorWood, M_INTERIOR);
        r.emitPlankFloor(0.90f, floorC, scaleC(floorC, 0.8f));
        m.quad(r.I(r.iu0, r.Yc - 0.01f, r.d0), r.I(r.iu1, r.Yc - 0.01f, r.d0),
               r.I(r.iu1, r.Yc - 0.01f, r.d1), r.I(r.iu0, r.Yc - 0.01f, r.d1), withMat(ceil, M_INTERIOR));
        const WallBand houseBands[5] = {
            {r.Y,         r.Y + 0.14f,  baseb, baseb},
            {r.Y + 0.14f, r.Y + 1.00f,  panel, panel},
            {r.Y + 1.00f, r.Y + 1.08f,  trimW, trimW},
            {r.Y + 1.08f, r.Yc - 0.22f, W_,    W_},
            {r.Yc - 0.22f, r.Yc,        trimW, trimW},
        };
        r.emitWallBands(houseBands, 5);

        Color pane = withMat(col(176, 208, 232), M_EMISSIVE), frame = withMat(col(246, 242, 232), M_INTERIOR);
        for (float c = (ceilf((r.fu0 + 0.75f) / CELL_W - 0.5f) + 0.5f) * CELL_W; c <= r.fu1 - 0.75f; c += CELL_W)
            for (int wallK = 0; wallK < 2; wallK++) {
                if (wallK == 0 && fabsf(c - r.doorU) < 1.6f) continue;
                float df = wallK == 0 ? (r.d0 + 0.025f) : (r.d1 - 0.025f);
                float dp = wallK == 0 ? (r.d0 + 0.048f) : (r.d1 - 0.048f);
                m.quad(r.I(c - 0.5f, r.Y + 0.75f, df), r.I(c + 0.5f, r.Y + 0.75f, df),
                       r.I(c + 0.5f, r.Y + 2.65f, df), r.I(c - 0.5f, r.Y + 2.65f, df), frame);
                m.quad(r.I(c - 0.42f, r.Y + 0.83f, dp), r.I(c + 0.42f, r.Y + 0.83f, dp),
                       r.I(c + 0.42f, r.Y + 2.57f, dp), r.I(c - 0.42f, r.Y + 2.57f, dp), pane);
            }
    }

    bool doorLeft = r.doorU < (r.fu0 + r.fu1) * 0.5f;
    float dp = std::clamp(r.D * 0.42f, 5.5f, 9.f);
    float gapC = doorLeft ? r.iu0 + 1.5f : r.iu1 - 1.5f;
    float g0 = gapC - 0.7f, g1 = gapC + 0.7f;
    if (r.iu1 - r.iu0 > 5.f) {
        auto part = [&](float u0, float u1) {
            if (u1 - u0 >= 0.1f) r.aabb(u0, u1, dp, dp + 0.2f, r.Y, r.Yc, wall, true, PK_BUILDING);
        };
        part(r.iu0, g0);
        part(g1, r.iu1);
        float hu0 = r.geo ? (g0 + 0.01f) : g0;
        float hu1 = r.geo ? (g1 - 0.01f) : g1;
        r.aabb(hu0, hu1, dp, dp + 0.2f, r.Y + 2.35f, r.Yc, wall, true, PK_BUILDING);
    }

    float farU0 = doorLeft ? r.iu1 - 2.4f : r.iu0, farU1 = doorLeft ? r.iu1 : r.iu0 + 2.4f;
    float nearU0 = doorLeft ? r.iu0 : r.iu1 - 2.4f;
    Color sofaC = r.geo ? FAB[hr.irange(0, 3)] : Color{};
    float sofaD = r.d0 + 3.2f;
    r.aabb(farU0, farU1, sofaD, sofaD + 2.2f, r.Y, r.Y + 0.45f, sofaC, true);
    {
        float bu0 = doorLeft ? (farU1 - 0.45f) : farU0;
        float bu1 = doorLeft ? farU1 : (farU0 + 0.45f);
        float sdA = r.geo ? (sofaD + 0.015f) : sofaD;
        float sdB = r.geo ? (sofaD + 2.185f) : (sofaD + 2.2f);
        float by0 = r.geo ? (r.Y + 0.44f) : (r.Y + 0.45f);
        if (r.geo) {
            if (doorLeft) bu1 -= 0.028f; else bu0 += 0.028f;
        }
        r.aabb(bu0, bu1, sdA, sdB, by0, r.Y + 0.95f, scaleC(sofaC, 0.9f), true);
    }
    r.aabb((farU0 + farU1) * 0.5f - 0.5f, (farU0 + farU1) * 0.5f + 0.5f, sofaD + 3.0f, sofaD + 3.9f, r.Y, r.Y + 0.045f, col(176, 70, 60), false);
    r.aabb((farU0 + farU1) * 0.5f - 0.45f, (farU0 + farU1) * 0.5f + 0.45f, sofaD + 0.2f, sofaD + 1.6f, r.Y, r.Y + 0.42f, wood, true);
    r.aabb(nearU0, nearU0 + 0.4f, dp - 2.4f, dp - 0.4f, r.Y, r.Y + 2.1f, scaleC(wood, 0.8f), true);
    if (doorLeft) r.aabb(r.iu1 - 0.35f, r.iu1 - 0.12f, sofaD + 2.5f, sofaD + 2.75f, r.Y, r.Y + 1.6f, col(60, 60, 64), true);
    r.aabb((farU0 + farU1) * 0.5f - 0.2f, (farU0 + farU1) * 0.5f + 0.2f, r.d0 + 1.0f, r.d0 + 1.4f, r.Yc - 0.1f, r.Yc - 0.025f, withMat(col(255, 236, 190), M_EMISSIVE), false);

    float kLen = std::min(3.2f, r.iu1 - r.iu0 - 1.f);
    r.aabb(r.iu0, r.iu0 + kLen, r.d1 - 0.65f, r.d1, r.Y, r.Y + 0.92f, col(190, 184, 170), true);
    r.aabb(r.iu0 + 0.02f, r.iu0 + kLen + 0.02f, r.d1 - 0.68f, r.d1 - 0.02f, r.Y + 0.928f, r.Y + 0.97f, col(70, 70, 76), false);
    float tu = (r.iu0 + r.iu1) * 0.5f + (doorLeft ? 0.6f : -0.6f), td = (dp + 0.2f + r.d1) * 0.5f;
    r.aabb(tu - 0.7f, tu + 0.7f, td - 0.45f, td + 0.45f, r.Y, r.Y + 0.76f, wood, true);
    for (int k = 0; k < 4; k++) {
        float cu = tu + (k % 2 ? 0.95f : -0.95f), cd = td;
        if (k >= 2) { cu = tu + (k == 2 ? -0.35f : 0.35f); cd = td + 0.85f; }
        r.aabb(cu - 0.2f, cu + 0.2f, cd - 0.2f, cd + 0.2f, r.Y, r.Y + 0.45f, scaleC(wood, 0.85f), true);
    }
    r.aabb(tu - 0.2f, tu + 0.2f, td - 0.2f, td + 0.2f, r.Y + 0.77f, r.Y + 0.95f, withMat(col(255, 226, 150), M_EMISSIVE), false);
    r.aabb(tu - 0.25f, tu + 0.25f, td - 0.25f, td + 0.25f, r.Yc - 0.1f, r.Yc - 0.025f, withMat(col(255, 236, 190), M_EMISSIVE), false);

    if (r.geo) {
        MeshBuilder& m = *r.geo;
        Color curt = withMat(FAB[hr.irange(0, 3)], M_INTERIOR);
        for (float cc = (ceilf((r.fu0 + 0.75f) / CELL_W - 0.5f) + 0.5f) * CELL_W; cc <= r.fu1 - 0.75f; cc += CELL_W)
            for (int wallK = 0; wallK < 2; wallK++) {
                if (wallK == 0 && fabsf(cc - r.doorU) < 1.6f) continue;
                float dd = wallK == 0 ? (r.d0 + 0.070f) : (r.d1 - 0.070f);
                for (int sd = -1; sd <= 1; sd += 2)
                    m.quad(r.I(cc + sd * 0.62f - 0.13f, r.Y + 0.6f, dd), r.I(cc + sd * 0.62f + 0.13f, r.Y + 0.6f, dd),
                           r.I(cc + sd * 0.62f + 0.13f, r.Y + 2.9f, dd), r.I(cc + sd * 0.62f - 0.13f, r.Y + 2.9f, dd), curt);
            }
    }

    {
        float fu0b = doorLeft ? r.iu1 - 0.55f : r.iu0, fu1b = doorLeft ? r.iu1 : r.iu0 + 0.55f;
        float fd = r.d0 + 6.4f;
        if (fd < dp + 0.35f && fd + 1.85f > dp - 0.15f) fd = dp + 0.35f;
        if (fd + 1.85f < r.d1 - 0.2f) {
            r.aabb(fu0b, fu1b, fd, fd + 1.7f, r.Y, r.Y + 1.21f, col(150, 144, 138), true);
            r.aabb(fu0b - (doorLeft ? 0.08f : -0.028f), doorLeft ? (fu1b - 0.028f) : (fu1b + 0.08f), fd - 0.1f, fd + 1.8f, r.Y + 1.20f, r.Y + 1.28f, wood, false);
            if (r.geo) {
                float fireU = doorLeft ? (r.iu1 - 0.575f) : (r.iu0 + 0.575f);
                Vector3 g0f = r.I(fireU, r.Y + 0.12f, fd + 0.45f);
                Vector3 g1f = r.I(fireU, r.Y + 0.12f, fd + 1.25f);
                r.geo->quad(g0f, g1f, {g1f.x, r.Y + 0.75f, g1f.z}, {g0f.x, r.Y + 0.75f, g0f.z}, withMat(col(255, 150, 60), M_EMISSIVE));
            }
        }
    }

    {
        float span0 = doorLeft ? g1 : farU1, span1 = doorLeft ? farU0 : g0;
        float tc = (span0 + span1) * 0.5f;
        if (r.iu1 - r.iu0 > 6.f && span1 - span0 >= 1.7f) {
            r.aabb(tc - 0.8f, tc + 0.8f, dp - 0.55f, dp - 0.05f, r.Y, r.Y + 0.5f, wood, true);
            r.aabb(tc - 0.6f, tc + 0.6f, dp - 0.12f, dp - 0.05f, r.Y + 0.55f, r.Y + 1.1f, col(20, 22, 26), true);
            r.aabb(tc - 0.54f, tc + 0.54f, dp - 0.15f, dp - 0.13f, r.Y + 0.6f, r.Y + 1.05f, withMat(col(110, 150, 220), M_EMISSIVE), false);
        }
    }

    if (r.geo) {
        for (int k = 0; k < 7; k++) {
            float bd = dp - 2.35f + k * 0.26f, bh = 0.30f + 0.06f * (k % 3);
            for (int row = 0; row < 4; row++)
                r.aabb(nearU0 + 0.415f, nearU0 + 0.475f, bd, bd + 0.2f, r.Y + 0.3f + row * 0.48f, r.Y + 0.3f + row * 0.48f + bh, FAB[(k + row) % 4], false);
        }
    }

    {
        float ku = r.iu0 + kLen;
        r.aabb(ku + 0.10f, ku + 0.84f, r.d1 - 0.8f, r.d1, r.Y, r.Y + 1.85f, col(214, 218, 222), true);
        r.aabb(ku + 0.86f, ku + 1.55f, r.d1 - 0.7f, r.d1, r.Y, r.Y + 0.92f, col(60, 62, 68), true);
        r.aabb(ku + 0.90f, ku + 1.50f, r.d1 - 0.65f, r.d1 - 0.1f, r.Y + 0.93f, r.Y + 0.965f, withMat(col(255, 120, 50), M_EMISSIVE), false);
        r.aabb(farU0 + 0.2f, farU0 + 0.7f, sofaD - 1.0f, sofaD - 0.5f, r.Y, r.Y + 0.4f, col(150, 84, 60), false);
        if (r.geo) {
            r.geo->prism(r.I(farU0 + 0.45f, r.Y + 0.41f, sofaD - 0.75f), 6, 0.32f, 0.12f, 0.9f,
                         withMat(col(64, 128, 70), M_INTERIOR), withMat(col(64, 128, 70), M_INTERIOR), 0.f, true, 1.f);
            for (int k = 0; k < 3; k++) {
                Color pc = withMat(FAB[(k + 1) % 4], M_INTERIOR);
                float dd = r.d0 + 2.0f + k * 3.1f;
                r.geo->quad(r.I(r.iu0 + 0.028f, r.Y + 1.5f, dd), r.I(r.iu0 + 0.028f, r.Y + 1.5f, dd + 1.0f),
                            r.I(r.iu0 + 0.028f, r.Y + 2.3f, dd + 1.0f), r.I(r.iu0 + 0.028f, r.Y + 2.3f, dd), pc);
            }
        } else {
            Vector3 pa = r.I(farU0 + 0.2f, 0, sofaD - 1.0f), pb = r.I(farU0 + 0.7f, 0, sofaD - 0.5f);
            r.plat({std::min(pa.x, pb.x), std::max(pa.x, pb.x), std::min(pa.z, pb.z), std::max(pa.z, pb.z), r.Y + 1.3f, r.Y + 1.3f, r.Y, 0, PK_PROP});
        }
    }
}

void emitHouseInterior(const House& h, float base, float top, float doorU, RNG& hr,
                       MeshBuilder* geo, std::vector<Platform>* outPlats) {
    RoomCtx r(h, base, top, doorU, geo, outPlats);
    if (!geo) r.emitShellCollision();
    if (h.shopKind != SHOP_NONE) emitShopInterior(r);
    else emitResidentialInterior(r, hr);
}

} // namespace

void World::buildHouseInteriorMesh(const House& h, float base, float top, float doorU, RNG& hr, MeshBuilder& geo) const {
    emitHouseInterior(h, base, top, doorU, hr, &geo, nullptr);
}

void World::buildHouseInteriorCollision(const House& h, float base, float top, float doorU, RNG& hr,
                                        std::vector<Platform>& outPlats) const {
    emitHouseInterior(h, base, top, doorU, hr, nullptr, &outPlats);
}
