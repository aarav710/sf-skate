// City blocks, Victorian/Edwardian facades, and residential/commercial building placement.
#include "world_city_internal.h"
#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------- buildings
// Muted San Francisco house colors: cream, sage, slate blue, dusty rose, butter, terra cotta...
const Color PASTEL[12] = {col(228, 214, 182), col(176, 192, 160), col(132, 152, 176), col(214, 172, 168),
                          col(230, 208, 150), col(172, 196, 210), col(194, 134, 110), col(202, 188, 168),
                          col(168, 198, 184), col(182, 164, 178), col(206, 176, 108), col(238, 234, 224)};
static const Color MISSION_C[] = {col(222, 128, 98), col(228, 188, 96), col(100, 152, 180), col(170, 104, 136),
                                  col(132, 170, 122), col(224, 154, 86), col(106, 130, 176), col(226, 220, 204)};
const Color STONE[8] = {col(202, 192, 176), col(172, 162, 150), col(152, 92, 72), col(222, 216, 206),
                              col(122, 126, 136), col(92, 102, 116), col(190, 178, 150), col(140, 120, 100)};
static const Color GLASSC[] = {col(72, 98, 124), col(98, 122, 142), col(62, 82, 92), col(142, 162, 178), col(112, 132, 120)};

// Trim, door and roof colors for the Victorian/Edwardian fronts.
static const Color TRIMS[] = {col(242, 236, 220), col(248, 246, 240), col(236, 224, 190), col(226, 226, 218)};
static const Color DARK_TRIMS[] = {col(66, 78, 92), col(58, 84, 70), col(108, 56, 56), col(74, 62, 84), col(60, 60, 64)};
static const Color DOORS[] = {col(104, 36, 38), col(38, 66, 54), col(34, 48, 78), col(40, 36, 34), col(120, 76, 40), col(86, 40, 62)};
static const unsigned char HOUSE_MATS[4] = {M_HOUSE, M_HOUSE1, M_HOUSE2, M_HOUSE3};
constexpr float STOREY = 3.3f;    // matches the window rows in the M_HOUSE shader

static float luma(Color c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }

// Three-faced angled bay window (2 triangles per face) with a small hipped cap.
// c = center, hw = half width at the wall, fhw = half width of the front panel, D = projection.
// yLow..y0 is a solid base (skipped when hovering), y0..y1 the windowed part.
static void bayWindow(const Facade& F, float c, float hw, float fhw, float D, float yLow, float y0, float y1,
                      Color wall, Color base, Color trim, Color roof, bool hover) {
    signed char was = F.m.smooth;
    if (F.m.smooth == SMOOTH_CRISP) F.m.smooth = SMOOTH_FLAT;
    const float pu[4] = {c - hw, c - fhw, c + fhw, c + hw}, po[4] = {0.f, D, D, 0.f};
    auto face = [&](int i, float ya, float yb, Color k) {
        F.m.quad(F.P(pu[i], ya, po[i]), F.P(pu[i + 1], ya, po[i + 1]), F.P(pu[i + 1], yb, po[i + 1]), F.P(pu[i], yb, po[i]), k);
    };
    if (hover) F.m.quad(F.P(pu[0], y0, 0), F.P(pu[1], y0, D), F.P(pu[2], y0, D), F.P(pu[3], y0, 0), base);
    else for (int i = 0; i < 3; i++) face(i, yLow, y0, base);
    // the front panel carries the windows; the angled cheeks are plain and a shade darker
    Color cheek = withMat(scaleC(wall, 0.9f), M_PLAIN);
    face(0, y0, y1, cheek);
    face(1, y0, y1, wall);
    face(2, y0, y1, cheek);
    // cornice ring and hipped cap, slightly wider than the bay
    const float cu[4] = {pu[0] - 0.08f, pu[1] - 0.1f, pu[2] + 0.1f, pu[3] + 0.08f}, co[4] = {0.f, D + 0.12f, D + 0.12f, 0.f};
    for (int i = 0; i < 3; i++)
        F.m.quad(F.P(cu[i], y1, co[i]), F.P(cu[i + 1], y1, co[i + 1]), F.P(cu[i + 1], y1 + 0.25f, co[i + 1]),
                 F.P(cu[i], y1 + 0.25f, co[i]), trim);
    Vector3 apex = F.P(c, y1 + 0.9f, D * 0.45f);
    for (int i = 0; i < 3; i++) F.m.tri(F.P(cu[i], y1 + 0.25f, co[i]), F.P(cu[i + 1], y1 + 0.25f, co[i + 1]), apex, roof);
    F.m.smooth = was;
}

// What the street front decided: whether the door is open to a real room, and where.
struct FrontInfo {
    bool enter = false;
    float cDoor = 0, gd = 0, H = 0;
    Color trim{}, doorC{};
    int ns = 0;
    float tread = 0.55f;
    // a front stair that runs along the facade (houses well above a steep street): ramp and landing rectangles
    bool side = false;
    float uA = 0, uL = 0, yStart = 0, lu0 = 0, lu1 = 0;
    // the angled bay (a box over its footprint, in facade coordinates): u range, projection, bottom and top
    bool bay = false;
    float bayU0 = 0, bayU1 = 0, bayD = 0, bayY0 = 0, bayY1 = 0;
    float doorY = 0;   // floor level at the front door (below the entry floor for a garden-level door)
};

// A house body with a doorway cut through its street wall (the other three sides and the roof as a plain box).
static void shellMesh(MeshBuilder& m, MeshBuilder& mNoSh, float x0, float z0, float x1, float z1, float base, float top, int facing,
                      float cDoor, float floorY, Color side, Color roof, float ao, Color trim, Color floorC) {
    signed char was = m.smooth;
    if (m.smooth == SMOOTH_CRISP) m.smooth = SMOOTH_FLAT;
    Vector3 p[8];
    for (int i = 0; i < 8; i++) p[i] = {(i & 1) ? x1 : x0, (i & 2) ? top : base, (i & 4) ? z1 : z0};
    Color sb = scaleC(side, ao);
    static const int faces[4][4] = {{0, 4, 6, 2}, {1, 5, 7, 3}, {0, 1, 3, 2}, {4, 5, 7, 6}};
    static const int frontFace[4] = {2, 3, 0, 1};
    for (int f = 0; f < 4; f++) {
        if (f == frontFace[facing]) continue;
        Color k[4];
        for (int i = 0; i < 4; i++) k[i] = (faces[f][i] & 2) ? side : sb;
        m.quadC(p[faces[f][0]], p[faces[f][1]], p[faces[f][2]], p[faces[f][3]], k[0], k[1], k[2], k[3]);
    }
    m.quad(p[2], p[3], p[7], p[6], roof);
    Facade F{m, x0, z0, x1, z1, facing};
    float fu0 = facing < 2 ? x0 : z0, fu1 = facing < 2 ? x1 : z1;
    float d0 = cDoor - DOOR_HW, d1 = cDoor + DOOR_HW, dTop = floorY + OPEN_H;
    m.quadC(F.P(fu0, base, 0), F.P(d0, base, 0), F.P(d0, top, 0), F.P(fu0, top, 0), sb, sb, side, side);
    m.quadC(F.P(d1, base, 0), F.P(fu1, base, 0), F.P(fu1, top, 0), F.P(d1, top, 0), sb, sb, side, side);
    m.quad(F.P(d0, dTop, 0), F.P(d1, dTop, 0), F.P(d1, top, 0), F.P(d0, top, 0), side);
    m.smooth = was;
    // Doorway reveals, header underside and sill (near-only detail, hidden past 200 m)
    signed char wasN = mNoSh.smooth;
    if (mNoSh.smooth == SMOOTH_CRISP) mNoSh.smooth = SMOOTH_FLAT;
    mNoSh.quad(F.P(d0, floorY, 0), F.P(d0, floorY, -WALL_T), F.P(d0, dTop, -WALL_T), F.P(d0, dTop, 0), trim);
    mNoSh.quad(F.P(d1, floorY, 0), F.P(d1, floorY, -WALL_T), F.P(d1, dTop, -WALL_T), F.P(d1, dTop, 0), trim);
    mNoSh.quad(F.P(d0, dTop, 0), F.P(d1, dTop, 0), F.P(d1, dTop, -WALL_T), F.P(d0, dTop, -WALL_T), trim);
    mNoSh.quad(F.P(d0, floorY + 0.01f, 0), F.P(d1, floorY + 0.01f, 0), F.P(d1, floorY + 0.01f, -WALL_T), F.P(d0, floorY + 0.01f, -WALL_T), floorC);
    mNoSh.smooth = wasN;
}

// Victorian / Edwardian / Queen Anne street front: Pass 1 (layout, RNG draws, FrontInfo, zero mesh vertices).
static void victorianFrontPlan(World& w, float x0, float z0, float x1, float z1, int facing, int style,
                               float L0, int n, float top, Color side, Color roof, bool gable, RNG& hr, bool canEnter,
                               float maxStoopDepth, float sideStairMinH, FrontInfo& info, VicPlan& vp) {
    auto P = [&](float u, float y, float o) -> Vector3 {
        switch (facing) {
        case 0: return {u, y, z0 - o};
        case 1: return {u, y, z1 + o};
        case 2: return {x0 - o, y, u};
        default: return {x1 + o, y, u};
        }
    };
    float fu0 = facing < 2 ? x0 : z0, fu1 = facing < 2 ? x1 : z1, fw = fu1 - fu0;
    float depth = facing < 2 ? z1 - z0 : x1 - x0;
    auto ground = [&](float u) { Vector3 p = P(u, 0, 0); return w.terrain(p.x, p.z); };
    float gLow = std::min(ground(fu0), ground(fu1));
    bool sunset = style == BS_SUNSET, lady = style == BS_LADY;

    // paint scheme
    Color trim = TRIMS[hr.irange(0, 3)];
    if (hr.chance(lady ? 0.4f : 0.3f)) trim = DARK_TRIMS[hr.irange(0, 4)];
    if (fabsf(luma(trim) - luma(side)) < 40.f) trim = luma(side) > 150.f ? DARK_TRIMS[hr.irange(0, 4)] : TRIMS[1];
    Color doorC = DOORS[hr.irange(0, 5)];
    Color accent = lady ? withMat(mixC(doorC, trim, 0.15f), M_PLAIN) : trim;      // brackets, bay cap
    Color plinth = withMat(scaleC(mixC(side, col(118, 112, 104), 0.6f), 0.9f), M_PLAIN);
    Color shingle = withMat(jitterC(mixC(side, trim, 0.55f), hr, 0.05f), M_PLAIN);
    Color roofC = withMat(scaleC(roof, hr.range(0.85f, 1.2f)), M_ROOF);

    // layout: window columns (centers of the shader's cells) available on this facade
    int nc = 0;
    for (float c = (ceilf((fu0 + 0.75f) / CELL_W - 0.5f) + 0.5f) * CELL_W; c <= fu1 - 0.75f && nc < 8; c += CELL_W) vp.cs[nc++] = c;
    bool doorFirst = hr.chance(0.5f);
    float cDoor = nc ? vp.cs[doorFirst ? 0 : nc - 1] : (fu0 + fu1) * 0.5f;
    float cBay = nc ? vp.cs[doorFirst ? nc - 1 : 0] : cDoor;
    if (nc >= 3 && hr.chance(0.35f)) cBay = vp.cs[1];

    float top2 = L0 - 0.12f;                       // top of the raised plinth

    // bay window or turret
    float hw = std::min(1.6f, std::min(cBay - fu0 - 0.05f, fu1 - 0.05f - cBay));
    float fhw = std::min(0.78f, hw - 0.12f), D = 1.15f * (hw - fhw);
    int bayFloors = sunset ? 1 : std::min(2, n - 1);
    float by0 = sunset ? L0 + STOREY - 0.3f : top2;
    float by1 = sunset ? top - 0.35f : L0 + bayFloors * STOREY;
    bool turret = lady && hr.chance(0.35f) && fw > 9.f;
    bool hasBay = false;
    if (turret) {
        cBay = doorFirst ? fu1 - 1.45f : fu0 + 1.45f;
    } else if (hw > 0.85f && by1 > by0 + 2.f) {
        hasBay = true;
        // collision: the front panel plus most of the cheeks; solid to the ground unless the bay hovers (Sunset)
        info.bay = true;
        info.bayU0 = cBay - fhw - 0.3f; info.bayU1 = cBay + fhw + 0.3f; info.bayD = D;
        info.bayY0 = sunset ? by0 : gLow - 0.4f; info.bayY1 = by1;
    }

    // entry: stoop, door, surround
    {   // a door too close to the lot edge has no room for its side walls: move it one window column inward
        float mid = (fu0 + fu1) * 0.5f;
        if (canEnter && nc >= 3 && (cDoor - fu0 < DOOR_HW + WALL_T + 0.15f || fu1 - cDoor < DOOR_HW + WALL_T + 0.15f)) {
            float alt = cDoor + (cDoor < mid ? CELL_W : -CELL_W);
            if (fabsf(alt - cBay) > 2.4f) cDoor = alt;
        }
    }
    if (canEnter && (cDoor - fu0 < DOOR_HW + WALL_T + 0.15f || fu1 - cDoor < DOOR_HW + WALL_T + 0.15f) && fw >= 6.5f) {
        // a narrow lot with no window column to move to: centre the door, if that clears the bay window
        float mid = (fu0 + fu1) * 0.5f;
        if (fabsf(mid - cBay) > 2.6f || turret) cDoor = mid;
    }
    float gd = ground(cDoor), H = L0 - gd;
    info.cDoor = cDoor; info.gd = gd; info.H = H; info.trim = trim; info.doorC = doorC;
    bool inMargin = cDoor - DOOR_HW - 0.12f > fu0 + WALL_T && cDoor + DOOR_HW + 0.12f < fu1 - WALL_T;
    if (canEnter && !inMargin) w.wStat[0]++;
    else if (canEnter && H > 6.5f) w.wStat[1]++;
    else if (canEnter && H > 2.3f && fw < 7.4f) w.wStat[2]++;
    else if (canEnter && H > 2.3f) w.wStat[3]++;
    info.enter = canEnter && H <= 2.3f && inMargin;
    auto trySide = [&]() {
        bool doorLow = cDoor < (fu0 + fu1) * 0.5f;
        float uA = doorLow ? fu1 - 0.5f : fu0 + 0.5f;
        float uL = doorLow ? cDoor + 1.15f : cDoor - 1.15f;
        Vector3 sP = P(uA, 0, 0.7f), sQ = P(uA, 0, 2.2f);
        float gS = std::min(w.terrain(sP.x, sP.z), w.terrain(sQ.x, sQ.z));
        float run = fabsf(uA - uL);
        if (run < 3.5f || (L0 - std::min(L0 - 0.1f, gS + 0.3f)) / run > 0.72f) return false;
        float yS = std::min(L0 - 0.1f, gS + ROLL_UP - 0.03f);
        info.side = true;
        info.uA = uA; info.uL = uL; info.yStart = yS;
        info.lu0 = std::max(fu0 + 0.3f, cDoor - 1.15f);
        info.lu1 = std::min(fu1 - 0.3f, cDoor + 1.15f);
        return true;
    };
    if (!info.enter && canEnter && inMargin && H > sideStairMinH && H <= 6.5f && fw >= 7.4f && trySide()) info.enter = true;
    float doorY = L0;
    const float STOOP_MAX = 2.6f;
    if (!info.enter && H > STOOP_MAX && (sunset || turret || !trySide())) {
        doorY = std::max(ground(cDoor - 0.7f), ground(cDoor + 0.7f)) + 0.17f;
        H = doorY - gd;
    }
    info.doorY = doorY;
    if (!info.side && H > 0.1f) {
        info.ns = std::max(1, (int)ceilf(H / 0.22f));
        info.tread = std::min(0.32f, maxStoopDepth / info.ns);
    }

    Color gdoor{};
    if (sunset) gdoor = hr.chance(0.5f) ? col(226, 222, 212) : col(150, 118, 86);

    bool hasPediment = false, hasChimney = false;
    float chimneyU = 0;
    if (gable) {
    } else if (!sunset && hr.chance(0.5f)) {
        hasPediment = true;
    } else if (hr.chance(0.35f) && depth > 8.f) {
        hasChimney = true;
        chimneyU = fu0 + fw * hr.range(0.25f, 0.75f);
    }

    vp.x0 = x0; vp.z0 = z0; vp.x1 = x1; vp.z1 = z1;
    vp.L0 = L0; vp.top = top; vp.gLow = gLow; vp.cDoor = cDoor; vp.cBay = cBay;
    vp.hw = hw; vp.fhw = fhw; vp.D = D; vp.by0 = by0; vp.by1 = by1;
    vp.gd = gd; vp.H = H; vp.doorY = doorY; vp.tread = info.tread;
    vp.uA = info.uA; vp.uL = info.uL; vp.yStart = info.yStart; vp.lu0 = info.lu0; vp.lu1 = info.lu1;
    vp.chimneyU = chimneyU;
    vp.facing = facing; vp.nc = nc; vp.ns = info.ns;
    vp.sideC = side; vp.trim = trim; vp.doorC = doorC; vp.accent = accent;
    vp.plinth = plinth; vp.shingle = shingle; vp.roofC = roofC; vp.gdoor = gdoor;
    vp.sunset = sunset; vp.lady = lady; vp.doorFirst = doorFirst; vp.turret = turret;
    vp.hasBay = hasBay; vp.enter = info.enter; vp.side = info.side; vp.gable = gable;
    vp.hasPediment = hasPediment; vp.hasChimney = hasChimney;
}

// Close the underside too: the street camera often looks up under the trim.
static void projectingTrim(const Facade& f, float a, float b, float y, float depth, Color paint) {
    f.frontBox(a, b, y, y + 0.115f, depth, depth + 0.19f, paint);
    f.m.quad(f.P(a, y, depth), f.P(b, y, depth), f.P(b, y, depth + 0.19f),
             f.P(a, y, depth + 0.19f), scaleC(paint, 0.78f));
}

// Victorian / Edwardian / Queen Anne street front: Pass 2 (pure mesh emission, thread-safe per MeshBuilder).
// Main silhouettes (plinth, bay, turret, cornice, gable, chimney) go to `m` (LAYER_MAIN).
// Close-range 3D features (stoops, stairs, handrails) go to `mDet` (LAYER_DETAIL_STATIC).
// Flush facade trims (door panels, mail slots, projecting sills, brackets, corner boards) go to `mNoSh` (LAYER_DETAIL_NOSHADOW).
static void victorianFrontEmit(const World& w, MeshBuilder& m, MeshBuilder& mDet, MeshBuilder& mNoSh, const VicPlan& vp) {
    Facade F{m, vp.x0, vp.z0, vp.x1, vp.z1, vp.facing};
    Facade FD{mDet, vp.x0, vp.z0, vp.x1, vp.z1, vp.facing};
    Facade FN{mNoSh, vp.x0, vp.z0, vp.x1, vp.z1, vp.facing};
    float fu0 = vp.facing < 2 ? vp.x0 : vp.z0, fu1 = vp.facing < 2 ? vp.x1 : vp.z1, fw = fu1 - fu0;
    float depth = vp.facing < 2 ? vp.z1 - vp.z0 : vp.x1 - vp.x0;
    auto ground = [&](float u) { Vector3 p = F.P(u, 0, 0); return w.terrain(p.x, p.z); };
    Color glassC = col(50, 66, 84);
    float top2 = vp.L0 - 0.12f;

    // plinth (raised basement, 5 cm flush panel) -> near-only detail
    if (!vp.sunset) FN.panel(fu0, fu1, vp.gLow - 0.4f, top2, 0.05f, vp.plinth);

    // bay window or turret
    if (vp.turret) {
        float tr = 1.3f;
        Vector3 b = F.P(vp.cBay, vp.gLow - 0.4f, -0.35f);
        m.prism(b, 8, tr, tr, vp.top + 1.2f - b.y, vp.sideC, vp.sideC, 0.39f, false, 1.f);
        m.prism({b.x, vp.top + 1.2f, b.z}, 8, tr + 0.12f, tr + 0.12f, 0.25f, vp.trim, vp.trim, 0.39f, false, 1.f);
        m.prism({b.x, vp.top + 1.45f, b.z}, 8, tr + 0.2f, 0.f, 3.4f, vp.roofC, vp.roofC, 0.39f, true, 1.f);
    } else if (vp.hasBay) {
        bayWindow(F, vp.cBay, vp.hw, vp.fhw, vp.D, vp.gLow - 0.4f, vp.by0, vp.by1, vp.sideC, vp.plinth, vp.accent, vp.roofC, vp.sunset);
        // Match the shader's lower sash edge (27% of the floor height).
        // Keep the relief to the first two street-facing rows of the bay.
        float floor = vp.L0 + (vp.sunset ? STOREY : 0.f);
        for (int row = 0; row < 2 && floor + STOREY * 0.83f <= vp.by1; ++row, floor += STOREY)
            projectingTrim(FN, vp.cBay - vp.fhw, vp.cBay + vp.fhw, floor + STOREY * 0.27f - 0.115f, vp.D, vp.trim);
    }

    Color conc = col(188, 184, 176), concSide = col(158, 154, 146), rail = col(40, 44, 48, M_METAL);
    if (vp.side) {
        float rise = vp.L0 - vp.yStart, run = vp.uL - vp.uA;
        int ns = std::clamp((int)ceilf(rise / 0.19f), 2, 40);
        float yBase = vp.gLow - 1.5f;
        signed char was = mDet.smooth;
        if (mDet.smooth == SMOOTH_CRISP) mDet.smooth = SMOOTH_FLAT;
        Vector3 hub = FD.P(vp.uL, yBase, 1.4f);
        for (int i = 0; i < ns; i++) {
            float ua = vp.uA + run * i / ns, ub = vp.uA + run * (i + 1) / ns;
            float yTop = vp.yStart + rise * i / ns;
            float yPrev = i == 0 ? yBase : vp.yStart + rise * (i - 1) / ns;
            // tread (top) and riser (exposed step face)
            mDet.quad(FD.P(ua, yTop, 0), FD.P(ub, yTop, 0), FD.P(ub, yTop, 1.4f), FD.P(ua, yTop, 1.4f), conc);
            mDet.quad(FD.P(ua, yPrev, 0), FD.P(ua, yPrev, 1.4f), FD.P(ua, yTop, 1.4f), FD.P(ua, yTop, 0), concSide);
            // outer stringer face at o=1.4 as star-shaped fan from bottom-high corner (zero buried internal faces)
            Vector3 pT0 = FD.P(ua, yTop, 1.4f), pT1 = FD.P(ub, yTop, 1.4f), pB = FD.P(ua, yPrev, 1.4f);
            mDet.tri(hub, pT1, pT0, concSide);
            mDet.tri(hub, pT0, pB, concSide);
        }
        FD.frontBox(vp.lu0, vp.lu1, yBase, vp.L0, 0, 1.4f, concSide, false);
        mDet.quad(FD.P(vp.lu0, vp.L0, 0), FD.P(vp.lu1, vp.L0, 0), FD.P(vp.lu1, vp.L0, 1.4f), FD.P(vp.lu0, vp.L0, 1.4f), conc);
        mDet.smooth = was;
        mDet.beam(FD.P(vp.uA, vp.yStart + 0.95f, 1.3f), FD.P(vp.uL, vp.L0 + 0.95f, 1.3f), 0.06f, 0.06f, rail);
        mDet.beam(FD.P(vp.uL, vp.L0 + 0.95f, 1.3f), FD.P(vp.uL > vp.cDoor ? vp.lu1 : vp.lu0, vp.L0 + 0.95f, 1.3f), 0.06f, 0.06f, rail);
        for (int k = 0; k <= 5; k++) {
            float u = lerpf(vp.uA, vp.uL, k / 5.f), yy = lerpf(vp.yStart, vp.L0, k / 5.f);
            mDet.beam(FD.P(u, yy, 1.3f), FD.P(u, yy + 0.95f, 1.3f), 0.06f, 0.06f, rail, false);
        }
    } else if (vp.H > 0.1f) {
        Color stC = col(176, 172, 164);
        float u0 = vp.cDoor - 0.9f, u1 = vp.cDoor + 0.9f, yBase = vp.gd - 0.4f;
        signed char was = mDet.smooth;
        if (mDet.smooth == SMOOTH_CRISP) mDet.smooth = SMOOTH_FLAT;
        Vector3 hubL = FD.P(u0, yBase, 0), hubR = FD.P(u1, yBase, 0);
        for (int i = 1; i <= vp.ns; i++) {
            float yTop = vp.gd + vp.H * i / vp.ns;
            float yPrev = i == 1 ? yBase : vp.gd + vp.H * (i - 1) / vp.ns;
            float oFront = vp.tread * (vp.ns - i + 1);
            float oBack = vp.tread * (vp.ns - i);
            // tread and riser only (no buried overlap)
            mDet.quad(FD.P(u0, yTop, oBack), FD.P(u1, yTop, oBack), FD.P(u1, yTop, oFront), FD.P(u0, yTop, oFront), stC);
            mDet.quad(FD.P(u0, yPrev, oFront), FD.P(u1, yPrev, oFront), FD.P(u1, yTop, oFront), FD.P(u0, yTop, oFront), stC);
            // left and right side stringers as star-shaped fans from bottom-back corner (eliminates stacked z-fighting)
            mDet.tri(hubL, FD.P(u0, yTop, oBack), FD.P(u0, yTop, oFront), stC);
            mDet.tri(hubL, FD.P(u0, yTop, oFront), FD.P(u0, yPrev, oFront), stC);
            mDet.tri(hubR, FD.P(u1, yTop, oBack), FD.P(u1, yTop, oFront), stC);
            mDet.tri(hubR, FD.P(u1, yTop, oFront), FD.P(u1, yPrev, oFront), stC);
        }
        mDet.smooth = was;
    }
    if (vp.enter) {
        FN.panel(vp.cDoor - DOOR_HW - 0.18f, vp.cDoor - DOOR_HW, vp.L0, vp.L0 + OPEN_H + 0.35f, 0.07f, vp.trim);
        FN.panel(vp.cDoor + DOOR_HW, vp.cDoor + DOOR_HW + 0.18f, vp.L0, vp.L0 + OPEN_H + 0.35f, 0.07f, vp.trim);
        FN.panel(vp.cDoor - DOOR_HW - 0.18f, vp.cDoor + DOOR_HW + 0.18f, vp.L0 + OPEN_H, vp.L0 + OPEN_H + 0.35f, 0.07f, vp.trim);
        FN.panel(vp.cDoor - DOOR_HW - 0.1f, vp.cDoor + DOOR_HW + 0.1f, vp.L0 + OPEN_H + 0.05f, vp.L0 + OPEN_H + 0.3f, 0.09f, glassC);
        projectingTrim(FN, vp.cDoor - DOOR_HW - 0.22f, vp.cDoor + DOOR_HW + 0.22f,
                       vp.L0 + OPEN_H + 0.35f, 0.f, vp.accent);
    } else {
        float dh = vp.doorY < vp.L0 ? std::clamp(vp.L0 - 0.6f - vp.doorY, 2.1f, 2.5f) : 2.5f;
        FN.panel(vp.cDoor - 0.62f, vp.cDoor + 0.62f, vp.doorY, vp.doorY + dh + 0.45f, 0.07f, vp.trim);
        FN.panel(vp.cDoor - 0.46f, vp.cDoor + 0.46f, vp.doorY, vp.doorY + dh, 0.1f, vp.doorC);
        FN.panel(vp.cDoor - 0.46f, vp.cDoor + 0.46f, vp.doorY + dh + 0.08f, vp.doorY + dh + 0.35f, 0.1f, glassC);
        // Paired raised door panels and a brass mail slot below the transom.
        for (float u : {vp.cDoor - 0.19f, vp.cDoor + 0.19f}) {
            FN.panel(u - 0.15f, u + 0.15f, vp.doorY + 0.18f, vp.doorY + 0.85f, 0.12f, scaleC(vp.doorC, 0.66f));
            FN.panel(u - 0.15f, u + 0.15f, vp.doorY + 1.2f, vp.doorY + dh - 0.14f, 0.12f, scaleC(vp.doorC, 1.32f));
        }
        FN.panel(vp.cDoor - 0.16f, vp.cDoor + 0.16f, vp.doorY + 0.99f, vp.doorY + 1.065f, 0.13f, col(184, 141, 72, M_METAL));
    }

    if (vp.sunset) {
        float gc = vp.nc ? (vp.cDoor == vp.cs[0] ? vp.cs[vp.nc - 1] : vp.cs[0]) : fu0 + fw * 0.3f;
        float gw = std::min(1.25f, std::min(gc - fu0 - 0.05f, fu1 - 0.05f - gc));
        float gg = std::min(ground(gc - gw), ground(gc + gw)) - 0.3f;
        FN.panel(gc - gw, gc + gw, gg, vp.L0 + 2.4f, 0.08f, vp.gdoor);
        FN.panel(gc - gw, gc + gw, vp.L0 + 2.4f, vp.L0 + 3.05f, 0.08f, withMat(scaleC(vp.sideC, 1.0f), M_PLAIN));
        for (int k = 1; k <= 2; k++) {
            float yy = gg + (vp.L0 + 2.4f - gg) * k / 3.f;
            FN.panel(gc - gw, gc + gw, yy - 0.03f, yy + 0.03f, 0.1f, scaleC(vp.gdoor, 0.6f));
        }
    }

    // corner boards between neighbours
    FN.panel(fu0, fu0 + 0.2f, vp.gLow - 0.4f, vp.top, 0.05f, vp.trim);
    FN.panel(fu1 - 0.2f, fu1, vp.gLow - 0.4f, vp.top, 0.05f, vp.trim);

    // cornice with paired brackets between the windows (thin projecting trim -> near-only detail)
    if (vp.sunset) {
        FD.frontBox(fu0, fu1, vp.top - 0.35f, vp.top + 0.25f, 0, 0.3f, vp.trim);
    } else {
        FD.frontBox(fu0, fu1, vp.top - 0.4f, vp.top + 0.2f, 0, 0.55f, vp.trim);
        signed char was = mNoSh.smooth;
        if (mNoSh.smooth == SMOOTH_CRISP) mNoSh.smooth = SMOOTH_FLAT;
        for (int i = 0; i < vp.nc; i++)
            for (int s = -1; s <= 1; s += 2) {
                float bu = vp.cs[i] + s * 0.85f;
                if (bu < fu0 + 0.3f || bu > fu1 - 0.3f) continue;
                mNoSh.quad(FN.P(bu - 0.13f, vp.top - 0.4f, 0.1f), FN.P(bu + 0.13f, vp.top - 0.4f, 0.1f),
                           FN.P(bu + 0.05f, vp.top - 1.0f, 0.1f), FN.P(bu - 0.05f, vp.top - 1.0f, 0.1f), vp.trim);
            }
        mNoSh.smooth = was;
    }

    // roofline: front gable (Queen Anne / Stick) with bargeboards and attic window, or a pediment
    float um = (fu0 + fu1) * 0.5f;
    if (vp.gable) {
        float rise = fw * (vp.lady ? 0.4f : 0.3f);
        Color wall = vp.lady ? vp.shingle : withMat(vp.sideC, M_PLAIN);
        signed char was = m.smooth;
        if (m.smooth == SMOOTH_CRISP) m.smooth = SMOOTH_FLAT;
        m.gable(vp.x0, vp.x1, vp.z0, vp.z1, vp.top, rise, vp.facing < 2 ? 1 : 0, vp.roofC, wall);
        m.smooth = was;
        signed char wasN = mNoSh.smooth;
        if (mNoSh.smooth == SMOOTH_CRISP) mNoSh.smooth = SMOOTH_FLAT;
        for (int s = -1; s <= 1; s += 2) {
            float ue = s < 0 ? fu0 : fu1;
            mNoSh.quad(FN.P(ue, vp.top + 0.1f, 0.04f), FN.P(um, vp.top + rise, 0.04f), FN.P(um, vp.top + rise - 0.45f, 0.04f),
                       FN.P(ue, vp.top - 0.35f, 0.04f), vp.trim);
        }
        mNoSh.smooth = wasN;
        float ay0 = vp.top + rise * 0.2f, ay1 = vp.top + rise * 0.62f;
        FN.panel(um - 0.5f, um + 0.5f, ay0 - 0.1f, ay1 + 0.1f, 0.04f, vp.trim);
        FN.panel(um - 0.38f, um + 0.38f, ay0, ay1, 0.06f, glassC);
    } else if (vp.hasPediment) {
        FN.tri(um - 1.4f, vp.top + 0.2f, um + 1.4f, vp.top + 0.2f, um, vp.top + 1.15f, 0.06f, vp.trim);
        FN.tri(um - 0.85f, vp.top + 0.3f, um + 0.85f, vp.top + 0.3f, um, vp.top + 0.85f, 0.08f, scaleC(vp.sideC, 0.9f));
    } else if (vp.hasChimney) {
        F.box(vp.chimneyU - 0.45f, vp.chimneyU + 0.45f, vp.top - 0.2f, vp.top + 1.9f, -depth * 0.45f - 0.45f, -depth * 0.45f + 0.45f, col(146, 84, 68));
    }
}

void emitBuildingMesh(World& w, MeshBuilder& m, MeshBuilder* mDetPtr, MeshBuilder* mNoShPtr, const BuildingJob& j,
                      std::vector<Platform>* deferPlats, std::vector<Seat>* deferSeats) {
    MeshBuilder& mDet = mDetPtr ? *mDetPtr : m;
    MeshBuilder& mNoSh = mNoShPtr ? *mNoShPtr : m;
    if (j.victorian) victorianFrontEmit(w, m, mDet, mNoSh, j.vic);
    if (j.enter) {
        Color floorCol = j.shopKind != SHOP_NONE ? col(218, 206, 186, M_INTERIOR) : col(150, 108, 70, M_INTERIOR);
        shellMesh(m, mNoSh, j.x0, j.z0, j.x1, j.z1, j.base, j.top, j.facing, j.cDoor, j.L0, j.side, j.roof, 0.72f, j.trim, floorCol);
        Facade FD{mDet, j.x0, j.z0, j.x1, j.z1, j.facing};
        Vector3 la = FD.P(j.cDoor - DOOR_HW + 0.03f, j.L0, -WALL_T - 0.02f), lb = FD.P(j.cDoor - DOOR_HW + 0.03f, j.L0 + 2.5f, -WALL_T - 1.3f);
        signed char was = mDet.smooth;
        if (mDet.smooth == SMOOTH_CRISP) mDet.smooth = SMOOTH_FLAT;
        mDet.quad(la, FD.P(j.cDoor - DOOR_HW + 0.03f, j.L0, -WALL_T - 1.3f), lb, FD.P(j.cDoor - DOOR_HW + 0.03f, j.L0 + 2.5f, -WALL_T - 0.02f),
                  withMat(j.doorC, M_INTERIOR));
        mDet.smooth = was;
    } else {
        m.box({j.x0, j.base, j.z0}, {j.x1, j.top, j.z1}, j.side, j.roof, 0.72f);
    }
    if (j.facing < 0) return;

    float fu0 = (j.facing < 2) ? j.x0 : j.z0, fu1 = (j.facing < 2) ? j.x1 : j.z1;
    if (j.hasShop) {
        ShopfrontSpec sp;
        sp.x0 = j.x0; sp.z0 = j.z0; sp.x1 = j.x1; sp.z1 = j.z1;
        sp.facing = j.facing; sp.maxTopY = j.top;
        sp.hasOpenDoor = j.shopKind != SHOP_NONE;
        sp.openDoorU = j.cDoor; sp.openDoorY = j.L0;
        sp.openShopKind = j.shopKind;
        sp.deferPlats = deferPlats; sp.deferSeats = deferSeats;
        sp.detailM = &mDet; sp.noShadowM = &mNoSh;
        addShopfront(w, m, sp);
        if (!j.rowhouse) {
            Facade F{m, j.x0, j.z0, j.x1, j.z1, j.facing};
            RNG br(hashu((int)(j.x0 * 8), (int)(j.z0 * 8), 91 + j.facing));
            float len = fu1 - fu0;
            struct Ad { const char *brand, *tag; Color bg, fg; };
            static const Ad ADS[] = {
                {"ZOOMCO", "FASTER EVERY DAY", col(230, 60, 50), col(255, 255, 255)}, {"FOGBREW", "COFFEE FOR THE FOG", col(40, 90, 70), col(250, 240, 210)},
                {"BAYWAVE", "STREAM THE BAY", col(30, 80, 170), col(255, 255, 255)}, {"SKYBANK", "BANK ON THE SKY", col(20, 40, 90), col(255, 215, 90)},
                {"GOLDEN FIZZ", "TASTE THE SUN", col(240, 170, 30), col(120, 30, 20)}, {"HAPPY TACO", "TACOS TACOS TACOS", col(210, 60, 120), col(255, 245, 200)},
                {"SUNSET MOTORS", "DRIVE THE COAST", col(30, 30, 36), col(250, 120, 60)}, {"TECHNOVA", "BUILD WHATS NEXT", col(90, 50, 190), col(210, 240, 255)},
                {"ORCA AIR", "FLY THE PACIFIC", col(20, 130, 150), col(255, 255, 255)}, {"CABLE FIT", "MOVE YOUR CITY", col(235, 235, 230), col(200, 40, 40)}};
            if (len >= 15.f && br.chance(j.style == BS_MIDRISE ? 0.4f : 0.2f)) {
                const Ad& ad = ADS[br.irange(0, 9)];
                float w2 = std::min(14.f, len - 5.f), h2 = 5.5f, yb = j.top + 2.4f, u = fu0 + len * br.range(0.35f, 0.65f);
                float ua = u - w2 * 0.5f, ub = u + w2 * 0.5f;
                Color metal = col(70, 74, 80, M_METAL);
                F.box(ua + 1.0f, ua + 1.4f, j.top, yb, -1.5f, -1.1f, metal);
                F.box(ub - 1.4f, ub - 1.0f, j.top, yb, -1.5f, -1.1f, metal);
                F.box(ua, ub, yb, yb + h2, -1.3f, -0.95f, metal);
                Color bg = ad.bg; bg.a = M_EMISSIVE;
                F.panel(ua + 0.2f, ub - 0.2f, yb + 0.2f, yb + h2 - 0.2f, -0.9f, bg);
                Color fg = ad.fg; fg.a = M_EMISSIVE;
                float tw = w2 - 1.6f;
                facadeText(w, F, ad.brand, u, yb + h2 * 0.5f, -0.88f, 1.7f, tw, fg);
                facadeText(w, F, ad.tag, u, yb + 0.7f, -0.88f, 0.6f, tw, fg);
                Color bar = scaleC(ad.fg, 0.9f); bar.a = M_EMISSIVE;
                F.panel(ua + 0.5f, ub - 0.5f, yb + h2 - 0.75f, yb + h2 - 0.55f, -0.88f, bar);
            }
        }
        Facade{m, j.x0, j.z0, j.x1, j.z1, j.facing}.frontBox(fu0, fu1, j.top - 0.65f, j.top, 0, 0.45f, scaleC(j.side, 0.9f));
    }
    if (j.roofKind == 1) {
        m.prism({j.roofCx, j.top, j.roofCz}, 8, 1.8f, 1.8f, 3.2f, col(120, 90, 60, M_WOOD), col(90, 70, 50, M_WOOD));
        m.prism({j.roofCx, j.top + 3.2f, j.roofCz}, 8, 1.9f, 0.2f, 1.0f, col(90, 70, 50, M_ROOF), col(90, 70, 50, M_ROOF));
    } else if (j.roofKind == 2) {
        // Twin rooftop condensers, visible above neighbouring lots on steep streets.
        float x = j.roofCx, z = j.roofCz;
        unsigned unit = hashu((int)floorf(x), (int)floorf(z), 37);
        float y = j.top + ((unit & 1) ? 1.8f : 1.15f);
        Color casing = (unit & 2) ? col(158, 160, 158, M_METAL) : col(165, 151, 131, M_METAL);
        Color vent = col(52, 60, 65, M_METAL);
        mDet.box({x - 2, j.top, z - 1.5f}, {x + 2, y, z + 1.5f}, casing);
        for (float cx : {x - 0.95f, x + 0.95f}) {
            mDet.prism({cx, y, z}, 10, 0.81f, 0.76f, 0.14f, casing, vent);
            mDet.prism({cx, y + 0.14f, z}, 6, 0.18f, 0.18f, 0.05f, vent, casing);
        }
        for (int side : {-1, 1}) {
            Facade grille{mNoSh, x - 2, z - 1.5f, x + 2, z + 1.5f, side < 0 ? 0 : 1};
            for (int row = 0; row < ((unit & 1) ? 5 : 3); ++row) {
                float h = y - .50f - row * .23f;
                grille.panel(x - 1.72f, x + 1.72f, h, h + 0.14f, 0.025f, vent);
            }
        }
    }
}

static bool isCommercialCorridorFace(float x0, float z0, float x1, float z1, int style, int facing) {
    if (facing < 0) return false;
    float cx = (x0 + x1) * 0.5f, cz = (z0 + z1) * 0.5f;
    float stU = facing == 0 ? z0 - BLOCK_INSET : facing == 1 ? z1 + BLOCK_INSET
              : facing == 2 ? x0 - BLOCK_INSET : x1 + BLOCK_INSET;
    // North Beach commercial corridors: Grant Ave (gx 19), Stockton/Washington Sq (gx 20), Union (gz 2), Columbus/Broadway (gz 3)
    if (style == BS_ROWHOUSE && inNorthBeachDistrict(cx, cz)) {
        if (facing >= 2) return fabsf(stU - gx(19)) < 4.5f || fabsf(stU - gx(20)) < 4.5f;
        return fabsf(stU - gz(2)) < 4.5f || fabsf(stU - gz(3)) < 4.5f;
    }
    // The Mission commercial corridors: Valencia St (gx 14), Mission St (gx 15), 16th St (gz 17), 24th St (gz 19)
    if (style == BS_MISSION && inMissionDistrict(cx, cz)) {
        if (facing >= 2) return fabsf(stU - gx(14)) < 4.5f || fabsf(stU - gx(15)) < 4.5f;
        return fabsf(stU - gz(17)) < 4.5f || fabsf(stU - gz(19)) < 4.5f;
    }
    return false;
}

void World::addBuilding(float x0, float z0, float x1, float z1, float height, Color side, Color roof, int style,
                        int facing, RNG& r) {
    roof = withMat(roof, M_ROOF);
    float h00 = terrain(x0, z0), h10 = terrain(x1, z0), h01 = terrain(x0, z1), h11 = terrain(x1, z1);
    float hmin = std::min(std::min(h00, h10), std::min(h01, h11));
    float hmax = std::max(std::max(h00, h10), std::max(h01, h11));
    float base = hmin - 1.5f, top = hmax + height;
    bool rowhouse = style == BS_ROWHOUSE || style == BS_MISSION || style == BS_OAK || style == BS_LADY || style == BS_SUNSET;
    bool corridorShop = rowhouse && isCommercialCorridorFace(x0, z0, x1, z1, style, facing);
    bool hasShop = facing >= 0 && (corridorShop || (!rowhouse && (style == BS_MIDRISE || style == BS_WHARF || style == BS_OAK_DOWNTOWN)));
    float L0 = 0;
    int nFloors = 0;
    float lotTmax = -1e9f;
    bool lotBigEnough = false;
    if (rowhouse && !corridorShop && facing >= 0) {
        // Snap the roofline to whole storeys above an entry floor a little over street level, and pick the
        // window-row phase so the shader's floor lines coincide with it.
        float gMid;
        switch (facing) {
        case 0: gMid = (h00 + h10) * 0.5f; break;
        case 1: gMid = (h01 + h11) * 0.5f; break;
        case 2: gMid = (h00 + h01) * 0.5f; break;
        default: gMid = (h10 + h11) * 0.5f; break;
        }
        float minE = style == BS_SUNSET ? 0.1f : style == BS_OAK ? 0.6f : 1.0f;
        int phase = 0;
        L0 = 1e9f;
        for (int p = 0; p < 4; p++) {
            float o = 0.825f * p, y = o + STOREY * ceilf((gMid + minE - o) / STOREY);
            if (y < L0) { L0 = y; phase = p; }
        }
        {   // hillside houses sit higher on their lots, like real ones with a tall flight of steps: lift the floor line
            // (in window-row quarter steps) until it clears the ground under the whole footprint
            float depthH = facing < 2 ? z1 - z0 : x1 - x0, widthH = facing < 2 ? x1 - x0 : z1 - z0;
            if (depthH >= 9.f && widthH >= 6.5f) {
                lotBigEnough = true;
                for (int a = 0; a <= 4; a++)
                    for (int b = 0; b <= 4; b++)
                        lotTmax = std::max(lotTmax, terrain(lerpf(x0 + WALL_T, x1 - WALL_T, a / 4.f), lerpf(z0 + WALL_T, z1 - WALL_T, b / 4.f)));
                for (int guard = 0; lotTmax > L0 - 0.1f && guard < 8; guard++) { L0 += 0.825f; phase = (phase + 1) & 3; }
            }
        }
        nFloors = std::clamp((int)roundf((hmax + height - L0) / STOREY), 2, style == BS_SUNSET ? 3 : 4);
        if (L0 + nFloors * STOREY < hmax + 4.f) nFloors = (int)ceilf((hmax + 4.f - L0) / STOREY);
        top = L0 + nFloors * STOREY;
        if (side.a == M_HOUSE) side.a = HOUSE_MATS[phase];
    }
    auto facadeP = [&](float u, float y, float o) -> Vector3 {
        switch (facing) {
        case 0: return {u, y, z0 - o};
        case 1: return {u, y, z1 + o};
        case 2: return {x0 - o, y, u};
        default: return {x1 + o, y, u};
        }
    };
    FrontInfo fi;
    VicPlan vp{};
    bool victorian = rowhouse && !corridorShop && facing >= 0;
    bool gable = false;
    RNG hr(hashu((int)(x0 * 8), (int)(z0 * 8), 31));
    if (rowhouse && facing >= 0) {
        // Preserve global RNG stream even on mixed-use commercial corridor buildings
        gable = style == BS_LADY || (style != BS_SUNSET && r.chance(0.3f));
    }
    if (victorian) {
        // a house is enterable if its floor sits above the ground under the whole footprint
        bool canEnter = lotBigEnough && lotTmax <= L0 - 0.1f;
        if (!canEnter) houseTooSteep++;
        bool narrowFrontage = (facing < 2 && x0 >= gx(16) && x1 <= gx(17) && fabsf((facing == 0 ? z0 : z1) - LOMBARD_ZC) < 12.f);
        victorianFrontPlan(*this, x0, z0, x1, z1, facing, style, L0, nFloors, top, side, roof, gable, hr, canEnter,
                           narrowFrontage ? 1.40f : 3.0f, narrowFrontage ? 1.1f : 2.3f, fi, vp);
        rowhouseCount++;
        if (canEnter && !fi.enter) houseTooHigh++;
    }
    // Select ground-floor cafes, bakeries, bookstores, record shops, and skate shops on flat/gentle commercial lots
    // get open doorways and lazy enterable 3D commercial interiors (near-zero memory!).
    ShopKind shopKind = SHOP_NONE;
    if (hasShop && !victorian) {
        float fw = facing < 2 ? x1 - x0 : z1 - z0;
        float dep = facing < 2 ? z1 - z0 : x1 - x0;
        float fu0 = facing < 2 ? x0 : z0, fu1 = facing < 2 ? x1 : z1;
        uint32_t sh = hashu((int)(x0 * 8), (int)(z0 * 8), 511 + facing);
        ShopDistrict sd = shopDistrictAt((x0 + x1) * 0.5f, (z0 + z1) * 0.5f);
        uint32_t prob = (sd == SD_NORTH_BEACH || sd == SD_MISSION || sd == SD_CHINATOWN || sd == SD_MENLO) ? 145u : 92u;
        if (fw >= 7.0f && fw <= 24.f && dep >= 10.f && dep <= 32.f && (sh & 0xFFu) < prob) {
            float cDoor = fu0 + std::clamp(fw < 11.f ? fw * 0.28f : 1.55f, DOOR_HW + WALL_T + 0.55f, fw - DOOR_HW - WALL_T - 0.55f);
            if (cDoor - DOOR_HW - 0.20f > fu0 + WALL_T && cDoor + DOOR_HW + 0.20f < fu1 - WALL_T) {
                float sTmin = 1e9f, sTmax = -1e9f;
                for (int a = 0; a <= 4; a++)
                    for (int b = 0; b <= 4; b++) {
                        float t = terrain(lerpf(x0 + WALL_T, x1 - WALL_T, a / 4.f), lerpf(z0 + WALL_T, z1 - WALL_T, b / 4.f));
                        sTmin = std::min(sTmin, t); sTmax = std::max(sTmax, t);
                    }
                Vector3 pd0 = facadeP(cDoor, 0, 0.4f), pd1 = facadeP(cDoor, 0, 1.4f), pd2 = facadeP(cDoor, 0, 3.2f);
                float gDoor = terrain(pd0.x, pd0.z), gOut = terrain(pd1.x, pd1.z), gFar = terrain(pd2.x, pd2.z);
                float sFloor = std::max(sTmax + 0.06f, gDoor + 0.04f);
                if (sTmin >= 1.2f && gDoor >= 1.2f && sTmax - sTmin <= 0.75f &&
                    sFloor - gDoor <= 0.28f && fabsf(gDoor - gOut) <= 0.28f && fabsf(gDoor - gFar) <= 0.45f &&
                    sFloor + CEIL_H + 0.75f <= top) {
                    static constexpr ShopKind KINDS[5] = {SHOP_CAFE, SHOP_BAKERY, SHOP_BOOKSTORE, SHOP_RECORD, SHOP_SKATE};
                    shopKind = KINDS[(sh >> 8) % 5u];
                    L0 = sFloor;
                    fi.enter = true;
                    fi.cDoor = cDoor;
                    fi.gd = gDoor;
                    fi.doorY = sFloor;
                    fi.trim = col(46, 48, 54);
                    fi.doorC = col(64, 52, 44);
                }
            }
        }
    }
    // remember each step box, so sidewalk walkers can go round the front of it instead of through it
    Vector2 toStreet = facing == 0 ? Vector2{0, -1} : facing == 1 ? Vector2{0, 1} : facing == 2 ? Vector2{-1, 0} : Vector2{1, 0};
    auto addStoopBox = [&](float sx0, float sx1, float sz0, float sz1) {
        this->addStoop(sx0, sx1, sz0, sz1, toStreet);
    };
    auto addDoorWaySeg = [&](Vector2 p0, Vector2 p1) {
        Vector4 seg = {p0.x, p0.y, p1.x, p1.y};
        int n = std::max(2, (int)(Vector2Distance(p0, p1) / 4.f) + 1);
        for (int k = 0; k <= n; k++) {
            float px = lerpf(seg.x, seg.z, (float)k / n), pz = lerpf(seg.y, seg.w, (float)k / n);
            doorWays.emplace((int)floorf(px / 16.f) * 4096 + (int)floorf(pz / 16.f), seg);
        }
    };
    // collision for the front steps and a clear way to them (no trees, lamps or parked cars in front)
    auto frontStairs = [&]() {
        Vector3 po = facadeP(fi.cDoor, 0, fi.side ? 0.8f : fi.ns * fi.tread + 0.7f), pi = facadeP(fi.cDoor, 0, -1.6f), pf = facadeP(fi.uA, 0, 0.7f);
        Vector2 doorOut = {po.x, po.z}, doorIn = {pi.x, pi.z}, foot = {pf.x, pf.z};
        if (fi.side) {   // collision for the flight along the front and its landing
            float ulo = std::min(fi.uA, fi.uL), uhi = std::max(fi.uA, fi.uL);
            Vector3 a = facadeP(ulo, 0, 0), b = facadeP(uhi, 0, 1.4f);
            float h0 = fi.uA < fi.uL ? fi.yStart : fi.doorY, h1 = fi.uA < fi.uL ? fi.doorY : fi.yStart;
            addPlat({std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.z, b.z), std::max(a.z, b.z), h0, h1, fi.yStart - 2.f, (uint8_t)(facing < 2 ? 0 : 1), PK_PROP});
            addStoopBox(std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.z, b.z), std::max(a.z, b.z));
            Vector3 la = facadeP(fi.lu0, 0, 0), lb = facadeP(fi.lu1, 0, 1.4f);
            addPlat({std::min(la.x, lb.x), std::max(la.x, lb.x), std::min(la.z, lb.z), std::max(la.z, lb.z), fi.doorY, fi.doorY, fi.gd - 2.f, 0, PK_PROP});
            addStoopBox(std::min(la.x, lb.x), std::max(la.x, lb.x), std::min(la.z, lb.z), std::max(la.z, lb.z));
        } else {   // collision for the front steps: a flat top step, then a smooth ramp down to the street so you roll up
            // instead of bouncing off each tread (it follows the front edges of the drawn steps)
            float W2 = fi.ns * fi.tread;
            // the far end of the ramp meets the street wherever the street actually is there, a short step up from it
            Vector3 farP = facadeP(fi.cDoor, 0, W2 + 0.4f), farQ = facadeP(fi.cDoor, 0, W2);
            // (under ROLL_UP: a rolling board rides onto it like a curb)
            float yFar = std::min(fi.doorY - 0.05f, std::min(terrain(farP.x, farP.z), terrain(farQ.x, farQ.z)) + ROLL_UP - 0.03f);
            auto stepPlat = [&](float dep0, float dep1, float yNear, float yFar2) {
                Vector3 a = facadeP(fi.cDoor - 0.9f, 0, dep0), b = facadeP(fi.cDoor + 0.9f, 0, dep1);
                float x0s = std::min(a.x, b.x), x1s = std::max(a.x, b.x), z0s = std::min(a.z, b.z), z1s = std::max(a.z, b.z);
                float base2 = fi.gd - 0.4f;
                addStoopBox(x0s, x1s, z0s, z1s);
                switch (facing) { // wall side is the near end
                case 0: addPlat({x0s, x1s, z0s, z1s, yFar2, yNear, base2, 1, PK_PROP}); break;
                case 1: addPlat({x0s, x1s, z0s, z1s, yNear, yFar2, base2, 1, PK_PROP}); break;
                case 2: addPlat({x0s, x1s, z0s, z1s, yFar2, yNear, base2, 0, PK_PROP}); break;
                default: addPlat({x0s, x1s, z0s, z1s, yNear, yFar2, base2, 0, PK_PROP}); break;
                }
            };
            if (fi.ns >= 2) {
                stepPlat(0, std::min(fi.tread, W2), fi.doorY, fi.doorY);
                stepPlat(fi.tread, W2, fi.doorY, yFar);
            } else if (fi.ns == 1) {
                stepPlat(0, W2, fi.doorY, yFar);   // a single step (up to ~22 cm): its tread slopes down to a curb-sized lip
            }
        }
        if (fi.ns >= 1 || fi.side) {   // keep trees, lamps and parked cars off the way to the door
            Vector2 out = Vector2Normalize({doorOut.x - doorIn.x, doorOut.y - doorIn.y});
            Vector2 from = fi.side ? foot : doorOut;
            addDoorWaySeg({from.x - out.x * 3.6f, from.y - out.y * 3.6f}, {from.x + out.x * 8.f, from.y + out.y * 8.f}); // steps and the way to them
            if (fi.side) addDoorWaySeg(foot, doorOut); // along the flight to the landing
        }
    };
    if (fi.enter && shopKind != SHOP_NONE) {
        House h{x0, z0, x1, z1, L0, facing, {}, {}};
        Vector3 po = facadeP(fi.cDoor, 0, 0.85f), pi = facadeP(fi.cDoor, 0, -1.6f);
        h.doorOut = {po.x, po.z};
        h.doorIn = {pi.x, pi.z};
        h.sideStair = false;
        h.shopKind = shopKind;
        h.route[0] = h.doorOut;
        h.route[1] = h.doorIn;
        h.nRoute = 2;
        addHouse(h, {-1, base, top, fi.cDoor, hr});
        addPlat({x0, x1, z0, z1, top, top, L0 + CEIL_H, 0, PK_BUILDING}); // upper storeys above the shop
        // Smooth curb-sized threshold ramp when shop floor sits slightly above the sidewalk
        if (L0 > fi.gd + 0.03f) {
            Vector3 ra = facadeP(fi.cDoor - DOOR_HW - 0.15f, 0, 0.f), rb = facadeP(fi.cDoor + DOOR_HW + 0.15f, 0, 0.72f);
            float rx0 = std::min(ra.x, rb.x), rx1 = std::max(ra.x, rb.x), rz0 = std::min(ra.z, rb.z), rz1 = std::max(ra.z, rb.z);
            Vector3 farP = facadeP(fi.cDoor, 0, 0.75f);
            float yFar = std::min(L0 - 0.02f, terrain(farP.x, farP.z) + ROLL_UP - 0.04f);
            float rBase = fi.gd - 0.4f;
            switch (facing) {
            case 0: addPlat({rx0, rx1, rz0, rz1, yFar, L0, rBase, 1, PK_PROP}); break;
            case 1: addPlat({rx0, rx1, rz0, rz1, L0, yFar, rBase, 1, PK_PROP}); break;
            case 2: addPlat({rx0, rx1, rz0, rz1, yFar, L0, rBase, 0, PK_PROP}); break;
            default: addPlat({rx0, rx1, rz0, rz1, L0, yFar, rBase, 0, PK_PROP}); break;
            }
        }
        // Keep street furniture, parked cars, trees, lamps, and cafe tables clear of the open shop doorway
        Vector2 out = Vector2Normalize({h.doorOut.x - h.doorIn.x, h.doorOut.y - h.doorIn.y});
        addDoorWaySeg({h.doorOut.x - out.x * 3.6f, h.doorOut.y - out.y * 3.6f},
                      {h.doorOut.x + out.x * 8.f, h.doorOut.y + out.y * 8.f});
    } else if (fi.enter) {
        House h{x0, z0, x1, z1, L0, facing, {}, {}};
        Vector3 po = facadeP(fi.cDoor, 0, fi.side ? 0.8f : fi.ns * fi.tread + 0.7f), pi = facadeP(fi.cDoor, 0, -1.6f);
        h.doorOut = {po.x, po.z};
        h.doorIn = {pi.x, pi.z};
        h.sideStair = fi.side;
        if (fi.side) {
            Vector3 pre = facadeP(fi.uA, 0, 3.4f), foot = facadeP(fi.uA, 0, 0.7f);
            h.route[0] = {pre.x, pre.z};
            h.route[1] = {foot.x, foot.z};
            h.route[2] = h.doorOut;
            h.route[3] = h.doorIn;
            h.nRoute = 4;
        } else {
            h.route[0] = h.doorOut;
            h.route[1] = h.doorIn;
            h.nRoute = 2;
        }
        addHouse(h, {-1, base, top, fi.cDoor, hr});   // room mesh and interior collision are built lazily
        addPlat({x0, x1, z0, z1, top, top, L0 + CEIL_H, 0, PK_BUILDING}); // upper storeys above the ground floor
        frontStairs();
    } else {
        addPlat({x0, x1, z0, z1, top, top, base, 0, PK_BUILDING});
        if (victorian) frontStairs();
    }
    if (victorian && fi.bay) {
        // the bay sticks out of the facade: a thin collision box over its footprint (not over the doorway, steps or
        // the flight along the front, if one of them is beside it), and sidewalk walkers go round it
        auto overlaps = [&](float a0, float a1) { return fi.bayU0 < a1 && fi.bayU1 > a0; };
        bool clear = !overlaps(fi.cDoor - DOOR_HW - 1.1f, fi.cDoor + DOOR_HW + 1.1f);
        if (fi.side) clear = clear && !overlaps(std::min(fi.uA, fi.uL) - 0.3f, std::max(fi.uA, fi.uL) + 0.3f) &&
                             !overlaps(fi.lu0 - 0.3f, fi.lu1 + 0.3f);
        if (clear) {
            Vector3 a = facadeP(fi.bayU0, 0, 0), b = facadeP(fi.bayU1, 0, fi.bayD);
            float bx0 = std::min(a.x, b.x), bx1 = std::max(a.x, b.x), bz0 = std::min(a.z, b.z), bz1 = std::max(a.z, b.z);
            addPlat({bx0, bx1, bz0, bz1, fi.bayY1, fi.bayY1, fi.bayY0, 0, PK_BUILDING});
            if (style != BS_SUNSET) addStoopBox(bx0, bx1, bz0, bz1);
            bayBoxes++; bayPlats.push_back({(int)plats.size() - 1, toStreet});
        }
    }

    uint8_t roofKind = 0;
    float roofCx = 0, roofCz = 0;
    if (facing >= 0 && (style == BS_MIDRISE || style == BS_OAK_DOWNTOWN) && r.chance(0.5f)) {
        roofCx = lerpf(x0, x1, r.range(0.3f, 0.7f));
        roofCz = lerpf(z0, z1, r.range(0.3f, 0.7f));
        roofKind = r.chance(0.5f) ? 1 : 2;
    }

    BuildingJob bj{x0, z0, x1, z1, base, top, L0, fi.cDoor, roofCx, roofCz,
                   side, roof, fi.trim, fi.doorC, style, facing, roofKind, shopKind,
                   rowhouse, victorian, fi.enter, hasShop, vp};
    size_t estimate = victorian ? 200 : (hasShop ? 220 : 30);
    if (roofKind == 2) estimate += 116;
    if (!cityBatchBuilding(*this, (x0 + x1) / 2, (z0 + z1) / 2, bj, estimate)) {
        emitBuildingMesh(*this, mb((x0 + x1) / 2, (z0 + z1) / 2), nullptr, nullptr, bj, nullptr, nullptr);
    }
}

static bool lotOK(const World& w, float x0, float z0, float x1, float z1) {
    if (!w.inPlay(x0, z0) || !w.inPlay(x1, z1)) return false;
    const float mkR2 = sq(MK_HALF + 3.f);
    for (int k = 0; k < 9; k++) {
        float x = lerpf(x0, x1, (k % 3) * 0.5f), z = lerpf(z0, z1, (k / 3) * 0.5f);
        float rs;
        if (z > 800 && w.railDistance(x, z, &rs) < 16) return false; // Caltrain right of way
        if (w.terrain(x, z) < 1.2f) return false;
        if (w.zoneFlags(x, z, true) & Z_NOBUILD) return false;
        if (distToSeg2DSq(x, z, MK_AX, MK_AZ, MK_BX, MK_BZ) < mkR2) return false;
    }
    return true;
}

void World::buildBlocks(const Grid& g, bool oakland) {
    if (!oakland) {
        plats.reserve(plats.size() + 200000);
        houses.reserve(houses.size() + 16000);
        interiorSrc.reserve(interiorSrc.size() + 16000);
        stoops.reserve(65536);
        doorWays.reserve(131072);
        treeCells.reserve(8192);
    }
    beginCityBatch();
    RNG r(oakland ? 777 : 1234);
    float inset = oakland ? 10.5f : BLOCK_INSET;
    for (int j = 0; j + 1 < g.nj; j++)
        for (int i = 0; i + 1 < g.ni; i++) {
            Vector2 a = g.node(i, j), b = g.node(i + 1, j + 1);
            // need at least one street touching this block
            bool road = g.edge(i, j, 0) || g.edge(i, j, 2) || g.edge(i + 1, j, 2) || g.edge(i, j + 1, 0);
            if (!road) continue;
            float bx0 = a.x + inset, bz0 = a.y + inset, bx1 = b.x - inset, bz1 = b.y - inset;
            float cx = (bx0 + bx1) / 2, cz = (bz0 + bz1) / 2;
            int style = buildStyleAt(cx, cz);
            if (oakland && style != BS_OAK_DOWNTOWN) style = BS_OAK;

            if (style == BS_TOWERS || style == BS_OAK_DOWNTOWN) {
                int nx = r.irange(1, 3), nz = r.irange(1, 3);
                float lw = (bx1 - bx0) / nx, lz = (bz1 - bz0) / nz;
                for (int u = 0; u < nx; u++)
                    for (int v = 0; v < nz; v++) {
                        float x0 = bx0 + u * lw + 1.5f, x1 = bx0 + (u + 1) * lw - 1.5f;
                        float z0 = bz0 + v * lz + 1.5f, z1 = bz0 + (v + 1) * lz - 1.5f;
                        if (!lotOK(*this, x0, z0, x1, z1)) continue;
                        float maxH;
                        if (style == BS_OAK_DOWNTOWN) maxH = 30 + 70 * expf(-(sq(cx - 4380) + sq(cz + 60)) / sq(200));
                        else maxH = 45 + 140 * expf(-(sq(cx - 1050) + sq(cz + 200)) / sq(420));
                        float H = maxH * r.range(0.35f, 1.0f) * (nx * nz > 4 ? 0.7f : 1.0f);
                        uint8_t shopMask = 0;
                        if (v == 0) shopMask |= (1u << 0);
                        if (v == nz - 1) shopMask |= (1u << 1);
                        if (u == 0) shopMask |= (1u << 2);
                        if (u == nx - 1) shopMask |= (1u << 3);
                        addTower(x0, z0, x1, z1, H, r, shopMask);
                        float towerTop = terrain((x0 + x1) * 0.5f, (z0 + z1) * 0.5f) + H;
                        auto qShop = [&](int fc) {
                            if (!cityBatchShop(*this, x0, z0, x1, z1, towerTop, fc)) {
                                ShopfrontSpec sp;
                                sp.x0 = x0; sp.z0 = z0; sp.x1 = x1; sp.z1 = z1; sp.facing = fc;
                                addShopfront(*this, mb((x0 + x1) / 2, (z0 + z1) / 2), sp);
                            }
                        };
                        if (shopMask & (1u << 0)) qShop(0);
                        if (shopMask & (1u << 1)) qShop(1);
                        if (shopMask & (1u << 2)) qShop(2);
                        if (shopMask & (1u << 3)) qShop(3);
                    }
                continue;
            }

            // perimeter lots around the block
            float wMin = 7, wMax = 10.5f, dMin = 18, dMax = 22, hMin = 9, hMax = 14;
            const Color* pal = PASTEL;
            int npal = 12;
            switch (style) {
            case BS_MIDRISE: wMin = 14; wMax = 26; dMin = 26; dMax = 36; hMin = 14; hMax = 40; pal = STONE; npal = 8; break;
            case BS_WHARF: wMin = 14; wMax = 28; dMin = 24; dMax = 30; hMin = 6; hMax = 11; pal = STONE; npal = 8; break;
            case BS_SUNSET: wMin = 7.5f; wMax = 10; dMin = 17; dMax = 19; hMin = 6.5f; hMax = 9; break;
            case BS_MISSION: pal = MISSION_C; npal = 8; hMin = 8; hMax = 13; break;
            case BS_OAK: wMin = 9; wMax = 16; dMin = 16; dMax = 22; hMin = 6; hMax = 11; break;
            default: break;
            }
            float depth = r.range(dMin, dMax);
            for (int side = 0; side < 4; side++) {
                float s0, s1;
                if (side < 2) { s0 = bx0; s1 = bx1; }
                else { s0 = bz0 + depth; s1 = bz1 - depth; }
                float s = s0;
                while (s < s1 - 3) {
                    float w = r.range(wMin, wMax);
                    if (s1 - (s + w) < wMin * 0.7f) w = s1 - s;
                    float x0, x1, z0, z1;
                    switch (side) {
                    case 0: x0 = s; x1 = s + w; z0 = bz0; z1 = bz0 + depth; break;
                    case 1: x0 = s; x1 = s + w; z0 = bz1 - depth; z1 = bz1; break;
                    case 2: x0 = bx0; x1 = bx0 + depth; z0 = s; z1 = s + w; break;
                    default: x0 = bx1 - depth; x1 = bx1; z0 = s; z1 = s + w; break;
                    }
                    s += w;
                    if (!lotOK(*this, x0, z0, x1, z1)) continue;
                    Color c = pal[r.irange(0, npal - 1)];
                    c = jitterC(c, r, 0.05f);
                    c.a = (style == BS_MIDRISE && r.chance(0.5f)) ? M_OFFICE : M_HOUSE;
                    Color roof = (style == BS_MIDRISE || style == BS_WHARF) ? col(120, 118, 115) : col(92, 88, 86);
                    float h = r.range(hMin, hMax);
                    addBuilding(x0 + 0.05f, z0 + 0.05f, x1 - 0.05f, z1 - 0.05f, h, c, roof, style, side, r);
                }
            }
            // backyard trees
            if (style != BS_MIDRISE && style != BS_WHARF) {
                int nt = r.irange(0, 3);
                for (int t = 0; t < nt; t++) {
                    float x = r.range(bx0 + depth + 4, bx1 - depth - 4), z = r.range(bz0 + depth + 4, bz1 - depth - 4);
                    if (lotOK(*this, x - 1, z - 1, x + 1, z + 1)) addTree(x, z, r.chance(0.3f) ? 1 : 0, r.range(0.8f, 1.2f), r, false);
                }
                for (int t = 0; t < 2; t++) { // garden: bushes and a flower bed
                    float x = r.range(bx0 + depth + 3, bx1 - depth - 3), z = r.range(bz0 + depth + 3, bz1 - depth - 3);
                    if (!lotOK(*this, x - 1.5f, z - 1.5f, x + 1.5f, z + 1.5f)) continue;
                    if (r.chance(0.5f)) addShrub(x, z, r.range(0.9f, 1.4f), r, r.chance(0.5f));
                    else addFlowerBed(x - 1.2f, z - 0.8f, x + 1.2f, z + 0.8f, 14, r);
                }
            }
        }
    endCityBatch(*this);
}

