// Headless checks: traffic flow, intersections, walkers, tree trunks, grade crossings, vehicle roofs, Union Square.
#include "sim_harness.h"

void testTraffic() {
    char b[256];
    {   // traffic doesn't drive through itself: the queue behind a skater standing on the Golden Gate, and Market St and
        // the Bay Bridge's Embarcadero end against the street grid; and nobody gets gridlocked at those crossings
        auto overlap = [](const Car& a, const Car& b) {   // oriented boxes, a little inside the drawn bodies
            const CarModel &ma = carModel(a.type), &mb = carModel(b.type);
            if (fabsf(a.pos.y - b.pos.y) > 3) return false;
            Vector2 ax[4] = {{cosf(a.yaw), sinf(a.yaw)}, {-sinf(a.yaw), cosf(a.yaw)}, {cosf(b.yaw), sinf(b.yaw)}, {-sinf(b.yaw), cosf(b.yaw)}};
            Vector2 d = {b.pos.x - a.pos.x, b.pos.z - a.pos.z};
            for (auto& n : ax) {
                float ra = (ma.halfLen - 0.15f) * fabsf(Vector2DotProduct(ax[0], n)) + (ma.halfWid - 0.15f) * fabsf(Vector2DotProduct(ax[1], n));
                float rb = (mb.halfLen - 0.15f) * fabsf(Vector2DotProduct(ax[2], n)) + (mb.halfWid - 0.15f) * fabsf(Vector2DotProduct(ax[3], n));
                if (fabsf(Vector2DotProduct(d, n)) > ra + rb) return false;
            }
            return true;
        };
        struct { const char* n; float x, z; } spots[] = {{"Golden Gate", -1100, -2000}, {"Bay Bridge end", 1265, 335}, {"Market St", 1100, -80},
                                                          // the path ends on the Embarcadero line (x = 1265): Market St and the airport highway
                                                          {"Market St end", 1265, -200}, {"Airport hwy end", 1265, 1765}};
        bool steered = false, dipped = false, faded = false, bounded = true;
        float sameOv = 0, crossOv = 0, longestStop = 0;
        // embOv: crossing overlap at the Embarcadero line (roadway x 1258..1272), which the path ends' U-turns keep clear of.
        // slowest: the lowest average speed of the path cars (Market St, bridges, highway) at a spot (are they moving?)
        float embOv = 0, slowest = 1e9f;
        for (auto& sp : spots) {
            Traffic T; T.init(W);
            Player pl; pl.spawn({sp.x, W.ground(sp.x, sp.z, 1000), sp.z}, 0);
            bool onBridge = &sp == &spots[0];
            if (!onBridge) pl.pos.y += 200;   // the skater out of everyone's way
            std::vector<float> still(T.cars.size(), 0);
            float mainV = 0; int mainN = 0;
            for (int f = 0; f < 60 * 70; f++) {
                T.update(1.f / 60, W, pl);
                for (size_t i = 0; i < T.cars.size(); i++) {
                    const Car& a = T.cars[i];
                    if (a.mode > 1 || sq(a.pos.x - sp.x) + sq(a.pos.z - sp.z) > 300 * 300) continue;
                    steered |= fabsf(a.steering) > .05f;
                    dipped |= a.bodyPitch < -.005f;
                    faded |= a.brakeLight > .1f && a.brakeLight < .9f;
                    bounded &= fabsf(a.steering) <= .481f && fabsf(a.bodyPitch) <= .027f &&
                               a.brakeLight >= 0.f && a.brakeLight <= 1.f;
                    still[i] = a.speed < 0.3f ? still[i] + 1.f / 60 : 0;
                    if (!onBridge) longestStop = std::max(longestStop, still[i]);
                    if (!onBridge && a.mode == 1) { mainV += a.speed; mainN++; }
                    if (f < 60 * 10 || sq(a.pos.x - sp.x) + sq(a.pos.z - sp.z) > 150 * 150) continue;
                    for (size_t j = i + 1; j < T.cars.size(); j++) {
                        const Car& b = T.cars[j];
                        if (b.mode > 1 || (a.mode == 0 && b.mode == 0) || fabsf(a.pos.x - b.pos.x) > 25 || fabsf(a.pos.z - b.pos.z) > 25) continue;
                        if (a.mode != b.mode && std::max(a.pos.x, b.pos.x) > 1235 && overlap(a, b)) embOv += 1.f / 60;
                        // not checked here: a bus swinging wide round the inner U-turn loop, or a streetcar crossing
                        // over to the other track at the end of its line, against the same road's other lane
                        bool big = a.type == CT_BUS || b.type == CT_BUS || a.type == CT_STREETCAR || b.type == CT_STREETCAR;
                        if (big && a.mode == b.mode) continue;
                        if (overlap(a, b)) (a.mode == b.mode ? sameOv : crossOv) += 1.f / 60;
                    }
                }
            }
            if (!onBridge) slowest = std::min(slowest, mainV / std::max(mainN, 1));
        }
        snprintf(b, sizeof b, "overlapping: same road %.1f s, crossing %.1f s (Embarcadero %.1f s); longest stop %.0f s; main roads avg %.1f m/s",
                 sameOv, crossOv, embOv, longestStop, slowest);
        check(bounded && steered && dipped && faded, "cars steer, dip and fade brake lights", "");
        check(sameOv == 0 && crossOv < 20 && embOv == 0 && longestStop < 60 && slowest > 5, "Traffic keeps out of itself", b);
        W.vehicleTops.clear();   // T.update published the roofs of the cars near pl
    }
    {   // street-grid cars take turns at intersections instead of driving through each other, and nobody gets
        // gridlocked waiting on everyone else: the whole city, a few minutes of traffic. Crossings of a main road
        // (Market St, the bridges and highways) go by its rules, checked above, so this looks at the rest of the grid.
        // (Over nine traffic seeds, 240 s: overlapping 0-5.3 s, where the streets without turn-taking run to ~600 s;
        // longest stop under 45 s; nobody stood in an intersection more than 7 s.)
        auto overlap = [](const Car& a, const Car& b) {   // oriented boxes, a little inside the drawn bodies
            const CarModel &ma = carModel(a.type), &mb = carModel(b.type);
            if (fabsf(a.pos.y - b.pos.y) > 3) return false;
            Vector2 ax[4] = {{cosf(a.yaw), sinf(a.yaw)}, {-sinf(a.yaw), cosf(a.yaw)}, {cosf(b.yaw), sinf(b.yaw)}, {-sinf(b.yaw), cosf(b.yaw)}};
            Vector2 d = {b.pos.x - a.pos.x, b.pos.z - a.pos.z};
            for (auto& n : ax) {
                float ra = (ma.halfLen - 0.15f) * fabsf(Vector2DotProduct(ax[0], n)) + (ma.halfWid - 0.15f) * fabsf(Vector2DotProduct(ax[1], n));
                float rb = (mb.halfLen - 0.15f) * fabsf(Vector2DotProduct(ax[2], n)) + (mb.halfWid - 0.15f) * fabsf(Vector2DotProduct(ax[3], n));
                if (fabsf(Vector2DotProduct(d, n)) > ra + rb) return false;
            }
            return true;
        };
        // 20 m cells within 120 m of a main road
        const float MC = 20, MR = 120;
        std::vector<int64_t> nearMain;
        auto cellOf = [&](float x, float z) { return (int64_t)floorf(x / MC) << 32 ^ (int64_t)(uint32_t)(int)floorf(z / MC); };
        for (auto& P : W.carPaths)
            for (float s = 0; s <= P.len; s += 4) {
                Vector2 q = P.at(s);
                for (float dz = -MR; dz <= MR; dz += MC)
                    for (float dx = -MR; dx <= MR; dx += MC)
                        if (dx * dx + dz * dz <= MR * MR) nearMain.push_back(cellOf(q.x + dx, q.y + dz));
            }
        std::sort(nearMain.begin(), nearMain.end());
        nearMain.erase(std::unique(nearMain.begin(), nearMain.end()), nearMain.end());
        auto away = [&](const Car& c) { return !std::binary_search(nearMain.begin(), nearMain.end(), cellOf(c.pos.x, c.pos.z)); };
        Traffic T; T.init(W);
        Player pl; pl.spawn({0, W.ground(0, 0, 1000) + 200, 0}, 0);   // the skater out of everyone's way
        std::vector<int> grid;
        for (size_t i = 0; i < T.cars.size(); i++) if (T.cars[i].mode == 0) grid.push_back((int)i);
        std::vector<float> still(T.cars.size(), 0), stillIn(T.cars.size(), 0);
        float gridOv = 0, longest = 0, longestIn = 0;
        double dist = 0;   // (summed over ~370k car-seconds: a float drifts several percent)
        const int SECS = 240;
        for (int f = 0; f < 60 * SECS; f++) {
            T.update(1.f / 60, W, pl);
            std::sort(grid.begin(), grid.end(), [&](int a, int b) { return T.cars[a].pos.x < T.cars[b].pos.x; });
            bool counting = f >= 60 * 10;   // after everyone's settled in from where they were dropped
            for (size_t k = 0; k < grid.size(); k++) {
                const Car& a = T.cars[grid[k]];
                if (!counting) continue;
                dist += a.speed / 60;
                if (!away(a)) { still[grid[k]] = 0; continue; }
                // (only counting queues for intersections off the main roads too: one backed up from a main-road
                // crossing can reach a long way back, and that crossing goes by the main road's rules)
                Vector2 nx = a.g->node(a.i + DI[a.d], a.j + DJ[a.d]);
                bool nextAway = !std::binary_search(nearMain.begin(), nearMain.end(), cellOf(nx.x, nx.y));
                still[grid[k]] = a.speed < 0.3f && nextAway ? still[grid[k]] + 1.f / 60 : 0;
                longest = std::max(longest, still[grid[k]]);
                // standing in the middle of an intersection (not waiting at its line): blocking everyone across
                const Grid& g = *a.g;
                float ux = (a.pos.x - g.x0) / g.sp, uz = (a.pos.z - g.z0) / g.sp;
                bool inBox = fabsf(ux - roundf(ux)) * g.sp < g.roadHalf && fabsf(uz - roundf(uz)) * g.sp < g.roadHalf;
                stillIn[grid[k]] = a.speed < 0.3f && inBox ? stillIn[grid[k]] + 1.f / 60 : 0;
                longestIn = std::max(longestIn, stillIn[grid[k]]);
                for (size_t m = k + 1; m < grid.size() && T.cars[grid[m]].pos.x - a.pos.x < 25; m++) {
                    const Car& b = T.cars[grid[m]];
                    if (fabsf(a.pos.z - b.pos.z) < 25 && overlap(a, b)) gridOv += 1.f / 60;
                }
            }
        }
        float avg = (float)(dist / ((SECS - 10) * (double)grid.size()));
        snprintf(b, sizeof b, "%d grid cars, off the main roads: overlapping %.1f s, longest stop %.0f s (%.0f s in an intersection); average speed %.1f m/s",
                 (int)grid.size(), gridOv, longest, longestIn, avg);
        check(gridOv < 15 && longest < 120 && longestIn < 30 && avg > 6.5f, "Grid traffic takes turns", b);
        W.vehicleTops.clear();   // T.update published the roofs of the cars near pl
    }
    {   // and where the main roads cross the grid, and at their ends, nobody waits on anybody for minutes (#47): the
        // whole city for ten minutes (those lockups mostly started after three), every car on the main roads and the
        // grid, near the main roads or not. (Over nine traffic seeds, 600 s: one car in all stood just over a minute,
        // 62 s; longest stop on the main roads 42 s. Before, 25-209 cars a seed stood over a minute, the longest
        // 4.5-9.5 minutes, main-road cars included.)
        Traffic T; T.init(W);
        Player pl; pl.spawn({0, W.ground(0, 0, 1000) + 200, 0}, 0);   // the skater out of everyone's way
        std::vector<float> still(T.cars.size(), 0), most(T.cars.size(), 0);
        float longGrid = 0, longMain = 0;
        for (int f = 0; f < 60 * 600; f++) {
            T.update(1.f / 60, W, pl);
            if (f < 60 * 10) continue;
            for (size_t i = 0; i < T.cars.size(); i++) {
                const Car& a = T.cars[i];
                if (a.mode > 1) continue;
                still[i] = a.speed < 0.3f ? still[i] + 1.f / 60 : 0;
                most[i] = std::max(most[i], still[i]);
                (a.mode == 0 ? longGrid : longMain) = std::max(a.mode == 0 ? longGrid : longMain, still[i]);
            }
        }
        int stuck = 0;
        for (float m : most) stuck += m > 60;
        snprintf(b, sizeof b, "%d cars stood over a minute; longest stop %.0f s on the grid, %.0f s on the main roads",
                 stuck, longGrid, longMain);
        check(std::max(longGrid, longMain) < 90 && longMain < 60, "Main-road crossings don't lock up", b);
        W.vehicleTops.clear();   // T.update published the roofs of the cars near pl
    }
    {   // sidewalk walkers go round the front of a house's steps, not through them (#86): the walking line runs ~2 m
        // out from the house fronts and a stoop reaches up to 3 m out, so following it put them inside the step boxes,
        // feet at street level and legs sunk into the stoop (about 2% of them at any moment). Checked near the
        // skater (the full update) and far from them (the cheap one), once a second for half a minute.
        Traffic T; T.init(W);
        Player pl; pl.spawn({0, W.ground(0, 0, 1000) + 200, 0}, 0);   // the skater out of everyone's way
        int sunk = 0, samples = 0, walkers = 0;
        float worst = 0;
        Vector3 at{};
        for (auto& p : T.peds) walkers += p.mode == 0;
        for (int f = 1; f <= 60 * 30; f++) {
            T.update(1.f / 60, W, pl);
            if (f < 60 * 5 || f % 60) continue;
            for (auto& p : T.peds) {
                if (p.mode != 0 || p.knock > 0) continue;
                samples++;
                bool in = false;
                for (int dx = -1; dx <= 1 && !in; dx++)
                    for (int dz = -1; dz <= 1 && !in; dz++) {
                        int cell = (int)floorf(p.pos.x / 16.f + dx) * 4096 + (int)floorf(p.pos.z / 16.f + dz);
                        W.stoops.forEach(cell, [&](const World::Stoop& st) {
                            if (in) return;
                            if (p.pos.x <= st.x0 + 0.05f || p.pos.x >= st.x1 - 0.05f || p.pos.z <= st.z0 + 0.05f || p.pos.z >= st.z1 - 0.05f) return;
                            float top = W.ground(p.pos.x, p.pos.z, p.pos.y + 5.f), feet = p.pos.y - p.evY;
                            if (top > feet + 0.3f) {
                                in = true;
                                if (top - feet > worst) { worst = top - feet; at = p.pos; }
                            }
                        });
                    }
                sunk += in;
            }
        }
        snprintf(b, sizeof b, "%d of %d walker samples (%d walkers) sunk into front steps; deepest %.2f m at (%.1f, %.1f)",
                 sunk, samples, walkers, worst, at.x, at.z);
        check(W.stoops.size() > 100 && sunk == 0, "Walkers go round front steps", b);
    }
    {   // solid tree trunks stand clear of the streets (#138, #143): none in a traffic lane (a few dozen sat in Haight-
        // Ashbury and Telegraph Hill lanes, bailing the skater and letting cars through), and no sidewalk or path
        // walker is ever inside one (1,101 trunks had somebody in them during a 150 s run, from t=0 in the Presidio,
        // since walkers only go round stoops). Trunk = a PK_POLE column 0.5-1.6 m across, as the trees' collision is.
        std::vector<const Platform*> trunks;
        std::unordered_multimap<int, const Platform*> tcell;
        auto key = [](float x, float z) { return (int)floorf(x / 8.f) * 8192 + (int)floorf(z / 8.f); };
        for (const Platform& pl : W.plats) {
            float wx = pl.x1 - pl.x0, wz = pl.z1 - pl.z0;
            if (pl.kind != PK_POLE || wx < 0.5f || wx > 1.6f || wz < 0.5f || wz > 1.6f) continue;
            trunks.push_back(&pl);
            tcell.insert({key((pl.x0 + pl.x1) / 2, (pl.z0 + pl.z1) / 2), &pl});
        }
        int inLane = 0;
        Vector2 firstLane{};
        for (const Platform* pl : trunks) {
            float cx = (pl->x0 + pl->x1) / 2, cz = (pl->z0 + pl->z1) / 2;
            // the lanes: within roadHalf of any drivable edge, measured straight against the edges (not via
            // nearGridStreet), except the Embarcadero's and El Camino Real's palm medians, which stand in the road on purpose
            if (fabsf(cx - W.sf.node(24, 0).x) < 3.f || fabsf(cx - W.mp.node(6, 0).x) < 3.f) continue;
            bool lane = false;
            for (const Grid* g : {&W.sf, &W.oak, &W.mp})
                for (int j = 0; j < g->nj && !lane; j++)
                    for (int i = 0; i < g->ni && !lane; i++)
                        for (int d : {0, 2}) {
                            if (!g->edge(i, j, d)) continue;
                            Vector2 m = g->node(i, j), e = g->node(i + DI[d], j + DJ[d]);
                            if (distToSeg2D(cx, cz, m.x, m.y, e.x, e.y) < g->roadHalf) { lane = true; break; }
                        }
            if (lane) {
                if (!inLane) firstLane = {cx, cz};
                inLane++;
            }
        }
        Traffic T; T.init(W);
        Player pl; pl.spawn({0, W.ground(0, 0, 1000) + 200, 0}, 0);   // the skater out of everyone's way
        int samples = 0, inside = 0;
        std::unordered_set<const Platform*> hit;
        Vector3 at{};
        for (int f = 1; f <= 60 * 40; f++) {
            T.update(1.f / 60, W, pl);
            if (f % 30) continue;   // twice a second, so every walker is checked wherever the run takes it
            for (const Ped& p : T.peds) {
                if (p.mode > 1 || p.knock > 0) continue;
                samples++;
                for (int dx = -1; dx <= 1; dx++)
                    for (int dz = -1; dz <= 1; dz++) {
                        auto r = tcell.equal_range(key(p.pos.x + dx * 8.f, p.pos.z + dz * 8.f));
                        for (auto it = r.first; it != r.second; ++it) {
                            const Platform* t = it->second;
                            if (p.pos.x > t->x0 && p.pos.x < t->x1 && p.pos.z > t->z0 && p.pos.z < t->z1 && fabsf(p.pos.y - t->h0) < 8.f) {
                                if (hit.insert(t).second) at = p.pos;
                                inside++;
                            }
                        }
                    }
            }
        }
        snprintf(b, sizeof b, "%d of %d trunks in a traffic lane (first at %.1f, %.1f); %d of %d walker samples inside one of %d trunks (%d different; first at %.1f, %.1f)",
                 inLane, (int)trunks.size(), firstLane.x, firstLane.y, inside, samples, (int)trunks.size(), (int)hit.size(), at.x, at.z);
        // (the bar is zero, not a few: trunks are kept off the walking lines outright, so no walker's route runs through
        // one. Forty seconds, ~430,000 samples; before, 829 of them in 494 trunks, and 165 trunks in lanes.)
        check(!trunks.empty() && inLane == 0 && inside == 0, "Solid trunks clear of streets and walkers", b);
    }
    {   // the Golden Gate walkways have people on them, on the deck: not on the seabed 45 m below or walking inside
        // the approach deck (#87). Skater standing mid-span, 30 s, every walker on a deck path checked twice a second,
        // near (full update) and far (route only) alike
        Traffic T; T.init(W);
        Player pl; pl.spawn({-1100, W.ground(-1100, -1500, 1e5f), -1500}, -PI / 2);
        int tot = 0, bad = 0, near = 0;
        float worst = 0;
        for (int f = 0; f <= 60 * 30; f++) {
            if (f > 0) T.update(1.f / 60, W, pl);
            if (f % 30) continue;
            for (const Ped& p : T.peds) {
                if (p.mode != 1 || !W.pedPaths[p.path].onDeck) continue;
                float g = W.ground(p.pos.x, p.pos.z, 1e5f), d = fabsf(p.pos.y - p.evY - g);
                tot++;
                near += sq(p.pos.x - pl.pos.x) + sq(p.pos.z - pl.pos.z) < 120 * 120;
                if (d > 0.3f) { bad++; worst = std::max(worst, d); }
            }
        }
        snprintf(b, sizeof b, "%d of %d walkway samples (%d within 120 m) off the deck, worst %.1f m", bad, tot, near, worst);
        check(tot > 61 * 200 && near > 61 * 10 && bad == 0, "Golden Gate walkers stay on the deck", b);
        W.vehicleTops.clear();   // T.update published the roofs of the cars near pl
    }
    {   // Caltrain grade crossings (#60): street cars wait for the trains instead of driving straight through them.
        // Eight minutes of traffic, every grid car near a crossing against every car of every train (oriented boxes, a
        // little inside the drawn bodies); and the cars that waited for one got going again after it.
        Traffic T; T.init(W);
        Player pl; pl.spawn({0, W.ground(0, 0, 1000) + 200, 0}, 0);   // the skater out of everyone's way
        int crossings = 0, menlo = 0;
        for (int gi = 0; gi < 3; gi++)
            for (size_t k = 0; k < T.railX[gi].size(); k++)
                if (T.railX[gi][k].stop < 1e8f) { crossings++; menlo += gi == 2; }
        const CarModel& tm = carModel(CT_CALTRAIN);
        auto hit = [&](const Car& a, Vector3 c, Vector2 d) {
            const CarModel& m = carModel(a.type);
            Vector2 ax[4] = {{cosf(a.yaw), sinf(a.yaw)}, {-sinf(a.yaw), cosf(a.yaw)}, d, {-d.y, d.x}};
            Vector2 r = {c.x - a.pos.x, c.z - a.pos.z};
            for (auto& n : ax) {
                float ra = (m.halfLen - 0.15f) * fabsf(Vector2DotProduct(ax[0], n)) + (m.halfWid - 0.15f) * fabsf(Vector2DotProduct(ax[1], n));
                float rb = (tm.halfLen - 0.15f) * fabsf(Vector2DotProduct(ax[2], n)) + (tm.halfWid - 0.15f) * fabsf(Vector2DotProduct(ax[3], n));
                if (fabsf(Vector2DotProduct(r, n)) > ra + rb) return false;
            }
            return true;
        };
        std::vector<float> still(T.cars.size(), 0);
        std::vector<uint8_t> waited(T.cars.size(), 0);
        float inside = 0, longest = 0;
        int samples = 0, waits = 0;
        for (int f = 0; f < 60 * 480; f++) {
            T.update(1.f / 60, W, pl);
            for (size_t i = 0; i < T.cars.size(); i++) {
                const Car& a = T.cars[i];
                float rs;
                if (a.mode != 0 || W.railDistance(a.pos.x, a.pos.z, &rs) > 30) { still[i] = 0; continue; }
                still[i] = a.speed < 0.3f ? still[i] + 1.f / 60 : 0;
                longest = std::max(longest, still[i]);
                bool in = false, near = false;
                for (auto& t : T.trains)
                    for (int k = 0; k < 5; k++) {
                        Vector2 d;
                        Vector3 c = W.trackPoint(t.s - t.dir * (k * 25.8f + 12.9f), 2.4f * t.dir, &d);
                        float d2 = sq(c.x - a.pos.x) + sq(c.z - a.pos.z);
                        near |= d2 < 40 * 40;
                        if (d2 < 30 * 30 && hit(a, c, d)) in = true;
                    }
                if (in) { inside += 1.f / 60; samples++; }
                if (near && a.speed < 0.3f && !waited[i]) { waited[i] = 1; waits++; }
            }
        }
        snprintf(b, sizeof b, "%d grade crossings (%d in Menlo Park); car inside a train %.1f s (%d samples); %d cars waited for one, longest stop %.0f s",
                 crossings, menlo, inside, samples, waits, longest);
        check(menlo >= 2 && samples == 0 && waits > 0 && longest < 90, "Cars stop for Caltrain", b);
    }
    {   // a stopped vehicle is solid all the way to its ends: roll at 3 m/s into each end of each type, on the axis and
        // near a corner, on the runway (flat and open), and the skater stops at the body (or bails), not inside it
        int bad = 0, tot = 0;
        std::string det;
        struct { int type; const char* n; } kinds[] = {{CT_SEDAN, "car"}, {CT_BUS, "bus"}, {CT_CABLECAR, "cable car"},
                                                       {CT_STREETCAR, "streetcar"}, {CT_LRV, "LRV"}, {CT_PEDALBUS, "pedal bus"}};
        for (auto& k : kinds) {
            int type = k.type;
            const CarModel& m = carModel(type);
            float worst = 1e9f;
            for (int end = -1; end <= 1; end += 2)
                for (float lat : {0.f, m.halfWid - 0.2f}) {
                    Traffic T;
                    Car c; c.type = type; c.speed = 0; c.stopT = 1e9f; c.placed = true;
                    c.pos = {1950, W.ground(1950, 2262, 500), 2262};
                    T.cars.push_back(c);
                    Sim s; s.spawn(1950 + end * (m.halfLen + 2.5f), 2262 + lat, end > 0 ? PI : 0, 3);
                    float reach = 1e9f;
                    for (int f = 0; f < 60 * 3 && s.p.state != Player::BAIL; f++) {
                        s.run(1, Input{});
                        T.interact(s.p);
                        reach = std::min(reach, fabsf(s.p.pos.x - 1950));
                    }
                    tot++;
                    if (s.p.state != Player::BAIL && reach < m.halfLen + 0.2f) bad++;
                    if (s.p.state != Player::BAIL) worst = std::min(worst, reach - m.halfLen);
                }
            char one[64];
            snprintf(one, sizeof one, "%s%s %+.2f", det.empty() ? "" : ", ", k.n, worst);
            det += one;
        }
        snprintf(b, sizeof b, "%d of %d rides got inside; closest stop, m outside the body: %s", bad, tot, det.c_str());
        check(bad == 0, "Vehicles are solid to their ends", b);
    }
    {   // the roof of a vehicle stopped in traffic is ground: drop onto it from 1 m up at 3 and 5 m/s (along it, from
        // just inside its back end) and the skater lands on top and rides, rather than sinking into it or bailing
        int bad = 0, tot = 0;
        std::string det;
        struct { int type; const char* n; } kinds[] = {{CT_SEDAN, "car"}, {CT_BUS, "bus"}, {CT_CABLECAR, "cable car"},
                                                       {CT_STREETCAR, "streetcar"}, {CT_LRV, "LRV"}, {CT_PEDALBUS, "pedal bus"}};
        for (auto& k : kinds)
            for (float spd : {3.f, 5.f}) {
                const CarModel& m = carModel(k.type);
                Traffic T;
                Car c; c.type = k.type; c.speed = 0; c.stopT = 1e9f; c.placed = true;
                c.pos = {1950, W.ground(1950, 2262, 500), 2262};
                T.cars.push_back(c);
                float roof = c.pos.y + m.height - 0.1f;
                Sim s; s.spawn(1950 - m.halfLen + 0.3f, 2262, 0, spd);
                s.p.pos.y = roof + 1; s.p.state = Player::AIR; s.p.vel = {spd, 0, 0}; s.p.vy = 0;
                bool rode = false;
                float low = 1e9f;
                for (int f = 0; f < 60 && s.p.state != Player::BAIL; f++) {
                    T.publishRoofs(W, s.p.pos);
                    s.run(1, Input{});
                    T.interact(s.p);
                    if (fabsf(s.p.pos.x - 1950) < m.halfLen - 0.3f) low = std::min(low, s.p.pos.y);
                    if (s.p.state == Player::RIDE && fabsf(s.p.pos.y - roof) < 0.05f) rode = true;
                }
                tot++;
                bool ok = rode && s.p.state != Player::BAIL && low > roof - 0.05f;
                if (!ok) {
                    char one[96];
                    snprintf(one, sizeof one, "%s%s at %.0f m/s: %s, lowest %+.2f", det.empty() ? "" : "; ", k.n, spd,
                             s.p.state == Player::BAIL ? s.p.popup.c_str() : rode ? "rode" : "never rode on top", low - roof);
                    det += one;
                    bad++;
                }
            }
        W.vehicleTops.clear();
        snprintf(b, sizeof b, "%d of %d drops onto a stopped vehicle missed the roof%s%s", bad, tot, det.empty() ? "" : ": ", det.c_str());
        check(bad == 0, "Stopped vehicles have a roof to land on", b);
    }
    {   // a vehicle that pulls away carries a skater standing on its roof along with it (#128), turning with it too;
        // before, it slid out from under them and they dropped to the street. Each kind is stopped, the skater put on
        // the roof (standing, as the player update leaves them) at the back, then at the front (the car must not
        // brake for its own rider), then the car let go for 8 s. The cars come from the generated traffic: every one
        // of the kind that's out on the road is a candidate, so a change to the world's generation or random numbers
        // can't leave a kind without one. Each runs on its own, with nobody beside or ahead of it to hold it up (how
        // cars give way to each other is checked above), and the first that gets away (past a stop, a signal or the
        // end of its line) is the one checked.
        int bad = 0, moved = 0;
        std::string det;
        struct { int type; const char* n; } kinds[] = {{CT_SEDAN, "car"}, {CT_BUS, "bus"}, {CT_CABLECAR, "cable car"},
                                                       {CT_STREETCAR, "streetcar"}, {CT_LRV, "LRV"}, {CT_PEDALBUS, "pedal bus"}};
        SetRandomSeed(12800);
        for (auto& k : kinds) {
            Traffic T; T.init(W);
            Player far; far.spawn({0, W.ground(0, 0, 1000) + 200, 0}, 0);   // out of everyone's way
            for (int f = 0; f < 60 * 3; f++) T.update(1.f / 60, W, far);
            const CarModel& m = carModel(k.type);
            std::vector<Car> pool;
            for (const Car& c : T.cars)
                if (c.type == k.type && c.placed) pool.push_back(c);
            std::vector<int> cands;   // spread over the pool, so they don't all share one stretch of road
            for (size_t i = 0; i < pool.size() && i < 40; i++) cands.push_back((int)(i * pool.size() / std::min<size_t>(pool.size(), 40)));
            size_t next = 0;
            for (float off : {-0.5f, 0.5f}) {
                bool got = false;
                for (; next < cands.size() && !got; next++) {
                    T.cars.assign(1, pool[cands[next]]);   // (on its own: nobody to hold it up)
                    T.boxUsers.clear();
                    T.rideCar = -1;
                    int ci = 0;
                    T.cars[ci].stopT = 1e9f;
                    for (int f = 0; f < 60 * 20 && T.cars[ci].speed > 0.02f; f++) T.update(1.f / 60, W, far);
                    Car& c = T.cars[ci];
                    if (c.speed > 0.02f) continue;
                    Sim s; s.spawn(c.pos.x, c.pos.z, c.yaw);
                    s.p.pos.x = c.pos.x + cosf(c.yaw) * off; s.p.pos.z = c.pos.z + sinf(c.yaw) * off;
                    float rSlope0 = c.roll != 0.f ? -tanf(c.roll) / std::max(cosf(c.pitch), 0.2f) : 0.f;
                    s.p.pos.y = c.pos.y + (m.height - 0.1f) * cosf(c.pitch) * cosf(c.roll) + off * tanf(c.pitch) + 0.f * rSlope0;
                    s.p.state = Player::RIDE; s.p.speed = 0;
                    T.update(1.f / 60, W, s.p);   // publish the roof
                    c.stopT = 0.3f;
                    Vector3 c0 = c.pos;
                    float low = 1e9f, lat = 0, along = 0, yawDrift = 0, yaw0 = wrapPi(s.p.yaw - c.yaw);
                    bool offRoof = false, bailed = false;
                    for (int f = 0; f < 60 * 8; f++) {
                        Input hold; hold.brake = true;   // (standing still: a pitched roof would roll them off otherwise)
                        s.run(1, hold);
                        T.update(1.f / 60, W, s.p);
                        T.interact(s.p);
                        if (s.p.state == Player::BAIL) bailed = true;
                        float dx = s.p.pos.x - c.pos.x, dz = s.p.pos.z - c.pos.z;
                        along = dx * cosf(c.yaw) + dz * sinf(c.yaw); lat = -dx * sinf(c.yaw) + dz * cosf(c.yaw);
                        float rSlope = c.roll != 0.f ? -tanf(c.roll) / std::max(cosf(c.pitch), 0.2f) : 0.f;
                        float roof = c.pos.y + (m.height - 0.1f) * cosf(c.pitch) * cosf(c.roll) + along * tanf(c.pitch) + lat * rSlope;
                        low = std::min(low, s.p.pos.y - roof);
                        yawDrift = std::max(yawDrift, fabsf(wrapPi(s.p.yaw - c.yaw - yaw0)));
                        if (s.p.state != Player::RIDE || fabsf(along) > m.halfLen || fabsf(lat) > m.halfWid) offRoof = true;
                    }
                    float cm = sqrtf(sq(c.pos.x - c0.x) + sq(c.pos.z - c0.z));
                    if (cm < 4 && !bailed && !offRoof) continue;   // (held up by the traffic or the end of its line: try another)
                    got = true;
                    moved++;
                    bool ok = !offRoof && !bailed && low > -0.1f && fabsf(along - off) < 1.0f && fabsf(lat) < 0.5f && yawDrift < 0.1f;
                    if (!ok) {
                        char one[160];
                        snprintf(one, sizeof one, "%s%s at %+.1f m: car moved %.1f m, skater %s, lowest %+.2f, %.1f m along, %.1f across, yaw off %.2f",
                                 det.empty() ? "" : "; ", k.n, off, cm, bailed ? "bailed" : offRoof ? "left the roof" : "stayed", low, along, lat, yawDrift);
                        det += one;
                        bad++;
                    }
                }
                if (!got) {   // none of the kind out in traffic got away with a rider on it (or none out at all)
                    char one[96];
                    snprintf(one, sizeof one, "%s%s at %+.1f m: none of %zu cars pulled away", det.empty() ? "" : "; ", k.n, off, cands.size());
                    det += one;
                    bad++;
                }
            }
        }
        W.vehicleTops.clear();
        snprintf(b, sizeof b, "%d of %d vehicles pulling away lost their rider%s%s", bad, moved, det.empty() ? "" : ": ", det.c_str());
        check(bad == 0 && moved >= 6, "A moving vehicle carries a skater on its roof", b);
    }
    {   // on a steep cross-slope, the rolled side of a roof is still a roof, not a side collision
        Traffic T;
        Car bus{};
        bus.type = CT_BUS; bus.placed = true; bus.speed = 6.f;
        bus.pos = {0.f, 10.f, 0.f}; bus.yaw = 0.f; bus.pitch = 0.f; bus.roll = 0.30f;
        T.cars.push_back(bus);
        const CarModel& m = carModel(CT_BUS);
        float lz = m.halfWid * 0.8f;   // low side when roll > 0 (rSlope = -tan(roll))
        float rSlope = -tanf(bus.roll);
        float roofH = bus.pos.y + (m.height - 0.1f) * cosf(bus.roll) + lz * rSlope;
        Player p;
        p.spawn({0.f, roofH + 0.02f, lz}, 0.f);
        p.speed = 0.f;
        T.interact(p);
        bool lowSideOk = p.state != Player::BAIL;
        // Also verify Traffic::update recognizes the rider on the rolled low side as onRoof (no braking)
        T.cars[0].maxSpeed = 6.f;
        T.cars[0].speed = 6.f;
        T.cars[0].stopT = 0.f;
        T.cars[0].mode = 0;
        T.cars[0].g = &W.sf;
        T.cars[0].i = 1; T.cars[0].j = 1; T.cars[0].d = 0;
        T.cars[0].nd = -1; T.cars[0].pd = -1;
        T.cars[0].t = 0.5f;
        T.cars[0].fwdX = 1.f; T.cars[0].fwdZ = 0.f;
        p.pos = {1.0f, roofH + 0.02f, lz};   // ahead of center (along > 0), on rolled low side
        float preSpd = T.cars[0].speed;
        T.update(0.1f, W, p);
        bool noBrakeOnRoof = T.cars[0].speed >= preSpd - 0.1f;
        snprintf(b, sizeof b, "low-side roofH=%.2f baseY=%.2f state=%d noBrake=%d spd=%.2f", roofH, bus.pos.y + (m.height - 0.1f) * cosf(bus.roll), (int)p.state, (int)noBrakeOnRoof, T.cars[0].speed);
        check(lowSideOk && noBrakeOnRoof, "Rolled vehicle roof low side stays rideable without braking", b);
    }
    {   // the "SFO Airport" label covers the airport fill, and not the East Bay shore and hills beyond it
        int wrong = 0, land = 0, missed = 0, fill = 0;
        for (float x = AX0 + 10; x < WX1; x += 40)
            for (float z = AZ0 + 10; z < WZ1; z += 40) {
                if (W.terrain(x, z) < 0.3f) continue;
                bool sfo = !strcmp(W.district(x, z), "SFO Airport");
                if (x < AX1 + 25 && z < AZ1 + 65) { fill++; if (!sfo) missed++; }
                else { land++; if (sfo) wrong++; }
            }
        snprintf(b, sizeof b, "%d of %d airport spots not labelled SFO; %d of %d land spots beyond it labelled SFO", missed, fill, wrong, land);
        check(missed == 0 && wrong == 0, "SFO label only at the airport", b);
    }
    {   // a skater who somehow ends up outside the play area is put back, not left skating out there
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2);
        s.p.pos = {-2700, W.ground(-2700, -2327, 500), -2327}; s.p.yaw = 0;   // on the Marin hills, heading east along them
        Input in; in.push = true;
        s.run(60 * 3, in);
        snprintf(b, sizeof b, "after 3 s at x=%.0f z=%.0f (%s)", s.p.pos.x, s.p.pos.z, W.district(s.p.pos.x, s.p.pos.z));
        check(W.inPlay(s.p.pos.x, s.p.pos.z), "out of bounds puts you back", b);
    }
    {   // Union Square's skate props sit on its sloping plaza: nothing floats over it or sinks into it
        // (assumes the square fills the block gx(19)..gx(20) x gz(6)..gz(7) and every PK_PROP platform in it is one of
        // its props; the largest of them is the deck, and props under 1 m wide are the ledges)
        const float X0 = gx(19), X1 = gx(20), Z0 = gz(6), Z1 = gz(7);
        int props = 0, floating = 0, buried = 0, badLedge = 0;
        float worstGap = 0, worstSink = 0;
        const Platform* deck = nullptr;
        for (const Platform& p : W.plats) {
            if (p.kind != PK_PROP || p.x0 < X0 || p.x1 > X1 || p.z0 < Z0 || p.z1 > Z1) continue;
            props++;
            if (!deck || (p.x1 - p.x0) * (p.z1 - p.z0) > (deck->x1 - deck->x0) * (deck->z1 - deck->z0)) deck = &p;
            bool thin = std::min(p.x1 - p.x0, p.z1 - p.z0) < 1.0f, fl = false, bu = false, bl = false;
            for (float x = p.x0; x <= p.x1 + 0.01f; x += std::max(0.25f, (p.x1 - p.x0) / 40))
                for (float z = p.z0; z <= p.z1 + 0.01f; z += std::max(0.25f, (p.z1 - p.z0) / 40)) {
                    float t = W.terrain(x, z), top = p.top(x, z);
                    worstGap = std::max(worstGap, p.base - t);
                    worstSink = std::max(worstSink, t - top);
                    fl |= p.base > t + 0.05f;
                    bu |= top < t - 0.02f;
                    bl |= thin && (top - t < 0.3f || top - t > 0.9f);
                }
            floating += fl; buried += bu; badLedge += bl;
        }
        snprintf(b, sizeof b, "%d props: %d floating (worst gap %.2f m), %d buried (worst %.2f m), %d ledges not ledge-height",
                 props, floating, worstGap, buried, worstSink, badLedge);
        check(props >= 8 && floating == 0 && buried == 0 && badLedge == 0, "Union Square props on the ground", b);

        int rails = 0, badRail = 0;
        float worst = 0;
        for (const Rail& r : W.rails) {
            if (r.a.x < X0 || r.a.x > X1 || r.a.z < Z0 || r.a.z > Z1) continue;
            rails++;
            bool ledge = strcmp(r.name, "Ledge") == 0, bad = false;
            for (int k = 0; k <= 20; k++) {
                Vector3 q = Vector3Lerp(r.a, r.b, k / 20.f);
                float up = q.y - W.terrain(q.x, q.z);
                if (up < 0.3f || (ledge && up > 0.9f)) { bad = true; worst = up < 0.3f ? std::min(worst, up) : std::max(worst, up); }
            }
            badRail += bad;
        }
        snprintf(b, sizeof b, "%d rails, %d under the ground or off their ledge (worst %.2f m above the ground)", rails, badRail, worst);
        check(rails >= 8 && badRail == 0, "Union Square rails above the ground", b);

        // walk from the plaza below up the stairs and onto the deck; its uphill (west) edge meets the ground
        bool onDeck = false;
        float maxDrop = 0, westLip = 99;
        if (deck) {
            float z = (deck->z0 + deck->z1) / 2, h = W.terrain(deck->x1 + 15, z);
            for (float x = deck->x1 + 15; x >= deck->x0 - 3; x -= 0.1f) {
                float nh = W.ground(x, z, h);
                maxDrop = std::max(maxDrop, h - nh);
                h = nh;
                onDeck |= deck->contains(x, z) && fabsf(h - deck->top(x, z)) < 0.01f;
            }
            westLip = 0;
            for (float zz = deck->z0; zz <= deck->z1; zz += 0.5f) westLip = std::max(westLip, deck->top(deck->x0, zz) - W.terrain(deck->x0 - 0.05f, zz));
        }
        snprintf(b, sizeof b, "reached deck=%d, biggest drop %.2f m, west lip %.2f m above the ground", onDeck, maxDrop, westLip);
        check(onDeck && maxDrop < STEP_UP && westLip < 0.3f, "Union Square stairs reach the deck", b);

        // push into the stairs from the plaza below, in the middle and along both edges: a rolling board can't
        // climb 0.34 m risers (#82), it takes an ollie
        int rides = 0, upOk = 0;
        std::string why;
        for (float v : {4.f, 6.f, 9.f, 12.f})
            for (int lane = 0; deck && lane < 3; lane++) {
                float z = lane == 0 ? deck->z0 + 1 : lane == 1 ? (deck->z0 + deck->z1) / 2 : deck->z1 - 1;
                Sim s; s.spawn(deck->x1 + 16, z, PI, v);
                Input in; in.push = true;
                bool bailed = false, on = false;
                s.run(60 * 8, in, [&](Player& q) {
                    bailed |= q.state == Player::BAIL;
                    on |= deck->contains(q.pos.x, q.pos.z) && fabsf(q.pos.y - deck->top(q.pos.x, q.pos.z)) < 0.05f;
                    return bailed || on;
                });
                rides++;
                if (on) { upOk++; if (why.empty()) { char w[96]; snprintf(w, sizeof w, " (first: %.0f m/s at z %.0f)", v, z); why = w; } }
            }
        snprintf(b, sizeof b, "%d of %d pushes up the stairs reached the deck%s", upOk, rides, why.c_str());
        check(rides == 12 && upOk == 0, "Union Square stairs take an ollie", b);

        // ollie onto each ledge while rolling along it
        int ledges = 0, grinds = 0;
        for (const Platform& p : W.plats) {
            if (p.kind != PK_PROP || p.x0 < X0 || p.x1 > X1 || p.z0 < Z0 || p.z1 > Z1 || std::min(p.x1 - p.x0, p.z1 - p.z0) >= 1.0f) continue;   // (ledges: under 1 m wide)
            ledges++;
            bool alongX = p.x1 - p.x0 > p.z1 - p.z0;
            float sx = alongX ? p.x0 - 6 : p.x0 + 0.04f, sz = alongX ? p.z0 + 0.04f : p.z0 - 6;
            Sim s; s.spawn(sx, sz, alongX ? 0 : PI / 2, 7);
            s.run(60, Input{}, [&](Player& q) { return alongX ? q.pos.x > p.x0 - 2.5f : q.pos.z > p.z0 - 2.5f; });
            Input in; in.ollie = true; s.run(1, in);
            grinds += s.run(90, Input{}, [](Player& q) { return q.state == Player::GRIND; });
        }
        snprintf(b, sizeof b, "%d of %d ledges grindable", grinds, ledges);
        check(ledges == 3 && grinds == ledges, "Union Square ledges grindable", b);
    }
    {   // Tourist spot crowds (Fisherman's Wharf / Pier 39, Union Square, Lombard) & Lombard side-stair pedestrians
        Traffic T; T.init(W);
        Player pl; pl.spawn({440.f, W.ground(440.f, LOMBARD_ZC, 200.f), LOMBARD_ZC}, 0.f);
        T.view = pl.pos;
        float zOff = (LOMBARD_WALL_Z + 0.27f + LOMBARD_STAIR_OUT) * 0.5f;
        int wharf = 0, unionSq = 0, lombardCrowd = 0, stairNorth = 0, stairSouth = 0, upCnt = 0, downCnt = 0;
        std::vector<float> startX(T.peds.size(), 0.f);
        for (size_t i = 0; i < T.peds.size(); i++) {
            const Ped& p = T.peds[i];
            startX[i] = p.pos.x;
            if (p.mode == 1 || p.mode == 2) {
                if (p.pos.z < -1000.f && p.pos.x > 280.f) wharf++;
                if (p.pos.x > gx(19) && p.pos.x < gx(20) && p.pos.z > gz(6) && p.pos.z < gz(7)) unionSq++;
                if (p.pos.x > 360.f && p.pos.x < 520.f && fabsf(p.pos.z - LOMBARD_ZC) < 30.f) lombardCrowd++;
            }
            if (p.mode == 1 && W.pedPaths[p.path].stairs) {
                if (p.pos.z < LOMBARD_ZC) stairNorth++; else stairSouth++;
                if (p.pdir < 0) upCnt++; else downCnt++;
            }
        }
        int stairSamples = 0, stairBad = 0, moved = 0;
        float worstZ = 0.f, worstY = 0.f;
        for (int f = 1; f <= 60 * 15; f++) {
            T.update(1.f / 60, W, pl);
            if (f % 30) continue;
            for (const Ped& p : T.peds) {
                if (p.mode != 1 || !W.pedPaths[p.path].stairs) continue;
                stairSamples++;
                float zMid = p.pos.z < LOMBARD_ZC ? (LOMBARD_ZC - zOff) : (LOMBARD_ZC + zOff);
                float dz = fabsf(p.pos.z - zMid);
                float stairY = W.terrain(p.pos.x, p.pos.z) + 0.13f;
                float dy = fabsf(p.pos.y - p.evY - stairY);
                worstZ = std::max(worstZ, dz);
                worstY = std::max(worstY, dy);
                if (dz > 0.70f || dy > 0.30f || p.pos.x < LOMBARD_X0 - 0.5f || p.pos.x > LOMBARD_X1 + 0.5f) stairBad++;
            }
        }
        for (size_t i = 0; i < T.peds.size(); i++) {
            const Ped& p = T.peds[i];
            if (p.mode == 1 && W.pedPaths[p.path].stairs && fabsf(p.pos.x - startX[i]) > 2.f) moved++;
        }
        W.vehicleTops.clear();
        snprintf(b, sizeof b, "wharf=%d unionSq=%d lombard=%d | stairs N=%d S=%d (up=%d down=%d, moved=%d) bad=%d/%d worstZ=%.2f worstY=%.2f",
                 wharf, unionSq, lombardCrowd, stairNorth, stairSouth, upCnt, downCnt, moved, stairBad, stairSamples, worstZ, worstY);
        check(wharf >= 180 && unionSq >= 80 && lombardCrowd >= 80 &&
              stairNorth >= 20 && stairSouth >= 20 && upCnt >= 10 && downCnt >= 10 && moved >= 30 && stairBad == 0,
              "Tourist crowds & Lombard stair walkers", b);
    }
    {   // Parked and moving cars on steep cross-sloped hills (Telegraph Hill, Nob Hill, Russian Hill...) align both
        // pitch and lateral roll to the road surface so all four tires sit on the slope instead of half-sinking / floating
        auto wheelMaxErr = [&](Vector3 pos, float yaw, float pitch, float roll, float hx, float hz) {
            float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch), cr = cosf(roll), sr = sinf(roll);
            Vector3 f = {cp * cy, sp, cp * sy};
            Vector3 u0 = {-sp * cy, cp, -sp * sy};
            Vector3 r0 = {-sy, 0.f, cy};
            Vector3 r = {-u0.x * sr + r0.x * cr, -u0.y * sr + r0.y * cr, -u0.z * sr + r0.z * cr};
            float worst = 0.f;
            for (float lx : {-hx, hx})
                for (float lz : {-hz, hz}) {
                    float wx = pos.x + f.x * lx + r.x * lz;
                    float wy = pos.y + f.y * lx + r.y * lz;
                    float wz = pos.z + f.z * lx + r.z * lz;
                    float roadY = W.terrain(wx, wz) + 0.08f;
                    worst = std::max(worst, fabsf(wy - roadY));
                }
            return worst;
        };
        int parkedRolled = 0, parkedChecked = 0, parkedBad = 0;
        float worstParked = 0.f;
        for (const StaticPropInst& sp : W.staticProps) {
            if (sp.kind != inst::SP_CAR) continue;
            float roll = unpackPropRoll(sp.rollQ);
            if (fabsf(roll) < 0.08f) continue;
            const CarModel& cm = carModel(sp.variant);
            float err = wheelMaxErr({sp.x, sp.y, sp.z}, sp.yaw, sp.pitch, roll, cm.halfLen * 0.72f, cm.halfWid * 0.85f);
            parkedChecked++;
            if (fabsf(roll) > 0.12f) parkedRolled++;
            worstParked = std::max(worstParked, err);
            if (err > 0.25f) parkedBad++;
        }
        Traffic T; T.init(W);
        Player far; far.spawn({0, W.ground(0, 0, 1000) + 200, 0}, 0);
        for (int f = 0; f < 10; f++) T.update(1.f / 60, W, far);
        int movingRolled = 0, movingBad = 0;
        float worstMoving = 0.f;
        for (const Car& c : T.cars) {
            if (!c.placed || c.mode != 0 || fabsf(c.roll) < 0.08f) continue;
            const CarModel& cm = carModel(c.type);
            float err = wheelMaxErr(c.pos, c.yaw, c.pitch, c.roll, cm.halfLen * 0.8f, cm.halfWid * 0.85f);
            movingRolled++;
            worstMoving = std::max(worstMoving, err);
            if (err > 0.25f) movingBad++;
        }
        W.vehicleTops.clear();
        snprintf(b, sizeof b, "parked rolled=%d(steep=%d) bad=%d worst=%.2fm | moving rolled=%d bad=%d worst=%.2fm",
                 parkedChecked, parkedRolled, parkedBad, worstParked, movingRolled, movingBad, worstMoving);
        check(parkedChecked > 100 && parkedRolled > 30 && parkedBad == 0 && movingRolled > 50 && movingBad == 0,
              "Cars align pitch and roll on hillsides", b);
    }
}
