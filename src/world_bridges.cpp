// Bridges (Golden Gate, Bay Bridge) and shared bridge deck/cable builders.
#include "world_internal.h"
#include "models.h"

void Path::finish() {
    cum.assign(p.size(), 0.f);
    for (size_t i = 1; i < p.size(); i++) cum[i] = cum[i - 1] + Vector2Distance(p[i - 1], p[i]);
    len = cum.empty() ? 0 : cum.back();
}

Vector2 Path::at(float s, Vector2* dir) const {
    s = clampf(s, 0, len);
    size_t k = 1;
    while (k + 1 < p.size() && cum[k] < s) k++;
    float seg = cum[k] - cum[k - 1];
    float t = seg > 0 ? (s - cum[k - 1]) / seg : 0;
    if (dir) *dir = Vector2Normalize(Vector2Subtract(p[k], p[k - 1]));
    return Vector2Lerp(p[k - 1], p[k], t);
}

float World::deckHeightAt(const std::vector<Vector2>& prof, float s) const {
    for (size_t k = 0; k + 1 < prof.size(); k++) {
        float a = prof[k].x, b = prof[k + 1].x;
        if ((s - a) * (s - b) <= 0) return lerpf(prof[k].y, prof[k + 1].y, (s - a) / (b - a));
    }
    return fabsf(s - prof.front().x) < fabsf(s - prof.back().x) ? prof.front().y : prof.back().y;
}

// Build a bridge deck from a height profile (s, h) along an axis.
void World::deckSegments(int axis, float center, float halfW, const std::vector<Vector2>& prof, Color sideCol,
                         Color railCol, const char* railName, int key) {
    Color road = C_ASPHALT, walk = col(150, 148, 144, M_GROUND), stripe = col(230, 230, 225, M_GROUND);
    MeshBuilder& m = mbKey(key);
    auto P = [&](float s, float lat, float y) { return axis == 0 ? V3(s, y, center + lat) : V3(center + lat, y, s); };
    for (size_t k = 0; k + 1 < prof.size(); k++) {
        float s0 = prof[k].x, s1 = prof[k + 1].x, h0 = prof[k].y, h1 = prof[k + 1].y;
        float lo = std::min(s0, s1), hi = std::max(s0, s1);
        float hlo = s0 < s1 ? h0 : h1, hhi = s0 < s1 ? h1 : h0;
        Platform deck, r1, r2;
        if (axis == 0) {
            deck = {lo, hi, center - halfW, center + halfW, hlo, hhi, std::min(h0, h1) - 7, 0, PK_DECK};
            r1 = {lo, hi, center - halfW - 0.4f, center - halfW + 0.05f, hlo + 1.15f, hhi + 1.15f, std::min(h0, h1) - 2, 0, PK_RAILING};
            r2 = {lo, hi, center + halfW - 0.05f, center + halfW + 0.4f, hlo + 1.15f, hhi + 1.15f, std::min(h0, h1) - 2, 0, PK_RAILING};
        } else {
            deck = {center - halfW, center + halfW, lo, hi, hlo, hhi, std::min(h0, h1) - 7, 1, PK_DECK};
            r1 = {center - halfW - 0.4f, center - halfW + 0.05f, lo, hi, hlo + 1.15f, hhi + 1.15f, std::min(h0, h1) - 2, 1, PK_RAILING};
            r2 = {center + halfW - 0.05f, center + halfW + 0.4f, lo, hi, hlo + 1.15f, hhi + 1.15f, std::min(h0, h1) - 2, 1, PK_RAILING};
        }
        addPlat(deck);
        addPlat(r1);
        addPlat(r2);
        float rl = halfW - 0.18f;
        rails.push_back({P(s0, -rl, h0 + 1.15f), P(s1, -rl, h1 + 1.15f), railName});
        rails.push_back({P(s0, rl, h0 + 1.15f), P(s1, rl, h1 + 1.15f), railName});
        // visual sub-segments
        int n = std::max(1, (int)(fabsf(s1 - s0) / 20.f));
        for (int i = 0; i < n; i++) {
            float a = lerpf(s0, s1, (float)i / n), b = lerpf(s0, s1, (float)(i + 1) / n);
            float ya = lerpf(h0, h1, (float)i / n), yb = lerpf(h0, h1, (float)(i + 1) / n);
            m.quad(P(a, -halfW + 3, ya), P(b, -halfW + 3, yb), P(b, halfW - 3, yb), P(a, halfW - 3, ya), road);
            m.quad(P(a, -halfW, ya + 0.12f), P(b, -halfW, yb + 0.12f), P(b, -halfW + 3, yb + 0.12f), P(a, -halfW + 3, ya + 0.12f), walk);
            m.quad(P(a, halfW - 3, ya + 0.12f), P(b, halfW - 3, yb + 0.12f), P(b, halfW, yb + 0.12f), P(a, halfW, ya + 0.12f), walk);
            // sides (truss / girder) and underside
            for (int sd = -1; sd <= 1; sd += 2)
                m.quad(P(a, sd * halfW, ya + 0.12f), P(b, sd * halfW, yb + 0.12f), P(b, sd * halfW, yb - 6), P(a, sd * halfW, ya - 6), sideCol);
            m.quad(P(a, -halfW, ya - 6), P(b, -halfW, yb - 6), P(b, halfW, yb - 6), P(a, halfW, ya - 6), scaleC(sideCol, 0.7f));
            // lane dashes
            for (float lat = -(halfW - 3) + (halfW - 3) / 3; lat < halfW - 3.01f; lat += (halfW - 3) / 3) {
                if (fabsf(lat) < 0.5f) continue;
                float c = (a + b) / 2, yc = (ya + yb) / 2;
                m.quad(P(c - 2, lat - 0.08f, yc + 0.02f), P(c + 2, lat - 0.08f, yc + 0.02f), P(c + 2, lat + 0.08f, yc + 0.02f),
                       P(c - 2, lat + 0.08f, yc + 0.02f), stripe);
            }
            // railings
            for (int sd = -1; sd <= 1; sd += 2) {
                m.beam(P(a, sd * rl, ya + 1.15f), P(b, sd * rl, yb + 1.15f), 0.12f, 0.12f, railCol);
                m.beam(P(a, sd * rl, ya + 0.6f), P(b, sd * rl, yb + 0.6f), 0.06f, 0.06f, railCol);
                for (int q = 0; q < 4; q++) {
                    float s = lerpf(a, b, q / 4.f), y = lerpf(ya, yb, q / 4.f);
                    m.beam(P(s, sd * rl, y + 0.1f), P(s, sd * rl, y + 1.15f), 0.08f, 0.08f, railCol);
                }
            }
            // lamps
            if (i % 3 == 0)
                for (int sd = -1; sd <= 1; sd += 2) {
                    Vector3 base = P(a, sd * (halfW - 0.6f), ya + 0.1f);
                    m.beam(base, {base.x, base.y + 5.5f, base.z}, 0.15f, 0.15f, railCol);
                    m.box({base.x - 0.3f, base.y + 5.3f, base.z - 0.3f}, {base.x + 0.3f, base.y + 5.7f, base.z + 0.3f},
                          col(255, 215, 150, M_EMISSIVE));
                    lamps.push_back({base.x, base.y + 5.1f, base.z});
                }
        }
    }
}

// parabolic cable between two points with a sag
template <class DeckFn>
static void cable(MeshBuilder& m, Vector3 a, Vector3 b, float sag, float thick, Color c, MeshBuilder* susp,
                  DeckFn&& deck, int axis, float lat, Color sc, World* aer = nullptr, float step = 15.f) {
    float L = axis == 0 ? fabsf(b.x - a.x) : fabsf(b.z - a.z);
    int n = std::max(2, (int)(L / step));
    Vector3 prev = a;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / n;
        Vector3 p = Vector3Lerp(a, b, t);
        p.y -= 4 * sag * t * (1 - t);
        m.beam(prev, p, thick, thick, c);
        if (aer) aer->addAerial(prev, p, thick * 0.5f);   // for the seaplane only: a skater never meets a cable
        if (susp && i < n) {
            float s = axis == 0 ? p.x : p.z;
            float dy = deck(s);
            if (p.y - dy > 1.5f) {
                Vector3 bot = axis == 0 ? V3(p.x, dy + 0.1f, lat) : V3(lat, dy + 0.1f, p.z);
                susp->beam(bot, p, 0.14f, 0.14f, sc);
                if (aer) aer->addAerial(bot, p, 0.07f);
            }
        }
        prev = p;
    }
}

// a bridge pier: drawn always, and solid where it stands in the water so boats can't pass through it (#63);
// the ones on land stay mesh-only, as before, so nothing that drives or walks there changes
void World::addBridgePier(MeshBuilder& m, float x0, float z0, float x1, float z1, float lo, float hi, Color c) {
    m.box({x0, lo, z0}, {x1, hi, z1}, c, c, 0.8f);
    if (terrain((x0 + x1) / 2, (z0 + z1) / 2) < 0.05f) addPlat({x0, x1, z0, z1, hi, hi, lo, 0, PK_BUILDING});
}

void World::buildGoldenGate() {
    const float X = -1100, HW = 14;
    Color orange = col(192, 58, 40, M_METAL), conc = col(160, 158, 152);
    // approach road through the Presidio, as wide as the deck it runs onto: its 22 m roadway and lane dashes, and its
    // sidewalks (raised as on the deck) from just north of the street it leaves. It lies on the ground, which is graded
    // level from side to side over its last stretch (rawHeight), so every lane and both sidewalks meet the deck's end
    // flush. The deck starts only 0.05 m over the ground, so a board rolling off it onto the hill doesn't take off over
    // the drop, and the road (0.08 m up, as everywhere) comes down to that over its last 10 m
    {
        const float RW = HW - 3, ZEND = -960, WALK0 = gz(4) - 9;   // (the cross street is 7 m wide each side of gz(4))
        Color walk = col(150, 148, 144, M_GROUND), stripe = col(230, 230, 225, M_GROUND);
        auto T = [&](float l, float z, float off) {
            return V3(X + l, terrain(X + l, z) + off - 0.03f * smooth01(ZEND + 10, ZEND, z), z);
        };
        for (float z0 = gz(4); z0 > ZEND + 0.01f; z0 -= 5) {
            float z1 = std::max(z0 - 5, ZEND);
            MeshBuilder& m = mb(X, z0);
            for (int q = 0; q < 8; q++) {   // strips narrow enough to follow the ground triangles where it isn't level
                float l0 = -RW + q * RW / 4, l1 = l0 + RW / 4;
                m.quad(T(l0, z0, 0.08f), T(l1, z0, 0.08f), T(l1, z1, 0.08f), T(l0, z1, 0.08f), C_ASPHALT);
            }
            if (z0 > WALK0 + 0.01f) continue;
            for (int sd = -1; sd <= 1; sd += 2) {
                float li = sd * RW, lo = sd * HW;
                m.quad(T(li, z0, 0.2f), T(lo, z0, 0.2f), T(lo, z1, 0.2f), T(li, z1, 0.2f), walk);
                m.quad(T(li, z0, 0.08f), T(li, z0, 0.2f), T(li, z1, 0.2f), T(li, z1, 0.08f), walk);   // curb
                m.quad(T(lo, z0, -0.1f), T(lo, z0, 0.2f), T(lo, z1, 0.2f), T(lo, z1, -0.1f), walk);
            }
        }
        // lane dashes in line with the deck's, every 20 m
        for (float c = ZEND + 10; c < WALK0 - 10; c += 20)
            for (float lat = -RW + RW / 3; lat < RW - 0.01f; lat += RW / 3) {
                if (fabsf(lat) < 0.5f) continue;
                mb(X, c).quad(T(lat - 0.08f, c + 2, 0.1f), T(lat + 0.08f, c + 2, 0.1f), T(lat + 0.08f, c - 2, 0.1f),
                              T(lat - 0.08f, c - 2, 0.1f), stripe);
            }
    }
    // each end is 0.05 m over the ground: the road runs onto it in the city, and in Marin it is just under the Vista Point
    // plaza's paving (0.06 m up). A board rolling off it doesn't take off over the drop, as it did off 0.1 m
    std::vector<Vector2> gg = {{-960, terrain(X, -960) + 0.05f}, {-1100, 30}, {-1700, 36}, {-2300, 30}, {-2410, terrain(X, -2410) + 0.05f}};
    auto ggDeck = [&](float s) { return deckHeightAt(gg, s); };
    deckSegments(1, X, HW, gg, orange, orange, "Golden Gate Railing", 900001);
    MeshBuilder& m = mbKey(900002);
    // towers
    for (float tz : {-1250.f, -2130.f}) {
        m.box({X - 30, -10, tz - 14}, {X + 30, 5, tz + 14}, conc, conc, 0.8f);
        // the whole concrete base is solid (not just its two ends), so boats can't run through between the legs (#63)
        addPlat({X - 30, X + 30, tz - 14, tz + 14, 5, 5, -10, 0, PK_BUILDING});
        for (int sd = -1; sd <= 1; sd += 2) {
            float lx = X + sd * 19.5f;
            m.box({lx - 4.5f, 5, tz - 5.5f}, {lx + 4.5f, 85, tz + 5.5f}, orange, orange, 0.85f);
            m.box({lx - 3.8f, 85, tz - 4.6f}, {lx + 3.8f, 152, tz + 4.6f}, orange, orange, 1.f);
            m.box({lx - 4.6f, 30, tz - 5.6f}, {lx + 4.6f, 31, tz + 5.6f}, scaleC(orange, 0.85f)); // banding
            addPlat({lx - 4.5f, lx + 4.5f, tz - 5.5f, tz + 5.5f, 152, 152, -10, 0, PK_BUILDING});
            m.box({lx - 0.8f, 152, tz - 0.8f}, {lx + 0.8f, 154, tz + 0.8f}, col(255, 30, 20, M_EMISSIVE));
        }
        for (float py : {22.f, 78.f, 108.f, 134.f, 148.f}) {
            float hgt = py > 140 ? 6 : 4.5f;
            m.box({X - 15.5f, py, tz - 4.0f}, {X + 15.5f, py + hgt, tz + 4.0f}, orange, orange, 0.9f);
            for (float dz : {-2.f, 2.f}) addAerial({X - 15.5f, py + hgt / 2, tz + dz}, {X + 15.5f, py + hgt / 2, tz + dz}, hgt / 2);   // the plane flies between the legs
        }
    }
    // main cables and suspenders
    MeshBuilder& cm = mbKey(900003);
    for (int sd = -1; sd <= 1; sd += 2) {
        float cx = X + sd * 15.0f;
        Vector3 sAnchor = {cx, ggDeck(-1045) + 4, -1045}, t1 = {cx, 150, -1250}, t2 = {cx, 150, -2130};
        Vector3 nAnchor = {cx, ggDeck(-2330) + 4, -2330};
        cable(cm, sAnchor, t1, 10, 0.9f, orange, &cm, ggDeck, 1, cx, orange, this);
        cable(cm, t1, t2, 110, 0.9f, orange, &cm, ggDeck, 1, cx, orange, this);
        cable(cm, t2, nAnchor, 10, 0.9f, orange, &cm, ggDeck, 1, cx, orange, this);
    }
    // anchorages
    for (float az : {-1045.f, -2330.f}) {
        float y = ggDeck(az);
        // both blocks are solid (#136); they start 0.5 m clear of the deck's side (X +- 14, railing and sidewalk). Each
        // goes 5 m below the lowest ground under it, so it doesn't hang over the hill's drop, and a board can't ride beneath
        for (int sd = -1; sd <= 1; sd += 2) {
            float x0 = sd < 0 ? X - 22 : X + 14.5f, x1 = sd < 0 ? X - 14.5f : X + 22, lo = 1e9f;
            for (float tx : {x0, x1})
                for (float tz : {az - 12, az, az + 12}) lo = std::min(lo, terrain(tx, tz) - 5);
            m.box({x0, lo, az - 12}, {x1, y + 4, az + 12}, conc, conc, 0.8f);
            addPlat({x0, x1, az - 12, az + 12, y + 4, y + 4, lo, 0, PK_BUILDING});
        }
    }
    // piers under the approach spans
    for (float z = -1060; z > -1240; z -= 45) {
        float y = ggDeck(z);
        for (int sd = -1; sd <= 1; sd += 2)
            addBridgePier(m, X + sd * 10 - 2, z - 2, X + sd * 10 + 2, z + 2, terrain(X, z) - 2, y - 6, orange);
    }
    for (float z = -2150; z > -2320; z -= 45) {
        float y = ggDeck(z);
        for (int sd = -1; sd <= 1; sd += 2)
            addBridgePier(m, X + sd * 10 - 2, z - 2, X + sd * 10 + 2, z + 2, std::min(terrain(X, z), 0.f) - 2, y - 6, orange);
    }
    // Vista Point plaza on the Marin side
    {
        float y = terrain(X, -2410);
        MeshBuilder& v = mb(X, -2410);
        // the paving goes round the deck's last 35 m rather than over it, and on from its end
        groundPad(*this, X - 45, -2445, X - HW, -2375, 0.06f, C_PLAZA);
        groundPad(*this, X + HW, -2445, X + 45, -2375, 0.06f, C_PLAZA);
        groundPad(*this, X - HW, -2445, X + HW, -2410, 0.06f, C_PLAZA);
        RNG r(31);
        for (int k = 0; k < 8; k++) {
            float px = X + 22 + (k % 4) * 5, pz = -2430 + (k / 4) * 9;
            Color c = randomCarColor(r);
            addCarToMesh(v, CT_SEDAN, c, {px, terrain(px, pz) + 0.06f, pz}, PI / 2, 0);
            addPlat({px - 0.92f, px + 0.92f, pz - 2.25f, pz + 2.25f, terrain(px, pz) + 1.4f, terrain(px, pz) + 1.4f, y - 1, 0, PK_CAR});
        }
        // the overlook rail along the plaza's south edge, in two pieces either side of the bridge road and its
        // sidewalks (X +- 14), so cars, walkers and skaters coming off the bridge pass between them
        addRailObj({X - 42, y + 1.0f, -2377}, {X - 17, y + 1.0f, -2377}, "Vista Point Rail");
        addRailObj({X + 17, y + 1.0f, -2377}, {X + 42, y + 1.0f, -2377}, "Vista Point Rail");
    }
    // cars U-turn at the city end 23 m short of the street the approach meets (gz(4)), the loop (9 m outer lane) clear
    // of its cross traffic rather than out across it, where the two waited on each other for minutes (#47)
    Path P;
    P.p = {{X, gz(4) - 23}, {X, -2410}};
    P.onDeck = true;
    P.finish();
    carPaths.push_back(P);
    carPathLanes.push_back(3);
    carPathKind.push_back(0);
    for (int sd = -1; sd <= 1; sd += 2) {
        Path W;
        W.p = {{X + sd * 12.5f, -990}, {X + sd * 12.5f, -2390}};
        W.onDeck = true;
        W.spacing = 8.0f;
        W.finish();
        pedPaths.push_back(W);
    }
}

void World::buildBayBridge() {
    const float Z = 335, HW = 15;
    Color steel = col(172, 178, 184, M_METAL), conc = col(150, 150, 146), white = col(236, 236, 232, M_METAL);
    Color lights = col(214, 220, 232, M_EMISSIVE);
    std::vector<Vector2> bb = {{1265, terrain(1265, Z) + 0.1f}, {1460, 35}, {1925, 40}, {2450, 36}, {2800, 36}, {3050, 38}, {3600, 22},
                               {4080, terrain(4080, Z) + 0.1f}};
    auto bbDeck = [&](float s) { return deckHeightAt(bb, s); };
    deckSegments(0, Z, HW, bb, scaleC(steel, 0.8f), withMat(conc, M_METAL), "Bay Bridge Railing", 900011);
    MeshBuilder& m = mbKey(900012);
    MeshBuilder& cm = mbKey(900013);
    // western suspension spans
    float towers[] = {1580, 1820, 2030, 2270};
    for (float tx : towers) {
        m.box({tx - 10, -10, Z - 28}, {tx + 10, 4, Z + 28}, conc, conc, 0.8f);
        addPlat({tx - 10, tx + 10, Z - 28, Z + 28, 4, 4, -10, 0, PK_BUILDING});   // the base in the water (#63)
        for (int sd = -1; sd <= 1; sd += 2) {
            float lz = Z + sd * 19.5f;
            m.box({tx - 3.5f, 4, lz - 3.5f}, {tx + 3.5f, 142, lz + 3.5f}, steel, steel, 0.85f);
            addPlat({tx - 3.5f, tx + 3.5f, lz - 3.5f, lz + 3.5f, 142, 142, -10, 0, PK_BUILDING});
            m.box({tx - 0.6f, 142, lz - 0.6f}, {tx + 0.6f, 144, lz + 0.6f}, col(255, 30, 20, M_EMISSIVE));
        }
        for (float y : {20.f, 60.f, 95.f, 125.f, 138.f}) {
            m.box({tx - 2.5f, y, Z - 16}, {tx + 2.5f, y + 3.5f, Z + 16}, steel, steel, 0.9f);
            addAerial({tx, y + 1.75f, Z - 16}, {tx, y + 1.75f, Z + 16}, 1.75f);
        }
        for (float y0 : {60.f, 95.f}) { // X bracing
            m.beam({tx, y0 + 3.5f, Z - 16}, {tx, y0 + 33, Z + 16}, 1.2f, 1.2f, steel);
            m.beam({tx, y0 + 3.5f, Z + 16}, {tx, y0 + 33, Z - 16}, 1.2f, 1.2f, steel);
            addAerial({tx, y0 + 3.5f, Z - 16}, {tx, y0 + 33, Z + 16}, 0.6f);
            addAerial({tx, y0 + 3.5f, Z + 16}, {tx, y0 + 33, Z - 16}, 0.6f);
        }
    }
    // center anchorage + end anchorages
    for (float ax : {1460.f, 1925.f, 2450.f}) {
        float y = bbDeck(ax);
        float top = ax == 1925 ? y + 22 : y + 5;
        m.box({ax - 20, -10, Z - 25}, {ax + 20, y - 6, Z + 25}, conc, conc, 0.8f);
        addPlat({ax - 20, ax + 20, Z - 25, Z + 25, y - 6, y - 6, -10, 0, PK_BUILDING});   // solid down to the water (#63)
        for (int sd = -1; sd <= 1; sd += 2)
            m.box({ax - 20, y - 6, sd > 0 ? Z + 15.5f : Z - 25}, {ax + 20, top, sd > 0 ? Z + 25 : Z - 15.5f}, conc, conc, 0.85f);
    }
    for (int sd = -1; sd <= 1; sd += 2) {
        float cz = Z + sd * 16.0f;
        auto C = [&](float x, float y) { return V3(x, y, cz); };
        cable(cm, C(1460, bbDeck(1460) + 5), C(1580, 140), 6, 0.8f, steel, &cm, bbDeck, 0, cz, lights, this);
        cable(cm, C(1580, 140), C(1820, 140), 95, 0.8f, steel, &cm, bbDeck, 0, cz, lights, this);
        cable(cm, C(1820, 140), C(1925, bbDeck(1925) + 22), 6, 0.8f, steel, &cm, bbDeck, 0, cz, lights, this);
        cable(cm, C(1925, bbDeck(1925) + 22), C(2030, 140), 6, 0.8f, steel, &cm, bbDeck, 0, cz, lights, this);
        cable(cm, C(2030, 140), C(2270, 140), 95, 0.8f, steel, &cm, bbDeck, 0, cz, lights, this);
        cable(cm, C(2270, 140), C(2450, bbDeck(2450) + 5), 8, 0.8f, steel, &cm, bbDeck, 0, cz, lights, this);
    }
    // eastern self-anchored span: one white tower
    {
        float tx = 3050;
        m.box({tx - 12, -10, Z - 30}, {tx + 12, 4, Z + 30}, conc, conc, 0.8f);
        addPlat({tx - 12, tx + 12, Z - 30, Z + 30, 4, 4, -10, 0, PK_BUILDING});
        for (int sd = -1; sd <= 1; sd += 2) {
            float lz = Z + sd * 19.0f;
            m.box({tx - 3.0f, 4, lz - 3.0f}, {tx + 3.0f, 160, lz + 3.0f}, white, white, 0.9f);
            addPlat({tx - 3, tx + 3, lz - 3, lz + 3, 160, 160, -10, 0, PK_BUILDING});
            for (float y : {50.f, 100.f, 150.f}) {
                m.box({tx - 2, y, Z - 19}, {tx + 2, y + 2.5f, Z + 19}, white, white, 0.9f);
                if (sd > 0) addAerial({tx, y + 1.25f, Z - 19}, {tx, y + 1.25f, Z + 19}, 1.25f);
            }
            float cz = Z + sd * 16.0f;
            cable(cm, V3(2860, bbDeck(2860) + 1, cz), V3(tx, 158, cz), -25, 0.9f, white, &cm, bbDeck, 0, cz, white, this);
            cable(cm, V3(tx, 158, cz), V3(3330, bbDeck(3330) + 1, cz), -25, 0.9f, white, &cm, bbDeck, 0, cz, white, this);
        }
    }
    // piers
    for (float x = 1320; x < 4040; x += 60) {
        if (x > 2440 && x < 2810) continue; // over Yerba Buena Island
        bool near = false;
        for (float tx : towers) near |= fabsf(x - tx) < 25;
        if (fabsf(x - 1925) < 30 || fabsf(x - 1460) < 30 || fabsf(x - 3050) < 30) near = true;
        if (near) continue;
        float y = bbDeck(x);
        float g = std::min(terrain(x, Z), 0.f) - 2;
        for (int sd = -1; sd <= 1; sd += 2)
            addBridgePier(m, x - 2, Z + sd * 9 - 2, x + 2, Z + sd * 9 + 2, g, y - 6, conc);
    }
    Path P;
    // cars U-turn at the city end up on the approach ramp, the loop (9.5 m outer lane) clear of the Embarcadero
    // roadway (x < 1272), rather than out across its cross traffic; the same at the Oakland end, short of the street
    // the bridge comes down onto (x > 4073), where they held each other up for minutes (#47)
    P.p = {{1288, Z}, {4056, Z}};
    P.onDeck = true;
    P.finish();
    carPaths.push_back(P);
    carPathLanes.push_back(3);
    carPathKind.push_back(0);
}

