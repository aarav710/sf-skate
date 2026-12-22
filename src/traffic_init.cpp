// Traffic initialization: spawning vehicles, trams, cable cars, Caltrain, pedestrians, tourists, and cats.
#include "traffic_internal.h"
#include "models.h"

void colorPed(Ped& p, RNG& r) {
    static const Color SKIN[] = {{240, 205, 175, 255}, {214, 170, 134, 255}, {170, 120, 85, 255}, {120, 80, 55, 255}, {90, 60, 40, 255}};
    static const Color HAIR[] = {{30, 25, 20, 255}, {80, 50, 30, 255}, {200, 170, 100, 255}, {120, 120, 120, 255}, {20, 20, 20, 255}};
    static const Color SHIRT[] = {{200, 50, 50, 255}, {40, 90, 170, 255}, {240, 240, 235, 255}, {30, 30, 35, 255}, {240, 200, 60, 255},
                                  {60, 140, 90, 255}, {150, 80, 160, 255}, {230, 120, 40, 255}, {120, 130, 140, 255}, {190, 60, 110, 255}};
    static const Color PANTS[] = {{40, 50, 80, 255}, {30, 30, 32, 255}, {120, 100, 80, 255}, {90, 90, 95, 255}, {60, 70, 110, 255}};
    p.skin = SKIN[r.irange(0, 4)];
    p.hair = HAIR[r.irange(0, 4)];
    p.shirt = SHIRT[r.irange(0, 9)];
    p.pants = PANTS[r.irange(0, 4)];
    p.scale = r.range(0.9f, 1.08f);
    p.speed = r.range(1.0f, 1.6f);
    p.phase = r.range(0, 6);
    static const Color EXTRA[] = {{40, 40, 44, 255}, {150, 40, 40, 255}, {50, 80, 140, 255}, {200, 170, 120, 255}, {90, 110, 60, 255},
                                  {230, 230, 225, 255}, {120, 70, 40, 255}, {220, 120, 40, 255}};
    static const uint8_t HAIRS[] = {HAIR_SHORT, HAIR_SHORT, HAIR_LONG, HAIR_LONG, HAIR_BUN, HAIR_BALD, HAIR_CAP, HAIR_CURLY};
    uint32_t h = r.next();
    p.hairStyle = HAIRS[h % 8];
    int c = (h >> 3) % 20;   // about half carry something; phones are everywhere, and the odd laptop open on the go
    p.carry = c < 8 ? CARRY_NONE : c < 9 ? CARRY_LAPTOP : c < 12 ? CARRY_BACKPACK : c < 14 ? CARRY_SHOULDER : c < 16 ? CARRY_SHOPPING : CARRY_PHONE;
    p.idle = (h >> 8) % 4;
    p.build = 0.9f + ((h >> 12) % 100) * 0.0022f;
    p.extra = EXTRA[(h >> 20) % 8];
}

static int pickCarType(RNG& r, bool sf) {
    float x = r.f();
    if (x < 0.5f) return CT_SEDAN;
    if (x < 0.72f) return CT_SUV;
    if (x < 0.8f) return CT_VAN;
    if (x < 0.9f) return CT_TAXI;
    return sf ? CT_BUS : CT_SEDAN;
}

static Color carBody(int type, RNG& r) {
    if (type == CT_TAXI) return col(242, 196, 30);
    return randomCarColor(r);
}

void Traffic::init(World& w) {
    trainWorld = &w;
    RNG& r = rng;
    auto spawnGrid = [&](const Grid* g, int n, bool sf) {
        for (int k = 0; k < n * 20 && n > 0; k++) {
            int i = r.irange(0, g->ni - 1), j = r.irange(0, g->nj - 1), d = r.irange(0, 3);
            if (!g->edge(i, j, d)) continue;
            Car c;
            c.mode = 0; c.g = g; c.i = i; c.j = j; c.d = d; c.t = r.f();
            c.type = pickCarType(r, sf);
            c.body = carBody(c.type, r);
            c.maxSpeed = c.type == CT_BUS ? r.range(7, 9) : r.range(9, 13);
            c.speed = c.maxSpeed;
            c.lane = 2.4f;
            cars.push_back(c);
            n--;
        }
    };
    // intersections close to a main road (Market St, the Embarcadero, the highways), or within 70 m up a block
    // that one crosses: crossing traffic there goes by the main road's rules (see Traffic::update), not by taking
    // turns, or a queue waiting its turn backs up across the main road and holds up the very cars the one ahead of
    // it is waiting on
    const Grid* grids[3] = {&w.sf, &w.oak, &w.mp};
    for (int gi = 0; gi < 3; gi++) {
        const Grid& g = *grids[gi];
        nearMain[gi].assign((size_t)g.ni * g.nj, 0);
        auto mark = [&](int i, int j) { if (g.in(i, j)) nearMain[gi][(size_t)j * g.ni + i] = 1; };
        for (auto& P : w.carPaths)
            for (float s = 0; s <= P.len; s += 4) {
                Vector2 q = P.at(s);
                float fi = (q.x - g.x0) / g.sp, fj = (q.y - g.z0) / g.sp;
                int i = (int)floorf(fi), j = (int)floorf(fj);
                float u = (fi - i) * g.sp, v = (fj - j) * g.sp;   // where in the block, from its (i, j) corner
                const float NEAR = 20, UP = 70;
                // on (or by) one of the block's four streets: the ends of it within UP
                for (int e = 0; e < 4; e++) {
                    bool alongX = e < 2;   // the streets along x (at v = 0 and v = sp), then along z (u = 0, u = sp)
                    float off = alongX ? (e == 0 ? v : g.sp - v) : (e == 2 ? u : g.sp - u), at = alongX ? u : v;
                    if (off >= NEAR) continue;
                    int i0 = alongX ? i : i + (e == 3), j0 = alongX ? j + (e == 1) : j;
                    if (at < UP) mark(i0, j0);
                    if (g.sp - at < UP) mark(i0 + alongX, j0 + !alongX);
                }
                for (int dj = 0; dj < 2; dj++)
                    for (int di = 0; di < 2; di++)
                        if (sq(u - di * g.sp) + sq(v - dj * g.sp) < 50 * 50) mark(i + di, j + dj);
            }
        exitTail[gi].assign((size_t)g.ni * g.nj * 4, 1e9f);
        // grade crossings of the Caltrain tracks (#60): where each lane (2.4 m right of the street's middle, as every
        // grid car drives) runs over the line at ground level, the stop line short of it and the far side
        railX[gi].assign((size_t)g.ni * g.nj * 4, RailCrossing{});
        for (int j = 0; j < g.nj; j++)
            for (int i = 0; i < g.ni; i++)
                for (int d = 0; d < 4; d++) {
                    if (!g.edge(i, j, d)) continue;
                    Vector2 a = g.node(i, j), dir = {(float)DI[d], (float)DJ[d]}, right = {-dir.y, dir.x};
                    auto at = [&](float u) { return Vector2Add(a, Vector2Add(Vector2Scale(dir, u), Vector2Scale(right, 2.4f))); };
                    auto railD = [&](float u, float* s) { Vector2 p = at(u); return w.railDistance(p.x, p.y, s); };
                    float s, best = 1e9f, bu = 0, bs = 0;
                    if (railD(g.sp / 2, &s) > g.sp) continue;   // nowhere near it
                    for (float u = 0; u <= g.sp; u += 0.25f) {
                        float dd = railD(u, &s);
                        if (dd < best) { best = dd; bu = u; bs = s; }
                    }
                    Vector2 p = at(bu);
                    if (best > 1 || fabsf(w.railGrade(bs) - w.terrain(p.x, p.y)) > 2.5f) continue;   // (not over or under it)
                    RailCrossing& x = railX[gi][((size_t)j * g.ni + i) * 4 + d];
                    x.s = bs;
                    x.stop = x.clear = bu;
                    while (x.stop > 0 && railD(x.stop, &s) < RAIL_CLEAR) x.stop -= 0.25f;
                    while (x.clear < g.sp && railD(x.clear, &s) < RAIL_CLEAR) x.clear += 0.25f;
                }
    }
    spawnGrid(&w.sf, 1300, true);
    spawnGrid(&w.oak, 170, false);
    spawnGrid(&w.mp, 190, false);
    for (int pi = 0; pi < (int)w.carPaths.size(); pi++) {
        const Path& P = w.carPaths[pi];
        int lanes = w.carPathLanes[pi];
        bool market = w.carPathKind[pi] == 1;
        int n = (int)(P.len / (market ? 24.f : 18.f));
        for (int k = 0; k < n; k++) {
            Car c;
            c.mode = 1; c.path = pi; c.s = r.range(std::min(60.f, P.len * 0.2f), std::max(P.len - 60, P.len * 0.8f)); c.pdir = r.chance(0.5f) ? 1 : -1;
            int ln = r.irange(0, lanes - 1);
            if (market) {
                c.lane = ln == 0 ? 3.0f : 7.0f;
                c.type = ln == 0 && r.chance(0.3f) ? CT_STREETCAR : pickCarType(r, true);
            } else {
                c.lane = (P.p[0].x < -1000 ? 2.0f : 2.5f) + ln * 3.5f;
                if (w.carPathKind[pi] == 2) c.lane = 2.2f + ln * 3.6f;
                c.type = pickCarType(r, false);
                if (c.type == CT_BUS && r.chance(0.6f)) c.type = CT_SUV;
            }
            if (c.type == CT_STREETCAR) {
                static const Color FL[] = {col(230, 120, 40), col(40, 110, 80), col(200, 40, 50), col(240, 200, 60), col(80, 120, 170)};
                c.body = FL[r.irange(0, 4)];
                c.lane = 3.0f;
            } else c.body = carBody(c.type, r);
            c.maxSpeed = market ? r.range(8, 11) : r.range(17, 23);
            if (c.type == CT_STREETCAR) c.maxSpeed = 7;
            c.speed = c.maxSpeed;
            cars.push_back(c);
        }
    }
    // crossings of the main roads and the street grid (Market St, El Camino Real; not where one runs along a street
    // itself). For each block of the grids, where its lane crosses a main road: out to the road's outer lane, plus
    // both cars' widths
    {
        std::vector<float> outer(w.carPaths.size(), 0);
        std::vector<std::vector<float>> lanes(w.carPaths.size());
        for (auto& c : cars)
            if (c.mode == 1) {
                outer[c.path] = std::max(outer[c.path], c.lane);
                if (std::find(lanes[c.path].begin(), lanes[c.path].end(), c.lane) == lanes[c.path].end()) lanes[c.path].push_back(c.lane);
            }
        for (int gi = 0; gi < 3; gi++) {
            const Grid& g = *grids[gi];
            mainBand[gi].assign((size_t)g.ni * g.nj * 4, Vector2{1e9f, -1e9f});
            for (int j = 0; j < g.nj; j++)
                for (int i = 0; i < g.ni; i++)
                    for (int d = 0; d < 4; d++) {
                        if (!g.edge(i, j, d)) continue;
                        Vector2 a = g.node(i, j), dir = {(float)DI[d], (float)DJ[d]};
                        a = Vector2Add(a, Vector2Scale({-dir.y, dir.x}, 2.4f));   // (the lane)
                        Vector2& band = mainBand[gi][((size_t)j * g.ni + i) * 4 + d];
                        for (size_t pi = 0; pi < w.carPaths.size(); pi++) {
                            const Path& P = w.carPaths[pi];
                            float half = outer[pi] + 3;
                            for (size_t k = 0; k + 1 < P.p.size(); k++) {
                                Vector2 p0 = P.p[k], p1 = P.p[k + 1];
                                if (fabsf(Vector2DotProduct(Vector2Normalize(Vector2Subtract(p1, p0)), dir)) > 0.9f) continue;
                                if (distToSeg2D(a.x + dir.x * g.sp * 0.5f, a.y + dir.y * g.sp * 0.5f, p0.x, p0.y, p1.x, p1.y) > half + g.sp) continue;
                                for (float u = 0; u <= g.sp; u += 1)
                                    if (distToSeg2D(a.x + dir.x * u, a.y + dir.y * u, p0.x, p0.y, p1.x, p1.y) < half) {
                                        band.x = std::min(band.x, u); band.y = std::max(band.y, u);
                                    }
                            }
                        }
                    }
        }
        // and along each main road, each way, where its lanes cross a grid street
        pathCross.assign(w.carPaths.size() * 2, {});
        for (size_t pi = 0; pi < w.carPaths.size(); pi++)
            for (int way = 0; way < 2; way++) {
                const Path& P = w.carPaths[pi];
                auto& v = pathCross[pi * 2 + way];
                for (float s = 0; s <= P.len; s += 0.5f) {
                    bool hit = false;
                    for (float ln : lanes[pi]) {
                        Vector2 dir, q = pathLane(P, s, way ? ln : -ln, &dir);
                        for (const Grid* g : grids) {
                            float fi = (q.x - g->x0) / g->sp, fj = (q.y - g->z0) / g->sp;
                            int i = (int)roundf(fi), j = (int)roundf(fj), i0 = (int)floorf(fi), j0 = (int)floorf(fj);
                            const float M = g->roadHalf + 1.5f;
                            if (fabsf(dir.y) < 0.9f && fabsf(fi - i) * g->sp < M && g->edge(i, j0, 2)) hit = true;   // a street along z
                            if (fabsf(dir.x) < 0.9f && fabsf(fj - j) * g->sp < M && g->edge(i0, j, 0)) hit = true;   // along x
                        }
                    }
                    if (!hit) continue;
                    if (!v.empty() && s - v.back().y < 0.75f) v.back().y = s;
                    else v.push_back({s, s});
                }
            }
    }
    for (int pi = 0; pi < (int)w.cablePaths.size(); pi++)
        for (int k = 0; k < 3; k++) {
            Car c;
            c.mode = 2; c.path = pi; c.s = w.cablePaths[pi].len * (k + 0.5f) / 3; c.pdir = k % 2 ? 1 : -1;
            c.type = CT_CABLECAR; c.body = col(120, 30, 35); c.lane = 0; c.maxSpeed = 4.5f; c.speed = 4.5f;
            cars.push_back(c);
        }
    for (int pi = 0; pi < (int)w.tramPaths.size(); pi++) {
        int n = std::max(2, (int)(w.tramPaths[pi].len / 450.f));
        for (int k = 0; k < n; k++) {
            Car c;
            c.mode = 3; c.path = pi; c.s = w.tramPaths[pi].len * (k + 0.5f) / n; c.pdir = k % 2 ? 1 : -1;
            c.type = CT_LRV; c.body = col(205, 207, 212); c.lane = 2.4f; c.maxSpeed = r.range(9, 11); c.speed = c.maxSpeed;
            c.honkCD = 0;
            cars.push_back(c);
        }
    }

    // pedal buses: slow party bikes on the flatter streets of the north side (the Wharf, North Beach, the Marina)
    {
        static const Color PARTY[] = {col(220, 50, 60), col(30, 160, 160), col(130, 60, 190), col(240, 140, 30), col(120, 190, 50), col(230, 80, 160)};
        int n = 34;
        for (int k = 0; k < 4000 && n > 0; k++) {
            const Grid* g = &w.sf;
            int i = r.irange(0, g->ni - 1), j = r.irange(0, g->nj - 1), d = r.irange(0, 3);
            if (!g->edge(i, j, d)) continue;
            Vector2 a = g->node(i, j), b = g->node(i + DI[d], j + DJ[d]);
            if (a.y > gz(9) || fabsf(w.terrain(a.x, a.y) - w.terrain(b.x, b.y)) > 5.f) continue;
            Car c;
            c.mode = 0; c.g = g; c.i = i; c.j = j; c.d = d; c.t = r.f();
            c.type = CT_PEDALBUS;
            c.body = PARTY[r.irange(0, 5)];
            c.maxSpeed = r.range(3.0f, 4.2f);
            c.speed = c.maxSpeed;
            c.lane = 2.4f;
            c.pedal = r.range(0, TAU_F);
            cars.push_back(c);
            n--;
        }
    }

    // pedestrians (reallocate part of SF's uniform grid walkers toward tourist & downtown neighborhoods)
    auto spawnPeds = [&](const Grid* g, int n, int i0, int j0, int i1, int j1) {
        for (int k = 0; k < n * 20 && n > 0; k++) {
            int i = r.irange(i0, i1), j = r.irange(j0, j1);
            if (!g->nodeOk(i, j)) continue;
            bool any = false;
            for (int d = 0; d < 4; d++) any |= g->edge(i, j, d);
            if (!any) continue;
            Ped p;
            p.mode = 0; p.g = g; p.i = i; p.j = j;
            p.qx = r.chance(0.5f) ? 1 : -1; p.qz = r.chance(0.5f) ? 1 : -1;
            colorPed(p, r);
            placeGridPed(p, r);
            peds.push_back(p);
            n--;
        }
    };
    spawnPeds(&w.sf, 3400, 0, 0, w.sf.ni - 1, w.sf.nj - 1);
    spawnPeds(&w.sf, 350, 16, 0, 23, 8);   // Fisherman's Wharf, North Beach, Lombard, Chinatown, Union Square, FiDi
    spawnPeds(&w.oak, 420, 0, 0, w.oak.ni - 1, w.oak.nj - 1);
    spawnPeds(&w.mp, 520, 0, 0, w.mp.ni - 1, w.mp.nj - 1);
    // Caltrain: three trains working the line
    if (!w.stations.empty()) {
        trains.push_back({w.stations[0].s, 1, 0, 8});
        trains.push_back({w.stations.back().s, -1, 0, 20});
        trains.push_back({w.stations[2].s, 1, 0, 2});
    }
    for (int pi = 0; pi < (int)w.pedPaths.size(); pi++) {
        const Path& P = w.pedPaths[pi];
        int n = std::max(1, (int)(P.len / std::max(P.spacing, 1.f)));
        for (int k = 0; k < n; k++) {
            Ped p;
            p.mode = 1; p.path = pi; p.s = r.range(0, P.len); p.pdir = r.chance(0.5f) ? 1 : -1;
            p.lane = P.keepRight ? r.range(0.06f, P.laneHalf) : r.range(-P.laneHalf, P.laneHalf);
            colorPed(p, r);
            if (P.stairs) p.speed = r.range(0.75f, 1.15f);
            // start every path walker standing on the surface (especially decks/piers and steep stairs)
            Vector2 dir, q = P.at(p.s, &dir);
            dir = Vector2Scale(dir, (float)p.pdir);
            q = Vector2Add(q, Vector2Scale({-dir.y, dir.x}, p.lane));
            float yRef = P.onDeck ? 1e5f : w.terrain(q.x, q.y) + 1.f;
            p.pos = {q.x, w.ground(q.x, q.y, yRef), q.y};
            p.yaw = atan2f(dir.y, dir.x);
            peds.push_back(p);
        }
    }
    for (auto& t : w.tourists) {
        Ped p;
        p.mode = 2; p.pos = t; p.from = {t.x, t.z}; p.yaw = r.range(-PI, PI);
        colorPed(p, r);
        peds.push_back(p);
    }
    // people sitting on benches and park lawns, more than half of them working on a laptop
    {
        RNG sr(777);   // its own stream, so nothing else in the city moves
        for (auto& st : w.seats) {
            if (sr.f() >= (st.grass ? 1.f : 0.45f)) continue;
            Ped p;
            p.mode = 3; p.grass = st.grass;
            p.pos = st.pos; p.from = {st.pos.x, st.pos.z}; p.yaw = st.yaw;
            colorPed(p, sr);
            float c = sr.f();
            p.carry = c < 0.6f ? (int)CARRY_LAPTOP : c < 0.85f ? (int)CARRY_PHONE : (p.carry == CARRY_PHONE ? (int)CARRY_NONE : p.carry);
            peds.push_back(p);
        }
    }

    // dogs: about one walker in ten has one on a leash (seeded per person, so nothing else in the city moves)
    static const Color COAT[] = {{214, 170, 90, 255}, {120, 80, 50, 255}, {30, 30, 32, 255}, {236, 232, 222, 255}, {150, 150, 155, 255},
                                 {190, 120, 60, 255}, {90, 60, 40, 255}, {230, 200, 150, 255}};
    for (size_t i = 0; i < peds.size(); i++) {
        Ped& p = peds[i];
        uint32_t h = hashu((int)i, 13, 3);
        bool onStairs = p.mode == 1 && w.pedPaths[p.path].stairs;
        float chance = onStairs ? 0.f : (p.mode == 0 ? 0.11f : p.mode == 1 ? 0.07f : p.mode == 2 ? 0.05f : 0.f);
        if ((h % 1000) / 1000.f >= chance) continue;
        p.pet = 1;
        p.petC = COAT[(h >> 10) % 8];
        p.petC2 = (h >> 14) & 1 ? scaleC(p.petC, 0.6f) : Color{40, 34, 30, 255};
        p.petS = 0.6f + 0.6f * (((h >> 16) % 100) / 100.f);
        p.speed = std::min(p.speed, 1.3f);   // strolling with the dog
    }
    // cats: on the front steps of a few houses
    static const Color FUR[] = {{30, 30, 32, 255}, {214, 130, 50, 255}, {130, 130, 135, 255}, {235, 232, 225, 255}, {120, 90, 60, 255}, {235, 232, 225, 255}};
    for (size_t i = 0; i < w.houses.size(); i++) {
        uint32_t h = hashu((int)i, 77, 9);
        if (h % 100 >= 3) continue;
        const House& hs = w.houses[i];
        float x = hs.doorOut.x + ((int)((h >> 8) % 100) - 50) * 0.01f, z = hs.doorOut.y + ((int)((h >> 15) % 100) - 50) * 0.01f;
        Cat c;
        c.pos = {x, w.ground(x, z, w.terrain(x, z) + 3.f), z};
        c.yaw = ((h >> 20) % 628) * 0.01f;
        c.pose = (h >> 4) & 1;
        int k = (h >> 24) % 6;
        c.c = FUR[k];
        c.patch = k == 5 ? Color{214, 130, 50, 255} : (k == 4 ? Color{70, 50, 34, 255} : c.c);   // calico and tabby markings
        c.t = (h % 97) * 0.1f;
        cats.push_back(c);
    }
}

