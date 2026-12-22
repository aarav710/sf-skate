// Headless checks: collisions, water, jet ski dismount, bridges, teleports, tokens, street furniture.
#include "sim_harness.h"

void testWorld() {
    char b[256];
    {   // find a real rowhouse facing a street and ride into it
        const Platform* tgt = nullptr;
        for (auto& pl : W.plats)
            if (pl.kind == PK_BUILDING && pl.x0 > -1300 && pl.x0 < 1000 && pl.z0 > -600 && pl.z0 < 1500 && pl.x1 - pl.x0 > 15 &&
                pl.z1 - pl.z0 > 6 && pl.h0 - W.terrain(pl.x0, (pl.z0 + pl.z1) / 2) > 6 &&
                W.zoneFlags(pl.x0 - 6, (pl.z0 + pl.z1) / 2, false) == 0 &&
                fabsf(W.terrain(pl.x0 - 6, (pl.z0 + pl.z1) / 2) - W.terrain(pl.x0 - 1, (pl.z0 + pl.z1) / 2)) < 0.3f) {
                Vector3 q = {pl.x0 - 6, W.terrain(pl.x0 - 6, (pl.z0 + pl.z1) / 2), (pl.z0 + pl.z1) / 2};
                Vector2 n;
                Vector3 q2 = q;
                if (!W.collide(q2, 1.0f, q.y, 1.7f, &n)) { tgt = &pl; break; }
            }
        check(tgt != nullptr, "found a test building", "");
        if (tgt) {
            float zc = (tgt->z0 + tgt->z1) / 2;
            Sim s; s.spawn(tgt->x0 - 6, zc, 0, 13);
            bool bailed = s.run(120, Input{}, [](Player& p) { return p.state == Player::BAIL; });
            snprintf(b, sizeof b, "bailed=%d x=%.1f wall at %.1f", bailed, s.p.pos.x, tgt->x0);
            check(bailed && s.p.pos.x < tgt->x0, "hitting a wall fast bails", b);
            Sim s2; s2.spawn(tgt->x0 - 6, zc, 0, 2);
            Input in; in.push = true;
            s2.run(400, in);
            snprintf(b, sizeof b, "x=%.1f state=%d wall at %.1f", s2.p.pos.x, s2.p.state, tgt->x0);
            check(s2.p.pos.x < tgt->x0, "buildings are solid", b);
        }
    }
    {   // ride at the Salesforce and Transamerica towers from 8 directions: the skater must stop at the drawn glass,
        // not metres inside it (#65). Salesforce: 16-gon of radius 23 (apothem 22.6); Transamerica: square base +-18
        // tapering to the apex 170 m up. Measures the closest the skater gets (radius / largest axis offset).
        struct T { const char* name; float cx, cz, lo, hi; bool square; };
        const T towers[] = {{"Salesforce walls at the glass", (gx(22) + gx(23)) / 2, (gz(11) + gz(12)) / 2, 21.5f, 24.0f, false},
                            {"Transamerica walls at the glass", (gx(21) + gx(22)) / 2, (gz(5) + gz(6)) / 2, 17.3f, 18.8f, true}};
        for (const T& t : towers) {
            float worstIn = 1e9f, worstOut = 0;
            for (int k = 0; k < 8; k++) {
                float a = k * PI / 4, d0 = (t.lo + 7) / (t.square ? std::max(fabsf(cosf(a)), fabsf(sinf(a))) : 1.f);
                Sim s; s.spawn(t.cx + cosf(a) * d0, t.cz + sinf(a) * d0, a + PI, 4);
                float closest = 1e9f;
                s.run(300, Input{}, [&](Player& q) {
                    float dx = q.pos.x - t.cx, dz = q.pos.z - t.cz;
                    closest = std::min(closest, t.square ? std::max(fabsf(dx), fabsf(dz)) : sqrtf(dx * dx + dz * dz));
                    return false;
                });
                worstIn = std::min(worstIn, closest);
                worstOut = std::max(worstOut, closest);
            }
            snprintf(b, sizeof b, "closest %.2f..%.2f m from centre (want %.1f..%.1f)", worstIn, worstOut, t.lo, t.hi);
            check(worstIn >= t.lo && worstOut <= t.hi, t.name, b);
        }
    }
    {   // fast riding into thin solids (poles, house side walls) stops on the near side instead of tunnelling through (issue #83)
        int tried = 0, through = 0;
        std::string first;
        for (const Platform& pl : W.plats) {
            if (pl.kind != PK_POLE && pl.kind != PK_BUILDING) continue;
            bool alongX = pl.x1 - pl.x0 < 0.5f;   // thin across x: ride along +x into it, else thin across z: ride along +z
            if (!alongX && pl.z1 - pl.z0 >= 0.5f) continue;
            float cx = (pl.x0 + pl.x1) / 2, cz = (pl.z0 + pl.z1) / 2;
            float sx = alongX ? pl.x0 - 1.5f : cx, sz = alongX ? cz : pl.z0 - 1.5f;
            float ex = alongX ? pl.x1 + 1.5f : cx, ez = alongX ? cz : pl.z1 + 1.5f;
            float g0 = W.ground(sx, sz, 500), g1 = W.ground(ex, ez, 500);
            if (fabsf(g1 - g0) > 0.1f || fabsf(W.terrain(sx, sz) - g0) > 0.1f) continue;   // flat street, nothing to ride up or onto
            float top = pl.top(cx, cz);
            if (top < g0 + 2.5f || pl.base > g0 + 0.5f) continue;   // a solid the skater can't hop or pass under
            Vector3 q = {sx, g0, sz};
            Vector2 n;
            if (W.collide(q, 0.6f, g0, 1.7f, &n)) continue;   // start spot clear
            for (float dt : {1.f / 60, 1.f / 30}) {
                tried++;
                Player p;
                p.spawn({sx, g0, sz}, alongX ? 0 : PI / 2);
                p.speed = 36;
                Input in; in.tuck = true;
                for (int f = 0; f < (int)(0.3f / dt) && p.state != Player::BAIL; f++) {
                    p.update(dt, in, W);
                    if ((alongX ? p.pos.x > pl.x1 : p.pos.z > pl.z1) && p.pos.y < top) {
                        through++;
                        if (first.empty()) { char w[96]; snprintf(w, sizeof w, " (first: %s at %.1f,%.1f, dt 1/%.0f)", pl.kind == PK_POLE ? "pole" : "wall", cx, cz, 1 / dt); first = w; }
                        break;
                    }
                }
            }
            if (tried >= 800) break;
        }
        snprintf(b, sizeof b, "%d of %d runs at 36 m/s passed through%s", through, tried, first.c_str());
        check(tried > 100 && through == 0, "fast rides don't tunnel thin walls", b);
    }
    {   // Oracle Park's grandstand, scoreboard, Coke bottle and glove are solid (issue #67): push across the field into each
        struct Run { const char* name; float x, z, yaw; bool alongX; float wall; int dir; };
        const Run runs[] = {
            {"grandstand", 1215, 775, PI, true, 1195, -1},          // westward into the stand's 2 m front wall
            {"scoreboard", 1284, 725, -PI / 2, false, 708, -1},     // north into the scoreboard
            {"bottle", 1268, 715, 0, true, 1287.5f, 1},             // east into the bottle's plinth
            {"glove", 1268, 735, 0, true, 1287.5f, 1},              // east into the glove's pedestal
        };
        int ok = 0;
        std::string why;
        for (const Run& r : runs) {
            Sim s; s.spawn(r.x, r.z, r.yaw, 2);
            Input in; in.push = true;
            float deepest = -1e9f;   // furthest past the face, in the direction of travel
            s.run(400, in, [&](Player& q) {
                float c = r.alongX ? q.pos.x : q.pos.z;
                deepest = std::max(deepest, (c - r.wall) * r.dir);
                return false;
            });
            if (deepest < 0) ok++;
            else if (why.empty()) { char w[96]; snprintf(w, sizeof w, " (first miss: %s, %.1f m past its face)", r.name, deepest); why = w; }
        }
        snprintf(b, sizeof b, "%d of 4 ballpark structures stopped the skater%s", ok, why.c_str());
        check(ok == 4, "Oracle Park structures are solid", b);
    }
    {   // Treasure Island's three hangars and the warehouse are solid (issue #135): ride east into each hangar's west face
        // and south into the warehouse's north face, and check nothing else was left inside the new boxes
        struct Run { const char* name; float x, z, yaw; bool alongX; float wall; int dir; };
        const Run runs[] = {
            {"hangar 1", 2498, -470, 0, true, 2510, 1},
            {"hangar 2", 2598, -470, 0, true, 2610, 1},
            {"hangar 3", 2698, -470, 0, true, 2710, 1},
            {"warehouse", 2620, -80, PI / 2, false, -52, 1},
        };
        int ok = 0;
        std::string why;
        for (const Run& r : runs) {
            Sim s; s.spawn(r.x, r.z, r.yaw, 8);
            Input in; in.push = true;
            float deepest = -1e9f;
            s.run(300, in, [&](Player& q) {
                float c = r.alongX ? q.pos.x : q.pos.z;
                deepest = std::max(deepest, (c - r.wall) * r.dir);
                return false;
            });
            if (deepest < 0) ok++;
            else if (why.empty()) { char w[96]; snprintf(w, sizeof w, " (first miss: %s, %.1f m past its face)", r.name, deepest); why = w; }
        }
        // anything placed inside those footprints (tokens, spawn spots, lamps, seats, tourists)?
        auto inBox = [](float x, float z) {
            for (int k = 0; k < 3; k++) if (fabsf(x - (2550 + k * 100)) < 40.5f && fabsf(z + 480) < 30.5f) return true;
            return fabsf(x - 2620) < 50.5f && fabsf(z + 40) < 12.5f;
        };
        int stray = 0;
        for (auto& t : W.tokens) if (inBox(t.pos.x, t.pos.z)) stray++;
        for (auto& sp : W.spots) if (inBox(sp.pos.x, sp.pos.z)) stray++;
        for (auto& l : W.lamps) if (inBox(l.x, l.z)) stray++;
        for (auto& se : W.seats) if (inBox(se.pos.x, se.pos.z)) stray++;
        for (auto& t : W.tourists) if (inBox(t.x, t.z)) stray++;
        snprintf(b, sizeof b, "%d of 4 buildings stopped the skater, %d objects inside them%s", ok, stray, why.c_str());
        check(ok == 4 && stray == 0, "Treasure Island hangars are solid", b);
    }
    {   // the grandstand stands east of the street beside it (issue #140): the lane and sidewalk are clear, no lamp is
        // buried in the wall
        int wallHits = 0, samples = 0;
        for (float z = 686; z < 866; z += 2)
            for (float x : {1148.f, 1152.f, 1157.4f, 1160.f, 1163.f, 1164.f, 1166.f}) {
                samples++;
                for (auto& pl : W.plats)
                    if (pl.kind == PK_BUILDING && pl.contains(x, z) && pl.x1 - pl.x0 < 600 && std::max(pl.h0, pl.h1) - pl.base > 5) { wallHits++; break; }
            }
        int lamps = 0, buried = 0;
        for (auto& p : W.plats) {
            if (p.kind != PK_POLE || p.x1 - p.x0 > 1.8f || p.z1 - p.z0 > 1.8f) continue;
            float x = (p.x0 + p.x1) / 2, z = (p.z0 + p.z1) / 2, tall = std::max(p.h0, p.h1) - p.base;
            if (x > 1140 && x < 1170 && z > 684 && z < 868 && tall > 5.9f && tall < 7.6f) {
                lamps++;
                for (auto& pl : W.plats)
                    if (pl.kind == PK_BUILDING && pl.contains(x, z) && pl.x1 - pl.x0 < 600) { buried++; break; }
            }
        }
        snprintf(b, sizeof b, "%d of %d lane/sidewalk samples inside a building, %d of %d lamps buried", wallHits, samples, buried, lamps);
        check(wallHits == 0 && buried == 0 && lamps >= 3, "Oracle Park street side is clear", b);
    }
    {   // ride into the Pacific
        Sim s; s.spawn(-1440, 0, PI, 6);
        Input in; in.push = true;
        bool splash = s.run(900, in, [](Player& p) { return p.splashed; });
        s.run(200, Input{});
        snprintf(b, sizeof b, "splash=%d respawned at x=%.1f y=%.1f state=%d", splash, s.p.pos.x, s.p.pos.y, s.p.state);
        check(splash && s.p.pos.y > 0.5f && s.p.state == Player::RIDE, "splash + respawn", b);
    }
    {   // piers name the shore they belong to, not the water under them; Alcatraz's dock end isn't the Wharf (#61)
        struct { float x, z; const char* want; } spots[] = {
            {1025, -1280, "Fisherman's Wharf"},   // Pier 39, by the carousel (its token is on the deck at z -1265)
            {1380, -800, "The Embarcadero"}, {1380, -660, "The Embarcadero"}, {1380, -520, "The Embarcadero"},
            {1380, -380, "The Embarcadero"}, {1380, 50, "The Embarcadero"}, {1380, 180, "The Embarcadero"},
            {1380, 480, "The Embarcadero"},
            {469, -1200, "Fisherman's Wharf"},    // Hyde Street Pier
            {440, -1886, "Alcatraz"},             // the Alcatraz dock
            {423, -1916, "Alcatraz"},             // Building 64
            {1600, -730, "San Francisco Bay"}};   // open water past the pier ends is still the bay
        int bad = 0; b[0] = 0;
        for (auto& sp : spots)
            if (std::string(W.district(sp.x, sp.z)) != sp.want && !bad++)
                snprintf(b, sizeof b, "(%.0f,%.0f) says %s, want %s", sp.x, sp.z, W.district(sp.x, sp.z), sp.want);
        check(bad == 0, "piers and Alcatraz dock have the right district", b);
    }
    {   // after a splash off a gentle shore, the respawn stays put: it doesn't roll back into the water (#90)
        struct { float x, z; } starts[] = {{4007.8f, -2575.6f}, {2825.3f, -713.9f}, {-751.0f, -1073.1f}};
        int bad = 0, tried = 0;
        std::string worst;
        for (auto& st : starts) {
            float best = 1e9f, yaw = 0;   // head for the nearest water
            for (int k = 0; k < 64; k++) {
                float a = k * (2 * PI / 64);
                for (float r = 1; r < 40 && r < best; r += 1)
                    if (W.isWater(st.x + cosf(a) * r, st.z + sinf(a) * r, 0)) { best = r; yaw = a; }
            }
            if (best > 39) continue;
            // from the start itself, and from 4 m short of the water: too close for any spot on the way to be
            // saved, so the respawn is the (unchecked) start spot, on the shore slope facing the water
            for (float back : {best, 4.f}) {
                float sx = st.x + cosf(yaw) * (best - back), sz = st.z + sinf(yaw) * (best - back);
                Sim s; s.spawn(sx, sz, yaw, 3);
                Input in; in.push = true;
                if (!s.run(60 * 20, in, [](Player& p) { return p.splashed; })) continue;
                tried++;
                int again = 0;
                for (int f = 0; f < 60 * 15; f++) {
                    s.p.update(1.f / 60, Input{}, W);
                    if (s.p.ev.splash) again++;
                }
                if (again || s.p.state != Player::RIDE) {
                    bad++;
                    char t[96];
                    snprintf(t, sizeof t, " (%.0f,%.0f): %d more splashes", sx, sz, again);
                    worst += t;
                }
            }
        }
        snprintf(b, sizeof b, "%d/%d shores re-splashed%s", bad, tried, worst.c_str());
        check(tried > 0 && bad == 0, "splash respawn stays out of water", b);
    }
    {   // R while riding a jet ski puts you back on land, not on the water where the ski is (issue #69)
        JetSkis js; js.place(W);
        bool found = false;
        Vector3 land{};
        if (!js.skis.empty()) {
            const Vector3 sk = js.skis[0].pos;
            for (float d = 2; d <= 40 && !found; d += 1)
                for (int k = 0; k < 16 && !found; k++) {
                    float a = k * TAU_F / 16, x = sk.x + cosf(a) * d, z = sk.z + sinf(a) * d, h = W.terrain(x, z);
                    if (h < 1.0f || h > 4.f || !W.inPlay(x, z) || W.isWater(x, z, h) || W.solidAt({x, h + 1.2f, z})) continue;
                    bool dry = true;   // clear of water for 6 m around, like a spot the game itself would save
                    for (int j = 0; j < 12 && dry; j++)
                        for (float r = 2; r <= 6 && dry; r += 2) {
                            float qx = x + cosf(j * PI / 6) * r, qz = z + sinf(j * PI / 6) * r;
                            if (W.isWater(qx, qz, W.ground(qx, qz, h + 1.f))) dry = false;
                        }
                    if (dry) { land = {x, W.ground(x, z, h + 2), z}; found = true; }
                }
        }
        Sim s; s.spawn(land.x, land.z, 0);              // on the shore by a moored ski (spawn records it as the safe spot)
        int ski = found ? js.nearest(s.p.pos, 50.f) : -1;
        bool onWater = false;
        if (ski >= 0) {
            js.mount(ski, s.p);
            Input in; in.push = true; in.steer = 0.3f;
            for (int f = 0; f < 60 * 4; f++) js.update(1.f / 60, in, false, s.p, W);
            onWater = js.riding && W.terrain(s.p.pos.x, s.p.pos.z) < 0.05f;
            // what main does on R: leave the ski where it is, then back to the safe spot
            js.skis[js.cur].pos = s.p.pos; js.riding = false; js.cur = -1;
            s.p.respawnSafe(W);
        }
        Vector3 r = s.p.pos;
        float h = W.terrain(r.x, r.z);
        Input hold; hold.brake = true;                   // stand still: a sloped shore mustn't roll you in
        bool splash = s.run(120, hold, [](Player& p) { return p.splashed; });
        snprintf(b, sizeof b, "ski=%d onWater=%d reset to %.0f,%.1f,%.0f terrain=%.1f splash=%d", ski, onWater, r.x, r.y, r.z, h, splash);
        check(ski >= 0 && onWater && h > 0.5f && !W.isWater(r.x, r.z, r.y) && !splash && s.p.state == Player::RIDE, "R on a jet ski resets to land", b);
    }
    {   // stepping off a jet ski onto a sloping shore (Crissy Field, the Marina, Aquatic Park) leaves you a few metres
        // inland with the board at rest: pushing and turning for a few seconds doesn't roll you back into the water (#129)
        struct { float x, z; } probes[] = {{-1000, -1060}, {-700, -1060}, {-600, -1060}, {-400, -1060},
                                           {600, -1120}, {640, -1100}, {680, -1100}, {720, -1100}};
        int tried = 0, bad = 0;
        std::string worst;
        for (auto& pr : probes) {
            // from the dry spot, head for the nearest water: that's where the ski floats
            float best = 1e9f, dir = 0;
            for (int k = 0; k < 64; k++) {
                float a = k * (2 * PI / 64);
                for (float r = 6; r < 120 && r < best; r += 2)
                    if (W.isWater(pr.x + cosf(a) * r, pr.z + sinf(a) * r, 0)) { best = r; dir = a; }
            }
            if (best > 119 || W.isWater(pr.x, pr.z, 0)) continue;
            float wx = pr.x + cosf(dir) * (best + 4), wz = pr.z + sinf(dir) * (best + 4);   // a little off the shore
            for (int mode = 0; mode < 3; mode++) {
                JetSkis js;
                js.skis.push_back({{wx, 0, wz}, dir, 0});
                Sim s; s.spawn(wx, wz, dir);
                js.mount(0, s.p);
                if (!js.dismount(s.p, W)) continue;
                tried++;
                bool splash = false;
                for (int f = 0; f < 60 * 6 && !splash; f++) {
                    Input in;
                    in.push = mode == 0 || f < 10;   // 0: ride off inland; 1, 2: a tap on the push, then coast (2: and a turn)
                    in.steer = mode == 0 ? clampf(wrapPi(dir + PI - s.p.yaw) * 3.f, -1.f, 1.f) : mode == 2 && f >= 20 && f < 40 ? 0.5f : 0.f;
                    s.p.update(1.f / 60, in, W);
                    splash = s.p.splashed;
                }
                if (splash) {
                    bad++;
                    char t[48];
                    snprintf(t, sizeof t, " (%.0f,%.0f) mode %d", pr.x, pr.z, mode);
                    if (worst.size() < 120) worst += t;
                }
            }
        }
        snprintf(b, sizeof b, "%d/%d dismounts splashed%s", bad, tried, worst.c_str());
        check(tried >= 20 && bad == 0, "jet ski dismount doesn't roll back into the water", b);
    }
    {   // ...and the spot it picks is bare ground: not on a pier deck, a prop or a porch, not in a house, no wall in the way (#129)
        int n = 0, bad = 0;
        for (float x = WX0 + 120; x < WX1 - 120; x += 25)
            for (float z = WZ0 + 120; z < WZ1 - 120; z += 25) {
                if (W.terrain(x, z) >= 0.05f || W.solidAt({x, 0.8f, z}) || !W.isWater(x, z, 0)) continue;
                JetSkis js;
                js.skis.push_back({{x, 0, z}, 0, 0});
                Player p; p.spawn({x, 0, z}, 0);
                js.mount(0, p);
                if (!js.dismount(p, W)) continue;
                n++;
                bool walled = false;   // the line from the water to the spot, checked at knee height
                float d = hypotf(p.pos.x - x, p.pos.z - z);
                for (float t = 1; t < d && !walled; t += 1) {
                    float px = x + (p.pos.x - x) * t / d, pz = z + (p.pos.z - z) * t / d;
                    walled = W.solidAt({px, W.terrain(px, pz) + 0.8f, pz});
                }
                if (p.pos.y > W.terrain(p.pos.x, p.pos.z) + 0.3f || W.overPier(p.pos.x, p.pos.z) ||
                    W.houseAt(p.pos.x, p.pos.z, p.pos.y) >= 0 || walled) bad++;
            }
        snprintf(b, sizeof b, "%d of %d dismount spots on a deck, prop, in a house or behind a wall", bad, n);
        check(n > 100 && bad == 0, "jet ski dismount lands on bare ground", b);
    }
    {   // the splash message names the water: ocean, bay, fountain, lake, lagoon, pool, salt pond (rolling in and dropping in)
        float sea = -1440;   // the Pacific, west of the city
        while (!W.isWater(sea, 0, 0) && sea > -3000) sea -= 5;
        float bay = 1500;    // the bay, out past the ends of the Embarcadero piers
        while (!W.isWater(bay, -730, 0) && bay < 3000) bay += 5;
        auto pondOf = [](const char* kind) -> const Pond* {
            for (auto& pd : W.ponds) if (std::string(pd.kind) == kind) return &pd;
            return nullptr;
        };
        const Pond* pool = pondOf("pool");   // a peninsula backyard pool, up on the hills
        const Pond* lagoon = pondOf("lagoon");   // by the Palace of Fine Arts
        const Pond* salt = pondOf("salt pond");   // past the Menlo Park bayfront
        auto mx = [](const Pond* pd) { return pd ? (pd->x0 + pd->x1) / 2 : 0.f; };
        auto mz = [](const Pond* pd) { return pd ? (pd->z0 + pd->z1) / 2 : 0.f; };
        check(std::string(W.district(sea - 20, 0)) == "Pacific Ocean" && std::string(W.district(bay + 20, -730)) == "San Francisco Bay",
              "splash test spots are in the ocean and the bay", "");
        struct { float x, z; const char* msg; } spots[] = {
            {sea - 20, 0, "Splash! Into the ocean"}, {bay + 20, -730, "Splash! Into the bay"},
            {1244.5f, -304, "Splash! Into the fountain"}, {-800, 387, "Splash! Into the lake"},
            {mx(lagoon), mz(lagoon), "Splash! Into the lagoon"}, {mx(pool), mz(pool), "Splash! Into the pool"},
            {mx(salt), mz(salt), "Splash! Into the salt pond"}};
        for (auto& sp : spots)
            for (int air = 0; air < 2; air++) {
                Sim s; s.spawn(sp.x, sp.z, 0);
                if (air) { s.p.state = Player::AIR; s.p.pos.y += 2; }
                bool splash = s.run(120, Input{}, [](Player& p) { return p.splashed; });
                snprintf(b, sizeof b, "%s: splash=%d \"%s\"", air ? "drop" : "roll", splash, s.p.subPopup.c_str());
                check(splash && s.p.subPopup == sp.msg, "splash message names the water", b);
            }
    }
    {   // Palace of Fine Arts lagoon: everywhere you splash is drawn under the water, the lawn around it is above it,
        // and riding in from the Palace you only splash once you're over drawn water
        const Pond* lg = nullptr;
        for (auto& pd : W.ponds) if (std::string(pd.kind) == "lagoon") { lg = &pd; break; }
        int dry = 0, n = 0, sunk = 0, m = 0;
        float top = -1e9f;
        if (lg)
            for (float z = lg->z0 + 0.1f; z < lg->z1; z += 0.5f)
                for (float x = lg->x0 + 0.1f; x < lg->x1; x += 0.5f) {
                    n++;
                    float t = W.terrain(x, z);
                    top = std::max(top, t);
                    if (t > LAGOON_Y - 0.1f) dry++;
                }
        // the water sheet reaches 10 m past the pond: its edge must be hidden under the bank
        for (float s = 0; s <= 1.001f; s += 0.01f) {
            float xs[] = {lerpf(LAGOON_X0 - 10, LAGOON_X1 + 10, s), LAGOON_X1 + 10, lerpf(LAGOON_X0 - 10, LAGOON_X1 + 10, s), LAGOON_X0 - 10};
            float zs[] = {LAGOON_Z0 - 10, lerpf(LAGOON_Z0 - 10, LAGOON_Z1 + 10, s), LAGOON_Z1 + 10, lerpf(LAGOON_Z0 - 10, LAGOON_Z1 + 10, s)};
            for (int k = 0; k < 4; k++, m++) if (W.terrain(xs[k], zs[k]) < LAGOON_Y + 0.1f) sunk++;
        }
        snprintf(b, sizeof b, "pond found=%d, %d/%d samples above the water (top %.2f vs %.2f), %d/%d sheet edge exposed",
                 lg != nullptr, dry, n, top, LAGOON_Y, sunk, m);
        check(lg && n > 0 && dry == 0 && sunk == 0, "lagoon drawn as water", b);
        int early = 0, wet = 0;
        for (float z0 : {-1030.f, -1020.f, -1000.f, -990.f}) {
            Sim s; s.spawn(-815, z0, 0, 4);   // just east of the Palace dome, rolling east into the lagoon
            Input in; in.push = true;
            bool splash = s.run(600, in, [](Player& p) { return p.splashed; });
            if (splash) wet++;
            if (splash && (s.p.pos.x < LAGOON_X0 || W.terrain(s.p.pos.x, s.p.pos.z) > LAGOON_Y - 0.1f)) early++;
        }
        snprintf(b, sizeof b, "%d/4 rides splashed, %d of them on drawn lawn", wet, early);
        check(wet == 4 && early == 0, "lagoon splash only in drawn water", b);
    }
    {   // Embarcadero promenade benches: none on the seabed or inside a pier deck, and no grind rails from them either
        int bad = 0, n = 0;
        for (auto& r : W.rails) {
            if (std::string(r.name) != "Ledge" || r.a.x < 1280.f || r.a.x > 1285.f || r.b.x > 1285.f || r.a.z < -910.f || r.a.z > 610.f) continue;
            n++;
            float mz = (r.a.z + r.b.z) / 2;
            if (W.terrain(r.a.x, mz) + 0.4f < 1.3f || W.overPier(r.a.x, mz)) bad++;
        }
        snprintf(b, sizeof b, "%d promenade bench rails, %d under water or in a pier", n, bad);
        check(n > 0 && bad == 0, "promenade benches stay off the seabed and piers", b);
    }
    {   // Vaillancourt Fountain: the basin is drawn (rim + water above the plaza) where the game counts water
        const Pond* fo = nullptr;
        for (auto& pd : W.ponds) if (std::string(pd.kind) == "fountain") { fo = &pd; break; }
        float wy = fo ? W.terrain((fo->x0 + fo->x1) / 2, (fo->z0 + fo->z1) / 2) + 0.4f : 0.f;
        int hidden = 0, rimLow = 0;
        if (fo) {
            for (float x = fo->x0 + 0.1f; x < fo->x1; x += 0.5f)
                for (float z = fo->z0 + 0.1f; z < fo->z1; z += 0.5f) if (W.terrain(x, z) > wy - 0.1f) hidden++;
            for (float t = 0; t <= 1.001f; t += 0.05f) {   // the rim stands above the water all the way round
                float xs = lerpf(fo->x0, fo->x1, t), zs = lerpf(fo->z0, fo->z1, t);
                float pts[4][2] = {{xs, fo->z0 - 0.5f}, {xs, fo->z1 + 0.5f}, {fo->x0 - 0.5f, zs}, {fo->x1 + 0.5f, zs}};
                for (auto& q : pts) if (W.ground(q[0], q[1], 500) < wy + 0.1f) rimLow++;
            }
        }
        snprintf(b, sizeof b, "pond found=%d, %d samples with the water hidden under ground, %d rim samples below the water", fo != nullptr, hidden, rimLow);
        check(fo && hidden == 0 && rimLow == 0, "fountain drawn as a visible basin", b);
        Sim s; s.spawn(1230, -304, 0, 5);   // pushing east from the plaza: must not splash before the rim
        Input in; in.push = true;
        bool splash = s.run(300, in, [](Player& p) { return p.splashed; });
        bool early = splash && s.p.pos.x < (fo ? fo->x0 : 0.f) - 0.5f;
        snprintf(b, sizeof b, "splash=%d at x=%.1f (basin starts %.0f)", splash, s.p.pos.x, fo ? fo->x0 : 0.f);
        check(!early, "no fountain splash short of the basin", b);
    }
    {   // every pond with a recorded water height sits in a basin: no ground inside its rectangle is drawn above the surface
        // (it would look dry but splash)
        int ponds = 0, bad = 0; char worst[160] = "";
        float worstOver = 0;
        for (auto& pd : W.ponds) {
            if (std::isnan(pd.y)) continue;
            ponds++;
            int n = 0, over = 0; float top = -1e9f, low = 1e9f;
            for (float z = pd.z0 + 0.25f; z < pd.z1; z += 0.5f)
                for (float x = pd.x0 + 0.25f; x < pd.x1; x += 0.5f) {
                    float t = W.terrain(x, z);
                    low = std::min(low, t);
                    if (t < -1.f) continue;   // open bay inside the rectangle: ground drawn well under the surface
                    n++;
                    if (t > pd.y + 0.05f) over++;
                    top = std::max(top, t);
                }
            // an all-land pond's water sheet reaches past the rectangle (the lagoon's 10 m, the others POND_SHEET): its edge
            // must be hidden under the bank
            float e = std::string(pd.kind) == "lagoon" ? 10.f : POND_SHEET;
            int edge = 0;
            if (low > 0.5f && std::string(pd.kind) != "fountain")
                for (float s = 0; s <= 1.0001f; s += 0.01f) {
                    float xs[] = {lerpf(pd.x0 - e, pd.x1 + e, s), pd.x1 + e, lerpf(pd.x0 - e, pd.x1 + e, s), pd.x0 - e};
                    float zs[] = {pd.z0 - e, lerpf(pd.z0 - e, pd.z1 + e, s), pd.z1 + e, lerpf(pd.z0 - e, pd.z1 + e, s)};
                    for (int k = 0; k < 4; k++) if (W.terrain(xs[k], zs[k]) < pd.y + 0.05f) edge++;
                }
            bool wrong = edge > 0;
            if (edge) { snprintf(worst, sizeof worst, "%s at (%.0f, %.0f): %d sheet-edge samples not under the bank", pd.kind, pd.x0, pd.z0, edge); }
            if (over > n / 200) {   // under 0.5% of the area (rounding at the rim)
                wrong = true;
                if (top - pd.y > worstOver) { worstOver = top - pd.y; snprintf(worst, sizeof worst, "%s at (%.0f, %.0f): %d/%d samples above %.2f, up to %.2f", pd.kind, pd.x0, pd.z0, over, n, pd.y, top); }
            }
            bad += wrong;
        }
        snprintf(b, sizeof b, "%d ponds checked, %d with ground above the water or a bare sheet edge%s%s", ponds, bad, bad ? ": " : "", worst);
        check(ponds >= 10 && bad == 0, "ponds are dug below their water", b);
    }
    {   // Stow Lake: riding in from the east bank you splash only over drawn water
        const Pond* lake = nullptr;
        for (auto& pd : W.ponds) if (std::string(pd.kind) == "lake") { lake = &pd; break; }
        int wet = 0, n = 0, dryBank = 0;
        if (lake)
            for (float z : {380.f, 390.f, 400.f}) {
                Sim s; s.spawn(-745, z, PI, 3);
                Input in; in.push = true;
                bool splash = s.run(600, in, [](Player& p) { return p.splashed; });
                n++;
                if (splash) { wet++; if (s.p.pos.x > lake->x1 || W.terrain(s.p.pos.x, s.p.pos.z) > lake->y + 0.05f) dryBank++; }
            }
        snprintf(b, sizeof b, "lake found=%d, %d/%d rides splashed, %d of them over ground above the water", lake != nullptr, wet, n, dryBank);
        check(lake && wet == n && dryBank == 0, "Stow Lake splash only in drawn water", b);
    }
    {   // the Golden Gate railing keeps you on the deck
        Sim s; s.spawn(-1100, -1500, 0, 8); // heading east toward the railing
        Input in; in.push = true;
        s.run(300, in);
        snprintf(b, sizeof b, "x=%.2f y=%.1f state=%d", s.p.pos.x, s.p.pos.y, s.p.state);
        check(s.p.pos.x < -1086 && s.p.pos.y > 25, "bridge railing holds", b);
    }
    {   // the Golden Gate's ends are flush in every lane and on both sidewalks, at a cruise and flat out, both ways: the
        // Presidio hill fell 1.2 m across the approach road, so its east lanes met the deck's flat end as a wall
        // ("Slammed into a wall") and ground came up through its west side; and rolling off either end hopped the board
        struct { float from, to, seam; } ends[] = {{-840, -1100, -960}, {-1100, -840, -960},        // the city end, north and back
                                                   {-2300, -2425, -2410}, {-2422, -2300, -2410}};   // the Marin end
        int ok = 0, tot = 0;
        char det[700] = "";
        for (auto& e : ends)
            for (float lat : {-12.5f, -10.f, -6.f, -2.f, 2.f, 6.f, 10.f, 12.5f})
                for (float v : {10.f, 18.f}) {
                    int dir = e.to < e.from ? -1 : 1;
                    float yaw = dir < 0 ? -PI / 2 : PI / 2;
                    Sim s; s.spawn(-1100 + lat, e.from, yaw, v);
                    bool there = false, hop = false;
                    for (int f = 0; f < 60 * 40 && !there && s.p.state != Player::BAIL; f++) {
                        Input in;
                        in.push = s.p.speed < v;
                        in.steer = clampf(wrapPi(yaw - s.p.yaw) * 3.f, -1.f, 1.f);
                        s.p.update(1.f / 60, in, W);
                        hop |= s.p.state == Player::AIR && fabsf(s.p.pos.z - e.seam) < 15;
                        there = dir < 0 ? s.p.pos.z < e.to : s.p.pos.z > e.to;
                    }
                    tot++;
                    if (there && !hop) { ok++; continue; }
                    char one[120];
                    snprintf(one, sizeof one, "x=%.1f %s %.0f m/s: %s at z=%.1f; ", -1100 + lat, dir < 0 ? "N" : "S", v,
                             !there ? (s.p.state == Player::BAIL ? s.p.subPopup.c_str() : "stuck") : "hopped the seam", s.p.pos.z);
                    strncat(det, one, sizeof det - strlen(det) - 1);
                }
        snprintf(b, sizeof b, "%d/%d rides across the seams. %.180s", ok, tot, det);
        check(ok == tot, "Golden Gate ends ride on flush", b);
    }
    {   // ...and the ground stays under the deck across its whole width, with no step at either end
        float worstStep = 0, worstUp = -1e9f, ux = 0, uz = 0;
        std::vector<const Platform*> decks;
        for (const Platform& pl : W.plats)
            if (pl.kind == PK_DECK && pl.x0 < -1100 && pl.x1 > -1100) decks.push_back(&pl);
        for (float x = -1113.5f; x <= -1086.5f; x += 0.5f) {
            worstStep = std::max(worstStep, fabsf(W.ground(x, -960.1f, W.terrain(x, -959.9f) + 0.5f) - W.terrain(x, -959.9f)));
            worstStep = std::max(worstStep, fabsf(W.ground(x, -2409.9f, W.terrain(x, -2410.1f) + 0.5f) - W.terrain(x, -2410.1f)));
            for (float z : {-960.f, -2410.f})
                for (float d = 0; d <= 120; d += 0.5f) {
                    float zz = z == -960.f ? z - d : z + d, top = -1e9f;
                    for (const Platform* pl : decks)
                        if (pl->contains(x, zz)) top = std::max(top, pl->top(x, zz));
                    if (top > -1e8f && W.terrain(x, zz) - top > worstUp) { worstUp = W.terrain(x, zz) - top; ux = x; uz = zz; }
                }
        }
        snprintf(b, sizeof b, "biggest step at an end %.2f m; ground highest %.2f m from the deck top at (%.1f, %.1f)", worstStep, worstUp, ux, uz);
        check(worstStep < 0.06f && worstUp < -0.02f, "Golden Gate deck over the ground", b);
    }
    {   // the Golden Gate's four concrete anchorage blocks are solid, and a ride west at one stops at its east face, not at
        // the deck's side wall beyond it (#136)
        int solid = 0;
        for (float az : {-1045.f, -2330.f})
            for (float cx : {-1118.f, -1082.f}) {
                float gy = W.terrain(cx, az);
                Vector3 pt = {cx, gy + 1, az};
                Vector2 n;
                if (W.collide(pt, 0.3f, gy, 1.7f, &n)) solid++;
            }
        float stopX = 1e9f;
        for (float az : {-2330.f, -1045.f}) {
            Sim s; s.spawn(-1060, az, PI, 8);
            Input in; in.push = true;
            s.run(300, in);
            if (az == -2330.f) stopX = s.p.pos.x;
        }
        snprintf(b, sizeof b, "%d/4 blocks solid; the ride west along z=-2330 stopped at x=%.2f (block east face -1078, deck wall -1086)", solid, stopX);
        check(solid == 4 && stopX > -1080 && stopX < -1070, "Golden Gate anchorages are solid", b);
    }
    {   // a jet ski at full throttle stops at piers, bridge bases and the Balclutha instead of driving through (#63)
        struct { const char* name; float x0, z0, x1, z1, sx, sz, yaw; } hits[] = {
            {"Pier 39", 990, -1300, 1060, -1105, 930, -1200, 0},
            {"Golden Gate south tower base", -1130, -1264, -1070, -1236, -1200, -1250, 0},
            {"Embarcadero pier", 1290, 165, 1480, 195, 1570, 180, PI},
            {"Balclutha", 489.5f, -1235, 500.5f, -1165, 570, -1200, PI},
            {"Bay Bridge tower base", 1570, 307, 1590, 363, 1580, 240, PI / 2},
        };
        int ok = 0, tot = 0;
        char det[600] = "";
        for (auto& h : hits) {
            tot++;
            JetSkis js;
            js.skis.push_back({{h.sx, 0, h.sz}, h.yaw, 0});
            Player p;
            js.mount(0, p);
            Input in; in.push = true;
            int inside = 0;
            float closest = 1e9f;
            for (int f = 0; f < 60 * 15; f++) {
                js.update(1.f / 60, in, false, p, W);
                float x = p.pos.x, z = p.pos.z;
                if (x > h.x0 + 0.5f && x < h.x1 - 0.5f && z > h.z0 + 0.5f && z < h.z1 - 0.5f) inside++;
                float dx = std::max(std::max(h.x0 - x, x - h.x1), 0.f), dz = std::max(std::max(h.z0 - z, z - h.z1), 0.f);
                closest = std::min(closest, sqrtf(dx * dx + dz * dz));
            }
            // it has to have actually reached the structure (not been stuck at the start) and never got inside
            if (inside == 0 && closest < 3.f) ok++;
            else snprintf(det + strlen(det), sizeof det - strlen(det), "%s: %d frames inside, closest %.1f m; ", h.name, inside, closest);
        }
        snprintf(b, sizeof b, "%d/%d stopped. %.200s", ok, tot, det);
        check(ok == tot, "jet ski can't drive through piers / bridge bases / ships", b);
    }
    {   // a grind that slows to a stop steps off onto the deck: not over the Golden Gate railing, not into a rail
        struct { float x, z; bool ns; } spots[] = {{-1086.2f, -1500, true}, {-1130, -2377, false}};
        int ok = 0, tot = 0;
        char det[400] = "";
        for (auto& sp : spots) {
            int ri = -1;
            for (int i = 0; i < (int)W.rails.size() && ri < 0; i++) {
                const Rail& r = W.rails[i];
                float lo = sp.ns ? std::min(r.a.z, r.b.z) : std::min(r.a.x, r.b.x), hi = sp.ns ? std::max(r.a.z, r.b.z) : std::max(r.a.x, r.b.x);
                float c = sp.ns ? sp.z : sp.x;
                if ((sp.ns ? fabsf(r.a.x - sp.x) + fabsf(r.b.x - sp.x) : fabsf(r.a.z - sp.z) + fabsf(r.b.z - sp.z)) < 0.3f && c > lo && c < hi) ri = i;
            }
            if (ri < 0) continue;
            for (int dirn = -1; dirn <= 1; dirn += 2) {
                const Rail& r = W.rails[ri];
                Sim s; s.spawn(sp.x, sp.z, 0, 0);
                float t = sp.ns ? (sp.z - r.a.z) / (r.b.z - r.a.z) : (sp.x - r.a.x) / (r.b.x - r.a.x);
                s.p.state = Player::GRIND; s.p.rail = ri; s.p.railT = t; s.p.railDir = dirn;
                s.p.pos = Vector3Lerp(r.a, r.b, t); s.p.speed = 0.5f; s.p.yaw = atan2f((r.b.z - r.a.z) * dirn, (r.b.x - r.a.x) * dirn); s.p.balance = s.p.balanceVel = 0;
                float railY = s.p.pos.y;
                s.run(1, Input{});
                float side = sp.ns ? s.p.pos.x - sp.x : s.p.pos.z - sp.z;
                s.run(180, Input{}, [](Player& p) { return p.state == Player::RIDE || p.state == Player::BAIL; });
                float deck = W.ground(sp.ns ? sp.x - 1.5f : sp.x, sp.ns ? sp.z : sp.z - 1.5f, railY);
                bool good = s.p.state == Player::RIDE && !s.p.splashed && fabsf(side) > 0.4f && fabsf(s.p.pos.y - deck) < 0.5f;
                tot++; ok += good;
                char one[120]; snprintf(one, sizeof one, "%s%s off=%.2f y=%.1f st=%d %s; ", r.name, dirn > 0 ? "+" : "-", side, s.p.pos.y, s.p.state, s.p.subPopup.c_str());
                strncat(det, one, sizeof det - strlen(det) - 1);
            }
        }
        check(tot == 4 && ok == tot, "grind stop steps off onto the deck", det);
    }
    {   // a boardslide that slows to a stop on the Embarcadero Flat Bar rolls out like a 50-50, not "Landed sideways"
        int ri = -1;
        for (int i = 0; i < (int)W.rails.size(); i++) if (strcmp(W.rails[i].name, "Flat Bar") == 0) ri = i;
        int ok = 0, tot = 0;
        char det[400] = "";
        for (int bs = 0; bs <= 1 && ri >= 0; bs++)
            for (int dirn = -1; dirn <= 1; dirn += 2) {
                const Rail& r = W.rails[ri];
                SetRandomSeed(8400 + tot);
                Sim s; s.spawn(1205, -238, 0, 0);
                float t = 0.5f, along = atan2f((r.b.z - r.a.z) * dirn, (r.b.x - r.a.x) * dirn);
                s.p.state = Player::GRIND; s.p.rail = ri; s.p.railT = t; s.p.railDir = dirn; s.p.railFakie = false;
                s.p.boardslide = bs; s.p.yaw = wrapPi(along + (bs ? PI / 2 : 0.f));
                s.p.pos = Vector3Lerp(r.a, r.b, t); s.p.speed = 0.5f; s.p.balance = s.p.balanceVel = 0;
                s.p.combo = {bs ? "Boardslide (Flat Bar)" : "50-50 (Flat Bar)"}; s.p.comboPts = 500;
                s.run(180, Input{}, [](Player& p) { return p.state == Player::RIDE || p.state == Player::BAIL; });
                bool good = s.p.state == Player::RIDE && s.p.score > 0;
                tot++; ok += good;
                char one[120]; snprintf(one, sizeof one, "%s%s st=%d score=%lld %s; ", bs ? "board" : "50-50", dirn > 0 ? "+" : "-", s.p.state, s.p.score, s.p.subPopup.c_str());
                strncat(det, one, sizeof det - strlen(det) - 1);
            }
        check(tot == 4 && ok == tot, "boardslide stop rolls out", det);
    }
    {   // ride the length of the Bay Bridge deck
        Sim s; s.spawn(1500, 335 + 4, 0, 10);
        Input in; in.push = true; in.tuck = true;
        s.run(60 * 20, in);
        snprintf(b, sizeof b, "x=%.0f y=%.1f state=%d (%s)", s.p.pos.x, s.p.pos.y, s.p.state, W.district(s.p.pos.x, s.p.pos.z));
        check(s.p.pos.x > 1600 && s.p.pos.y > 20 && s.p.state == Player::RIDE, "Bay Bridge is rideable", b);
    }
    {   // spawn points are all on solid ground
        int bad = 0;
        for (auto& sp : W.spots) {
            Sim s; s.spawn(sp.pos.x, sp.pos.z, sp.yaw);
            s.run(30, Input{});
            if (s.p.state != Player::RIDE) { bad++; printf("      spot %s state %d\n", sp.name, s.p.state); }
        }
        snprintf(b, sizeof b, "%d bad of %d", bad, (int)W.spots.size());
        check(bad == 0, "teleport spots are safe", b);
    }
    {   // spots on steep hills (Twin Peaks, Union Square, Coit Tower...) hold the skater still until the first input (#85)
        int bad = 0;
        for (auto& sp : W.spots) {
            Sim s; s.spawn(sp.pos.x, sp.pos.z, sp.yaw);
            Vector3 p0 = s.p.pos;
            Input aim; aim.steer = 0.3f;   // steering only lines the board up: it doesn't let go
            s.run(60, aim);
            s.run(60 * 19, Input{});
            float moved = sqrtf(sq(s.p.pos.x - p0.x) + sq(s.p.pos.z - p0.z));
            if (s.p.state != Player::RIDE || moved > 1.f || fabsf(s.p.speed) > 0.1f) {
                bad++;
                printf("      spot %s state %d moved %.1f m speed %.1f\n", sp.name, s.p.state, moved, s.p.speed);
            }
        }
        // ...and a push or a tuck lets go: on the flat it pushes off, down Twin Peaks gravity takes over
        Sim s; s.spawn(W.spots[0].pos.x, W.spots[0].pos.z, W.spots[0].yaw);
        Input push; push.push = true;
        s.run(60, push);
        float pushed = s.p.speed, rolled = 0;
        for (auto& sp : W.spots)
            if (!strcmp(sp.name, "Twin Peaks")) {
                Sim t; t.spawn(sp.pos.x, sp.pos.z, sp.yaw);
                Input tuck; tuck.tuck = true;
                t.run(60, tuck);
                rolled = fabsf(t.p.speed);
            }
        snprintf(b, sizeof b, "%d of %d spots roll off; 1 s push %.1f m/s, 1 s tuck at Twin Peaks %.1f m/s", bad, (int)W.spots.size(), pushed, rolled);
        check(bad == 0 && pushed > 4 && rolled > 1, "spawns hold still until the first input", b);
    }
    {   // teleporting is not a free token: idling at a spawn point (held still until the first input, #85) never
        // brings the skater into a token's pickup radius (the game's test: feet + 1 m within 3 m)
        int bad = 0;
        for (auto& sp : W.spots) {
            Sim s; s.spawn(sp.pos.x, sp.pos.z, sp.yaw);
            const char* hit = nullptr;
            s.run(60 * 3, Input{}, [&](Player& p) {
                for (auto& t : W.tokens)
                    if (Vector3Distance(t.pos, {p.pos.x, p.pos.y + 1.0f, p.pos.z}) < 3.0f) { hit = t.name; return true; }
                return false;
            });
            if (hit) { bad++; printf("      spot %s collects token %s with no input\n", sp.name, hit); }
        }
        snprintf(b, sizeof b, "%d of %d", bad, (int)W.spots.size());
        check(bad == 0, "no token is collected just by teleporting", b);
    }
    {   // every token is reachable-ish: above ground, not inside a wall
        int bad = 0;
        for (auto& t : W.tokens) {
            Vector3 p = {t.pos.x, t.pos.y - 1.4f, t.pos.z};
            Vector3 q = p;
            Vector2 n;
            if (W.collide(q, 0.3f, p.y, 1.5f, &n) || W.isWater(p.x, p.z, p.y)) { bad++; printf("      token %s blocked\n", t.name); }
        }
        snprintf(b, sizeof b, "%d bad of %d", bad, (int)W.tokens.size());
        check(bad == 0, "tokens are not inside walls", b);
    }
    {   // every token can be reached from the surrounding ground: flood backwards from the surface under the token on
        // a 1 m grid, stepping onto a neighbour only if the skater there could get up to this cell (at most one ollie,
        // ~2 m, higher), and see that the flood gets 30 m out. A token parked on top of something tall and isolated
        // (Pier 39's was on the 8 m carousel roof, 8.4 m from the deck -- out of the 3 m pickup range) never gets out.
        const float CLIMB = 2.0f, OUT = 30;
        const int N = (int)OUT * 2 + 5, C = N / 2;
        int bad = 0;
        std::vector<float> h((size_t)N * N);
        std::vector<int> q;
        for (auto& t : W.tokens) {
            std::fill(h.begin(), h.end(), -1e9f);
            q.clear();
            h[(size_t)C * N + C] = t.pos.y - 1.4f;
            q.push_back(C * N + C);
            bool out = false;
            for (size_t k = 0; k < q.size() && !out; k++) {
                int i = q[k] % N, j = q[k] / N;
                float hc = h[q[k]];
                if (sq((float)(i - C)) + sq((float)(j - C)) >= OUT * OUT) out = true;
                for (int d = 0; d < 4 && !out; d++) {
                    int ni = i + (d == 0) - (d == 1), nj = j + (d == 2) - (d == 3);
                    if (ni < 0 || nj < 0 || ni >= N || nj >= N || h[(size_t)nj * N + ni] > -1e8f) continue;
                    float x = t.pos.x + (ni - C), z = t.pos.z + (nj - C);
                    float hn = W.ground(x, z, hc + CLIMB);
                    if (hc > hn + CLIMB || W.isWater(x, z, hn)) continue;
                    h[(size_t)nj * N + ni] = hn;
                    q.push_back(nj * N + ni);
                }
            }
            if (!out) { bad++; printf("      token %s unreachable (y %.1f)\n", t.name, t.pos.y); }
        }
        snprintf(b, sizeof b, "%d bad of %d", bad, (int)W.tokens.size());
        check(bad == 0, "tokens are reachable from the ground", b);
    }
    {   // the Port of Oakland token can be skated up to at street level (#127: it sat on a 3-high container stack, out
        // of reach): push along the quay lane between the cranes' legs and the containers and see it come in range
        const Token* tk = nullptr;
        for (auto& t : W.tokens) if (strcmp(t.name, "Port of Oakland") == 0) tk = &t;
        float best = 1e9f;
        if (tk) {
            Sim s;
            s.spawn(4024, 905, PI / 2);
            for (int f = 0; f < 60 * 20 && s.p.pos.z < 1005 && s.p.state != Player::BAIL; f++) {
                Input in;
                in.steer = clampf(wrapPi(atan2f(1005 - s.p.pos.z, 4024 - s.p.pos.x) - s.p.yaw) * 3.f, -1.f, 1.f);
                in.push = s.p.speed < 4.0f;
                s.p.update(1.f / 60, in, W);
                best = std::min(best, Vector3Distance(tk->pos, {s.p.pos.x, s.p.pos.y + 1.0f, s.p.pos.z}));
            }
        }
        snprintf(b, sizeof b, "closest %.2f m (pickup < 3)", best);
        check(best < 3.0f, "Port of Oakland token is collected riding the quay", b);
    }
    {   // street lamps, trees and curb clutter are never built inside a building or landmark base (issue #88:
        // Coit Tower's base swallowed the hilltop's lamps and trees, a lamp head poking out of its roof)
        std::unordered_map<long long, std::vector<const Platform*>> blds;   // building boxes bucketed by 32 m cell
        auto cell = [](float x, float z) { return (long long)floorf(x / 32.f) * 1000003LL + (long long)floorf(z / 32.f); };
        for (auto& pl : W.plats) {
            if (pl.kind != PK_BUILDING || pl.x1 - pl.x0 > 600 || pl.z1 - pl.z0 > 600) continue;
            for (float x = floorf(pl.x0 / 32.f) * 32.f; x <= pl.x1; x += 32.f)
                for (float z = floorf(pl.z0 / 32.f) * 32.f; z <= pl.z1; z += 32.f) blds[cell(x + 1, z + 1)].push_back(&pl);
        }
        auto inside = [&](const Platform& p) {   // pole centre inside a building box that overlaps its height
            float x = (p.x0 + p.x1) / 2, z = (p.z0 + p.z1) / 2, top = std::max(p.h0, p.h1);
            auto it = blds.find(cell(x, z));
            if (it == blds.end()) return false;
            for (const Platform* bl : it->second)
                if (bl->contains(x, z) && bl->base < top - 0.5f && std::max(bl->h0, bl->h1) > p.base + 1.2f) return true;
            return false;
        };
        int coit = 0, coitBad = 0, city = 0, cityBad = 0;
        for (auto& p : W.plats) {
            if (p.kind != PK_POLE || p.x1 - p.x0 > 1.8f || p.z1 - p.z0 > 1.8f) continue;
            float x = (p.x0 + p.x1) / 2, z = (p.z0 + p.z1) / 2, tall = std::max(p.h0, p.h1) - p.base;
            if (x > 840 && x < 920 && z > -920 && z < -840) {   // Telegraph Hill around Coit Tower: everything small
                coit++;
                if (inside(p)) { coitBad++; printf("      pole at %.1f, %.1f inside Coit Tower's base\n", x, z); }
            }
            // city-wide: street lamps / signal poles (7.3-7.5 m boxes) and trees (6 m boxes) on the SF grid
            if (x > -1460 && x < 1340 && z > -1080 && z < 1820 && tall > 5.9f && tall < 7.6f) {
                city++;
                if (inside(p)) { cityBad++; if (cityBad <= 5) printf("      lamp/tree at %.1f, %.1f inside a building\n", x, z); }
            }
        }
        snprintf(b, sizeof b, "Coit hill: %d of %d inside; city lamps/trees: %d of %d inside", coitBad, coit, cityBad, city);
        check(coitBad == 0 && city > 1000 && cityBad == 0, "no street furniture inside buildings", b);
    }
    {   // rayBlocked2D must check diagonal corner cells when a capsule passes within radius r of a grid corner
        World tw;
        tw.pgW = 10; tw.pgH = 10;
        tw.pgrid.init(100);
        float cx = World::PG_X0 + 5 * World::PG_CELL;
        float cz = World::PG_Z0 + 5 * World::PG_CELL;
        Platform blk{cx + 0.05f, cx + 2.0f, cz + 0.05f, cz + 2.0f, 5.f, 5.f, 0.f, 0, PK_BUILDING};
        tw.plats.push_back(blk);
        tw.pgrid.push(5 * tw.pgW + 5, 0);   // lives only in diagonal cell (5, 5)
        tw.pgrid.finalize();
        // Diagonal ray spans >4 cells through (4,5) -> (4,4) -> (5,4), never entering (5,5),
        // yet passing within r=0.5 of (cx + 0.05, cz + 0.05) at the (4,4)/(5,5) corner.
        Vector3 from{cx - 48.1f, 0.f, cz + 47.9f};
        Vector3 to{cx + 47.9f, 0.f, cz - 48.1f};
        bool hitCorner = tw.rayBlocked2D(from, to, 0.5f, 0.f, 1.7f);
        bool missFar = tw.rayBlocked2D({from.x - 2.f, 0.f, from.z - 2.f}, {to.x - 2.f, 0.f, to.z - 2.f}, 0.5f, 0.f, 1.7f);
        snprintf(b, sizeof b, "hitCorner=%d missFar=%d", (int)hitCorner, (int)missFar);
        check(hitCorner && !missFar, "rayBlocked2D checks diagonal corner cells", b);
    }
    {   // pondAt must compare against recorded water surface y instead of the deeper dug basin bed
        World tw;
        float cx = 0.f, cz = 0.f;
        float bed = tw.terrain(cx, cz);   // ~0 on empty world
        float surf = bed + 1.5f;
        tw.ponds.push_back({-10.f, -10.f, 10.f, 10.f, "lake", surf});
        bool hitAtSurf = tw.pondAt(cx, cz, surf - 0.1f) != nullptr;
        bool missAbove = tw.pondAt(cx, cz, surf + 0.5f) == nullptr;
        snprintf(b, sizeof b, "bed=%.2f surf=%.2f hitAtSurf=%d missAbove=%d", bed, surf, (int)hitAtSurf, (int)missAbove);
        check(hitAtSurf && missAbove, "pondAt uses recorded water surface height", b);
    }
    {   // rayBlocked2D starting outside pgrid must step all the way to the target inside pgrid
        World tw;
        tw.pgW = 10; tw.pgH = 10;
        tw.pgrid.init(100);
        float cx = World::PG_X0 + 5 * World::PG_CELL;
        float cz = World::PG_Z0 + 5 * World::PG_CELL;
        Platform blk{cx + 2.f, cx + 10.f, cz + 2.f, cz + 10.f, 5.f, 5.f, 0.f, 0, PK_BUILDING};
        tw.plats.push_back(blk);
        tw.pgrid.push(5 * tw.pgW + 5, 0);
        tw.pgrid.finalize();
        Vector3 from{World::PG_X0 - 15.f * World::PG_CELL, 0.f, cz + 6.f};
        Vector3 to{cx + 14.f, 0.f, cz + 6.f};
        bool hitFromOutside = tw.rayBlocked2D(from, to, 0.5f, 0.f, 1.7f);
        snprintf(b, sizeof b, "hitFromOutside=%d", (int)hitFromOutside);
        check(hitFromOutside, "rayBlocked2D detects hits when starting outside pgrid", b);
    }
    {   // Grid::edge must safely reject out-of-bounds indices (including i=-1, d=0 and j=-1, d=2)
        Grid g;
        g.ni = 4; g.nj = 4;
        g.ok.assign(16, 1); g.ex.assign(16, 0); g.ez.assign(16, 0);
        g.setEdge(-1, 0, 0, true);
        g.setEdge(0, -1, 2, true);
        g.setEdge(4, 0, 1, true);
        bool safe = !g.edge(-1, 0, 0) && !g.edge(0, -1, 2) && !g.edge(4, 0, 1) && !g.edge(0, 4, 3);
        g.setEdge(0, 0, 0, true);
        bool valid = g.edge(0, 0, 0) && g.edge(1, 0, 1);
        snprintf(b, sizeof b, "safe=%d valid=%d", (int)safe, (int)valid);
        check(safe && valid, "Grid::edge guards out-of-bounds coordinates", b);
    }
}
