// Headless checks: tourists, transit, Caltrain, Menlo Park, houses, interiors, gondolas, Lombard, bus shelters.
#include "sim_harness.h"

void testCity() {
    char b[256];
    {   // tourists stand on the ground at their landmark: on the terrain (or a kerb a step up from it), or on a deck
        // or pier (SFO's departures level, out over the water) -- never up on a roof or a monument, never inside
        // one, and never out in the traffic on a car path or a city street
        auto road = [](float x, float z, bool deck) {
            for (size_t k = 0; k < W.carPaths.size(); k++) {
                const Path& P = W.carPaths[k];
                if (P.onDeck != deck) continue;
                for (size_t s = 0; s + 1 < P.p.size(); s++)
                    if (distToSeg2D(x, z, P.p[s].x, P.p[s].y, P.p[s + 1].x, P.p[s + 1].y) < W.carPathLanes[k] * 4.f) return true;
            }
            if (deck) return false;
            for (const Grid* g : {&W.sf, &W.oak, &W.mp})
                for (int j = 0; j < g->nj; j++)
                    for (int i = 0; i < g->ni; i++)
                        for (int d : {0, 2}) {
                            if (!g->edge(i, j, d)) continue;
                            Vector2 m = g->node(i, j), e = g->node(i + DI[d], j + DJ[d]);
                            if (distToSeg2D(x, z, m.x, m.y, e.x, e.y) < g->roadHalf) return true;
                        }
            return false;
        };
        int bad = 0, roof = 0, inside = 0, floating = 0, inRoad = 0, decks = 0;
        for (const Vector3& t : W.tourists) {
            float terr = W.terrain(t.x, t.z), g = W.ground(t.x, t.z, t.y);
            bool deck = false;
            for (const Platform& pl : W.plats)
                deck |= (pl.kind == PK_PIER || pl.kind == PK_DECK) && pl.contains(t.x, t.z) && std::min(pl.x1 - pl.x0, pl.z1 - pl.z0) > 4.f &&
                        fabsf(pl.top(t.x, t.z) - t.y) < 0.05f && t.y <= std::max(terr, 0.f) + 10.f;
            bool over = !deck && (terr < 0.15f || t.y - terr > STEP_UP + 0.1f);
            Vector3 q = t;
            Vector2 n;
            bool in = W.collide(q, 0.3f, t.y, 1.7f, &n) || W.solidAt({t.x, t.y + 0.6f, t.z}, true);
            bool fl = fabsf(g - t.y) > 0.05f || t.y < terr - 0.05f || W.isWater(t.x, t.z, t.y);
            bool rd = road(t.x, t.z, deck);
            if (over || in || fl || rd) {
                if (bad++ < 6) printf("      tourist at %.0f,%.0f (%s) y %.2f, ground %.2f, terrain %.2f%s%s%s%s\n", t.x, t.z, W.district(t.x, t.z),
                                      t.y, g, terr, over ? " up high" : "", in ? " inside a solid" : "", fl ? " not on a surface" : "",
                                      rd ? " in a roadway" : "");
            }
            roof += over; inside += in; floating += fl; inRoad += rd; decks += deck;
        }
        snprintf(b, sizeof b, "%d of %d tourists misplaced (%d up high, %d inside a solid, %d off a surface, %d in a roadway; %d on decks)",
                 bad, (int)W.tourists.size(), roof, inside, floating, inRoad, decks);
        check(W.tourists.size() > 100 && bad == 0, "Tourists stand on the ground", b);
    }
    {   // streetcar lines exist and run through the city
        std::string names;
        float total = 0;
        for (size_t i = 0; i < W.tramPaths.size(); i++) { names += W.tramNames[i]; names += " "; total += W.tramPaths[i].len; }
        snprintf(b, sizeof b, "%d lines, %.1f km: %s", (int)W.tramPaths.size(), total / 1000, names.c_str());
        check(W.tramPaths.size() >= 6 && total > 6000, "Muni Metro lines built", b);
    }
    {   // ride the highway from the south end of the city to SFO
        Sim s; s.spawn(1268, 1770, atan2f(120, 235), 10);
        Input in; in.push = true;
        s.run(60 * 25, in, [](Player& p) { return p.pos.x > 1495; });
        snprintf(b, sizeof b, "x=%.0f z=%.0f state=%d (%s)", s.p.pos.x, s.p.pos.z, s.p.state, W.district(s.p.pos.x, s.p.pos.z));
        check(s.p.pos.x > 1495 && s.p.state == Player::RIDE, "highway reaches the airport", b);
        Sim r; r.spawn(2010, 2262, PI, 12); // runway is long, flat and open
        Input go; go.push = true; go.tuck = true;
        r.run(60 * 20, go);
        snprintf(b, sizeof b, "x=%.0f speed=%.1f state=%d", r.p.pos.x, r.p.speed, r.p.state);
        check(r.p.pos.x < 1800 && r.p.state == Player::RIDE, "runway is skateable", b);
    }
    {   // Caltrain: gentle grade, clear right of way, five stations
        float maxGrade = 0, L = W.railLen();
        for (float t = 1800; t < L - 50; t += 20) maxGrade = std::max(maxGrade, fabsf(W.railGrade(t + 20) - W.railGrade(t)) / 20);
        int blocked = 0;
        for (auto& pl : W.plats) {
            if (pl.kind != PK_BUILDING && pl.kind != PK_CAR) continue;
            float s;
            float cx = (pl.x0 + pl.x1) / 2, cz = (pl.z0 + pl.z1) / 2;
            float half = std::max(pl.x1 - pl.x0, pl.z1 - pl.z0) / 2;
            if (cz > 800 && W.railDistance(cx, cz, &s) < 5.5f + half * 0.5f && W.railDistance(cx, cz, &s) < 6) blocked++;
        }
        snprintf(b, sizeof b, "length %.1f km, %d stations, steepest grade %.1f%%, %d obstacles on the tracks",
                 L / 1000, (int)W.stations.size(), maxGrade * 100, blocked);
        check(W.stations.size() == 5 && maxGrade < 0.04f && blocked == 0 && L > 9000, "Caltrain line", b);
    }
    {   // stepping off the train (at 4th & King or Menlo Park, the two ends you can ride to): on the platform,
        // clear of the station building, and you can push off down the platform without hitting anything
        int bad = 0;
        for (int i : {0, (int)W.stations.size() - 1}) {
            float yaw;
            Vector3 p = W.caltrainDropoff(i, &yaw);
            Vector3 q = p;
            Vector2 n;
            bool inWall = W.collide(q, 0.4f, p.y, 1.5f, &n);
            bool onGround = fabsf(W.ground(p.x, p.z, p.y + 0.5f) - p.y) < 0.05f && !W.isWater(p.x, p.z, p.y);
            Sim s; s.p.spawn(p, yaw);
            Input in; in.push = true;
            bool bailed = s.run(60 * 8, in, [](Player& pl) { return pl.state == Player::BAIL; });   // push off down the platform
            float moved = Vector2Distance({s.p.pos.x, s.p.pos.z}, {p.x, p.z});
            if (inWall || !onGround || bailed || s.p.state != Player::RIDE || moved < 40) {
                bad++;
                printf("      %s: (%.1f, %.1f) wall %d ground %d state %d moved %.1f\n", W.stations[i].name, p.x, p.z, inWall, onGround,
                       s.p.state, moved);
            }
        }
        snprintf(b, sizeof b, "%d bad of 2", bad);
        check(bad == 0, "Caltrain arrival spots are clear", b);
    }
    {   // the stations don't block the streets (#139, #141, #142): no traffic lane of the street grids runs through a
        // station building, platform or depot, the 4th & King spawn rides down the platform, and so does the Menlo Park
        // street (z = 9412) beside the depot
        std::vector<const Platform*> near;
        for (auto& pl : W.plats) {
            if (pl.kind != PK_BUILDING && pl.kind != PK_PROP) continue;
            float cx = (pl.x0 + pl.x1) / 2, cz = (pl.z0 + pl.z1) / 2, s;
            if (cz > 800 && pl.h1 > W.terrain(cx, cz) + 0.2f && W.railDistance(cx, cz, &s) < 40) near.push_back(&pl);
        }
        int blocked = 0;
        std::string det;
        const Grid* grids[2] = {&W.sf, &W.mp};
        for (const Grid* g : grids)
            for (int j = 0; j < g->nj; j++)
                for (int i = 0; i < g->ni; i++)
                    for (int d = 0; d < 4; d += 2) {
                        if (!g->edge(i, j, d)) continue;
                        Vector2 a = g->node(i, j), dir = {(float)DI[d], (float)DJ[d]}, right = {-dir.y, dir.x};
                        for (float lat : {-2.4f, 2.4f})   // the two lanes of the street, as the cars drive them
                            for (float u = 0; u <= g->sp; u += 0.5f) {
                                float x = a.x + dir.x * u + right.x * lat, z = a.y + dir.y * u + right.y * lat;
                                bool hit = false;
                                for (auto* pl : near) hit |= x > pl->x0 - 1 && x < pl->x1 + 1 && z > pl->z0 - 1 && z < pl->z1 + 1;
                                if (!hit) continue;
                                if (blocked++ < 3) { char t[80]; snprintf(t, sizeof t, " (%.0f, %.0f)", x, z); det += t; }
                                u = g->sp;   // one hit per lane is enough
                            }
                    }
        for (auto& tk : W.tokens)   // and no token hangs over a lane of those streets (the platform gaps are streets)
            for (const Grid* g : grids)
                for (int j = 0; j < g->nj; j++)
                    for (int i = 0; i < g->ni; i++)
                        for (int d = 0; d < 4; d += 2) {
                            if (!g->edge(i, j, d)) continue;
                            Vector2 a = g->node(i, j), dir = {(float)DI[d], (float)DJ[d]};
                            float u = (tk.pos.x - a.x) * dir.x + (tk.pos.z - a.y) * dir.y;
                            float off = fabsf((tk.pos.x - a.x) * dir.y - (tk.pos.z - a.y) * dir.x);
                            float s;
                            if (u > 0 && u < g->sp && off < g->roadHalf && W.railDistance(tk.pos.x, tk.pos.z, &s) < 40) {
                                blocked++;
                                det += std::string(" token ") + tk.name;
                            }
                        }
        // the spawn at 4th & King, facing along the platform
        const Spot* sp = nullptr;
        for (auto& s : W.spots) if (strcmp(s.name, "Caltrain 4th & King") == 0) sp = &s;
        float movedKing = 0; bool bailKing = true;
        if (sp) {
            Sim s; s.spawn(sp->pos.x, sp->pos.z, sp->yaw);
            Input in; in.push = true;
            // (the platform ends at the street ahead, 65 m on: ride half of that)
            s.run(60 * 6, in, [&](Player& p) { return p.state == Player::BAIL || Vector2Distance({p.pos.x, p.pos.z}, {sp->pos.x, sp->pos.z}) > 40; });
            bailKing = s.p.state == Player::BAIL;
            movedKing = Vector2Distance({s.p.pos.x, s.p.pos.z}, {sp->pos.x, sp->pos.z});
        }
        // east along Menlo Park's Santa Cruz Avenue, past the depot and across the tracks
        float zS = W.mp.node(0, 4).y + 2.4f, xEnd = 0; bool bailMenlo = true;
        {
            Sim s; s.spawn(W.mp.node(6, 4).x + 20, zS, 0);
            bailMenlo = false;
            for (int f = 0; f < 60 * 40 && !bailMenlo && s.p.pos.x < W.mp.node(8, 4).x - 20; f++) {
                Input in; in.push = s.p.speed < 8;
                s.run(1, in);
                bailMenlo = s.p.state == Player::BAIL;
            }
            xEnd = s.p.pos.x;
        }
        snprintf(b, sizeof b, "%d street lanes through station boxes%s; 4th & King spawn rides %.0f m (bail %d); Menlo street bail %d at x=%.1f",
                 blocked, det.c_str(), movedKing, bailKing, bailMenlo, xEnd);
        check(blocked == 0 && sp && !bailKing && movedKing > 39 && !bailMenlo && xEnd > W.mp.node(8, 4).x - 25, "Stations stay off the streets", b);
    }
    {   // Menlo Park: big homes, oak-lined streets you can skate down
        int homes = 0;
        for (auto& pl : W.plats)
            if (pl.kind == PK_BUILDING && pl.x0 > MX0 && pl.x1 < MX1 && pl.z0 > MZ0 && pl.z1 < MZ1 && (pl.x1 - pl.x0) > 15) homes++;
        int oaks = 0;
        for (auto& pl : W.plats)
            if (pl.kind == PK_POLE && pl.x0 > MX0 && pl.x1 < MX1 && pl.z0 > MZ0 && pl.z1 < MZ1 && (pl.x1 - pl.x0) > 0.6f) oaks++;
        Sim s; s.spawn(W.mp.node(9, 0).x + 2.4f, W.mp.node(0, 2).y, PI / 2, 8); // ride south down a residential street
        Input in; in.push = true;
        s.run(60 * 6, in);
        snprintf(b, sizeof b, "%d houses, %d big trees, skated to z=%.0f state=%d (%s)", homes, oaks, s.p.pos.z, s.p.state,
                 W.district(s.p.pos.x, s.p.pos.z));
        check(homes > 150 && oaks > 300 && s.p.state == Player::RIDE && s.p.pos.z > W.mp.node(0, 2).y + 60, "Menlo Park", b);
    }
    {   // houses you can walk into
        int n = (int)W.houses.size(), enteredOk = 0, tried = 0;
        for (int k = 0; k < n && tried < 12; k += std::max(1, n / 12)) {
            const House& h = W.houses[k];
            if (h.sideStair) continue;
            tried++;
            // roll from the sidewalk toward the door
            Vector2 d = Vector2Normalize({h.doorIn.x - h.doorOut.x, h.doorIn.y - h.doorOut.y});
            Sim s;
            Vector2 start = {h.doorOut.x - d.x * 4.f, h.doorOut.y - d.y * 4.f};
            s.spawn(start.x, start.y, atan2f(d.y, d.x), 5.5f);
            bool inside = false;
            for (int f = 0; f < 60 * 8 && !inside; f++) { // a person pushes only when slow: full speed into a jamb would bail
                Input in; in.push = s.p.speed < 5.5f;
                s.p.update(1.f / 60, in, W);
                if (W.houseAt(s.p.pos.x, s.p.pos.z, s.p.pos.y) >= 0) inside = true;
            }
            if (inside && s.p.state != Player::BAIL) enteredOk++;
        }
        int blockedDoors = 0;
        for (auto& h : W.houses) { // is the way from the sidewalk to the door free of trees, lamps and parked cars?
            Vector2 dd = Vector2Normalize({h.doorIn.x - h.doorOut.x, h.doorIn.y - h.doorOut.y});
            bool bad = false;
            for (float t = -3.f; t <= 2.5f && !bad; t += 0.4f) {
                Vector3 p = {h.doorOut.x + dd.x * t, 0, h.doorOut.y + dd.y * t};
                p.y = W.ground(p.x, p.z, h.floorY + (t > 0 ? 0.f : -0.5f));
                Vector3 q = p;
                if (W.collide(q, 0.4f, p.y, 1.7f, nullptr) && Vector3Distance(p, q) > 0.05f) {
                    for (auto& pl : W.plats) if (pl.contains(p.x, p.z, 0.5f) && (pl.kind == PK_POLE || pl.kind == PK_CAR) && pl.top(p.x, p.z) > p.y + 0.5f) { bad = true; break; }
                }
            }
            if (bad) blockedDoors++;
        }
        for (int k : {100, 2000, 4000}) { const House& q = W.houses[k]; printf("   house %d: x %.1f..%.1f z %.1f..%.1f floor %.2f facing %d door %.1f,%.1f\n", k, q.x0, q.x1, q.z0, q.z1, q.floorY, q.facing, q.doorOut.x, q.doorOut.y); }
        {   // what is in the way, by platform kind (diagnostic)
            int byKind[8] = {0};
            for (auto& h : W.houses) {
                Vector2 dd = Vector2Normalize({h.doorIn.x - h.doorOut.x, h.doorIn.y - h.doorOut.y});
                for (float t = -3.f; t <= 2.5f; t += 0.4f) {
                    Vector3 p = {h.doorOut.x + dd.x * t, 0, h.doorOut.y + dd.y * t};
                    p.y = W.ground(p.x, p.z, h.floorY + (t > 0 ? 0.f : -0.5f));
                    for (auto& pl : W.plats)
                        if (pl.contains(p.x, p.z, 0.4f) && pl.top(p.x, p.z) > p.y + 0.5f && pl.base < p.y + 1.7f && (pl.kind == PK_POLE || pl.kind == PK_CAR)) { byKind[pl.kind]++; break; }
                }
            }
            printf("   door blockers by kind: deck %d railing %d prop %d pole %d car %d pier %d\n", byKind[PK_DECK], byKind[PK_RAILING], byKind[PK_PROP], byKind[PK_POLE], byKind[PK_CAR], byKind[PK_PIER]);
        }
        printf("   %d street fronts: %d enterable, %d on ground too steep, %d with a step too high\n", W.rowhouseCount, n, W.houseTooSteep, W.houseTooHigh);
        printf("   closed fronts that could hold a room: no room beside the door %d, rise over 6.5 m %d, narrow facade with a high door %d, stair too steep %d\n", W.wStat[0], W.wStat[1], W.wStat[2], W.wStat[3]);
        printf("   %d of %d front doors have something in the way\n", blockedDoors, n);
        {   // the tallest front stairs must still be climbable from the street with a bit of push
            std::vector<std::pair<float, int>> byRise;
            for (int k = 0; k < n; k++) {
                const House& hs = W.houses[k];
                if (hs.sideStair) continue;
                byRise.push_back({hs.floorY - W.terrain(hs.doorOut.x, hs.doorOut.y), k});
            }
            std::sort(byRise.rbegin(), byRise.rend());
            int ok = 0, tot = 0;
            for (int i = 0; i < 400 && tot < 10; i += 40) {
                const House& hs = W.houses[byRise[i].second];
                Vector2 dd = Vector2Normalize({hs.doorIn.x - hs.doorOut.x, hs.doorIn.y - hs.doorOut.y});
                Sim s;
                s.spawn(hs.doorOut.x - dd.x * 6.f, hs.doorOut.y - dd.y * 6.f, atan2f(dd.y, dd.x), 6.f);
                bool inside = false;
                for (int f = 0; f < 60 * 8 && !inside; f++) { // push only when slow, as a person would
                    Input in; in.push = s.p.speed < 6.5f;
                    s.p.update(1.f / 60, in, W);
                    if (W.houseAt(s.p.pos.x, s.p.pos.z, s.p.pos.y) >= 0) inside = true;
                }
                tot++;
                if (inside) ok++;
            }
            snprintf(b, sizeof b, "tallest stoops: rode %d of %d up to the door (rise of the top ones %.1f m)", ok, tot, byRise[0].first);
            check(ok >= tot - 2, "tall stoops climbable", b);
        }
        {   // houses high above steep streets: the flight of stairs along the front must be ridable up to the door
            int ok = 0, tot = 0;
            std::vector<int> idx;
            for (int k = 0; k < n; k++) if (W.houses[k].sideStair) idx.push_back(k);
            for (int q = 0; q < (int)idx.size() && tot < 12; q += std::max(1, (int)idx.size() / 12)) {
                const House& hs = W.houses[idx[q]];
                Sim s;
                s.spawn(hs.route[0].x, hs.route[0].y, atan2f(hs.route[1].y - hs.route[0].y, hs.route[1].x - hs.route[0].x), 3.f);
                tot++;
                if (rideRoute(s, hs, true)) ok++;
            }
            snprintf(b, sizeof b, "%d houses with a front stair along the facade; rode up %d of %d", (int)idx.size(), ok, tot);
            check(idx.size() > 500 && ok >= tot - 2, "side stairs climbable", b);
        }
        // jumping indoors must not pop you through the ceiling or the walls
        const House& h = W.houses[0];
        Sim s; s.p.spawn({(h.x0 + h.x1) * 0.5f, h.floorY, (h.z0 + h.z1) * 0.5f}, 0);
        float y0 = s.p.pos.y, maxY = y0;
        Input j; j.ollie = true; s.run(1, j);
        s.run(90, Input{}, [&](Player& p) { maxY = std::max(maxY, p.pos.y); return false; });
        bool stayed = W.houseAt(s.p.pos.x, s.p.pos.z, s.p.pos.y) >= 0 && maxY - y0 < 2.0f;
        snprintf(b, sizeof b, "%d enterable houses, rolled in %d of %d, ollie inside peak %.2f m stayed=%d", n, enteredOk, tried, maxY - y0, stayed);
        check(n > 300 && enteredOk >= tried - 1 && stayed, "walk into houses", b);
    }
    {   // furniture indoors stops you (sofa back, floor lamp, potted plant, TV), and the TV leaves the way to the
        // back room open. Positions follow the room layout in World::addHouseInterior (u along the facade, d inward).
        int tried = 0, bad[5] = {0}, runs[5] = {0};
        for (int k = 0; k < (int)W.houses.size() && tried < 16; k += 37) {
            const House& h = W.houses[k];
            if (h.shopKind != 0) continue;
            const float t = 0.35f;
            float fu0 = h.facing < 2 ? h.x0 : h.z0, fu1 = h.facing < 2 ? h.x1 : h.z1;
            float D = h.facing < 2 ? h.z1 - h.z0 : h.x1 - h.x0, iu0 = fu0 + t, iu1 = fu1 - t;
            if (iu1 - iu0 < 6.3f) continue;
            tried++;
            auto toW = [&](float u, float d) -> Vector2 {
                switch (h.facing) { case 0: return {u, h.z0 + d}; case 1: return {u, h.z1 - d}; case 2: return {h.x0 + d, u}; default: return {h.x1 - d, u}; }
            };
            auto toU = [&](Vector3 p) { return h.facing < 2 ? p.x : p.z; };
            auto toD = [&](Vector3 p) { switch (h.facing) { case 0: return p.z - h.z0; case 1: return h.z1 - p.z; case 2: return p.x - h.x0; default: return h.x1 - p.x; } };
            // ride from (u, d) along (du, dd) for 3 s; returns how far it got along that direction
            auto ride = [&](float u, float d, float du, float dd) {
                Vector2 s0 = toW(u, d), s1 = toW(u + du, d + dd);
                Sim s; s.p.spawn({s0.x, h.floorY, s0.y}, atan2f(s1.y - s0.y, s1.x - s0.x)); s.p.speed = 3;
                float best = 0;
                for (int f = 0; f < 180; f++) {
                    Input in; in.push = s.p.speed < 3;
                    s.p.update(1.f / 60, in, W);
                    best = std::max(best, (toU(s.p.pos) - u) * du + (toD(s.p.pos) - d) * dd);
                }
                return best;
            };
            float doorU = h.facing < 2 ? h.doorIn.x : h.doorIn.y;
            bool doorLeft = doorU < (fu0 + fu1) * 0.5f;
            float dp = std::clamp(D * 0.42f, 5.5f, 9.f), sofaD = t + 3.2f, gapC = doorLeft ? iu0 + 1.5f : iu1 - 1.5f;
            float farU0 = doorLeft ? iu1 - 2.4f : iu0, farU1 = doorLeft ? iu1 : iu0 + 2.4f, sgn = doorLeft ? 1.f : -1.f;
            float plantU = farU0 + 0.45f;   // plant: ride at it from 2 m out, toward the side wall behind it
            runs[0]++; if (ride(plantU - 2.f * sgn, sofaD - 0.75f, sgn, 0) > 1.5f) bad[0]++;
            float span0 = doorLeft ? gapC + 0.7f : farU1, span1 = doorLeft ? farU0 : gapC - 0.7f;
            if (span1 - span0 >= 1.7f) {   // TV: ride at it toward the partition; it stops you in front of the screen
                runs[1]++; if (ride((span0 + span1) * 0.5f, dp - 2.2f, 0, 1) > 1.79f) bad[1]++;
            }
            runs[2]++; if (ride(gapC, dp - 2.2f, 0, 1) < 2.8f) bad[2]++;   // the doorway in the partition stays open
            if (doorLeft) {
                runs[3]++; if (ride(iu1 - 0.35f, sofaD - 1.5f, 0, 1) > 1.3f) bad[3]++;   // along the wall into the sofa back
                float ld = sofaD + 2.625f;
                if (fabsf(ld - (dp + 0.1f)) > 0.9f) { runs[4]++; if (ride(iu1 - 2.235f, ld, 1, 0) > 1.6f) bad[4]++; } // lamp
            }
        }
        snprintf(b, sizeof b, "%d rooms; rode through plant %d/%d, TV %d/%d, sofa back %d/%d, lamp %d/%d; doorway blocked %d/%d",
                 tried, bad[0], runs[0], bad[1], runs[1], bad[3], runs[3], bad[4], runs[4], bad[2], runs[2]);
        check(tried >= 8 && runs[1] > 0 && runs[3] > 0 && runs[4] > 0 && !bad[0] && !bad[1] && !bad[2] && !bad[3] && !bad[4],
              "Furniture indoors is solid", b);
    }
    {   // gondola towers stand on four legs: you can ride straight through between them
        // (each tower adds its four leg boxes in a row: PK_POLE, 4 m tall, about a metre across)
        auto isLeg = [](const Platform& q) {
            return q.kind == PK_POLE && fabsf(q.h0 - q.base - 4.f) < 0.01f && q.x1 - q.x0 > 0.6f && q.x1 - q.x0 < 1.6f;
        };
        int towers = 0, through = 0;
        for (size_t i = 0; i + 3 < W.plats.size(); i++) {
            const Platform* l[4] = {&W.plats[i], &W.plats[i + 1], &W.plats[i + 2], &W.plats[i + 3]};
            bool ok = true;
            Vector2 c[4], mid = {0, 0};
            for (int k = 0; k < 4; k++) {
                ok &= isLeg(*l[k]);
                c[k] = {(l[k]->x0 + l[k]->x1) * 0.5f, (l[k]->z0 + l[k]->z1) * 0.5f};
                mid = Vector2Add(mid, Vector2Scale(c[k], 0.25f));
            }
            for (int k = 0; k < 4 && ok; k++) ok &= Vector2Distance(c[k], mid) < 6.f;
            if (!ok) continue;
            towers++;
            i += 3;
            Vector2 d = Vector2Normalize(Vector2Subtract(c[1], c[0]));   // between legs 0 and 1 and out between 2 and 3
            // ride in from the downhill side so the skater keeps speed
            float hA = W.terrain(mid.x - d.x * 12, mid.y - d.y * 12), hB = W.terrain(mid.x + d.x * 12, mid.y + d.y * 12);
            if (hA < hB) d = Vector2Scale(d, -1);
            // start on the hillside itself, not on top of whatever might stand there
            Sim s;
            float sx = mid.x - d.x * 6, sz = mid.y - d.y * 6;   // close in: some towers sit on steep slopes
            s.p.spawn({sx, W.ground(sx, sz, W.terrain(sx, sz) + 0.5f), sz}, atan2f(d.y, d.x));
            s.p.speed = 6;
            Input in; in.push = true;
            bool bailed = false;
            bool passed = s.run(360, in, [&](Player& p) {
                bailed |= p.state == Player::BAIL;
                return Vector2DotProduct({p.pos.x - mid.x, p.pos.z - mid.y}, d) > 5.f;
            });
            if (passed && !bailed) through++;
        }
        snprintf(b, sizeof b, "%d of %d towers ridden through", through, towers);
        check(towers > 0 && through == towers, "Ride between gondola tower legs", b);
    }
    {   // gondola cabins clear the station roofs: wherever the cable passes over a terminal, the cabin's floor
        // stays above the roof slab (terminal: a 12 m PK_PROP box under the station; slab top 0.38 m above it)
        int stations = 0, clear = 0;
        float worst = 1e9f;
        for (const GondolaLine& g : W.gondolas)
            for (float ss : g.stationS) {
                size_t k = std::lower_bound(g.cum.begin(), g.cum.end(), ss) - g.cum.begin();
                Vector3 c = g.path[std::min(k, g.path.size() - 1)];
                const Platform* term = nullptr;
                for (const Platform& q : W.plats)
                    if (q.kind == PK_PROP && fabsf(q.x1 - q.x0 - 12.f) < 0.01f && fabsf(q.z1 - q.z0 - 12.f) < 0.01f &&
                        fabsf((q.x0 + q.x1) * 0.5f - c.x) < 1.f && fabsf((q.z0 + q.z1) * 0.5f - c.z) < 1.f) term = &q;
                if (!term) continue;
                stations++;
                float roof = term->h0 + 0.38f, gap = 1e9f;
                for (float s = std::max(0.f, ss - 30.f); s <= std::min(g.len, ss + 30.f); s += 0.5f) {
                    size_t i = std::min(std::max<size_t>(std::upper_bound(g.cum.begin(), g.cum.end(), s) - g.cum.begin(), 1), g.path.size() - 1);
                    float t = clampf((s - g.cum[i - 1]) / std::max(g.cum[i] - g.cum[i - 1], 1e-4f), 0, 1);
                    Vector3 p = Vector3Lerp(g.path[i - 1], g.path[i], t);
                    if (sq(p.x - c.x) + sq(p.z - c.z) > sq(7.2f * 1.4143f + 1.2f)) continue;   // not over the roof
                    gap = std::min(gap, p.y - GONDOLA_CABIN_DROP - roof);
                }
                worst = std::min(worst, gap);
                if (gap > 0) clear++;
            }
        snprintf(b, sizeof b, "%d of %d stations clear, tightest %.2f m", clear, stations, worst);
        check(stations >= 7 && clear == stations, "Gondola cabins clear station roofs", b);
    }
    {   // Lombard planters: cusp-free curved brick retaining walls & hydrangea beds, smooth analytic curb collision,
        // skateable S-curve, continuous downhill handrail grinds, side pedestrian stairs, vintage lampposts, and signage
        const float x0 = LOMBARD_X0, x1 = LOMBARD_X1, zc = LOMBARD_ZC;
        constexpr int NS = LOMBARD_CURVE_N;
        Vector2 curve[NS + 1];
        for (int i = 0; i <= NS; i++) {
            float x = lerpf(x0, x1, (float)i / NS);
            curve[i] = {x, lombardCenterZ(x)};
        }
        auto curveDist = [&](float px, float pz) {
            float d = 99.f;
            W.lombardClosest(px, pz, d);
            return d;
        };
        int tot = 0, tallOk = 0, wideOk = 0;
        float worst = 99;
        for (int i = 6; i <= NS - 6; i += 3) {
            Vector2 d = Vector2Normalize(Vector2Subtract(curve[i + 1], curve[i - 1]));
            Vector2 n = {-d.y, d.x};
            for (int side = -1; side <= 1; side += 2) {
                Vector2 p = Vector2Add(curve[i], Vector2Scale(n, side * 3.15f));
                if (p.x < x0 + 1.0f || p.x > x1 - 1.0f || fabsf(p.y - zc) > LOMBARD_WALL_Z - 0.55f) continue;
                if (curveDist(p.x, p.y) < LOMBARD_ROAD_HALF + LOMBARD_GUTTER_W + LOMBARD_CURB_T + 0.55f) continue;
                float gy = W.terrain(p.x, p.y);
                tot++;
                if (W.ground(p.x, p.y, gy + 2.f) > gy + 1.0f) tallOk++;   // standing on it puts the board at hydrangea crown
                // roll from the brick road straight toward the planter: the curved brick wall stops the skater outside
                Vector2 q = Vector2Add(curve[i], Vector2Scale(n, side * 1.05f));
                Sim s;
                s.p.spawn({q.x, W.ground(q.x, q.y, W.terrain(q.x, q.y) + 0.5f), q.y}, atan2f(p.y - q.y, p.x - q.x));
                s.p.speed = 4;
                float minD = 99;
                s.run(90, Input{}, [&](Player& pl) { minD = std::min(minD, sqrtf(sq(pl.pos.x - p.x) + sq(pl.pos.z - p.y))); return false; });
                worst = std::min(worst, minD);
                if (minD > 1.05f) wideOk++;
            }
        }
        // Verify zero backwards curb folds / cusps along both sides of all 8 hairpins
        int curbFolds = 0;
        const float wallOuter = LOMBARD_ROAD_HALF + LOMBARD_GUTTER_W + LOMBARD_CURB_T;
        for (int si = 0; si < 2; si++) {
            float side = si == 0 ? -1.f : 1.f;
            Vector2 prevC{};
            for (int i = 0; i <= NS; i++) {
                Vector2 t = (i == 0 || i == NS) ? Vector2{1.f, 0.f} : Vector2Normalize(Vector2Subtract(curve[i + 1], curve[i - 1]));
                Vector2 n = {-t.y, t.x};
                Vector2 c = Vector2Add(curve[i], Vector2Scale(n, side * wallOuter));
                if (i > 0) {
                    Vector2 dp = Vector2Subtract(curve[i], curve[i - 1]);
                    Vector2 dc = Vector2Subtract(c, prevC);
                    if (Vector2DotProduct(dp, dc) <= 0.f) curbFolds++;
                }
                prevC = c;
            }
        }
        // Verify smooth downhill wall-scrape deflection (no AABB stair-step snags or bails during 0.4 s glancing slide)
        int scrapeBad = 0;
        for (int side = -1; side <= 1; side += 2) {
            for (int k = 1; k <= 7; k++) {
                float sx = lerpf(x0 + 4.f, x1 - 12.f, k / 8.f);
                float dz = (lombardCenterZ(sx + 0.06f) - lombardCenterZ(sx - 0.06f)) / 0.12f;
                float invL = 1.f / sqrtf(1.f + dz * dz);
                Vector2 t = {invL, dz * invL}, n = {-t.y, t.x};
                Vector2 sp = Vector2Add({sx, lombardCenterZ(sx)}, Vector2Scale(n, side * 1.45f));
                Sim s;
                s.p.spawn({sp.x, W.skaterGround(sp.x, sp.y, W.terrain(sp.x, sp.y) + 0.5f), sp.y}, atan2f(t.y, t.x) + side * 0.14f);
                s.p.speed = 7.f;
                float prevSpd = s.p.speed;
                bool bad = false;
                s.run(25, Input{}, [&](Player& pl) {
                    if (pl.state == Player::BAIL || prevSpd - pl.speed > 2.5f) { bad = true; return true; }
                    prevSpd = pl.speed;
                    return false;
                });
                if (bad) scrapeBad++;
            }
        }
        // Live downhill carving through all 8 hairpins from Hyde St to Leavenworth St
        bool carveOk = false;
        {
            Sim s;
            s.p.spawn({x0 - 2.f, W.skaterGround(x0 - 2.f, zc, W.terrain(x0 - 2.f, zc) + 0.5f), zc}, 0.f);
            s.p.speed = 8.f;
            for (int f = 0; f < 1600 && s.p.pos.x < x1 + 3.f; f++) {
                float lookX = std::min(x1 + 5.f, s.p.pos.x + 2.2f);
                float wantYaw = atan2f(lombardCenterZ(lookX) - s.p.pos.z, lookX - s.p.pos.x);
                Input in{};
                in.steer = clampf(wrapPi(wantYaw - s.p.yaw) * 2.4f, -1.f, 1.f);
                if (s.p.speed > 8.5f) in.brake = true;
                s.p.update(1.f / 60.f, in, W);
                if (s.p.state == Player::BAIL) break;
            }
            carveOk = (s.p.state != Player::BAIL && s.p.pos.x >= x1 + 1.f);
        }
        // Verify continuous single-grind downhill handrail on both sides
        int railBad = 0;
        for (int si = 0; si < 2; si++) {
            int firstR = -1;
            for (int i = 0; i < (int)W.rails.size(); i++) {
                if (W.rails[i].name && strcmp(W.rails[i].name, "Lombard Handrail") == 0 && (W.rails[i].a.z > zc ? 1 : 0) == si) {
                    firstR = i; break;
                }
            }
            if (firstR < 0) { railBad++; continue; }
            const Rail& r0 = W.rails[firstR];
            Sim s;
            s.p.spawn({r0.a.x + 1.f, r0.a.y + 0.15f, r0.a.z}, 0.f);
            s.p.state = Player::AIR; s.p.vel = {6.f, 0, 0}; s.p.vy = -1.f; s.p.speed = 6.f;
            int starts = 0;
            for (int f = 0; f < 900 && s.p.pos.x < x1; f++) {
                Input in{};
                if (s.p.state == Player::GRIND) in.steer = clampf(-s.p.balance * 3.f - s.p.balanceVel * 0.8f, -1.f, 1.f);
                s.p.update(1.f / 60.f, in, W);
                if (s.p.ev.grindStart) starts++;
                if (s.p.state == Player::BAIL || (s.p.state == Player::RIDE && f > 10)) break;
            }
            if (starts != 1 || s.p.pos.x < x1 - 1.f || s.p.state == Player::BAIL) railBad++;
        }
        int roadBad = 0, stairBad = 0;
        for (int k = 0; k <= 80; k++) {
            float x = lerpf(x0, x1, k / 80.f), z = lombardCenterZ(x), gy = W.terrain(x, z);
            Vector3 probe = {x, gy + 0.1f, z};
            Vector2 hn{};
            if (W.ground(x, z, gy + 0.5f) > gy + 0.25f || W.collide(probe, 0.45f, gy + 0.1f, 1.7f, &hn)) roadBad++;
        }
        for (int side = -1; side <= 1; side += 2) {
            float sz = zc + side * 8.44f;
            for (int k = 1; k < 20; k++) {
                float x = lerpf(x0, x1, k / 20.f), gy = W.terrain(x, sz);
                float g = W.ground(x, sz, gy + 0.6f);
                if (g < gy + 0.04f || g > gy + 0.35f) stairBad++;
            }
            Sim s;
            s.p.spawn({x0 - 3.f, W.skaterGround(x0 - 3.f, sz, W.terrain(x0 - 3.f, sz) + 0.5f), sz}, 0.f);
            s.p.speed = 5.f;
            for (int f = 0; f < 900 && s.p.pos.x < x1 + 3.f; f++) {
                Input in{};
                if (s.p.speed < 6.f) in.push = true;
                s.p.update(1.f / 60.f, in, W);
                if (s.p.state == Player::BAIL) { stairBad++; break; }
            }
            if (s.p.pos.x < x1 + 1.f) stairBad++;
        }
        int lomLamps = 0, lomSigns = 0;
        for (const Vector3& lp : W.lamps)
            if (lp.x >= x0 - 1.f && lp.x <= x1 + 1.f && fabsf(lp.z - zc) < 10.f) lomLamps++;
        bool hasOneWay = false, has5Mph = false;
        for (const FacadeSign& sg : W.signs) {
            if (sg.origin.x < x0 - 2.f || sg.origin.x > x1 + 2.f || fabsf(sg.origin.z - zc) > 6.f) continue;
            lomSigns++;
            std::string txt = decodeSignText(sg);
            if (txt.find("ONE WAY") != std::string::npos) hasOneWay = true;
            if (txt.find("5 MPH") != std::string::npos) has5Mph = true;
        }
        snprintf(b, sizeof b, "%d planters (%d tall, %d stop outside, closest %.2f m), folds=%d, scrapeBad=%d, carve=%d, railBad=%d, roadBad=%d, stairBad=%d, lamps=%d, signs=%d(1way=%d,5mph=%d)",
                 tot, tallOk, wideOk, worst, curbFolds, scrapeBad, (int)carveOk, railBad, roadBad, stairBad, lomLamps, lomSigns, (int)hasOneWay, (int)has5Mph);
        check(tot > 20 && tallOk == tot && wideOk == tot && curbFolds == 0 && scrapeBad == 0 && carveOk && railBad == 0 &&
              roadBad == 0 && stairBad == 0 && lomLamps >= 10 && hasOneWay && has5Mph,
              "Lombard planters match the shrubs", b);
    }
    {   // Muni bus shelters: the end panels and the stop-sign pole stop you, the front stays open, the roof is a ceiling
        // (the roof is a thin PK_DECK box about 4.1 m by 1.5 m, 2.44 m above the sidewalk; the curb-side back panel
        // is a PK_POLE box 3.8 m long and 3.3 m tall, the sign pole a 0.12 m PK_POLE 3.9 m tall at the glass end)
        auto near = [](const Platform& q, Vector2 m, float r) { return fabsf((q.x0 + q.x1) * 0.5f - m.x) < r && fabsf((q.z0 + q.z1) * 0.5f - m.y) < r; };
        int shelters = 0, blocked = 0, poles = 0, open = 0, capped = 0;
        float worstGap = 0;
        for (const Platform& r : W.plats) {
            float sx = r.x1 - r.x0, sz = r.z1 - r.z0;
            if (r.kind != PK_DECK || fabsf(r.h0 - r.base - 0.12f) > 0.01f || fabsf(std::max(sx, sz) - 4.1f) > 0.05f || fabsf(std::min(sx, sz) - 1.5f) > 0.05f) continue;
            if (shelters >= 20) break;
            Vector2 mid = {(r.x0 + r.x1) * 0.5f, (r.z0 + r.z1) * 0.5f}, d = sx > sz ? Vector2{1, 0} : Vector2{0, 1}, o = {-d.y, d.x};
            const Platform *back = nullptr, *sign = nullptr;
            for (const Platform& q : W.plats) {
                if (q.kind != PK_POLE || !near(q, mid, 3.f)) continue;
                float w = q.x1 - q.x0, h = q.z1 - q.z0, t = q.h0 - q.base;
                if (fabsf(std::max(w, h) - 3.8f) < 0.05f && std::min(w, h) < 0.2f && fabsf(t - 3.3f) < 0.01f) back = &q;
                if (w < 0.13f && h < 0.13f && fabsf(t - 3.9f) < 0.01f) sign = &q;
            }
            if (!back || !sign) continue;
            shelters++;
            // shelter space: +o toward the back panel (curb), -o the open front the bench faces; +d toward the sign pole
            if (Vector2DotProduct({(back->x0 + back->x1) * 0.5f - mid.x, (back->z0 + back->z1) * 0.5f - mid.y}, o) < 0) o = Vector2Scale(o, -1);
            Vector2 sp = {(sign->x0 + sign->x1) * 0.5f, (sign->z0 + sign->z1) * 0.5f};
            if (Vector2DotProduct(Vector2Subtract(sp, mid), d) < 0) d = Vector2Scale(d, -1);
            float g = W.ground(mid.x, mid.y, r.base - 1.f);
            // ride from 4.5 m out toward a target `at` along d (offset `out` along o); the skater must stop short of it,
            // within 0.5 m (the gap is measured from the skater's center to the target's center plane)
            auto rideInto = [&](float at, float out, float sgn) {
                Vector2 dir = Vector2Scale(d, -sgn), c = Vector2Add(mid, Vector2Scale(o, out));
                float x = c.x + d.x * sgn * (fabsf(at) + 4.5f), z = c.y + d.y * sgn * (fabsf(at) + 4.5f);
                Sim s;
                s.p.spawn({x, W.ground(x, z, g + 0.5f), z}, atan2f(dir.y, dir.x));
                s.p.speed = 6;
                Input in; in.push = true;
                float gap = 99;
                s.run(240, in, [&](Player& p) { gap = std::min(gap, Vector2DotProduct({p.pos.x - c.x, p.pos.z - c.y}, Vector2Scale(dir, -1.f)) - fabsf(at)); return false; });
                worstGap = std::max(worstGap, gap);
                return gap > 0 && gap <= 0.5f;
            };
            if (rideInto(1.9f, -0.02f, -1) && rideInto(1.9f, -0.02f, 1)) blocked++;   // ad panel end, glass end
            float pAt = Vector2DotProduct(Vector2Subtract(sp, mid), d), pOut = Vector2DotProduct(Vector2Subtract(sp, mid), o);
            if (rideInto(pAt, pOut, 1)) poles++;
            // the open front: standing room in the middle, nothing in the gap between the front posts
            Vector3 c = {mid.x, g, mid.y}, f = {mid.x - o.x * 0.8f, g, mid.y - o.y * 0.8f};
            if (!W.collide(c, 0.3f, g, 1.7f, nullptr) && !W.collide(f, 0.3f, g, 1.7f, nullptr)) open++;
            // an ollie underneath bumps the roof instead of poking through it
            Sim s;
            s.p.spawn({mid.x, g, mid.y}, atan2f(d.y, d.x));
            Input in; in.ollie = true;
            float top = 0;
            s.run(90, in, [&](Player& p) { top = std::max(top, p.pos.y + 1.75f); return false; });
            if (W.ceiling(mid.x, mid.y, g) <= r.base + 0.01f && top <= r.base + 0.02f) capped++;
        }
        snprintf(b, sizeof b, "%d shelters: %d ends blocked, %d sign poles, %d open fronts, %d roofs overhead (widest gap %.2f m)", shelters, blocked, poles, open, capped, worstGap);
        check(shelters > 0 && blocked == shelters && poles == shelters && open == shelters && capped == shelters, "Bus shelters are solid", b);
    }
}
