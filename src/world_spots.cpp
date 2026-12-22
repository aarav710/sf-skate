// Skate spots (ramps, ledges, stairs, plazas) and Alcatraz Island.
#include "world_internal.h"

// ---------------------------------------------------------------- skate spots
void World::addRamp(float x0, float z0, float x1, float z1, float rise, int axis, bool up, bool coping) {
    float y = terrain((x0 + x1) / 2, (z0 + z1) / 2);
    float lo = y, hi = y + rise;
    Platform p{x0, x1, z0, z1, up ? lo : hi, up ? hi : lo, y - 0.4f, (uint8_t)axis, PK_PROP};
    addPlat(p);
    mb((x0 + x1) / 2, (z0 + z1) / 2).slab(x0, x1, z0, z1, p.h0, p.h1, axis, y - 0.4f, col(184, 152, 112, M_GROUND), col(120, 120, 124));
    // coping rail on the high edge (not where the ramp butts against a deck or box: there it's a seam in a flat top)
    if (!coping) return;
    if (axis == 0) {
        float ex = up ? x1 : x0;
        rails.push_back({{ex, hi, z0 + 0.1f}, {ex, hi, z1 - 0.1f}, "Coping"});
    } else {
        float ez = up ? z1 : z0;
        rails.push_back({{x0 + 0.1f, hi, ez}, {x1 - 0.1f, hi, ez}, "Coping"});
    }
}

void World::addLedge(float x0, float z0, float x1, float z1, float h, Color c) {
    float y = terrain((x0 + x1) / 2, (z0 + z1) / 2);
    addBox(x0, z0, x1, z1, y - 0.3f, y + h, PK_PROP, c, scaleC(c, 1.05f), 0.85f);
    if (x1 - x0 > z1 - z0) {
        rails.push_back({{x0, y + h, z0 + 0.04f}, {x1, y + h, z0 + 0.04f}, "Ledge"});
        rails.push_back({{x0, y + h, z1 - 0.04f}, {x1, y + h, z1 - 0.04f}, "Ledge"});
    } else {
        rails.push_back({{x0 + 0.04f, y + h, z0}, {x0 + 0.04f, y + h, z1}, "Ledge"});
        rails.push_back({{x1 - 0.04f, y + h, z0}, {x1 - 0.04f, y + h, z1}, "Ledge"});
    }
}

// Stairs going DOWN in direction dir (0 +x, 1 -x, 2 +z, 3 -z) from a raised level `drop` above ground.
void World::addStairs(float x0, float z0, float x1, float z1, float drop, int steps, int dir, bool handrails) {
    float y = terrain((x0 + x1) / 2, (z0 + z1) / 2);
    Color stone = col(186, 180, 170);
    for (int k = 0; k < steps; k++) {
        float t0 = (float)k / steps, t1 = (float)(k + 1) / steps;
        float top = y + drop * (steps - k) / (steps + 1);
        float a0, a1, b0, b1;
        if (dir < 2) {
            float s0 = dir == 0 ? lerpf(x0, x1, t0) : lerpf(x1, x0, t1), s1 = dir == 0 ? lerpf(x0, x1, t1) : lerpf(x1, x0, t0);
            a0 = s0; a1 = s1; b0 = z0; b1 = z1;
        } else {
            float s0 = dir == 2 ? lerpf(z0, z1, t0) : lerpf(z1, z0, t1), s1 = dir == 2 ? lerpf(z0, z1, t1) : lerpf(z1, z0, t0);
            a0 = x0; a1 = x1; b0 = s0; b1 = s1;
        }
        addBox(a0, b0, a1, b1, y - 0.3f, top, PK_PROP, stone, stone, 0.9f);
    }
    if (handrails) {
        float hr = 0.95f;
        if (dir >= 2) {
            float zt = dir == 2 ? z0 : z1, zb = dir == 2 ? z1 : z0;
            for (float x : {x0 + 0.4f, x1 - 0.4f})
                addRailObj({x, y + drop + hr, zt}, {x, y + hr * 0.6f, zb + (dir == 2 ? 1.5f : -1.5f)}, "Handrail");
        } else {
            float xt = dir == 0 ? x0 : x1, xb = dir == 0 ? x1 : x0;
            for (float z : {z0 + 0.4f, z1 - 0.4f})
                addRailObj({xt, y + drop + hr, z}, {xb + (dir == 0 ? 1.5f : -1.5f), y + hr * 0.6f, z}, "Handrail");
        }
    }
}

void World::buildSkateSpots() {
    Color conc = col(182, 178, 170), gran = col(150, 146, 142);
    // --- Embarcadero Plaza ("EMB"), the classic SF skate spot
    {
        float y = terrain(1190, -300);
        addBox(1170, -312, 1205, -286, y - 0.3f, y + 1.6f, PK_PROP, conc, C_PLAZA);
        addStairs(1176, -286, 1199, -278, 1.6f, 4, 2, true);
        addRamp(1205, -310, 1216, -288, 1.6f, 0, false, false); // bank down off the deck (no coping: it adjoins the deck)
        addLedge(1172, -268, 1190, -267.2f, 0.55f, gran);
        addLedge(1172, -258, 1190, -257.2f, 0.45f, gran);
        addLedge(1172, -248, 1192, -247.0f, 0.7f, gran);
        addRailObj({1196, y + 0.45f, -238}, {1214, y + 0.45f, -238}, "Flat Bar");
        addRamp(1222, -262, 1226, -250, 1.0f, 0, true, false);   // funbox: the ramps' high edges meet the box top
        addBox(1226, -262, 1232, -250, y - 0.3f, y + 1.0f, PK_PROP, conc, C_PLAZA);
        rails.push_back({{1226, y + 1.0f, -261.9f}, {1232, y + 1.0f, -261.9f}, "Funbox"});
        rails.push_back({{1226, y + 1.0f, -250.1f}, {1232, y + 1.0f, -250.1f}, "Funbox"});
        addRamp(1232, -262, 1236, -250, 1.0f, 0, false, false);
        addRamp(1240, -244, 1243, -238, 0.9f, 0, true);     // kicker
        addRamp(1222, -300, 1225, -294, 0.9f, 0, true);     // kicker
        // Vaillancourt Fountain
        // a raised basin: a stone rim around the splash rectangle with the water drawn above the plaza, so the
        // visible pool is exactly where the game counts water (you splash only after clearing the rim)
        float fy = terrain(1244.5f, -304), wy = fy + 0.4f;
        ponds.push_back({1236, -312, 1253, -296, "fountain", wy});
        Color rim = col(150, 146, 142);
        addLedge(1235, -313, 1254, -312, 0.7f, rim);   // north and south sides, then west and east
        addLedge(1235, -296, 1254, -295, 0.7f, rim);
        addLedge(1235, -312, 1236, -296, 0.7f, rim);
        addLedge(1253, -312, 1254, -296, 0.7f, rim);
        MeshBuilder& m = mb(1245, -304);
        m.quad({1236, wy, -312}, {1253, wy, -312}, {1253, wy, -296}, {1236, wy, -296}, col(60, 110, 120, M_WATER));
        RNG r(12);
        for (int k = 0; k < 14; k++) {
            Vector3 a = {r.range(1238, 1251), y - 0.5f, r.range(-310, -298)};
            Vector3 b = {a.x + r.range(-4, 4), y + r.range(3, 9), a.z + r.range(-4, 4)};
            m.beam(a, b, 2.2f, 2.2f, col(160, 154, 140));
            m.beam(b, {b.x + r.range(-5, 5), b.y + r.range(-1, 2), b.z + r.range(-3, 3)}, 2.0f, 2.0f, col(160, 154, 140));
        }
        addPlat({1239, 1250, -309, -299, y + 9, y + 9, y - 1, 0, PK_BUILDING});
    }
    // --- Union Square: Dewey Monument, palms, ledges
    // The square sits on a hill that falls ~2 m every 10 m to the east, so nothing here can share one height: each
    // prop is fitted to the ground under its own footprint.
    {
        float cx = (gx(19) + gx(20)) / 2, cz = (gz(6) + gz(7)) / 2, y = terrain(cx, cz);
        // lowest / highest ground under a footprint (the terrain mesh is 10 m triangles; 1 m samples catch its kinks)
        auto lowHigh = [&](float x0, float z0, float x1, float z1, float& lo, float& hi) {
            lo = 1e9f; hi = -1e9f;
            int nx = std::max(1, (int)ceilf(x1 - x0)), nz = std::max(1, (int)ceilf(z1 - z0));
            for (int j = 0; j <= nz; j++)
                for (int i = 0; i <= nx; i++) {
                    float t = terrain(lerpf(x0, x1, (float)i / nx), lerpf(z0, z1, (float)j / nz));
                    lo = std::min(lo, t); hi = std::max(hi, t);
                }
        };
        float mLo, mHi;
        lowHigh(cx - 3, cz - 3, cx + 3, cz + 3, mLo, mHi);
        MeshBuilder& m = mb(cx, cz);
        m.box({cx - 3, mLo - 0.3f, cz - 3}, {cx + 3, y + 2, cz + 3}, col(200, 196, 190));
        m.prism({cx, y + 2, cz}, 12, 1.4f, 1.2f, 26, col(225, 222, 215), col(225, 222, 215));
        m.prism({cx, y + 28, cz}, 8, 0.8f, 0.2f, 4, col(200, 160, 60), col(200, 160, 60));
        addPlat({cx - 3, cx + 3, cz - 3, cz + 3, y + 28, y + 28, mLo - 1, 0, PK_BUILDING});
        RNG r(44);
        for (int k = 0; k < 4; k++) addTree(cx + (k & 1 ? 32.f : -32.f), cz + (k & 2 ? 32.f : -32.f), 2, 1.1f, r, true);
        // granite ledges that run with the slope, standing h above the ground along their whole length
        auto ledge = [&](float x0, float z0, float x1, float z1, float h) {
            int axis = x1 - x0 > z1 - z0 ? 0 : 1;
            float lo, hi, e0, e1, dummy;
            lowHigh(x0, z0, x1, z1, lo, hi);
            if (axis == 0) { lowHigh(x0, z0, x0, z1, dummy, e0); lowHigh(x1, z0, x1, z1, dummy, e1); }
            else           { lowHigh(x0, z0, x1, z0, dummy, e0); lowHigh(x0, z1, x1, z1, dummy, e1); }
            float h0 = e0 + h, h1 = e1 + h;
            Platform p{x0, x1, z0, z1, h0, h1, lo - 0.3f, (uint8_t)axis, PK_PROP};
            addPlat(p);
            mb((x0 + x1) / 2, (z0 + z1) / 2).slab(x0, x1, z0, z1, h0, h1, axis, lo - 0.3f, scaleC(gran, 1.05f), gran);
            if (axis == 0) {
                rails.push_back({{x0, h0, z0 + 0.04f}, {x1, h1, z0 + 0.04f}, "Ledge"});
                rails.push_back({{x0, h0, z1 - 0.04f}, {x1, h1, z1 - 0.04f}, "Ledge"});
            } else {
                rails.push_back({{x0 + 0.04f, h0, z0}, {x0 + 0.04f, h1, z1}, "Ledge"});
                rails.push_back({{x1 - 0.04f, h0, z0}, {x1 - 0.04f, h1, z1}, "Ledge"});
            }
        };
        ledge(cx - 25, cz - 15, cx - 10, cz - 14.2f, 0.55f);
        ledge(cx + 10, cz + 14.2f, cx + 25, cz + 15, 0.55f);
        ledge(cx - 15, cz + 20, cx - 14.2f, cz + 34, 0.55f);   // (like every ledge, over ROLL_UP: it takes an ollie to get on)
        // a terrace dug into the hill: level with the ground on its uphill (west) side, with stairs and handrails
        // running down its downhill (east) face to the plaza below. The ground keeps falling under the stairs, so the
        // bottom step is set just above the highest ground under it (its face then stands only ~0.3 m over the plaza
        // where you ride into it) and the rest share the climb from there to the deck evenly.
        float dx0 = cx + 12, dx1 = cx + 20, sx1 = cx + 30, dz0 = cz - 27, dz1 = cz - 15;
        float dLo, dHi;
        lowHigh(dx0, dz0, dx1, dz1, dLo, dHi);
        float deck = dHi;
        addBox(dx0, dz0, dx1, dz1, dLo - 0.3f, deck, PK_PROP, conc, C_PLAZA);
        Color stone = col(186, 180, 170);
        const int steps = 10;
        float bLo, bHi;
        lowHigh(lerpf(dx1, sx1, (float)(steps - 1) / steps), dz0, sx1, dz1, bLo, bHi);
        float bottom = bHi + 0.05f;
        for (int k = 0; k < steps; k++) {
            float a0 = lerpf(dx1, sx1, (float)k / steps), a1 = lerpf(dx1, sx1, (float)(k + 1) / steps);
            float sLo, sHi;
            lowHigh(a0, dz0, a1, dz1, sLo, sHi);
            float top = std::max(lerpf(deck, bottom, (float)(k + 1) / steps), sHi + 0.05f);
            addBox(a0, dz0, a1, dz1, sLo - 0.3f, top, PK_PROP, stone, stone, 0.9f);
        }
        float hr = 0.95f;
        for (float z : {dz0 + 0.4f, dz1 - 0.4f})
            addRailObj({dx1, deck + hr, z}, {sx1 + 1.5f, terrain(sx1 + 1.5f, z) + hr * 0.6f, z}, "Handrail");
    }
    // --- Civic Center Plaza: raised lawns with grindable edges
    {
        float cx = (gx(14) + gx(15)) / 2, cz = (gz(12) + gz(13)) / 2;
        Color lawn = col(90, 140, 70, M_GROUND);
        for (int k = 0; k < 4; k++) {
            float lx = cx + (k & 1 ? 8.f : -38.f), lz = cz + (k & 2 ? 8.f : -38.f);
            float y = terrain(lx + 15, lz + 15);
            addBox(lx, lz, lx + 30, lz + 30, y - 0.3f, y + 0.55f, PK_PROP, conc, lawn, 0.9f);
            rails.push_back({{lx, y + 0.55f, lz + 0.05f}, {lx + 30, y + 0.55f, lz + 0.05f}, "Lawn Ledge"});
            rails.push_back({{lx, y + 0.55f, lz + 29.95f}, {lx + 30, y + 0.55f, lz + 29.95f}, "Lawn Ledge"});
            rails.push_back({{lx + 0.05f, y + 0.55f, lz}, {lx + 0.05f, y + 0.55f, lz + 30}, "Lawn Ledge"});
            rails.push_back({{lx + 29.95f, y + 0.55f, lz}, {lx + 29.95f, y + 0.55f, lz + 30}, "Lawn Ledge"});
            RNG r(70 + k);
            for (int t = 0; t < 4; t++) {
                float tx = lx + 6 + (t & 1) * 18, tz = lz + 6 + (t >> 1) * 18;
                float ty = y + 0.55f;
                MeshBuilder& mm = mb(tx, tz);
                mm.beam({tx, ty, tz}, {tx, ty + 3.5f, tz}, 0.4f, 0.4f, col(96, 72, 52));
                mm.prism({tx, ty + 3.0f, tz}, 6, 0.5f, 2.6f, 1.6f, col(80, 125, 60), col(80, 125, 60));
                mm.prism({tx, ty + 4.6f, tz}, 6, 2.6f, 0.3f, 2.0f, col(86, 132, 64), col(80, 125, 60));
                addPlat({tx - 0.25f, tx + 0.25f, tz - 0.25f, tz + 0.25f, ty + 5, ty + 5, ty - 1, 0, PK_POLE});
            }
        }
        addRamp(cx - 4, cz - 3, cx - 1, cz + 3, 1.0f, 0, true);
    }
    // --- Marina Green mega kicker: kicker, a table a real drop below the lip, then a long landing slope back down to
    // the grass, like a real kicker-to-landing setup. The table butts against the kicker's high end, so its face
    // toward the kicker is hidden under the lip and nothing faces the kicker with a wall: rolling off the lip or an
    // ollie lands on the table or the landing slope, and anything faster lands on open grass past it (#94).
    {
        float y = terrain(-474, -1046), lip = y + 3.4f, table = lip - 1.3f;   // the kicker's base (addRamp samples its centre)
        addRamp(-480, -1050, -468, -1042, 3.4f, 0, true);
        addBox(-468, -1050, -458, -1042, y - 0.4f, table, PK_PROP, col(120, 120, 124), col(184, 152, 112, M_GROUND));
        float yl = terrain(-438, -1046), base = fminf(y, yl) - 0.4f;   // the landing meets the grass at its foot
        addPlat({-458, -438, -1050, -1042, table, yl, base, 0, PK_PROP});
        mb(-448, -1046).slab(-458, -438, -1050, -1042, table, yl, 0, base, col(184, 152, 112, M_GROUND), col(120, 120, 124));
    }
    // --- Twin Peaks summit lookout with a kicker
    {
        float cx = -280, cz = 890, y = terrain(cx, cz);
        (void)y;
        groundPad(*this, cx - 25, cz - 15, cx + 25, cz + 15, 0.06f, C_PLAZA);
        addRailObj({cx - 20, terrain(cx - 20, cz - 16) + 1.0f, cz - 16}, {cx + 20, terrain(cx + 20, cz - 16) + 1.0f, cz - 16}, "Lookout Rail");
    }
    // --- Dolores Park: a kicker at the top of the hill
    addRamp(gx(12) + 30, gz(17) + 50, gx(12) + 33, gz(17) + 56, 0.9f, 0, true);
    // --- benches along the Embarcadero promenade
    for (float z = -900; z < 600; z += 45) {
        if (z > -300 && z < -100) continue;
        if (z > 300 && z < 370) continue;
        float y = terrain(1282.75f, z + 0.4f) + 0.5f;
        // the north end of the row runs out past the seawall, under the bay, or onto a pier deck: no bench there
        if (y < 1.3f || overPier(1282.75f, z + 0.4f)) continue;
        addLedge(1281, z, 1284.5f, z + 0.8f, 0.5f, col(120, 90, 60, M_WOOD));
        bool north = ((int)(z / 45.f)) & 1;   // alternate benches face up and down the promenade
        for (float x : {1282.f, 1283.6f}) seats.push_back({{x, y, north ? z + 0.32f : z + 0.48f}, north ? -PI / 2 : PI / 2, false});
    }
}

// ---------------------------------------------------------------- Alcatraz
// The rock in the middle of the bay, worth the jet ski ride: a road winding up from the dock past Building 64 to
// the cellhouse on top, which you can skate straight through (in the front door, down Broadway between the cell
// blocks, out into the recreation yard), plus the lighthouse, the burned-out Warden's House, the water tower and
// the smokestack.
void World::buildAlcatraz() {
    const float Y = AZ_TOP;
    Color wall = col(206, 200, 186, M_HOUSE), plain = col(206, 200, 186), roofC = col(122, 120, 114, M_ROOF);
    Color inside = col(188, 182, 168, M_INTERIOR), cellDark = col(40, 40, 44, M_INTERIOR), steel = col(78, 82, 86, M_INTERIOR);
    auto solid = [&](float x0, float z0, float x1, float z1, float base, float top, Color side, Color topC) {
        addBox(x0, z0, x1, z1, base, top, PK_BUILDING, side, topC, 0.85f);
    };
    auto lowest = [&](float x0, float z0, float x1, float z1) {
        return std::min(std::min(terrain(x0, z0), terrain(x1, z0)), std::min(terrain(x0, z1), terrain(x1, z1)));
    };
    auto pole = [&](float x, float z, float r, float top) { addPlat({x - r, x + r, z - r, z + r, top, top, terrain(x, z) - 1, 0, PK_POLE}); };

    // ---- the road up from the dock: asphalt on its shelf, lamps on the uphill side, handrails along the drops
    for (int k = 0; k + 1 < AZ_ROAD_N; k++) {
        Vector2 a = {AZ_ROAD[k].x, AZ_ROAD[k].z}, b = {AZ_ROAD[k + 1].x, AZ_ROAD[k + 1].z};
        roadStrip(*this, a, b, 3.5f, 3.5f, 2.f, 0.06f, col(70, 70, 74, M_GROUND), 3.f);
        Vector2 d = Vector2Normalize(Vector2Subtract(b, a)), n = {-d.y, d.x};
        Vector2 mid = Vector2Scale(Vector2Add(a, b), 0.5f);
        if (Vector2DotProduct(n, {mid.x - AZ_X, mid.y - AZ_Z}) < 0) n = Vector2Scale(n, -1);   // n points out, toward the water
        float L = Vector2Distance(a, b);
        if (k == 1 || k == 2 || k == 5 || k == 6) {
            Vector2 p0 = Vector2Add(Vector2Add(a, Vector2Scale(d, 3)), Vector2Scale(n, 4.4f)), p1 = Vector2Add(Vector2Add(b, Vector2Scale(d, -3)), Vector2Scale(n, 4.4f));
            float y0 = lerpf(AZ_ROAD[k].y, AZ_ROAD[k + 1].y, 3 / L), y1 = lerpf(AZ_ROAD[k].y, AZ_ROAD[k + 1].y, 1 - 3 / L);
            addRailObj({p0.x, y0 + 1.0f, p0.y}, {p1.x, y1 + 1.0f, p1.y}, "Alcatraz Rail");
        }
        for (float s = 12; s < L - 6; s += 38) {
            Vector2 q = Vector2Add(Vector2Add(a, Vector2Scale(d, s)), Vector2Scale(n, -5.6f));
            addLamp(q.x, q.y, atan2f(n.y, n.x));
        }
    }

    // ---- the cellhouse: 68 x 24 m and three storeys, doors at both ends lined up with Broadway
    const float CX0 = 280, CX1 = 348, CZ0 = -1913, CZ1 = -1889, CH = 14, T = 0.6f;
    const float DZ0 = -1903.5f, DZ1 = -1898.5f, DH = 4.f;
    MeshBuilder& m = mb((CX0 + CX1) / 2, (CZ0 + CZ1) / 2);
    solid(CX0, CZ0, CX1, CZ0 + T, Y - 1, Y + CH, wall, roofC);
    solid(CX0, CZ1 - T, CX1, CZ1, Y - 1, Y + CH, wall, roofC);
    for (float wx : {CX0, CX1 - T}) {
        solid(wx, CZ0 + T, wx + T, DZ0, Y - 1, Y + CH, wall, roofC);
        solid(wx, DZ1, wx + T, CZ1 - T, Y - 1, Y + CH, wall, roofC);
        solid(wx, DZ0, wx + T, DZ1, Y + DH, Y + CH, wall, roofC);
        m.box({wx, Y + DH - 0.02f, DZ0}, {wx + T, Y + DH, DZ1}, inside, inside, 1.f, true);   // underside of the lintel
    }
    solid(CX0, CZ0, CX1, CZ1, Y + CH - 0.5f, Y + CH, plain, roofC);   // roof
    m.box({CX0 + 4, Y + CH, DZ0 - 1}, {CX1 - 4, Y + CH + 2.2f, DZ1 + 1}, col(150, 160, 166), roofC, 0.9f);   // clerestory
    for (float x = CX0 + 4.5f; x < CX1 - 4.5f; x += 3)   // its window strip, both sides
        for (float z : {DZ0 - 1.02f, DZ1 + 1.0f}) m.box({x, Y + CH + 0.5f, z}, {x + 2.2f, Y + CH + 1.7f, z + 0.02f}, col(60, 70, 78));
    // inside: walls and ceiling lined so the sun-lit outside faces don't show through
    m.box({CX0 + T, Y + CH - 0.52f, CZ0 + T}, {CX1 - T, Y + CH - 0.5f, CZ1 - T}, inside, inside, 1.f, true);
    m.box({CX0 + T, Y, CZ0 + T}, {CX1 - T, Y + CH - 0.5f, CZ0 + T + 0.03f}, inside);
    m.box({CX0 + T, Y, CZ1 - T - 0.03f}, {CX1 - T, Y + CH - 0.5f, CZ1 - T}, inside);
    for (float wx : {CX0 + T, CX1 - T - 0.03f}) {
        m.box({wx, Y, CZ0 + T}, {wx + 0.03f, Y + CH - 0.5f, DZ0}, inside);
        m.box({wx, Y, DZ1}, {wx + 0.03f, Y + CH - 0.5f, CZ1 - T}, inside);
        m.box({wx, Y + DH, DZ0}, {wx + 0.03f, Y + CH - 0.5f, DZ1}, inside);
    }
    // B and C blocks: three tiers of barred cells on each face, galleries along the upper tiers, lamps down Broadway
    layer = LAYER_INTERIOR;
    for (int blk = 0; blk < 2; blk++) {
        float z0 = blk ? DZ1 : -1909.f, z1 = blk ? -1893.f : DZ0;
        addBox(290, z0, 338, z1, Y - 0.5f, Y + 8.2f, PK_BUILDING, inside, col(150, 146, 138, M_INTERIOR), 0.8f);
        MeshBuilder& c = mb(314, (z0 + z1) / 2);
        for (int face = 0; face < 2; face++) {
            float fz = face ? z1 : z0, o = face ? 1.f : -1.f;
            auto Z = [&](float a, float b) { return std::pair<float, float>{std::min(fz + o * a, fz + o * b), std::max(fz + o * a, fz + o * b)}; };
            for (int tier = 0; tier < 3; tier++) {
                float y0 = Y + tier * 2.65f;
                for (float x = 290.3f; x + 1.5f <= 337.9f; x += 1.6f) {
                    auto [ra, rb] = Z(0.f, 0.02f);
                    c.box({x + 0.1f, y0 + 0.1f, ra}, {x + 1.4f, y0 + 2.3f, rb}, cellDark);
                    auto [ba, bb] = Z(0.02f, 0.09f);
                    for (int b = 0; b < 3; b++) { float bx = x + 0.35f + b * 0.3f; c.box({bx - 0.025f, y0 + 0.1f, ba}, {bx + 0.025f, y0 + 2.3f, bb}, steel); }
                    c.box({x + 0.1f, y0 + 1.15f, ba}, {x + 1.4f, y0 + 1.22f, bb}, steel);
                }
                if (tier > 0) {   // the gallery outside the upper cells, with its railing
                    auto [ga, gb] = Z(0.f, 1.f);
                    c.box({290, y0 - 0.15f, ga}, {338, y0, gb}, steel, steel, 1.f, true);
                    float rz = fz + o * 0.97f;
                    c.box({290, y0 + 0.95f, rz - 0.03f}, {338, y0 + 1.0f, rz + 0.03f}, steel);
                    for (float px = 290; px <= 338; px += 2) c.box({px - 0.03f, y0, rz - 0.03f}, {px + 0.03f, y0 + 0.95f, rz + 0.03f}, steel);
                }
            }
        }
    }
    for (float x = 292; x < 338; x += 8) {   // lamps hanging over Broadway
        MeshBuilder& c = mb(x, -1901);
        c.beam({x, Y + 9.5f, -1901}, {x, Y + CH - 0.5f, -1901}, 0.04f, 0.04f, steel);
        c.box({x - 0.25f, Y + 9.2f, -1901.25f}, {x + 0.25f, Y + 9.5f, -1900.75f}, col(255, 236, 190, M_EMISSIVE));
    }
    layer = LAYER_MAIN;
    // the administration wing across the east end, with the way in tunneling through it, and a plaque over the door
    solid(CX1, -1910, CX1 + 9, DZ0, Y - 1, Y + 10, wall, roofC);
    solid(CX1, DZ1, CX1 + 9, -1892, Y - 1, Y + 10, wall, roofC);
    solid(CX1, DZ0, CX1 + 9, DZ1, Y + DH, Y + 10, wall, roofC);
    m.box({CX1, Y + DH - 0.02f, DZ0}, {CX1 + 9, Y + DH, DZ1}, inside, inside, 1.f, true);
    for (float z : {DZ0, DZ1 - 0.03f}) m.box({CX1, Y, z}, {CX1 + 9, Y + DH, z + 0.03f}, inside);
    m.box({CX1 + 9, Y + 4.6f, DZ0 - 1.5f}, {CX1 + 9.12f, Y + 6.f, DZ1 + 1.5f}, col(64, 60, 54));
    for (float z = DZ0 - 1.1f; z < DZ1 + 1.1f; z += 0.42f) m.box({CX1 + 9.12f, Y + 5.05f, z}, {CX1 + 9.15f, Y + 5.55f, z + 0.26f}, col(220, 214, 196));   // the lettering
    {   // flagpole on the plaza
        float fx = 362, fz = -1890, fy = terrain(fx, fz);
        m.beam({fx, fy, fz}, {fx, fy + 14, fz}, 0.12f, 0.12f, col(200, 200, 205, M_METAL));
        pole(fx, fz, 0.15f, fy + 14);
        for (int s = 0; s < 7; s++) m.box({fx + 0.1f, fy + 12.6f - s * 0.2f, fz - 0.02f}, {fx + 3.2f, fy + 12.8f - s * 0.2f, fz + 0.02f}, s & 1 ? col(240, 240, 240) : col(190, 40, 46));
        m.box({fx + 0.1f, fy + 12.0f, fz - 0.03f}, {fx + 1.4f, fy + 12.8f, fz + 0.03f}, col(40, 54, 120));
    }

    // ---- the recreation yard off the west end: high walls, and concrete bleachers stepping up the north wall
    solid(245, -1916, CX0, -1915, Y - 1, Y + 6, plain, roofC);
    solid(245, -1885, CX0, -1884, Y - 1, Y + 6, plain, roofC);
    solid(245, -1916, 246, -1884, Y - 1, Y + 6, plain, roofC);
    for (int s = 0; s < 4; s++) solid(251, -1915, 275, -1915 + (4 - s) * 0.9f, Y - 1, Y + (s + 1) * 0.45f, col(196, 190, 178), col(184, 178, 166));
    for (float x : {255.f, 268.f}) m.box({x - 0.1f, Y, -1886}, {x + 0.1f, Y + 3.2f, -1885.8f}, col(90, 92, 96, M_METAL)),   // a pair of backboards
                                    m.box({x - 0.9f, Y + 3.0f, -1886.1f}, {x + 0.9f, Y + 4.1f, -1885.95f}, col(236, 236, 230));
    {   // guard tower at the yard's corner
        MeshBuilder& g = mb(246, -1915);
        for (int k = 0; k < 4; k++) g.beam({245.f + (k & 1) * 2.4f, Y, -1917.f + (k >> 1) * 2.4f}, {245.f + (k & 1) * 2.4f, Y + 9, -1917.f + (k >> 1) * 2.4f}, 0.2f, 0.2f, col(90, 92, 96, M_METAL));
        g.box({244.6f, Y + 9, -1917.4f}, {247.8f, Y + 11.4f, -1914.2f}, col(180, 176, 166), roofC, 0.9f);
        g.box({244.5f, Y + 10.0f, -1917.5f}, {247.9f, Y + 11.0f, -1914.1f}, col(50, 60, 66));   // windows all round
        g.box({244.3f, Y + 11.4f, -1917.7f}, {248.1f, Y + 11.6f, -1913.9f}, roofC);
        pole(246.2f, -1915.8f, 1.3f, Y + 11.6f);
        addAerial({246.2f, Y + 1.7f, -1915.8f}, {246.2f, Y + 9.9f, -1915.8f}, 1.7f);
    }

    // ---- the lighthouse, and the burned shell of the Warden's House beside it
    {
        float lx = 366, lz = -1884, ly = terrain(lx, lz) - 0.5f, top = Y + 22;
        MeshBuilder& l = mb(lx, lz);
        l.prism({lx, ly, lz}, 8, 1.9f, 1.5f, top - ly, col(242, 240, 232), col(242, 240, 232), 0.39f);
        l.prism({lx, top, lz}, 8, 2.5f, 2.5f, 0.3f, col(60, 62, 64, M_METAL), col(60, 62, 64, M_METAL), 0.39f);   // gallery
        l.prism({lx, top + 0.3f, lz}, 8, 1.3f, 1.3f, 2.2f, col(255, 244, 205, M_EMISSIVE), col(255, 244, 205, M_EMISSIVE), 0.39f);
        l.prism({lx, top + 2.5f, lz}, 8, 1.6f, 0.2f, 1.3f, col(52, 54, 56, M_METAL), col(52, 54, 56, M_METAL), 0.39f);
        pole(lx, lz, 1.9f, top + 3.8f);
        // capsules reach their radius past each end: the tower (tapering 1.9 to 1.5), then the lamp room and its roof
        addAerial({lx, ly + 1.8f, lz}, {lx, top - 1.8f, lz}, 1.8f);
        addAerial({lx, top + 1.6f, lz}, {lx, top + 2.5f, lz}, 1.3f);
    }
    {
        RNG wr(1963);
        Color brick = col(158, 104, 84), burnt = col(70, 62, 58);
        const float X0 = 330, X1 = 350, Z0 = -1886.5f, Z1 = -1874;
        float base = lowest(X0, Z0, X1, Z1) - 1;
        auto wallRun = [&](float x0, float z0, float x1, float z1) {   // in 2.5 m bays, alternately a window gap and a jagged pier
            bool alongX = fabsf(x1 - x0) > fabsf(z1 - z0);
            float L = alongX ? x1 - x0 : z1 - z0;
            for (float u = 0; u < L - 0.01f; u += 2.5f) {
                float u1 = std::min(u + 2.5f, L), h = (int)(u / 2.5f) % 2 ? wr.range(1.2f, 3.f) : wr.range(4.5f, 8.5f);
                float ya = terrain(alongX ? x0 + u : x0, alongX ? z0 : z0 + u);
                float bx0 = alongX ? x0 + u : x0, bx1 = alongX ? x0 + u1 : x1, bz0 = alongX ? z0 : z0 + u, bz1 = alongX ? z1 : z0 + u1;
                solid(bx0, bz0, bx1, bz1, base, ya + h, brick, burnt);
            }
        };
        wallRun(X0, Z0, X1, Z0 + 0.5f);
        wallRun(X0, Z1 - 0.5f, X1, Z1);
        wallRun(X0, Z0 + 0.5f, X0 + 0.5f, Z1 - 0.5f);
        wallRun(X1 - 0.5f, Z0 + 0.5f, X1, Z1 - 0.5f);
        mb(340, -1880).prism({344, terrain(344, -1880) - 0.5f, -1880}, 4, 0.9f, 0.8f, 10.5f, brick, burnt, 0.79f);   // the chimney still standing
        pole(344, -1880, 0.9f, terrain(344, -1880) + 10);
        addAerial({344, terrain(344, -1880) + 0.4f, -1880}, {344, terrain(344, -1880) + 9.1f, -1880}, 0.9f);
    }

    // ---- the water tower on its stilts, and the smokestack
    {
        float wx = 380, wz = -1928, wy = terrain(wx, wz), ty = wy + 15;
        MeshBuilder& w = mb(wx, wz);
        Color legC = col(150, 146, 138, M_METAL), tank = col(214, 206, 190, M_METAL);
        for (int k = 0; k < 4; k++) {
            float lx = wx + (k & 1 ? 3.5f : -3.5f), lz = wz + (k & 2 ? 3.5f : -3.5f);
            w.beam({lx, terrain(lx, lz) - 0.5f, lz}, {lx, ty, lz}, 0.35f, 0.35f, legC);
            pole(lx, lz, 0.3f, ty);
            addAerial({lx, terrain(lx, lz) - 0.5f, lz}, {lx, ty, lz}, 0.35f);
        }
        addAerial({wx, ty + 3.25f, wz}, {wx, ty + 3.25f, wz}, 4.4f);   // the tank, round (its plat is a box)
        for (float y : {wy + 5.f, wy + 10.f}) {   // cross braces
            w.beam({wx - 3.5f, y, wz - 3.5f}, {wx + 3.5f, y + 4, wz - 3.5f}, 0.12f, 0.12f, legC);
            w.beam({wx - 3.5f, y, wz + 3.5f}, {wx + 3.5f, y + 4, wz + 3.5f}, 0.12f, 0.12f, legC);
            w.beam({wx - 3.5f, y, wz - 3.5f}, {wx - 3.5f, y + 4, wz + 3.5f}, 0.12f, 0.12f, legC);
            w.beam({wx + 3.5f, y, wz - 3.5f}, {wx + 3.5f, y + 4, wz + 3.5f}, 0.12f, 0.12f, legC);
        }
        w.prism({wx, ty, wz}, 14, 4.4f, 4.4f, 6.5f, tank, tank, 0.f, true, 0.9f);
        w.prism({wx, ty + 2.2f, wz}, 14, 4.45f, 4.45f, 1.1f, col(176, 70, 56), col(176, 70, 56), 0.f, false);   // faded red lettering band
        w.prism({wx, ty + 6.5f, wz}, 14, 4.6f, 0.4f, 2.f, col(150, 140, 128, M_ROOF), col(150, 140, 128, M_ROOF), 0.f, true);
        addPlat({wx - 4.4f, wx + 4.4f, wz - 4.4f, wz + 4.4f, ty + 6.5f, ty + 6.5f, ty, 0, PK_BUILDING});
    }
    {
        float sx = 262, sz = -1925, sy = terrain(sx, sz) - 0.5f;
        mb(sx, sz).prism({sx, sy, sz}, 10, 1.7f, 1.2f, Y + 26 - sy, col(176, 164, 150), col(60, 56, 52), 0.f, true, 0.9f);
        pole(sx, sz, 1.6f, Y + 26);
        addAerial({sx, sy + 1.5f, sz}, {sx, Y + 24.5f, sz}, 1.5f);
    }

    // ---- down at the dock: Building 64 (the old barracks) with its sign, a pier, a guard tower and the ferry
    {
        const float X0 = 403, X1 = 424, Z0 = -1927, Z1 = -1905;
        float base = lowest(X0, Z0, X1, Z1), top = base + 14;
        solid(X0, Z0, X1, Z1, base - 1, top, col(214, 200, 166, M_HOUSE), roofC);
        MeshBuilder& b = mb(X1, (Z0 + Z1) / 2);
        b.box({X1 - 0.5f, top, Z0 + 3}, {X1, top + 2.4f, Z1 - 3}, col(236, 232, 220));   // the sign on the roof
        for (float z = Z0 + 3.6f; z < Z1 - 3.6f; z += 0.55f)
            if (hashu((int)(z * 10), 64, 1) % 5) b.box({X1 + 0.0f, top + 0.7f, z}, {X1 + 0.04f, top + 1.6f, z + 0.35f}, col(36, 36, 40));
        float px0 = 426, px1 = 455, pz0 = -1892, pz1 = -1880, py = 3.f;
        b.box({px0, py - 0.4f, pz0}, {px1, py, pz1}, col(122, 104, 84), col(134, 116, 94, M_WOOD), 0.9f, true);
        addPlat({px0, px1, pz0, pz1, py, py, py - 0.4f, 0, PK_PIER});
        for (float x = px0 + 2; x < px1; x += 4)
            for (float z : {pz0 + 0.4f, pz1 - 0.4f}) b.beam({x, -4, z}, {x, py - 0.4f, z}, 0.4f, 0.4f, col(84, 70, 58, M_WOOD));
        for (float x = px0 + 4; x < px1; x += 8) b.prism({x, py, pz1 - 0.5f}, 6, 0.25f, 0.22f, 0.6f, col(40, 40, 42, M_METAL), col(40, 40, 42, M_METAL));   // bollards
        MeshBuilder& g = mb(450, -1897);   // guard tower standing in the water off the pier
        for (int k = 0; k < 4; k++) g.beam({448.f + (k & 1) * 3, -3, -1899.f + (k >> 1) * 3}, {448.f + (k & 1) * 3, 9, -1899.f + (k >> 1) * 3}, 0.3f, 0.3f, col(110, 108, 104, M_METAL));
        g.box({447.6f, 9, -1899.4f}, {451.4f, 11.6f, -1895.6f}, col(196, 190, 176), roofC, 0.9f);
        g.box({447.5f, 10.2f, -1899.5f}, {451.5f, 11.2f, -1895.5f}, col(50, 60, 66));
        g.box({447.2f, 11.6f, -1899.8f}, {451.8f, 11.8f, -1895.2f}, roofC);
        addAerial({449.5f, -0.8f, -1897.5f}, {449.5f, 9.5f, -1897.5f}, 2.2f);   // no plat at all: legs in the water, a cabin on top
        // the ferry tied up along the pier's south side
        MeshBuilder& f = mb(440, -1874);
        f.box({429, -1.f, -1878.8f}, {452, 2.2f, -1870.4f}, col(232, 234, 236), col(160, 120, 90, M_WOOD), 0.85f);
        f.box({429, 0.2f, -1878.85f}, {452, 0.6f, -1870.35f}, col(40, 70, 130));   // stripe at the waterline
        f.box({433, 2.2f, -1878.f}, {447, 4.8f, -1871.2f}, col(240, 240, 240), col(210, 210, 214), 0.9f);
        f.box({432.9f, 3.2f, -1878.1f}, {447.1f, 4.2f, -1871.1f}, col(50, 64, 76));   // cabin windows
        f.box({443, 4.8f, -1876.5f}, {446.5f, 6.6f, -1872.7f}, col(240, 240, 240), col(200, 200, 204), 0.9f);   // wheelhouse
        addPlat({429, 452, -1878.8f, -1870.4f, 2.2f, 2.2f, -1.f, 0, PK_BUILDING});
    }

    // ---- the gardens gone wild on the slopes: cypress, eucalyptus and flowering shrubs, kept off the road and buildings
    {
        RNG gr(1934);
        const Rectangle keep[] = {{240, -1920, 125, 40}, {326, -1890, 46, 20}, {370, -1938, 20, 20}, {398, -1932, 32, 32}, {255, -1932, 14, 14}};
        auto clear = [&](float x, float z) {
            float ry;
            if (alcatrazRoad(x, z, &ry) < 12.5f || terrain(x, z) < 4.f) return false;
            for (auto& k : keep) if (x > k.x && x < k.x + k.width && z > k.y && z < k.y + k.height) return false;
            return true;
        };
        for (int k = 0, tries = 0; k < 12 && tries < 400; tries++) {
            float x = gr.range(185, 420), z = gr.range(-1970, -1830), d = alcatrazD(x, z);
            if (d < 0.6f || d > 0.92f || !clear(x, z)) continue;
            addTree(x, z, gr.chance(0.5f) ? 1 : 3, gr.range(0.9f, 1.25f), gr, true);
            k++;
        }
        for (int k = 0, tries = 0; k < 45 && tries < 900; tries++) {
            float x = gr.range(185, 420), z = gr.range(-1970, -1830), d = alcatrazD(x, z);
            if (d < 0.55f || d > 0.95f || !clear(x, z)) continue;
            addShrub(x, z, gr.range(0.7f, 1.3f), gr, gr.chance(0.6f));
            k++;
        }
    }
}

