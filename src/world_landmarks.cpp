// Civic/park landmarks, waterfront/Pier 39, metadata, ped paths, and World::generate().
#include "world_internal.h"
#include "instance.h"
#include <cstdio>
#include <unordered_set>

// ---------------------------------------------------------------- landmarks
static const Color LADIES[] = {col(110, 160, 200), col(236, 160, 170), col(244, 220, 120), col(140, 190, 150),
                               col(190, 150, 200), col(240, 230, 210), col(150, 200, 225)};

void World::buildLandmarks() {
    RNG r(8080);
    // --- Transamerica Pyramid
    {
        float cx = (gx(21) + gx(22)) / 2, cz = (gz(5) + gz(6)) / 2, y = terrain(cx, cz) - 1;
        MeshBuilder& m = mb(cx, cz);
        Color wc = col(236, 233, 226, M_OFFICE);
        float b = 18, H = 170;
        Vector3 apex = {cx, y + H, cz};
        Vector3 c[4] = {{cx - b, y, cz - b}, {cx + b, y, cz - b}, {cx + b, y, cz + b}, {cx - b, y, cz + b}};
        for (int i = 0; i < 4; i++) m.tri(c[i], c[(i + 1) % 4], apex, wc);
        for (int sd = -1; sd <= 1; sd += 2) { // elevator "wings"
            float wy0 = y + 95, wy1 = y + 178;
            float off = b * (1 - 95 / H);
            m.box({cx + sd * off - (sd > 0 ? 0 : 5), wy0, cz - 4}, {cx + sd * off + (sd > 0 ? 5 : 0), wy1, cz + 4}, wc, col(220, 218, 210), 1.f);
        }
        m.beam({cx, y + H - 5, cz}, {cx, y + H + 35, cz}, 0.8f, 0.8f, col(236, 233, 226, M_METAL));
        addAerial({cx, y + H - 5, cz}, {cx, y + H + 37, cz}, 0.5f);
        m.box({cx - 0.5f, y + H + 35, cz - 0.5f}, {cx + 0.5f, y + H + 37, cz + 0.5f}, col(255, 40, 30, M_EMISSIVE));
        // collision steps up the taper: each box is as wide as the glass at its own top, so it sits just inside the
        // walls all the way down (the old single +-15 box let the skater ride 2.4 m into the base, #65)
        for (float t : {4.f, 20.f, 40.f, 60.f, 80.f, 100.f, 120.f, 140.f, 160.f}) {
            float hw = b * (1 - t / H);
            addPlat({cx - hw, cx + hw, cz - hw, cz + hw, y + t, y + t, y, 0, PK_BUILDING});
        }
        for (int sd = -1; sd <= 1; sd += 2) { // the wings stick out past the taper above 95 m
            float off = b * (1 - 95 / H);
            addPlat({cx + (sd > 0 ? off : -off - 5), cx + (sd > 0 ? off + 5 : -off), cz - 4, cz + 4, y + 178, y + 178, y + 95, 0, PK_BUILDING});
        }
        for (int k = 0; k < 6; k++) addTree(cx - 40 + k * 4, cz + 30, 0, 0.9f, r, true);
    }
    // --- Salesforce Tower (rounded glass obelisk with a glowing crown)
    {
        float cx = (gx(22) + gx(23)) / 2, cz = (gz(11) + gz(12)) / 2, y = terrain(cx, cz) - 1;
        MeshBuilder& m = mb(cx, cz);
        Color g = col(178, 190, 198, M_GLASS);
        m.prism({cx, y, cz}, 16, 23, 18, 200, g, g, 0.2f, false);
        m.prism({cx, y + 200, cz}, 16, 18, 15, 20, col(220, 225, 235, M_EMISSIVE), col(90, 90, 95, M_ROOF), 0.2f, true);
        // collision for the round, tapering shaft: at each step a stack of centred boxes whose corners sit on the
        // glass radius at that step's top. At the deepest (45 deg) notches the skater's centre stops about 0.6 m
        // inside the glass's flat face, against 4.6 m inside the 23 m base with the old +-18 square (#65)
        auto disc = [&](float top, float rad, int k) {
            for (int i = 0; i < k; i++) {
                float a = (i + 0.5f) * (PI / 2) / k, hx = rad * cosf(a), hz = rad * sinf(a);
                addPlat({cx - hx, cx + hx, cz - hz, cz + hz, y + top, y + top, y, 0, PK_BUILDING});
            }
        };
        disc(4, 23 - 5 * 4 / 200.f, 12);   // street level, where the skater rides: finest fit
        for (float t : {50.f, 100.f, 150.f, 200.f}) disc(t, 23 - 5 * t / 200, 8);
        disc(220, 15, 8);                  // the crown's roof
        m.box({cx - 40, y + 0.9f, cz + 25}, {cx + 40, y + 1.4f, cz + 40}, col(90, 140, 70)); // rooftop-park nod
    }
    // --- Coit Tower on Telegraph Hill
    {
        float cx = 880, cz = -880, y = terrain(cx, cz);
        MeshBuilder& m = mb(cx, cz);
        Color w = col(226, 220, 204, M_HOUSE);
        m.box({cx - 14, y - 2, cz - 14}, {cx + 14, y + 5, cz + 14}, col(212, 204, 186), col(150, 140, 120), 0.8f);
        m.prism({cx, y + 5, cz}, 16, 6, 5.4f, 52, w, w, 0, false);
        m.prism({cx, y + 57, cz}, 16, 6.2f, 6.2f, 3, col(220, 214, 196), col(200, 195, 180, M_ROOF), 0, true);
        addPlat({cx - 14, cx + 14, cz - 14, cz + 14, y + 5, y + 5, y - 2, 0, PK_BUILDING});
        addPlat({cx - 5, cx + 5, cz - 5, cz + 5, y + 60, y + 60, y, 0, PK_BUILDING});
        groundPad(*this, cx - 30, cz + 14, cx + 30, cz + 40, 0.07f, C_PLAZA);
    }
    // --- City Hall with its golden dome
    {
        float cx = (gx(14) + gx(15)) / 2, cz = (gz(13) + gz(14)) / 2, y = terrain(cx, cz) - 1;
        MeshBuilder& m = mb(cx, cz);
        Color w = col(216, 212, 202, M_HOUSE), roof = col(170, 168, 160, M_ROOF);
        addBox(cx - 45, cz - 32, cx + 45, cz + 32, y - 1, y + 24, PK_BUILDING, w, roof);
        m.box({cx - 20, y + 0.5f, cz - 38}, {cx + 20, y + 20, cz - 32}, col(225, 220, 210), roof, 0.9f); // portico
        addPlat({cx - 20, cx + 20, cz - 38, cz - 32, y + 20, y + 20, y - 1, 0, PK_BUILDING});
        for (int k = 0; k < 8; k++) {   // the front columns, solid like the Palace of Fine Arts' ones
            float px = cx - 17.5f + k * 5, pz = cz - 39;
            m.prism({px, y + 0.5f, pz}, 8, 0.8f, 0.8f, 19, col(235, 232, 225), w);
            addPlat({px - 0.8f, px + 0.8f, pz - 0.8f, pz + 0.8f, y + 19.5f, y + 19.5f, y - 1, 0, PK_POLE});
        }
        m.prism({cx, y + 24, cz}, 16, 15, 15, 14, w, w);
        Color gold = col(212, 172, 72, M_METAL);
        m.sphere({cx, y + 38, cz}, 15, 12, 18, gold, true);
        m.prism({cx, y + 52, cz}, 8, 2.5f, 2.5f, 6, gold, gold);
        m.prism({cx, y + 58, cz}, 8, 2.5f, 0.1f, 5, gold, gold);
    }
    // --- Palace of Fine Arts
    {
        float cx = -830, cz = -1010, y = terrain(cx, cz);
        MeshBuilder& m = mb(cx, cz);
        Color peach = col(222, 182, 150), dome = col(196, 130, 100, M_ROOF);
        for (int k = 0; k < 8; k++) {
            float a = TAU_F * k / 8;
            float px = cx + cosf(a) * 15, pz = cz + sinf(a) * 15;
            m.prism({px, y - 0.5f, pz}, 8, 1.6f, 1.4f, 20, peach, peach);
            addPlat({px - 1.5f, px + 1.5f, pz - 1.5f, pz + 1.5f, y + 20, y + 20, y - 1, 0, PK_POLE});
        }
        m.prism({cx, y + 20, cz}, 16, 17, 16, 4, peach, peach);
        m.sphere({cx, y + 24, cz}, 15.5f, 12, 18, dome, true);
        for (int k = 0; k < 24; k++) { // colonnade arc
            float a = 2.4f + k * 0.075f;
            float px = cx + cosf(a) * 55, pz = cz + sinf(a) * 55 + 10;
            float py = terrain(px, pz);
            m.prism({px, py - 0.5f, pz}, 6, 1.0f, 1.0f, 12, peach, peach);
            m.box({px - 1.5f, py + 12, pz - 1.5f}, {px + 1.5f, py + 13.5f, pz + 1.5f}, peach);
            addPlat({px - 1, px + 1, pz - 1, pz + 1, py + 12, py + 12, py - 1, 0, PK_POLE});
        }
        // the lagoon sits in a basin dug into the terrain (rawHeight). The sheet reaches one ground cell past the
        // splash rectangle, over the bank, so the shoreline is drawn where the bank rises out of the water
        ponds.push_back({LAGOON_X0, LAGOON_Z0, LAGOON_X1, LAGOON_Z1, "lagoon", LAGOON_Y});
        float wx0 = LAGOON_X0 - 10, wx1 = LAGOON_X1 + 10, wz0 = LAGOON_Z0 - 10, wz1 = LAGOON_Z1 + 10, py = LAGOON_Y;
        m.quad({wx0, py, wz0}, {wx1, py, wz0}, {wx1, py, wz1}, {wx0, py, wz1}, col(50, 100, 110, M_WATER));
    }
    // --- Sutro Tower
    {
        float cx = -470, cz = 770, y = terrain(cx, cz);
        MeshBuilder& m = mb(cx, cz);
        Color red = col(196, 52, 42, M_METAL), wht = col(232, 230, 226, M_METAL);
        Vector3 top = {cx, y + 140, cz};
        for (int k = 0; k < 3; k++) {
            float a = TAU_F * k / 3 + 0.4f;
            Vector3 b = {cx + cosf(a) * 20, y - 1, cz + sinf(a) * 20};
            Vector3 t = {cx + cosf(a) * 4, y + 140, cz + sinf(a) * 4};
            for (int s = 0; s < 7; s++)
                m.beam(Vector3Lerp(b, t, s / 7.f), Vector3Lerp(b, t, (s + 1) / 7.f), 1.6f, 1.6f, (s % 2) ? wht : red);
            Vector3 mt = {cx + cosf(a) * 4, y + 140, cz + sinf(a) * 4};
            for (int s = 0; s < 3; s++)
                m.beam({mt.x, y + 140 + s * 20, mt.z}, {mt.x, y + 160 + s * 20, mt.z}, 1.0f, 1.0f, (s % 2) ? red : wht);
            addPlat({b.x - 1.5f, b.x + 1.5f, b.z - 1.5f, b.z + 1.5f, y + 50, y + 50, y - 2, 0, PK_POLE});
            addAerial(b, t, 0.8f);                                               // the plat stops at 50 m; the leg goes on up
            addAerial(mt, {mt.x, y + 200, mt.z}, 0.5f);                          // masts
            for (float hy : {100.f, 140.f, 165.f}) {
                float a2 = a + TAU_F / 3;
                float rr = hy > 120 ? 14.f : 8.f;
                addAerial({cx + cosf(a) * rr, y + hy, cz + sinf(a) * rr}, {cx + cosf(a2) * rr, y + hy, cz + sinf(a2) * rr}, 0.4f);   // cross arms
                m.beam({cx + cosf(a) * (hy > 120 ? 14 : 8), y + hy, cz + sinf(a) * (hy > 120 ? 14 : 8)},
                       {cx + cosf(a2) * (hy > 120 ? 14 : 8), y + hy, cz + sinf(a2) * (hy > 120 ? 14 : 8)}, 0.8f, 0.8f, red);
            }
        }
        m.box({top.x - 1, y + 200, top.z - 1}, {top.x + 1, y + 202, top.z + 1}, col(255, 30, 20, M_EMISSIVE));
    }
    // --- Painted Ladies on Steiner St, facing Alamo Square
    {
        float x0 = gx(10) + BLOCK_INSET, x1 = x0 + 17;
        for (int k = 0; k < 7; k++) {
            float z0 = gz(11) + BLOCK_INSET + 2 + k * 12.4f, z1 = z0 + 12.2f;
            Color c = withMat(LADIES[k], M_HOUSE);
            addBuilding(x0, z0, x1, z1, 10.5f, c, col(80, 70, 70), BS_LADY, 2, r);
        }
        // the rest of the block: regular rowhouses on the other sides
        float bz0 = gz(11) + BLOCK_INSET, bz1 = gz(12) - BLOCK_INSET, bx1 = gx(11) - BLOCK_INSET;
        for (float z = bz0; z < bz1 - 8; z += 9.5f) addBuilding(bx1 - 20, z, bx1, z + 9.3f, r.range(9, 13), withMat(PASTEL[r.irange(0, 11)], M_HOUSE), col(92, 88, 86), BS_ROWHOUSE, 3, r);
        for (float x = x1 + 1; x < bx1 - 21; x += 9.5f) {
            addBuilding(x, bz0, x + 9.3f, bz0 + 20, r.range(9, 13), withMat(PASTEL[r.irange(0, 11)], M_HOUSE), col(92, 88, 86), BS_ROWHOUSE, 0, r);
            addBuilding(x, bz1 - 20, x + 9.3f, bz1, r.range(9, 13), withMat(PASTEL[r.irange(0, 11)], M_HOUSE), col(92, 88, 86), BS_ROWHOUSE, 1, r);
        }
    }
    // --- Golden Gate Park: Dutch Windmill, Conservatory of Flowers, de Young tower
    {
        float cx = -1440, cz = 260, y = terrain(cx, cz);
        MeshBuilder& m = mb(cx, cz);
        Color w = col(236, 230, 214);
        m.prism({cx, y - 1, cz}, 8, 6, 4, 22, w, w, 0, false);
        m.prism({cx, y + 21, cz}, 8, 4.5f, 0.5f, 5, col(90, 80, 70, M_ROOF), col(90, 80, 70, M_ROOF));
        Vector3 hub = {cx + 5, y + 21, cz};
        for (int k = 0; k < 4; k++) {
            float a = PI / 4 + k * PI / 2;
            m.beam(hub, {hub.x + 0.3f, hub.y + sinf(a) * 14, hub.z + cosf(a) * 14}, 2.2f, 0.25f, col(130, 110, 90, M_WOOD));
        }
        addPlat({cx - 5, cx + 5, cz - 5, cz + 5, y + 22, y + 22, y - 1, 0, PK_BUILDING});
        // conservatory
        float kx = -560, kz = 255;
        y = terrain(kx, kz);
        Color wh = col(245, 245, 240, M_GLASS);
        addBox(kx - 30, kz - 6, kx + 30, kz + 6, y - 1, y + 7, PK_BUILDING, wh, wh);
        mb(kx, kz).sphere({kx, y + 7, kz}, 9, 10, 14, wh, true);
        // de Young copper tower
        float dx = -760, dz = 300;
        y = terrain(dx, dz);
        Color cu = col(150, 100, 66, M_OFFICE);
        addBox(dx - 50, dz - 20, dx + 20, dz + 20, y - 1, y + 12, PK_BUILDING, cu, col(120, 85, 60, M_ROOF));
        mb(dx, dz).obox({dx - 30, y + 24, dz}, {9, 24, 9}, 0.25f, 0, cu);
    }
    // --- Oracle Park
    {
        Color brick = col(150, 72, 56), green = col(60, 130, 60, M_GROUND), dirt = col(170, 120, 80, M_GROUND);
        float y = 3.0f;
        MeshBuilder& m = mb(1225, 775);
        m.quad({1175, y + 0.05f, 700}, {1300, y + 0.05f, 700}, {1300, y + 0.05f, 852}, {1175, y + 0.05f, 852}, green);
        Vector3 hp = {1190, y + 0.08f, 838};
        m.quad(hp, {hp.x + 19, hp.y, hp.z - 6}, {hp.x + 25, hp.y, hp.z - 25}, {hp.x + 6, hp.y, hp.z - 19}, dirt);
        // the west wall stands east of the x 1155 street's sidewalk (road edge 1162, sidewalk to ~1166), not on it
        addBox(1167, 684, 1175, 868, y - 1, y + 22, PK_BUILDING, brick, col(60, 90, 70, M_ROOF));
        addBox(1175, 852, 1300, 868, y - 1, y + 22, PK_BUILDING, brick, col(60, 90, 70, M_ROOF));
        addBox(1175, 684, 1225, 698, y - 1, y + 18, PK_BUILDING, brick, col(60, 90, 70, M_ROOF));
        addBox(1245, 684, 1300, 698, y - 1, y + 18, PK_BUILDING, brick, col(60, 90, 70, M_ROOF));
        addBox(1300, 690, 1312, 868, y - 1, y + 3, PK_PROP, col(40, 80, 60), col(40, 80, 60));
        // grandstand: a seating bank rising from a 2 m front wall at x 1195 up to the back wall at x 1175
        m.slab(1175, 1195, 698, 852, y + 18, y + 2, 0, y, col(40, 90, 70), brick);
        addPlat({1175, 1195, 698, 852, y + 18, y + 2, y - 1, 0, PK_PROP});
        m.box({1280, y, 702}, {1298, y + 26, 708}, col(30, 30, 34), col(30, 30, 34));       // scoreboard
        addPlat({1280, 1298, 702, 708, y + 26, y + 26, y - 1, 0, PK_PROP});
        // the giant bottle stands on a plinth (it used to float 3 m over the grass); solid down to the field
        Color red = col(190, 30, 30);
        m.box({1287.5f, y, 712.5f}, {1292.5f, y + 3, 717.5f}, brick, brick);
        m.prism({1290, y + 3, 715}, 10, 2.5f, 1.2f, 18, red, red);
        addPlat({1287.5f, 1292.5f, 712.5f, 717.5f, y + 3, y + 3, y - 1, 0, PK_PROP});      // plinth
        addPlat({1288.2f, 1291.8f, 713.2f, 716.8f, y + 21, y + 21, y - 1, 0, PK_PROP});    // bottle (its tapering 10-gon, roughly)
        // the giant glove sits on a pedestal (it used to float 6 m over the grass); the glove itself is approximated by
        // a box around the core of its r 6 sphere
        Color leather = col(140, 90, 50);
        m.box({1287.5f, y, 732.5f}, {1292.5f, y + 7, 737.5f}, brick, brick);
        m.sphere({1290, y + 12, 735}, 6, 8, 10, leather);
        addPlat({1287.5f, 1292.5f, 732.5f, 737.5f, y + 7, y + 7, y - 1, 0, PK_PROP});      // pedestal
        addPlat({1285.8f, 1294.2f, 730.8f, 739.2f, y + 16, y + 16, y + 8, 0, PK_PROP});    // glove
        for (Vector2 t : {Vector2{1171, 690}, Vector2{1171, 862}, Vector2{1295, 860}}) {     // light towers
            m.box({t.x - 0.7f, y, t.y - 0.7f}, {t.x + 0.7f, y + 40, t.y + 0.7f}, col(80, 80, 85, M_METAL));
            m.box({t.x - 3, y + 38, t.y - 3}, {t.x + 3, y + 42, t.y + 3}, col(255, 250, 220, M_EMISSIVE));
            addPlat({t.x - 0.7f, t.x + 0.7f, t.y - 0.7f, t.y + 0.7f, y + 40, y + 40, y - 1, 0, PK_POLE});
        }
    }
    buildAlcatraz();
    // --- Treasure Island hangars
    for (int k = 0; k < 3; k++) {
        float cx = 2550 + k * 100, cz = -480, y = terrain(cx, cz);
        addBox(cx - 40, cz - 30, cx + 40, cz + 30, y - 1, y + 24, PK_BUILDING, col(170, 172, 168), col(140, 140, 138, M_ROOF));
    }
    {
        float cx = 2620, cz = -40, y = terrain(cx, cz);
        addBox(cx - 50, cz - 12, cx + 50, cz + 12, y - 1, y + 14, PK_BUILDING, col(232, 222, 196, M_HOUSE), col(150, 140, 120, M_ROOF));
    }
    // --- Port of Oakland cranes and containers
    {
        Color cw = col(230, 230, 226, M_METAL), cr = col(200, 50, 40, M_METAL), cb = col(60, 90, 160, M_METAL);
        static const Color CONT[] = {col(180, 50, 40), col(40, 90, 150), col(50, 120, 70), col(200, 140, 40), col(130, 130, 135), col(150, 70, 110)};
        for (float z = 500; z <= 1300; z += 130) {
            float y = terrain(4005, z);
            MeshBuilder& m = mb(4005, z);
            Color c = (int)z % 260 == 0 ? cb : cw;
            for (int k = 0; k < 4; k++) {
                float lx = 4005 + (k & 1 ? 12.f : -12.f), lz = z + (k & 2 ? 9.f : -9.f);
                m.beam({lx, y - 1, lz}, {lx, y + 42, lz}, 1.4f, 1.4f, c);
                addPlat({lx - 0.7f, lx + 0.7f, lz - 0.7f, lz + 0.7f, y + 42, y + 42, y - 1, 0, PK_POLE});
            }
            m.box({3995 - 60, y + 42, z - 3}, {4005 + 30, y + 46, z + 3}, c, c, 1.f);
            m.beam({4005, y + 46, z}, {4005, y + 66, z}, 1.2f, 1.2f, c);
            addAerial({3935, y + 44, z}, {4035, y + 44, z}, 2.5f);                 // boom girder (a box 4 m by 6 m)
            addAerial({4005, y + 46, z}, {4005, y + 66, z}, 0.6f);
            addAerial({4005, y + 66, z}, {3940, y + 46, z}, 0.2f);
            addAerial({4005, y + 66, z}, {4035, y + 46, z}, 0.2f);
            m.beam({4005, y + 66, z}, {3940, y + 46, z}, 0.4f, 0.4f, c);
            m.beam({4005, y + 66, z}, {4035, y + 46, z}, 0.4f, 0.4f, c);
            m.box({4000, y + 46, z - 5}, {4012, y + 52, z + 5}, cr, cr, 1.f);
        }
        RNG cr2(77);
        for (float z = 480; z < 1320; z += 14) {
            if (cr2.chance(0.25f)) continue;
            for (float x = 4030; x < 4068; x += 3.0f) {
                if (cr2.chance(0.2f)) continue;
                int stack = cr2.irange(1, 4);
                float y = terrain(x, z);
                for (int s = 0; s < stack; s++)
                    mb(x, z).box({x, y + s * 2.6f, z}, {x + 2.5f, y + (s + 1) * 2.6f - 0.05f, z + 12}, CONT[cr2.irange(0, 5)], CONT[cr2.irange(0, 5)], 0.85f);
                addPlat({x, x + 2.5f, z, z + 12, y + stack * 2.6f, y + stack * 2.6f, y - 1, 0, PK_BUILDING});
            }
        }
    }
}

// ---------------------------------------------------------------- waterfront
void World::buildWaterfront() {
    RNG r(3939);
    Color wood = col(140, 112, 82, M_WOOD), pale = col(222, 216, 200, M_HOUSE), roof = col(120, 120, 118, M_ROOF);
    // Ferry Building with its clock tower
    {
        float y = terrain(1290, -200);
        Color w = col(226, 216, 196, M_HOUSE);
        addBox(1282, -292, 1312, -108, y - 3, y + 15, PK_BUILDING, w, roof);
        MeshBuilder& m = mb(1296, -200);
        m.box({1289, y + 15, -207}, {1303, y + 46, -193}, w, w, 1.f);
        m.box({1290.5f, y + 46, -205.5f}, {1301.5f, y + 62, -194.5f}, w, w, 1.f);
        m.box({1292, y + 62, -204}, {1300, y + 72, -196}, w, w, 1.f);
        Color face = col(250, 248, 235, M_EMISSIVE);
        m.box({1288.8f, y + 50, -203}, {1303.2f, y + 57, -197}, face, face, 1.f);
        m.box({1292.5f, y + 50, -205.7f}, {1299.5f, y + 57, -194.3f}, face, face, 1.f);
        m.prism({1296, y + 72, -200}, 4, 6, 0.3f, 10, w, w, PI / 4);
        addPlat({1289, 1303, -207, -193, y + 72, y + 72, y, 0, PK_BUILDING});
    }
    // Piers along the Embarcadero
    for (float zc : {-800.f, -660.f, -520.f, -380.f, 50.f, 180.f, 480.f}) {
        float root = 1290, x1 = 1480;   // the shed and the piles stand from the root out
        auto lowest = [&](float x) {
            float h = 1e9f;
            for (float z = zc - 15; z <= zc + 15; z += 2.5f) h = std::min(h, terrain(x, z));
            return h;
        };
        // level with the lowest point of the promenade across its root, so nowhere along it is there a lip a
        // rolling board can't ride up (the promenade falls across the width)
        float x0 = root, y = lowest(root) + 0.02f;
        if (y < 2.4f) {
            // The north end of the promenade runs out past the seawall: at z -800 the shore has already dropped into
            // the bay at the root. Run the deck back west over the shore to where the promenade is still up at its
            // height across the whole width, and build it at that height, so you roll straight off the promenade
            // onto it (never under the bay, and no step up out of the water at its end).
            while (x0 > root - 40 && lowest(x0) < 2.4f) x0 -= 1;
            y = std::max(lowest(x0), 2.0f) + 0.02f;
        }
        MeshBuilder& m = mb(1380, zc);
        m.box({x0, -3, zc - 15}, {x1, y, zc + 15}, col(110, 100, 90), wood, 0.7f);
        addPlat({x0, x1, zc - 15, zc + 15, y, y, -4, 0, PK_PIER});
        for (float x = root + 10; x < x1; x += 15)
            for (int sd = -1; sd <= 1; sd += 2) m.beam({x, -4, zc + sd * 14}, {x, y - 0.5f, zc + sd * 14}, 0.6f, 0.6f, col(80, 70, 60, M_WOOD));
        addBox(root + 12, zc - 11, x1 - 8, zc + 11, y - 0.5f, y + 11, PK_BUILDING, pale, roof);
        addBox(root + 4, zc - 13, root + 12, zc + 13, y - 0.5f, y + 14, PK_BUILDING, col(236, 230, 214, M_HOUSE), col(200, 195, 185, M_ROOF));
        m.gable(root + 12, x1 - 8, zc - 11, zc + 11, y + 11, 3.5f, 0, roof, pale);
    }
    // Pier 39
    {
        float x0 = 990, x1 = 1060, z0 = -1300, z1 = -1105;
        float y = std::max(terrain(1025, -1112), 2.0f) + 0.02f;
        MeshBuilder& m = mb(1025, -1200);
        m.box({x0, -3, z0}, {x1, y, z1}, col(110, 100, 90), wood, 0.7f);
        addPlat({x0, x1, z0, z1, y, y, -4, 0, PK_PIER});
        static const Color P39_WALL[] = {
            col(156, 118, 86), col(164, 88, 72), col(114, 136, 152),
            col(214, 198, 168), col(138, 152, 134), col(188, 146, 98),
            col(136, 102, 78), col(196, 178, 146)
        };
        static const Color P39_ROOF[] = {
            col(86, 62, 48, M_ROOF), col(68, 74, 82, M_ROOF), col(112, 66, 52, M_ROOF)
        };
        static const Color P39_UMB[] = {
            col(196, 48, 46), col(36, 76, 134), col(224, 174, 46),
            col(42, 132, 128), col(236, 228, 210), col(176, 82, 42)
        };
        static const Color P39_BLOSSOM[] = {
            col(236, 92, 118), col(246, 206, 74), col(242, 238, 228), col(224, 122, 68)
        };
        int rowIdx = 0;
        for (float z = z0 + 8; z < z1 - 20; z += 18, rowIdx++) {
            bool southEnd = (z + 18 >= z1 - 20);
            for (int sd = -1; sd <= 1; sd += 2) {
                float sx0 = sd < 0 ? x0 + 2 : x1 - 16, sx1 = sx0 + 14;
                float bh = r.range(6.2f, 9.2f);
                RNG pr(hashu((int)z, sd + 2, 3939)); // local variety so global r stays clean
                Color baseC = P39_WALL[pr.irange(0, 7)];
                Color c = withMat(jitterC(baseC, pr, 0.08f), M_HOUSE);
                Color roofC = P39_ROOF[pr.irange(0, 2)];
                Color trimC = col(236, 228, 210, M_WOOD);
                addBox(sx0, z, sx1, z + 15, y, y + bh, PK_BUILDING, c, roofC);
                // Timber roofline fascia & pitched maritime gable roof (clears shopfront y+4.5)
                m.box({sx0 - 0.18f, y + bh - 0.35f, z - 0.18f}, {sx1 + 0.18f, y + bh + 0.08f, z + 15.18f}, trimC, 1.f);
                m.gable(sx0 - 0.3f, sx1 + 0.3f, z - 0.25f, z + 15.25f, y + bh + 0.08f, pr.range(1.8f, 2.8f),
                        (rowIdx + (sd > 0 ? 1 : 0)) & 1, roofC, withMat(scaleC(baseC, 0.94f), M_PLAIN));

                // Authentic Wharf storefronts along the inner boardwalk promenade
                int facing = sd < 0 ? 3 : 2;
                ShopfrontSpec p39Spec;
                p39Spec.x0 = sx0; p39Spec.z0 = z; p39Spec.x1 = sx1; p39Spec.z1 = z + 15;
                p39Spec.facing = facing; p39Spec.dist = SD_WHARF;
                p39Spec.hasFixedFloorY = true; p39Spec.fixedFloorY = y; p39Spec.withOutdoorProps = false;
                addShopfront(*this, m, p39Spec);
                // Welcoming south-facing storefronts on the two entrance buildings facing Fisherman's Wharf
                if (southEnd) {
                    p39Spec.facing = 1;
                    addShopfront(*this, m, p39Spec);
                }

                // Boardwalk outdoor dining & street-life props along building edges, keeping x=1010..1040 wide open (30+ m)
                float wallX = sd < 0 ? sx1 : sx0;
                float inX = sd < 0 ? 1.f : -1.f;
                // Planters flanking the 3 m breezeways between buildings (never blocking shop doors)
                if (rowIdx > 0) {
                    float px = wallX + inX * 1.15f, pz = z - 1.5f;
                    addStaticProp({inst::SP_PLANTER, (uint8_t)((rowIdx + (sd > 0)) & 1), 0, px, y, pz, PI * 0.5f, 0.f, 1.f,
                                   P39_BLOSSOM[pr.irange(0, 3)]});
                }
                // Angled A-frame chalkboard menu near building corners
                if (pr.chance(0.7f)) {
                    float mx = wallX + inX * 1.95f;
                    float mz = pr.chance(0.5f) ? z + 1.15f : z + 13.85f;
                    float myaw = sd < 0 ? 0.35f : (PI - 0.35f);
                    addStaticProp({inst::SP_MENU_AFRAME, (uint8_t)pr.irange(0, 1), 0, mx, y, mz, myaw, 0.f, 1.f,
                                   P39_UMB[pr.irange(0, 5)]});
                }
                // Outdoor bistro cafe tables with colorful umbrellas & seated diners (stay outside x=1010..1040 tourist/skate lane)
                if (pr.chance(0.75f)) {
                    float tx = wallX + inX * 2.85f;
                    float tzs[2] = {z + 4.3f, z + 10.7f};
                    int nTab = pr.chance(0.6f) ? 2 : 1;
                    int startK = (nTab == 1 && pr.chance(0.5f)) ? 1 : 0;
                    for (int k = startK; k < startK + nTab; k++) {
                        float tz = tzs[k];
                        Color umb = P39_UMB[pr.irange(0, 5)];
                        uint8_t var = (uint8_t)pr.irange(0, 1);
                        emitCafeTable(*this, {tx, y, tz}, PI * 0.5f, var, umb, 0.38f, 0.76f, -0.2f);
                    }
                }
            }
        }
        m.prism({1025, y, z0 + 15}, 12, 7, 7, 4, col(240, 220, 200), col(200, 60, 60));
        m.prism({1025, y + 4, z0 + 15}, 12, 8, 0.3f, 4, col(200, 60, 60, M_ROOF), col(200, 60, 60, M_ROOF));
        addPlat({1018, 1032, z0 + 8, z0 + 22, y + 8, y + 8, y, 0, PK_BUILDING});
        for (int k = 0; k < 6; k++) { // sea lion docks
            float dx = x0 - 30 + (k % 3) * 9, dz = z0 + 30 + (k / 3) * 12;
            m.box({dx, -0.2f, dz}, {dx + 7, 0.4f, dz + 9}, col(120, 105, 85, M_WOOD));
            for (int s = 0; s < 4; s++) {
                float sx = dx + r.range(1, 6), sz = dz + r.range(1, 8);
                m.obox({sx, 0.6f, sz}, {0.9f, 0.25f, 0.35f}, r.range(0, 6), 0, col(70, 55, 45));
            }
        }
    }
    // Hyde Street Pier with the Balclutha tall ship
    {
        float y = std::max(terrain(470, -1130), 2.0f);
        addBox(462, -1270, 476, -1125, -3, y, PK_PIER, col(110, 100, 90), wood);
        MeshBuilder& m = mb(495, -1200);
        m.obox({495, 1.5f, -1200}, {35, 3.5f, 5.5f}, -PI / 2, 0, col(28, 28, 30));
        m.obox({495, 5.1f, -1200}, {34, 0.2f, 5.2f}, -PI / 2, 0, col(150, 120, 90, M_WOOD));
        // the hull is solid (it ran 489.5..500.5 x -1235..-1165, keel underwater, deck at 5.3): boats bump it (#63)
        addPlat({489.5f, 500.5f, -1235, -1165, 5.3f, 5.3f, -2, 0, PK_BUILDING});
        for (int k = -1; k <= 1; k++) {
            float mz = -1200 + k * 18;
            m.beam({495, 5, mz}, {495, 40, mz}, 0.6f, 0.6f, col(110, 85, 60, M_WOOD));
            for (float yy : {16.f, 25.f, 33.f}) m.beam({488, yy, mz}, {502, yy, mz}, 0.35f, 0.35f, col(110, 85, 60, M_WOOD));
        }
    }
    // Ghirardelli Square sign building
    {
        float x = 300, z = -1060, y = terrain(x, z);
        addBox(x - 20, z - 12, x + 20, z + 12, y - 1, y + 14, PK_BUILDING, col(170, 80, 60, M_HOUSE), col(110, 60, 50, M_ROOF));
        mb(x, z).box({x - 14, y + 14, z - 1}, {x + 14, y + 18, z + 1}, col(255, 240, 200, M_EMISSIVE));
    }
}

// ---------------------------------------------------------------- meta: teleports, tokens, labels, paths, people
// Writes zero geometry to builders (safe to run concurrently with stage-3 baking).
void World::buildMeta() {
    auto G = [&](float x, float z) { return ground(x, z, 200); };
    auto spot = [&](const char* n, float x, float z, float yaw) { spots.push_back({n, {x, G(x, z), z}, yaw}); };
    spot("Embarcadero Plaza", 1176, -231, 0);
    spot("Golden Gate Bridge", -1092, -1010, -PI / 2);
    spot("Twin Peaks", -282, 878, -0.6f);
    spot("Lombard Street", gx(16) - 4, gz(3), 0);
    spot("Painted Ladies", -300, 170, 0);
    spot("Bay Bridge", 1500, 339, 0);
    spot("Ocean Beach", -1430, -100, PI / 2);
    spot("Union Square", gx(19) + 15, gz(6) + 15, 0);
    spot("Coit Tower", 880, -855, PI / 2);
    spot("Vista Point (Marin)", -1095, -2400, PI / 2);
    spot("SFO Airport", 2010, 2095, PI);
    {
        // on the platform, inside the line of wire poles (lateral 6.4) so the ride down it is clear
        Vector3 p = trackPoint(stations[0].s - 30, 5.2f, nullptr);
        spots.push_back({"Caltrain 4th & King", {p.x, ground(p.x, p.z, 200), p.z}, PI / 2});
    }
    spot("Menlo Park", mp.node(5, 0).x - 20, mp.node(0, 4).y + 2.4f, PI);

    auto tok = [&](const char* n, float x, float z) { tokens.push_back({{x, G(x, z) + 1.4f, z}, n}); };
    tok("Coit Tower", 880, -904);   // behind the tower, well away from the teleport spot on the south plaza
    tok("Golden Gate Bridge", -1100, -1690);
    tok("Twin Peaks", -300, 905);
    tok("Lombard Street", gx(17) + 3, gz(3));
    tok("Painted Ladies", -330, 170);
    tok("Ferry Building", 1276, -200);
    tok("Yerba Buena Island", 2620, 335);
    tok("Ocean Beach", -1440, 600);
    tok("Vista Point", -1060, -2420);
    tok("Palace of Fine Arts", -830, -1010);
    tok("Union Square", gx(19) + 30, gz(6) + 55);
    tok("Oracle Park", 1235, 690);
    tok("Dolores Park", gx(12) + 55, gz(17) + 30);
    tok("Sutro Tower", -470, 800);
    // on the open quay between the cranes' landward legs (x <= 4017.7) and the container field (x >= 4030), midway
    // between the cranes at z 890 and 1020 (legs at z +-9): clear of every leg and every (RNG-stacked) container, so
    // you roll right up to it (it used to sit on a 3-high container stack, 7.8 m up, which no ollie can reach)
    tok("Port of Oakland", 4024, 955);
    tok("Pier 39", 1025, -1265);   // on the deck just south of the carousel (+z) (1018..1032, -1292..-1278), not on its 8 m roof
    tok("Salesforce Tower", 1100, 210);
    tok("Embarcadero Plaza", 1230, -256);
    tok("SFO Runway 28R", 1560, 2262);
    tok("Alcatraz", 263, -1893);   // out in the yard: skate in the front door and through the cellhouse to get it
    {
        Vector3 p = trackPoint(stations[0].s + 27, 6.2f, nullptr);
        tokens.push_back({{p.x, ground(p.x, p.z, 200) + 1.4f, p.z}, "4th & King"});
        p = trackPoint(stations.back().s + 30, 6.2f, nullptr);
        tokens.push_back({{p.x, ground(p.x, p.z, 200) + 1.4f, p.z}, "Menlo Park Station"});
    }
    tok("Santa Cruz Avenue", mp.node(4, 0).x + 30, mp.node(0, 4).y + 2.4f);
    tok("Bayfront Campus", 3285, mp.node(0, 4).y + 2.4f);
    tok("Oak-lined streets", mp.node(10, 0).x + 70, mp.node(0, 7).y + 2.4f);

    labels = {{"PACIFIC OCEAN", -1650, 400, 2}, {"SAN FRANCISCO BAY", 2000, -800, 2}, {"GOLDEN GATE", -1100, -1700, 1},
              {"MARIN HEADLANDS", -1500, -2700, 1}, {"ALCATRAZ", 300, -1960, 0}, {"ANGEL ISLAND", 330, -3000, 0},
              {"OAKLAND", 4380, -400, 1}, {"TREASURE ISLAND", 2650, -380, 0}, {"FINANCIAL DISTRICT", 1030, -320, 0},
              {"SOMA", 800, 500, 0}, {"MISSION", 250, 950, 0}, {"SUNSET", -950, 900, 0}, {"RICHMOND", -950, -250, 0},
              {"PRESIDIO", -1200, -850, 0}, {"MARINA", -500, -980, 0}, {"NOB HILL", 520, -380, 0},
              {"NORTH BEACH", 750, -780, 0}, {"GOLDEN GATE PARK", -950, 335, 0}, {"TWIN PEAKS", -290, 850, 0},
              {"HAIGHT", -300, 450, 0}, {"PACIFIC HEIGHTS", -150, -600, 0}, {"BAY BRIDGE", 2000, 300, 0}, {"SFO AIRPORT", 2000, 1980, 1}, {"MENLO PARK", 1700, 9100, 2},
              {"EL CAMINO REAL", 2190, 9900, 0}, {"SANTA CRUZ AVE", 1700, 9395, 0}, {"CALTRAIN", 2470, 9150, 0},
              {"LINFIELD OAKS", 2850, 9700, 0}, {"BAYFRONT", 3450, 9200, 1}, {"STANFORD", 2300, 10900, 1},
              {"WOODSIDE HILLS", 1150, 10200, 0}, {"SALT PONDS", 3760, 10000, 0}};

    RNG r(606);
    struct TS { float x, z, rad; int n; };
    TS ts[] = {
        // Golden Gate Vista Point (west and east overlooks) & Twin Peaks
        {-1132, -2408, 18, 22}, {-1068, -2402, 14, 14}, {-285, 885, 22, 24},
        // Alamo Square (Painted Ladies), Ferry Building / Embarcadero Plaza, Coit Tower, Palace of Fine Arts
        {-330, 175, 32, 34},    {1250, -224, 14, 22},   {1277, -170, 12, 26},
        {880, -856, 16, 24},    {-830, -1040, 26, 26},
        // Fisherman's Wharf, Pier 39 (entrance, mid boardwalk, carousel/sea lions), Hyde St Pier, Ghirardelli Sq
        {1025, -1125, 14, 24},  {1025, -1180, 16, 28},  {1025, -1248, 16, 26},
        {950, -1095, 28, 30},   {700, -1080, 42, 44},   {469, -1195, 6, 16},    {300, -1036, 18, 22},
        // Lombard Street (Hyde St top & Leavenworth St bottom photo viewpoints)
        {gx(16), gz(3), 18, 24}, {gx(17), gz(3), 20, 32},
        // Union Square, Chinatown (Grant Ave), North Beach (Washington Square)
        {gx(19) + 55, gz(6) + 55, 36, 48}, {gx(19), gz(5), 24, 24}, {gx(19), gz(4), 24, 22},
        {gx(20) + 55, gz(2) + 55, 24, 22},
        // SFO Airport & Menlo Park
        {1815, 1880, 25, 18},   {2380, 9400, 14, 10},   {1900, 9418, 30, 12},
        // Alcatraz: by the front door, in the yard, on the pier
        {360, -1900, 4, 8},     {263, -1900, 12, 14},   {438, -1886, 8, 10}
    };
    // tourists stand on the ground (the terrain, or a kerb or plaza a step up from it), not on whatever roof or
    // monument top is highest there. Where that ground is a roadway or the water, they stand on a deck or pier
    // above it instead (SFO's departures level, the piers), if there is one. A spot inside a building or a
    // monument, or out in the traffic, is skipped and another one tried, so each landmark still gets its crowd
    auto road = [&](float x, float z, bool deck) {   // on a car path (on a deck or not), or a city-grid street
        for (size_t k = 0; k < carPaths.size(); k++) {
            const Path& P = carPaths[k];
            if (P.onDeck != deck) continue;
            for (size_t s = 0; s + 1 < P.p.size(); s++)
                if (distToSeg2D(x, z, P.p[s].x, P.p[s].y, P.p[s + 1].x, P.p[s + 1].y) < carPathLanes[k] * 4.f) return true;
        }
        if (deck) return false;
        // fast O(1) check against the nearest grid street edges (same logic as nearGridStreet, using exact roadHalf)
        for (const Grid* g : {&sf, &oak, &mp}) {
            float rad = g->roadHalf;
            float ui = (x - g->x0) / g->sp, uj = (z - g->z0) / g->sp;
            int ri = (int)lroundf(ui), rj = (int)lroundf(uj);
            if (fabsf(ui - ri) * g->sp < rad)
                for (int j = (int)floorf(uj) - 1; j <= (int)floorf(uj) + 1; j++)
                    if (g->in(ri, j) && g->edge(ri, j, 2) &&
                        distToSeg2D(x, z, g->node(ri, j).x, g->node(ri, j).y, g->node(ri, j + 1).x, g->node(ri, j + 1).y) < rad)
                        return true;
            if (fabsf(uj - rj) * g->sp < rad)
                for (int i = (int)floorf(ui) - 1; i <= (int)floorf(ui) + 1; i++)
                    if (g->in(i, rj) && g->edge(i, rj, 0) &&
                        distToSeg2D(x, z, g->node(i, rj).x, g->node(i, rj).y, g->node(i + 1, rj).x, g->node(i + 1, rj).y) < rad)
                        return true;
        }
        return false;
    };
    auto deckOver = [&](float x, float z, float y) {   // the lowest deck or pier over y (up to 10 m up), else 1e9
        float best = 1e9f, lim = std::max(terrain(x, z), 0.f) + 10.f;
        int i = (int)floorf((x - PG_X0) / PG_CELL), j = (int)floorf((z - PG_Z0) / PG_CELL);
        if (i < 0 || j < 0 || i >= pgW || j >= pgH) return best;
        for (int idx : pgrid[(size_t)j * pgW + i]) {
            const Platform& pl = plats[idx];
            if ((pl.kind == PK_DECK || pl.kind == PK_PIER) && pl.contains(x, z) && std::min(pl.x1 - pl.x0, pl.z1 - pl.z0) > 4.f) {
                float t = pl.top(x, z);
                if (t > y + STEP_UP && t <= lim) best = std::min(best, t);
            }
        }
        return best;
    };
    for (auto& t : ts)
        for (int k = 0, tries = 0; k < t.n && tries < t.n * 10; tries++) {
            float a = r.range(0, TAU_F), d = r.range(2, t.rad);
            float x = t.x + cosf(a) * d, z = t.z + sinf(a) * d;
            if (onBridge(x, z) || fabsf(x + 1100) < 17) continue;
            // keep static tourists off Lombard's crooked brick roadway and terraced garden beds (walkers use the side stairs)
            if (x > LOMBARD_X0 - 4.f && x < LOMBARD_X1 + 4.f && fabsf(z - LOMBARD_ZC) < LOMBARD_WALL_Z + 0.5f) continue;
            Vector3 p = {x, ground(x, z, terrain(x, z)), z};
            if (isWater(x, z, p.y) || road(x, z, false)) {
                p.y = deckOver(x, z, p.y);
                if (p.y > 1e8f || ground(x, z, p.y) > p.y + 0.05f || road(x, z, true)) continue;
            }
            Vector3 tmp = p;
            Vector2 n;
            if (collide(tmp, 0.5f, p.y, 1.8f, &n) || solidAt({x, p.y + 0.6f, z}, true)) continue;
            tourists.push_back(p);
            k++;
        }
    // people out on the lawns of the parks on a blanket, many with a laptop (this is San Francisco)
    {
        RNG lr(4242);   // its own stream, so nothing else in the city moves
        struct Lawn { float x0, z0, x1, z1; int n; };
        const Lawn lawns[] = {{gx(12) + 6, gz(17) + 6, gx(13) - 6, gz(18) - 6, 22},   // Dolores Park
                              {gx(9) + 8, gz(11) + 8, gx(10) - 8, gz(12) - 8, 7},     // Alamo Square
                              {gx(20) + 8, gz(2) + 8, gx(21) - 8, gz(3) - 8, 6},      // Washington Square
                              {gx(11) + 8, gz(5) + 8, gx(12) - 8, gz(6) - 8, 5}};     // Lafayette Park
        for (auto& l : lawns)
            for (int k = 0, tries = 0; k < l.n && tries < l.n * 12; tries++) {
                float x = lr.range(l.x0, l.x1), z = lr.range(l.z0, l.z1);
                Vector3 p = {x, G(x, z), z}, tmp = p;
                Vector2 n;
                if (collide(tmp, 0.9f, p.y, 1.2f, &n)) continue;
                if (fabsf(terrain(x + 1, z) - terrain(x - 1, z)) > 0.6f || fabsf(terrain(x, z + 1) - terrain(x, z - 1)) > 0.6f) continue;   // too steep to sit
                bool close = false;
                for (auto& s : seats) if (s.grass && sq(s.pos.x - x) + sq(s.pos.z - z) < 9) close = true;
                if (close) continue;
                seats.push_back({p, lr.range(-PI, PI), true});
                k++;
            }
    }
}

// ---------------------------------------------------------------- generation order
// The promenades the walkers follow (waterfront, the Great Highway, the Marina Green). Laid out before the parks, so
// no solid tree is planted on them (walkers don't dodge trunks).
void World::buildPedPaths() {
    auto pedPath = [&](std::vector<Vector2> pts, float spacing = 11.f, float laneHalf = 1.0f,
                       bool onDeck = false, bool keepRight = false, bool stairs = false) {
        Path P;
        P.p = std::move(pts);
        P.spacing = spacing;
        P.laneHalf = laneHalf;
        P.onDeck = onDeck;
        P.keepRight = keepRight;
        P.stairs = stairs;
        P.finish();
        pedPaths.push_back(P);
    };
    pedPath({{1296, -950}, {1296, -300}});
    pedPath({{1278, -100}, {1278, 600}});
    pedPath({{-1435, -420}, {-1435, 1700}});
    pedPath({{-900, -1075}, {-200, -1080}});
    // Fisherman's Wharf waterfront promenade (dense tourist stream)
    pedPath({{1278, -1000}, {1100, -1090}, {700, -1120}}, 4.5f, 1.8f);
    // Pier 39 central boardwalk (between shops/tables at x=1009/1041 and south of the carousel at z=-1278)
    pedPath({{1025, -1110}, {1025, -1270}}, 3.2f, 7.0f, true);
    // Union Square strolling perimeter loop (clear of corner palms at +-32, ledges, and NE terrace)
    {
        float ux = (gx(19) + gx(20)) * 0.5f, uz = (gz(6) + gz(7)) * 0.5f;
        pedPath({{ux - 38, uz - 38}, {ux + 38, uz - 38}, {ux + 38, uz + 38},
                 {ux - 38, uz + 38}, {ux - 38, uz - 38}}, 5.0f, 2.0f);
    }
    // Lombard Street north & south brick side stairs: walkers climb up and descend keeping to their right
    {
        float zOff = (LOMBARD_WALL_Z + 0.27f + LOMBARD_STAIR_OUT) * 0.5f;
        pedPath({{LOMBARD_X0 + 0.5f, LOMBARD_ZC - zOff}, {LOMBARD_X1 - 0.5f, LOMBARD_ZC - zOff}}, 3.0f, 0.24f, false, true, true);
        pedPath({{LOMBARD_X0 + 0.5f, LOMBARD_ZC + zOff}, {LOMBARD_X1 - 0.5f, LOMBARD_ZC + zOff}}, 3.0f, 0.24f, false, true, true);
    }
}

void World::generate(void (*progress)(const char*, float)) {
    // between steps: hand whatever the early bake has finished to the GPU
    auto step = [&](const char* msg, float f) { if (bake) uploadReady(); progress(msg, f); };
    step("Shaping the hills of San Francisco", 0.02f);
    buildHeightfield();
    sf.x0 = -1375; sf.z0 = -1095; sf.sp = 110; sf.ni = 25; sf.nj = 27;
    oak.x0 = 4080; oak.z0 = -1565; oak.sp = 95; oak.ni = 7; oak.nj = 36;
    buildGrid(sf);
    buildGrid(oak);
    sf.setEdge(16, 3, 0, false); // Lombard's crooked block replaces the straight street
    sf.setEdge(20, 2, 0, false); // Coit Tower's base (880, -880) stands on this block of the street up Telegraph Hill
    step("Laying the ground", 0.25f);
    buildTerrainMesh();
    buildBackdrop();
    if (earlyBake || freezeEarly) startEarlyBakeStage(0);
    step("Paving the streets", 0.4f);
    beginCityBatch();
    buildRoads(sf, 0);
    buildRoads(oak, 0);
    buildMarket();
    buildLombard();
    buildTramLines();
    endCityBatch(*this);
    step("Building the Golden Gate Bridge", 0.5f);
    buildGoldenGate();
    buildBayBridge();
    if (earlyBake || freezeEarly) startEarlyBakeStage(1);
    step("Raising landmarks", 0.58f);
    buildLandmarks();
    buildWaterfront();
    buildSkateSpots();
    buildAirport();
    step("Laying Caltrain down the Peninsula", 0.62f);
    buildCaltrain();
    step("Planting the oaks of Menlo Park", 0.64f);
    beginCityBatch();
    buildMenlo();
    endCityBatch(*this);
    buildGondolas();
    // nothing from here on builds south of SFO, so the Peninsula and Menlo Park can bake while the city goes up
    if (earlyBake || freezeEarly) startEarlyBakeStage(2);
    step("Building neighborhoods", 0.66f);
    beginCityBatch();
    buildBlocks(sf, false);
    buildBlocks(oak, true);
    endCityBatch(*this);
    step("Planting trees and parking cars", 0.8f);
    beginCityBatch();
    buildStreetFurniture(sf, false);
    buildIntersections(sf);
    buildStreetFurniture(oak, true);
    buildPedPaths();
    buildParks();
    // cable car lines (Powell-Hyde and California): laid before planFoliage/stage-3 freeze so buildMeta() writes zero geometry
    {
        auto cablePath = [&](Vector2 a, Vector2 b) {
            Path P;
            P.p = {a, b};
            P.finish();
            cablePaths.push_back(P);
            Vector2 d = Vector2Normalize(Vector2Subtract(b, a)), r = {-d.y, d.x};
            Color steel = col(120, 122, 128, M_METAL), slot = col(30, 30, 32, M_GROUND);
            roadStrip(*this, Vector2Add(a, Vector2Scale(r, 0.75f)), Vector2Add(b, Vector2Scale(r, 0.75f)), 0.06f, 0.06f, 0, 0.11f, steel, 6.f, true);
            roadStrip(*this, Vector2Subtract(a, Vector2Scale(r, 0.75f)), Vector2Subtract(b, Vector2Scale(r, 0.75f)), 0.06f, 0.06f, 0, 0.11f, steel, 6.f, true);
            roadStrip(*this, a, b, 0.03f, 0.03f, 0, 0.11f, slot, 6.f, true);
        };
        cablePath({gx(19), gz(8)}, {gx(19), gz(1)});
        cablePath({gx(23), gz(6)}, {gx(14), gz(6)});
    }
    endCityBatch(*this);
    planFoliage();
    if (earlyBake || freezeEarly) startEarlyBakeStage(3);
    step("Drawing the map", 0.9f);
    buildMeta();
    step("Uploading to the GPU", 0.96f);
}
