// Traffic simulation: vehicle/intersection routing, Caltrain motion, and pedestrian evasion.
#include "traffic_internal.h"
#include "models.h"

// A rounded corner on a lane `off` metres right of a route that turns at `v` from direction din to dout.
// u runs 0..1 from R before the corner to R after it. Returns the position and writes the travel direction.
Vector2 cornerPos(Vector2 v, Vector2 din, Vector2 dout, float off, float u, float R, Vector2* tan) {
    Vector2 rin = {-din.y, din.x}, rout = {-dout.y, dout.x};
    Vector2 p0 = Vector2Add(v, Vector2Add(Vector2Scale(rin, off), Vector2Scale(din, -R)));
    Vector2 p3 = Vector2Add(v, Vector2Add(Vector2Scale(rout, off), Vector2Scale(dout, R)));
    float dp = Vector2DotProduct(din, dout), cr = din.x * dout.y - din.y * dout.x;
    float a, b;
    if (dp < -0.95f) a = b = (R + fabsf(off)) / 0.75f;     // U-turn: a loop reaching `off` past the corner
    else if (fabsf(cr) < 1e-4f) a = b = R * 0.55f;          // straight on
    else {                                                  // ease toward where the two lane lines meet
        Vector2 w = Vector2Subtract(p3, p0);
        a = std::max(0.3f, (w.x * dout.y - w.y * dout.x) / cr) * 0.55f;
        b = std::max(0.3f, (din.x * w.y - din.y * w.x) / cr) * 0.55f;
    }
    Vector2 p1 = Vector2Add(p0, Vector2Scale(din, a)), p2 = Vector2Subtract(p3, Vector2Scale(dout, b));
    u = clampf(u, 0, 1);
    float m = 1 - u;
    Vector2 pos = Vector2Add(Vector2Add(Vector2Scale(p0, m * m * m), Vector2Scale(p1, 3 * m * m * u)),
                             Vector2Add(Vector2Scale(p2, 3 * m * u * u), Vector2Scale(p3, u * u * u)));
    Vector2 d = Vector2Add(Vector2Add(Vector2Scale(Vector2Subtract(p1, p0), 3 * m * m), Vector2Scale(Vector2Subtract(p2, p1), 6 * m * u)),
                           Vector2Scale(Vector2Subtract(p3, p2), 3 * u * u));
    if (tan) *tan = Vector2Length(d) > 1e-5f ? Vector2Normalize(d) : (u < 0.5f ? din : dout);
    return pos;
}

// A point on a lane `off` metres right of a path (facing +s), with its bends rounded off.
Vector2 pathLane(const Path& P, float s, float off, Vector2* tan) {
    s = clampf(s, 0, P.len);
    for (size_t k = 1; k + 1 < P.p.size(); k++) {
        if (fabsf(s - P.cum[k]) > 40) continue;
        Vector2 din = Vector2Normalize(Vector2Subtract(P.p[k], P.p[k - 1]));
        Vector2 dout = Vector2Normalize(Vector2Subtract(P.p[k + 1], P.p[k]));
        float c = clampf(Vector2DotProduct(din, dout), -1, 1);
        if (c > 0.9995f) continue;
        float th = std::min(tanf(acosf(c) * 0.5f), 4.f);
        float R = std::min({0.45f * (P.cum[k] - P.cum[k - 1]), 0.45f * (P.cum[k + 1] - P.cum[k]), std::max(8.f, fabsf(off) * th + 4)});
        if (R > 0.5f && fabsf(s - P.cum[k]) < R) return cornerPos(P.p[k], din, dout, off, (s - P.cum[k] + R) / (2 * R), R, tan);
    }
    Vector2 d;
    Vector2 p = P.at(s, &d);
    if (tan) *tan = d;
    return Vector2Add(p, Vector2Scale({-d.y, d.x}, off));
}

// Pick which way a car leaves grid node (i, j), having arrived heading d. Prefers going straight; U-turns only at dead ends.
int pickGridDir(const Grid& g, int i, int j, int d, RNG& r) {
    int rev = d ^ 1;
    int opts[4], wts[4], n = 0, tot = 0;
    for (int k = 0; k < 4; k++) {
        if (k == rev || !g.edge(i, j, k)) continue;
        opts[n] = k; wts[n] = k == d ? 4 : 1; tot += wts[n]; n++;
    }
    if (n == 0) return rev;
    int x = r.irange(0, tot - 1);
    for (int k = 0; k < n; k++) { if (x < wts[k]) return opts[k]; x -= wts[k]; }
    return opts[0];
}

// A grid car's way through intersection n (j * ni + i): the heading it comes in on and the one it leaves on.
static bool boxMove(const Car& k, int n, int* in, int* out) {
    int ni = k.g->ni;
    if ((k.j + DJ[k.d]) * ni + k.i + DI[k.d] == n) { *in = k.d; *out = k.nd; return true; }
    if (k.j * ni + k.i == n) { *in = k.pd; *out = k.d; return true; }
    return false;
}

// Do two ways through the same intersection cross? One behind the other on the same approach is just following, and
// oncoming cars pass each other unless one turns across the other's lane; anything else (from the side, or into the
// same street) crosses.
static bool boxClash(int a1, int b1, int a2, int b2) {
    if (a1 == a2) return false;
    if (a1 < 0 || a2 < 0 || b1 < 0 || b2 < 0 || b1 == b2) return true;
    auto across = [](int a, int b) { return b != a && !(DI[b] == -DJ[a] && DJ[b] == DI[a]); };   // not straight on or the tight turn
    if (a2 == (a1 ^ 1)) return across(a1, b1) || across(a2, b2);
    return true;
}

void Traffic::placeGridPed(Ped& p, RNG& r) {
    Vector2 n = p.g->node(p.i, p.j);
    p.from = p.to = {n.x + p.qx * p.g->walkOff, n.y + p.qz * p.g->walkOff};
    p.t = 1;
    nextPedMove(p, r);
}

void Traffic::nextPedMove(Ped& p, RNG& r) {
    const Grid& g = *p.g;
    struct Opt { int ni, nj, qx, qz; float w; };
    Opt opts[4];
    int n = 0;
    int dx = p.qx > 0 ? 0 : 1, dz = p.qz > 0 ? 2 : 3;
    if (g.edge(p.i, p.j, dx)) opts[n++] = {p.i + p.qx, p.j, -p.qx, p.qz, 3};
    if (g.edge(p.i, p.j, dz)) opts[n++] = {p.i, p.j + p.qz, p.qx, -p.qz, 3};
    if (g.edge(p.i, p.j, 2) || g.edge(p.i, p.j, 3)) opts[n++] = {p.i, p.j, -p.qx, p.qz, 0.8f};
    if (g.edge(p.i, p.j, 0) || g.edge(p.i, p.j, 1)) opts[n++] = {p.i, p.j, p.qx, -p.qz, 0.8f};
    if (n == 0) { p.mode = 2; return; }
    float tot = 0;
    for (int k = 0; k < n; k++) tot += opts[k].w;
    float x = r.f() * tot;
    int pick = 0;
    for (int k = 0; k < n; k++) { if (x < opts[k].w) { pick = k; break; } x -= opts[k].w; }
    Opt o = opts[pick];
    p.from = p.to;
    p.i = o.ni; p.j = o.nj; p.qx = o.qx; p.qz = o.qz;
    Vector2 nd = g.node(p.i, p.j);
    p.to = {nd.x + p.qx * g.walkOff, nd.y + p.qz * g.walkOff};
    p.len = std::max(0.5f, Vector2Distance(p.from, p.to));
    p.t = 0;
}

void Traffic::startEvade(Ped& p, int kind, Vector2 dir, float dist) {
    p.evade = (uint8_t)kind;
    p.evT = 0;
    p.evFrom = p.dodge;
    p.evTo = Vector2Add(p.dodge, Vector2Scale(dir, dist));
    p.wait = 0;
    if (kind == EV_STEP)      { p.evMove = std::max(0.5f, dist / 2.6f); p.evDur = p.evMove + 0.35f; }   // brisk walk, then settle
    else if (kind == EV_BACK) { p.evMove = std::max(0.6f, dist / 2.0f); p.evDur = p.evMove + 0.5f; }
    else if (kind == EV_HOP)  { p.evMove = 0.5f; p.evDur = 0.95f; }                                     // hop, land in a crouch
    else                      { p.evMove = 0.65f; p.evDur = 0.65f + 1.4f + 0.95f; }                     // leap, lie there, get up
}

// The cheap update for someone far from the skater and the camera: walk the route with no dodging and no
// wall checks (the full update skips those past 250 m anyway), and one ground lookup for the height, so
// they're on their route at the right height whenever they come back into view.
void Traffic::farPedUpdate(Ped& p, float dt, World& w, RNG& r) {
    if (p.knock > 0) { p.knock -= dt; return; }
    if (p.mode == 3) return;
    float prevGround = p.pos.y - p.evY;
    if (p.evade != EV_NONE) { p.dodge = p.evTo; p.evade = EV_NONE; }   // nobody's dodging out here: finish the move
    p.evY = 0; p.evTilt = 0;
    float L = Vector2Length(p.dodge);   // and they drift back onto their route at a walk
    if (L > 0.01f) p.dodge = Vector2Scale(p.dodge, (L - std::min(L, 1.0f * dt)) / L);
    Vector2 base, routeDir = {0, 0};
    bool walking = false;
    if (p.mode == 0) {
        if (p.wait > 0) p.wait -= dt;
        else { p.t += p.speed * dt / p.len; walking = true; }
        if (p.t >= 1) { p.t = 1; nextPedMove(p, r); if (r.chance(0.22f)) p.wait = r.range(1.5f, 5.f); }
        base = Vector2Lerp(p.from, p.to, clampf(p.t, 0, 1));
        if (Vector2Length(Vector2Subtract(p.to, p.from)) > 0.1f) routeDir = Vector2Normalize(Vector2Subtract(p.to, p.from));
        base = Vector2Add(base, w.stoopDetour(base.x, base.y, routeDir));   // round the front of a house's steps
    } else if (p.mode == 1) {
        const Path& P = w.pedPaths[p.path];
        p.s += p.pdir * p.speed * dt;
        if (p.s > P.len) { p.s = P.len; p.pdir = -1; }
        if (p.s < 0) { p.s = 0; p.pdir = 1; }
        Vector2 dir;
        base = P.at(p.s, &dir);
        dir = Vector2Scale(dir, (float)p.pdir);
        base = Vector2Add(base, Vector2Scale({-dir.y, dir.x}, p.lane));
        routeDir = dir;
        walking = true;
    } else {
        base = p.from;
        p.idleTurn -= dt;
        if (p.idleTurn < 0) { p.idleTurn = r.range(2, 7); p.yaw += r.range(-1.2f, 1.2f); }
    }
    float x = base.x + p.dodge.x, z = base.y + p.dodge.y;
    float y = w.ground(x, z, std::max(w.terrain(x, z), prevGround));   // same step-climbing reference as the full update
    p.pos = {x, y, z};
    p.gait = walking && p.mode != 2 ? p.speed : 0;
    if (walking && (routeDir.x != 0 || routeDir.y != 0)) p.yaw = atan2f(routeDir.y, routeDir.x);
    p.phase += dt * p.gait * 5.2f;
}

// Where a walker's dog goes: a little ahead and off to one side (beside them when they stop), standing on the
// ground right there rather than at the walker's height, and never inside a wall or a pole. A blocked side sends
// it round to the other; if both are blocked (a narrow gap, a doorway) it's pulled in close, and failing that it
// takes the spot the wall pushes it out to. Usually one ground and one wall query per dog.
static Vector3 dogSpot(Ped& p, const World& w) {
    float s = p.petS, cy = cosf(p.yaw), sy = sinf(p.yaw), feet = p.pos.y - p.evY;
    bool sit = p.mode == 2 || p.knock > 0;
    float ax = sit ? 0.15f : 0.95f, az = sit ? 0.65f : 0.5f;
    // the wall check is a circle round the middle of the body (it runs from the tail to the nose along x)
    float r = 0.3f * s + 0.05f, mid = 0.15f * s, h = 0.8f * s;
    const float tries[4][2] = {{ax, az * p.dogSide}, {ax, -az * p.dogSide}, {ax * 0.45f, 0.3f * p.dogSide}, {ax * 0.45f, -0.3f * p.dogSide}};
    Vector3 pushed = {0, 0, 0};
    for (int k = 0; k < 4; k++) {
        float x = p.pos.x + tries[k][0] * cy - tries[k][1] * sy, z = p.pos.z + tries[k][0] * sy + tries[k][1] * cy;
        float y = w.ground(x, z, std::max(w.terrain(x, z), feet));
        Vector3 c = {x + mid * cy, y, z + mid * sy};
        if (!w.collide(c, r, y, h, nullptr)) {
            if (tries[k][1] * p.dogSide < 0) p.dogSide = -p.dogSide;   // stays on its new side until that's blocked too
            return {x, y, z};
        }
        if (k == 0) pushed = {c.x - mid * cy, 0, c.z - mid * sy};
    }
    pushed.y = w.ground(pushed.x, pushed.z, std::max(w.terrain(pushed.x, pushed.z), feet));
    return pushed;
}

void Traffic::updateCats(float dt, const World& w, const Player& pl) {
    for (auto& c : cats) {
        float dx = c.pos.x - pl.pos.x, dz = c.pos.z - pl.pos.z, d2 = dx * dx + dz * dz;
        if (d2 > 80 * 80) continue;
        c.t += dt;
        if (c.flee > 0) {
            c.flee -= dt;
            float nx = c.pos.x + cosf(c.yaw) * 6.5f * dt, nz = c.pos.z + sinf(c.yaw) * 6.5f * dt;
            float ny = w.ground(nx, nz, c.pos.y + 0.6f);
            if (w.solidAt({nx, ny + 0.25f, nz}) || fabsf(ny - c.pos.y) > 0.6f || w.isWater(nx, nz, ny)) c.yaw += 1.6f;
            else c.pos = {nx, ny, nz};
            if (c.flee <= 0) { c.pose = 0; c.yaw += PI; }
        } else if (d2 < 25 && pl.hspeed() > 3.f && fabsf(c.pos.y - pl.pos.y) < 2) {
            c.flee = 1.4f; c.pose = 2;
            c.yaw = atan2f(dz, dx) + ((int)(c.t * 10) % 2 ? 0.5f : -0.5f);
        }
    }
}

void Traffic::advanceCarPose(Car& c, float dt, float backOff, const World& w, RNG& r, bool nearPose) {
    Vector2 tp, tan = {c.fwdX, c.fwdZ};
    bool deck = false;
    auto dirOf = [](int d) { return Vector2{(float)DI[d], (float)DJ[d]}; };
    if (c.mode == 0) {
        const Grid& g = *c.g;
        if (c.pd < 0) c.pd = c.d;
        if (c.nd < 0) c.nd = pickGridDir(g, c.i + DI[c.d], c.j + DJ[c.d], c.d, r);
        c.t += c.speed * dt / g.sp;
        if (backOff > 0) c.t = std::max(0.f, c.t - std::min(backOff, 3 * dt) / g.sp);
        int guard = 0;
        while (c.t >= 1 && guard++ < 4) {
            c.t -= 1;
            c.i += DI[c.d]; c.j += DJ[c.d];
            c.pd = c.d; c.d = c.nd;
            c.nd = pickGridDir(g, c.i + DI[c.d], c.j + DJ[c.d], c.d, r);
        }
        Vector2 a = g.node(c.i, c.j), b = g.node(c.i + DI[c.d], c.j + DJ[c.d]);
        float u = c.t * g.sp, R = std::min(10.f, g.sp * 0.3f);
        if (u > g.sp - R) tp = cornerPos(b, dirOf(c.d), dirOf(c.nd), c.lane, (u - g.sp + R) / (2 * R), R, &tan);
        else if (u < R) tp = cornerPos(a, dirOf(c.pd), dirOf(c.d), c.lane, (u + R) / (2 * R), R, &tan);
        else {
            Vector2 right = {(float)-DJ[c.d], (float)DI[c.d]};
            tp = Vector2Add(Vector2Lerp(a, b, c.t), Vector2Scale(right, c.lane));
            tan = dirOf(c.d);
        }
    } else {
        const Path& P = c.mode == 1 ? w.carPaths[c.path] : (c.mode == 3 ? w.tramPaths[c.path] : w.cablePaths[c.path]);
        deck = P.onDeck;
        bool rail = c.mode >= 2 || c.type == CT_STREETCAR;
        float step = c.speed * dt, Lu = PI * std::max(c.lane, 1.f);
        if (c.uturn >= 0) {
            c.uturn = std::max(0.f, c.uturn + step - std::min(backOff, 3 * dt));
            if (c.uturn >= Lu) { c.uturn = -1; c.pdir = -c.pdir; }
        } else {
            if (backOff > 0) c.s = clampf(c.s - c.pdir * std::min(backOff, 3 * dt), 0, P.len);
            float before = c.s;
            c.s += c.pdir * step;
            c.xover += step;
            if (c.s > P.len || c.s < 0) {
                c.s = clampf(c.s, 0, P.len);
                if (rail) { c.pdir = -c.pdir; c.yaw = wrapPi(c.yaw + PI); c.xover = 0; }
                else c.uturn = 0;
            }
            if (c.mode >= 2 && floorf(before / 220.f) != floorf(c.s / 220.f) && c.stopT <= 0) c.stopT = 6;
            if (c.mode >= 2 && (c.s == 0 || c.s == P.len) && c.stopT <= 0 && c.speed > 2) c.stopT = 8;
        }
        if (c.uturn >= 0) {
            bool atEnd = c.s > P.len * 0.5f;
            size_t n = P.p.size();
            Vector2 e = atEnd ? P.p[n - 1] : P.p[0];
            Vector2 din = atEnd ? Vector2Normalize(Vector2Subtract(P.p[n - 1], P.p[n - 2]))
                                : Vector2Normalize(Vector2Subtract(P.p[0], P.p[1]));
            tp = cornerPos(e, din, Vector2Negate(din), c.lane, c.uturn / Lu, 0, &tan);
        } else {
            auto lanePt = [&](float s, float xo) {
                float f = rail ? -1 + 2 * smooth01(0, 45, xo) : 1.f;
                return pathLane(P, s, c.pdir * c.lane * f, nullptr);
            };
            tp = lanePt(c.s, c.xover);
            float s2 = c.s + c.pdir * 0.5f;
            Vector2 dd = s2 >= 0 && s2 <= P.len ? Vector2Subtract(lanePt(s2, c.xover + 0.5f), tp)
                                                : Vector2Subtract(tp, lanePt(c.s - c.pdir * 0.5f, c.xover - 0.5f));
            if (Vector2Length(dd) > 1e-4f) tan = Vector2Normalize(dd);
        }
    }
    Vector2 cur = c.placed ? Vector2{c.pos.x, c.pos.z} : tp;
    Vector2 np = Vector2Lerp(cur, tp, c.placed ? 1 - expf(-dt * 7) : 1.f);
    c.yaw = wrapPi(lerpAngle(c.yaw, atan2f(tan.y, tan.x), c.placed ? 1 - expf(-dt * 10) : 1.f));
    c.fwdX = cosf(c.yaw);
    c.fwdZ = sinf(c.yaw);
    auto H = [&](float x, float z) { return deck ? w.ground(x, z, 1e5f) : w.terrain(x, z) + 0.08f; };
    float cy = c.pos.y;
    if (nearPose || !c.placed) {
        const CarModel& cm = carModel(c.type);
        fitVehicleSlope(np.x, np.y, c.yaw, cm.halfLen * 0.8f, cm.halfWid * 0.85f, H, cy, c.pitch, c.roll, !deck);
    } else {
        if (c.speed > 0.05f || deck) cy = H(np.x, np.y);
        c.pitch = 0.f;
        c.roll = 0.f;
    }
    c.pos = {np.x, cy, np.y};
    c.placed = true;
}

void Traffic::updateCars(float dt, World& w, const Player& pl) {
    RNG& r = rng;
    Vector3 pp = pl.pos;
    const float CELL = CAR_HASH_CELL;
    auto cellKey = [](int cx, int cz) -> uint32_t { return trafficCellKey(cx, cz); };
    auto cellBucket = [](int cx, int cz) -> uint32_t { return carHashBucket(cx, cz); };
    if ((int)carHead.size() != CAR_HASH_SIZE) carHead.assign(CAR_HASH_SIZE, -1);
    else std::fill(carHead.begin(), carHead.end(), -1);
    if (carNext.size() != cars.size()) {
        carNext.resize(cars.size());
        carCellKey.resize(cars.size());
    }
    for (int k = 0; k < (int)cars.size(); k++) {
        if (!cars[k].placed) continue;
        int cx = (int)floorf(cars[k].pos.x / CELL), cz = (int)floorf(cars[k].pos.z / CELL);
        uint32_t b = cellBucket(cx, cz);
        carCellKey[k] = cellKey(cx, cz);
        carNext[k] = carHead[b];
        carHead[b] = k;
    }
    carHashReady = true;

    auto inWay = [](const Car& a, const Car& b, bool gap, float fwd, float from = 0) {
        const CarModel &ma = carModel(a.type), &mb = carModel(b.type);
        Vector2 f = {a.fwdX, a.fwdZ}, g = {b.fwdX, b.fwdZ};
        float rx = b.pos.x + g.x * fwd * 0.5f - a.pos.x, rz = b.pos.z + g.y * fwd * 0.5f - a.pos.z;
        float along = rx * f.x + rz * f.y, l = -rx * f.y + rz * f.x;
        float ga = fabsf(Vector2DotProduct(g, f)), gl = -g.x * f.y + g.y * f.x;
        float hl = mb.halfLen + fwd * 0.5f;
        float extA = ga * hl + fabsf(gl) * mb.halfWid;
        float extL = fabsf(gl) * hl + ga * mb.halfWid;
        float vl = b.speed * gl;
        if (vl * l < 0) extL += fabsf(vl) * (gap ? 2.5f : 0.8f);
        return along + extA > from && along - extA < ma.halfLen + 3 + a.speed * 0.9f + (gap ? 20 : 0) && fabsf(l) < extL + ma.halfWid + 0.4f;
    };
    auto loopPos = [&](const Car& k, float* loop) {
        float L = w.carPaths[k.path].len, Lu = PI * std::max(k.lane, 1.f);
        *loop = 2 * (L + Lu);
        return k.pdir > 0 ? (k.uturn >= 0 ? L + k.uturn : k.s) : (k.uturn >= 0 ? 2 * L + Lu + k.uturn : L + Lu + L - k.s);
    };
    auto gridIdx = [&](const Car& k) { return k.g == &w.sf ? 0 : k.g == &w.oak ? 1 : 2; };
    auto boxKey = [&](const Car& k, int n) { return gridIdx(k) << 20 | n; };
    auto setBox = [&](Car& k, int box, int want) {
        int idx = (int)(&k - cars.data());
        for (int n : {k.box, k.wantBox})
            if (n >= 0 && n != box && n != want) {
                auto& v = boxUsers[boxKey(k, n)];
                v.erase(std::remove(v.begin(), v.end(), idx), v.end());
            }
        for (int n : {box, want})
            if (n >= 0 && n != k.box && n != k.wantBox) boxUsers[boxKey(k, n)].push_back(idx);
        if (want != k.wantBox) k.boxSince = clock;
        k.box = box; k.wantBox = want;
    };
    for (int gi = 0; gi < 3; gi++) std::fill(exitTail[gi].begin(), exitTail[gi].end(), 1e9f);
    for (auto& k : cars)
        if (k.mode == 0 && (k.speed < 2 || (k.speed < 5 && k.braking))) {
            float& e = exitTail[gridIdx(k)][((size_t)k.j * k.g->ni + k.i) * 4 + k.d];
            e = std::min(e, k.t * k.g->sp - carModel(k.type).halfLen);
        }
    auto trainAt = [&](float s) {
        for (auto& t : trains) {
            float ahead = (s - t.s) * t.dir;
            if (ahead > -(TRAIN_LEN + 6) && ahead < 6) return true;
            if (ahead >= 6 && t.dwell < 4 && (ahead < 150 || ahead < t.v * 20)) return true;
        }
        return false;
    };

    const bool hasCamera = view.x < 1e5f;
    const float CAR_NEAR = 480.f, CAR_NEAR2 = CAR_NEAR * CAR_NEAR;
    const int CAR_FAR_SLICES = 8;
    carFarTurn = (carFarTurn + 1) % CAR_FAR_SLICES;
    int skitchIdx = pl.state == Player::SKITCH ? pl.skitch.car : -1;

    for (size_t ci = 0; ci < cars.size(); ci++) {
        Car& c = cars[ci];
        float distP2 = sq(c.pos.x - pp.x) + sq(c.pos.z - pp.z);
        float distV2 = hasCamera ? (sq(c.pos.x - view.x) + sq(c.pos.z - view.z)) : distP2;
        float minD2 = std::min(distP2, distV2);
        bool nearPose = !hasCamera || minD2 <= CAR_NEAR2 || (int)ci == rideCar || (int)ci == skitchIdx;
        float cdt = dt;
        if (hasCamera && c.placed && !nearPose) {
            c.lag += dt;
            if ((int)(ci % CAR_FAR_SLICES) != carFarTurn) continue;
            cdt = c.lag;
            c.lag = 0.f;
        } else if (c.lag > 0.f) {
            cdt = dt + c.lag;
            c.lag = 0.f;
        }
        float target = c.maxSpeed;
        if (c.stopT > 0) { c.stopT -= cdt; target = 0; }
        Vector2 f = {c.fwdX, c.fwdZ};
        if (c.placed && distP2 < 1600.f) {
            float rx = pp.x - c.pos.x, rz = pp.z - c.pos.z;
            float along = rx * f.x + rz * f.y, latS = -rx * f.y + rz * f.x, lat = fabsf(latS);
            const CarModel& cm = carModel(c.type);
            float look = 6 + c.speed * 0.9f + cm.halfLen;
            VehicleTop roof = roofAt(c.type, c.pos, c.yaw, c.pitch, c.roll);
            float roofH = roof.y + clampf(along, -roof.halfLen, roof.halfLen) * roof.slope
                                 + clampf(latS, -roof.halfWid, roof.halfWid) * roof.rSlope;
            bool onRoof = fabsf(along) <= cm.halfLen && lat <= cm.halfWid && pp.y > roofH - 0.5f;
            if (along > 0 && along < look && lat < 2.3f && fabsf(pp.y - c.pos.y) < std::max(3.f, cm.height) && !onRoof) {
                target = 0;
                if (c.honkCD <= 0 && c.speed > 3 && along < 14) { evHonk = true; c.honkCD = 4; }
            }
        }
        c.honkCD -= cdt;
        float backOff = 0, tailAhead = 1e9f, laneAhead = 1e9f;
        const Car* laneAheadCar = nullptr;
        bool passing = false, queued = false;
        int next = -1;
        if (c.mode == 0 && c.nd >= 0 && c.pd >= 0) {
            const Grid& g = *c.g;
            next = (c.j + DJ[c.d]) * g.ni + c.i + DI[c.d];
            bool through = c.box == c.j * g.ni + c.i && c.t * g.sp > 10 + carModel(c.type).halfLen;
            if (through || (c.box != next && c.box != c.j * g.ni + c.i)) setBox(c, -1, c.wantBox);
            if (nearMain[gridIdx(c)][next]) next = -1;
        }
        float holdD = -1e9f, crossEnd = 0;
        Vector2 crossA{}, crossN{}, crossE{};
        bool mainStopped = false, gapWait = false;
        if (c.mode == 0 && c.nd >= 0) {
            const Grid& g = *c.g;
            int gi = gridIdx(c), nn = (c.j + DJ[c.d]) * g.ni + c.i + DI[c.d];
            Vector2 cur = mainBand[gi][((size_t)c.j * g.ni + c.i) * 4 + c.d], nxt = mainBand[gi][(size_t)nn * 4 + c.nd];
            float u = c.t * g.sp, hl = carModel(c.type).halfLen, hold = 1e9f, from = 0;
            const float BACK = 15;
            if (cur.x < 1e8f && cur.x >= BACK + 7 + 2 * hl && u + hl < cur.x - BACK + 0.3f) {
                hold = cur.x - BACK; from = cur.x; crossEnd = cur.y;
                if (nxt.x < 1e8f && g.sp + nxt.x - cur.y < 2 * hl + 5) crossEnd = g.sp + nxt.y;
            } else if (nxt.x < BACK + 7 + 2 * hl && (cur.x > 1e8f || cur.y < u - hl)) { hold = from = g.sp - 11.5f; crossEnd = g.sp + nxt.y; }
            if (hold < 1e8f) {
                holdD = hold - u - hl;
                Vector2 a = g.node(c.i, c.j), b = g.node(c.i + DI[c.d], c.j + DJ[c.d]);
                Vector2 dir = {(float)DI[c.d], (float)DJ[c.d]}, ndir = {(float)DI[c.nd], (float)DJ[c.nd]};
                crossA = Vector2Add(a, Vector2Add(Vector2Scale(dir, from), Vector2Scale({-dir.y, dir.x}, c.lane)));
                crossE = crossEnd > g.sp ? Vector2Add(b, Vector2Add(Vector2Scale(ndir, crossEnd - g.sp), Vector2Scale({-ndir.y, ndir.x}, c.lane)))
                                         : Vector2Add(a, Vector2Add(Vector2Scale(dir, crossEnd), Vector2Scale({-dir.y, dir.x}, c.lane)));
                crossN = crossEnd > g.sp ? b : crossE;
            }
        }
        bool holding = holdD > -0.3f && holdD < 40;
        if (c.placed) {
            int cx = (int)floorf(c.pos.x / CELL), cz = (int)floorf(c.pos.z / CELL);
            for (int zz = cz - 1; zz <= cz + 1; zz++)
                for (int xx = cx - 1; xx <= cx + 1; xx++) {
                    uint32_t key = cellKey(xx, zz);
                    for (int oi = carHead[cellBucket(xx, zz)]; oi >= 0; oi = carNext[oi]) {
                        if (carCellKey[oi] != key) continue;
                        Car& o = cars[oi];
                        if (&o == &c) continue;
                        float rx = o.pos.x - c.pos.x, rz = o.pos.z - c.pos.z;
                        bool sameLane = c.mode == 1 && o.mode == 1 && c.path == o.path && c.type != CT_STREETCAR && o.type != CT_STREETCAR;
                        if (sameLane && c.lane != o.lane) continue;
                        if (fabsf(rx) > CELL || fabsf(rz) > CELL || (!sameLane && fabsf(o.pos.y - c.pos.y) >= 3)) continue;
                        float along = rx * f.x + rz * f.y, lat = fabsf(-rx * f.y + rz * f.x);
                        float gap = carModel(c.type).halfLen + carModel(o.type).halfLen + 2.5f;
                        float of = o.fwdX * f.x + o.fwdZ * f.y;
                        if (sameLane) {
                            float loop, uc = loopPos(c, &loop);
                            along = fmodf(loopPos(o, &loop) - uc + loop, loop);
                            lat = 0; of = 1;
                        }
                        if (c.mode == 0 && o.mode == 0 && o.g == c.g) {
                            float sp = c.g->sp, road = -1;
                            if (o.i == c.i && o.j == c.j && o.d == c.d && o.t > c.t) road = (o.t - c.t) * sp;
                            else if (o.i == c.i + DI[c.d] && o.j == c.j + DJ[c.d] && o.pd == c.d &&
                                     (o.d == c.nd || o.t * sp < 10 + carModel(o.type).halfLen)) road = (1 - c.t + o.t) * sp;
                            if (road >= 0) {
                                along = road < 30 ? std::min(road, sqrtf(rx * rx + rz * rz)) : road;
                                lat = 0; of = 1;
                                tailAhead = std::min(tailAhead, road - carModel(o.type).halfLen + o.speed * o.speed / 28);
                            }
                        }
                        bool ahead = along > 0 || (along == 0 && &o < &c);
                        bool cross = c.mode != o.mode && c.mode <= 1 && o.mode <= 1;
                        bool grid2 = c.mode == 0 && o.mode == 0;
                        if (c.mode == 1 && !cross && of > 0.3f && ahead && lat < 1.6f && along < laneAhead) { laneAhead = along; laneAheadCar = &o; }
                        if (!cross && (of > 0.3f || (grid2 && of > -0.3f)) && ahead && along < gap + c.speed * 1.4f && lat < 1.6f) {
                            float room = std::max(0.f, along - gap - c.speed * 0.4f);
                            float follow = along < gap ? 0.f : sqrtf(sq(of > 0.3f ? o.speed : 0.f) + 24 * room);
                            target = std::min(target, follow);
                            if (follow < 0.3f) queued = true;
                            backOff = std::max(backOff, gap - 2.f - along);
                        }
                        if (cross) {
                            const float ACROSS = 12;
                            if (c.mode == 1) {
                                if (inWay(c, o, false, o.queued && o.speed < 0.3f ? 0 : ACROSS)) {
                                    if (c.still > 12 && o.still > 12) c.passing = true;
                                    if (!c.passing || o.still < 5) { target = 0; o.acrossT = clock; }
                                    else { target = std::min(target, 2.f); passing = true; }
                                }
                            } else {
                                if (holding && o.speed < 2) {
                                    float rad = carModel(o.type).halfLen + carModel(c.type).halfWid;
                                    if (distToSeg2D(o.pos.x, o.pos.z, crossA.x, crossA.y, crossN.x, crossN.y) < rad ||
                                        distToSeg2D(o.pos.x, o.pos.z, crossN.x, crossN.y, crossE.x, crossE.y) < rad) mainStopped = true;
                                }
                                bool cNow = inWay(c, o, false, 0, carModel(c.type).halfLen * 0.5f);
                                bool oNow = inWay(o, c, false, c.queued && c.speed < 0.3f ? 0 : ACROSS);
                                bool across = clock - c.acrossT < 0.25f, passed = o.passing && c.still > 5;
                                if (cNow && (!oNow || o.stopT > 0) && !passed) target = 0;
                                else if (!across && !oNow && inWay(c, o, true, 0)) {
                                    if (holding && holdD > 0.3f) gapWait = true;
                                    else target = 0;
                                }
                            }
                        }
                    }
                }
        }
        if (!passing) c.passing = false;
        if (c.mode == 1 && c.uturn < 0 && laneAheadCar && laneAhead < 150) {
            float hl = carModel(c.type).halfLen, x = c.pdir > 0 ? c.s : -c.s;
            float room = x + laneAhead - carModel(laneAheadCar->type).halfLen + sq(laneAheadCar->speed) / 28 - 2.5f;
            float stop = 1e9f;
            for (Vector2 iv : pathCross[c.path * 2 + (c.pdir > 0)]) {
                float x0 = c.pdir > 0 ? iv.x : -iv.y, x1 = c.pdir > 0 ? iv.y : -iv.x;
                if (x0 > x + hl - 0.5f && x0 < room && x1 + 2 * hl > room) stop = std::min(stop, x0 - 1);
            }
            float d = stop - x - hl;
            if (stop < 1e8f && (c.speed < 1 || d > c.speed * c.speed / 28 + 0.3f))
                target = std::min(target, d > 0.4f ? sqrtf(2 * 4.5f * d) - 0.6f : 0.f);
        }
        {
            float cap = 1e9f, dist = 0;
            if (c.mode == 0 && c.nd >= 0) {
                float u = c.t * c.g->sp;
                if (c.pd >= 0 && c.pd != c.d && u < 10) cap = c.pd == (c.d ^ 1) ? 3.5f : 6.f;
                if (c.nd != c.d) { float k = c.nd == (c.d ^ 1) ? 3.5f : 6.f; dist = std::max(0.f, c.g->sp - 10 - u); cap = std::min(cap, sqrtf(k * k + 8 * dist)); }
            } else if (c.mode == 1 && c.type != CT_STREETCAR) {
                if (c.uturn >= 0) cap = 4;
                else { const Path& P = w.carPaths[c.path]; dist = c.pdir > 0 ? P.len - c.s : c.s; cap = sqrtf(16 + 8 * dist); }
            }
            target = std::min(target, cap);
        }
        bool sigHold = false;
        if (c.mode == 0 && c.g == &w.sf && !w.signals.empty()) {
            int ni = c.i + DI[c.d], nj = c.j + DJ[c.d];
            if (c.g->in(ni, nj) && w.signals[(size_t)nj * c.g->ni + ni]) {
                int st = signalState(nj * c.g->ni + ni, c.d < 2 ? 0 : 1, clock);
                float dist = c.g->sp - 11.5f - c.t * c.g->sp - carModel(c.type).halfLen;
                if (st != 0 && dist > -0.3f && !(st == 1 && dist < c.speed * 1.1f)) {
                    target = std::min(target, dist > 0.4f ? sqrtf(2 * 4.5f * dist) - 0.6f : 0.f);
                    sigHold = true;
                }
            }
        }
        if (c.mode == 0 && !railX[gridIdx(c)].empty()) {
            const Grid& g = *c.g;
            int gi = gridIdx(c);
            float u = c.t * g.sp, hl = carModel(c.type).halfLen, stop = 1e9f;
            const RailCrossing& x = railX[gi][((size_t)c.j * g.ni + c.i) * 4 + c.d];
            if (x.stop < 1e8f && u + hl < x.stop + 0.3f) {
                float tail = u + tailAhead, et = exitTail[gi][((size_t)c.j * g.ni + c.i) * 4 + c.d];
                if (et > u + hl) tail = std::min(tail, et);
                if (trainAt(x.s) || tail < x.clear + 2 * hl + 2.5f) stop = x.stop;
            } else if (c.nd >= 0) {
                int nn = (c.j + DJ[c.d]) * g.ni + c.i + DI[c.d];
                const RailCrossing& y = railX[gi][(size_t)nn * 4 + c.nd];
                if (y.stop < 10 + 2 * hl + 2.5f && trainAt(y.s)) stop = g.sp - 11.5f;
            }
            float d = stop - u - hl;
            if (stop < 1e8f && d > -0.3f && (c.speed < 1 || d > c.speed * c.speed / 28 + 0.3f))
                target = std::min(target, d > 0.4f ? sqrtf(2 * 4.5f * d) - 0.6f : 0.f);
        }
        if (c.mode == 0) {
            float hl = carModel(c.type).halfLen;
            float dist = c.g->sp - 11.5f - c.t * c.g->sp - hl;
            bool canStop = dist > c.speed * c.speed / 28 + 0.3f;
            auto stopAtLine = [&] { target = std::min(target, dist > 0.4f ? sqrtf(2 * 4.5f * dist) - 0.6f : 0.f); };
            if (holding && (c.speed < 1 || holdD > c.speed * c.speed / 28 + 0.3f)) {
                const Grid& g = *c.g;
                int gi = gridIdx(c), nn = (c.j + DJ[c.d]) * g.ni + c.i + DI[c.d];
                float u = c.t * g.sp, tail = u + tailAhead, et = exitTail[gi][((size_t)c.j * g.ni + c.i) * 4 + c.d];
                if (et > u + hl) tail = std::min(tail, et);
                tail = std::min(tail, g.sp + exitTail[gi][(size_t)nn * 4 + c.nd]);
                bool full = tail < crossEnd + 2 * hl + 2.5f;
                if (full) queued = true;
                if ((full || mainStopped || gapWait) && clock - c.acrossT > 0.25f)
                    target = std::min(target, holdD > 0.4f ? sqrtf(2 * 4.5f * holdD) - 0.6f : 0.f);
            }
            bool exitFull = next >= 0 && exitTail[gridIdx(c)][(size_t)next * 4 + c.nd] < 10 + 2 * hl + 2.5f;
            if (next >= 0 && c.box == next) {
                if (c.speed > 0.3f || !canStop) c.boxSince = clock;
                if (canStop && (sigHold || exitFull || clock - c.boxSince > 3)) { setBox(c, -1, -1); stopAtLine(); }
            } else if (next < 0 || sigHold || dist > 4 + c.speed * c.speed / 9) setBox(c, c.box, -1);
            else {
                bool held = exitFull, waitedOn = false, laneCleared = false;
                float since = c.wantBox == next && c.boxSince < 1e8f ? c.boxSince : clock;
                auto it = boxUsers.find(boxKey(c, next));
                bool goAnyway = dist <= -0.3f || clock - c.acrossT < 0.25f;
                if (goAnyway) held = false;
                else if (it != boxUsers.end())
                    for (int k : it->second) {
                        const Car& o = cars[k];
                        int oi, oo;
                        if (&o == &c || !boxMove(o, next, &oi, &oo)) continue;
                        bool lane = o.i == c.i && o.j == c.j && o.d == c.d;
                        if (o.box == next) {
                            if (lane && o.t < c.t) laneCleared = true;
                            else if (boxClash(c.d, c.nd, oi, oo)) held = true;
                        } else if (lane) {
                            if (o.t > c.t) held = true;
                        } else if ((o.boxSince < since || (o.boxSince == since && &o < &c)) && boxClash(c.d, c.nd, oi, oo)) waitedOn = true;
                    }
                if (!held && !(waitedOn && !laneCleared)) { setBox(c, next, -1); c.boxSince = clock; }
                else {
                    setBox(c, c.box, next);
                    if (exitFull) c.boxSince = 1e9f;
                    else if (c.boxSince >= 1e8f) c.boxSince = clock;
                    stopAtLine();
                }
            }
        }
        float dv = target - c.speed;
        c.speed += clampf(dv, -14 * cdt, 3.5f * cdt);
        c.speed = std::max(c.speed, 0.f);
        if (c.type == CT_PEDALBUS) c.pedal += c.speed * cdt * 1.7f;
        c.braking = dv < -0.5f;
        c.queued = queued;
        c.still = c.speed < 0.3f ? c.still + cdt : 0;
        float previousYaw = c.yaw;
        bool moving = c.placed && c.speed > .5f;
        advanceCarPose(c, cdt, backOff, w, r, nearPose);
        if (nearPose && c.mode < 2 && c.type != CT_STREETCAR) {
            float response = std::min(1.f, cdt * 10.f);
            float turn = moving ? wrapPi(c.yaw - previousYaw) / std::max(.01f, c.speed * cdt) : 0.f;
            c.steering = lerpf(c.steering, clampf(2.8f * turn, -.48f, .48f), response);
            float dive = clampf(dv * .012f, -.026f, .012f);
            c.bodyPitch = lerpf(c.bodyPitch, dive, response);
            float light = c.braking || (queued && c.speed < .5f) ? 1.f : 0.f;
            c.brakeLight = lerpf(c.brakeLight, light, std::min(1.f, cdt * (light > 0 ? 24.f : 9.f)));
        }
    }
}

void Traffic::updateNearPed(size_t pi, Ped& p, float dt, World& w, const Player& pl, Vector2 skDir, float skSp, RNG& r) {
    Vector3 pp = pl.pos;
    float dP2 = sq(p.pos.x - pp.x) + sq(p.pos.z - pp.z);
    Vector3 prev = p.pos;
    float prevGround = p.pos.y - p.evY;

    uint32_t ph = hashu((int)(p.scale * 1e4f), (int)(p.build * 1e4f), 9);
    float u01 = (ph % 1000) / 1000.f;
    bool distracted = p.carry == CARRY_PHONE || p.carry == CARRY_LAPTOP;
    float notice = distracted ? lerpf(3.5f, 7.f, u01) : lerpf(6.f, 14.f, u01);
    if (p.evade == EV_NONE && dP2 < notice * notice && skSp > 3.f && pl.state != Player::BAIL) {
        Vector2 rel = {p.pos.x - pp.x, p.pos.z - pp.z};
        Vector2 perp = {-skDir.y, skDir.x};
        float along = Vector2DotProduct(rel, skDir), lat = Vector2DotProduct(rel, perp);
        float tti = along / skSp;
        if (along > -0.3f && fabsf(lat) < 1.5f && tti < 1.5f && fabsf(pl.pos.y - p.pos.y) < 2.f) {
            uint32_t h = hashu((int)(p.phase * 1000.f), (int)(along * 10.f), 41);
            float side = fabsf(lat) > 0.2f ? (lat > 0 ? 1.f : -1.f) : ((h & 1) ? 1.f : -1.f);
            float clear = 1.5f - fabsf(lat) + 0.4f;
            auto blocked = [&](Vector2 off) {
                Vector2 to = Vector2Add(Vector2Add({p.pos.x, p.pos.z}, Vector2Subtract(off, p.dodge)), Vector2Scale(Vector2Normalize(off), 0.4f));
                float g = w.terrain(to.x, to.y);
                return w.solidAt({to.x, std::max(prevGround, g) + 0.6f, to.y}) || w.isWater(to.x, to.y, g);
            };
            float r01 = ((h >> 4) % 1000) / 1000.f;
            int kind;
            if (tti > 0.85f || skSp < 6.f) {
                float faceSk = cosf(p.yaw) * -skDir.x + sinf(p.yaw) * -skDir.y;
                kind = faceSk > 0.4f ? EV_BACK : EV_STEP;
            } else if (tti < 0.55f && skSp > 9.f && r01 < 0.55f) kind = EV_DIVE;
            else kind = EV_HOP;
            float dist = kind == EV_DIVE ? clear + 1.1f : kind == EV_HOP ? clear + 0.35f : clear;
            Vector2 dir = Vector2Scale(perp, side);
            if (kind == EV_BACK) dir = Vector2Normalize(Vector2Add(Vector2Scale(perp, side), Vector2Scale(skDir, 0.45f)));
            Vector2 off = Vector2Add(p.dodge, Vector2Scale(dir, dist));
            if (blocked(off)) {
                side = -side;
                dist += 2.f * fabsf(lat);
                dir = kind == EV_BACK ? Vector2Normalize(Vector2Add(Vector2Scale(perp, side), Vector2Scale(skDir, 0.45f))) : Vector2Scale(perp, side);
                off = Vector2Add(p.dodge, Vector2Scale(dir, dist));
                if (kind == EV_DIVE && blocked(off)) kind = EV_HOP;
            }
            startEvade(p, kind, dir, Vector2Length(Vector2Subtract(off, p.dodge)));
        }
    }
    bool evading = p.evade != EV_NONE;
    p.evY = 0;
    if (evading) {
        p.evT += dt;
        float k = clampf(p.evT / p.evMove, 0, 1);
        float e = p.evade == EV_STEP || p.evade == EV_BACK ? k * k * (3 - 2 * k) : k * (1.5f - 0.5f * k);
        p.dodge = Vector2Lerp(p.evFrom, p.evTo, e);
        if (p.evade == EV_HOP) p.evY = 4.f * 0.38f * k * (1 - k);
        if (p.evade == EV_DIVE) {
            p.evY = 4.f * 0.45f * k * (1 - k);
            float up = p.evDur - 0.95f;
            p.evTilt = p.evT < p.evMove ? smooth01(0.f, 1.f, k) : 1.f - smooth01(up, p.evDur - 0.1f, p.evT);
        } else p.evTilt = 0;
        if (p.evT >= p.evDur) { p.evade = EV_NONE; p.evTilt = 0; }
    } else if (Vector2Length(p.dodge) > 0.01f) {
        bool clear = dP2 > 6 * 6 || (skSp < 1.f && dP2 > 2.5f * 2.5f);
        if (clear) {
            float L = Vector2Length(p.dodge), step = std::min(L, 1.0f * dt);
            p.dodge = Vector2Subtract(p.dodge, Vector2Scale(p.dodge, step / L));
        }
    }

    Vector2 base, routeDir = {0, 0};
    bool hold = evading;
    if (p.mode == 0) {
        if (p.wait > 0) p.wait -= dt;
        else if (!hold) p.t += p.speed * dt / p.len;
        if (p.t >= 1) { p.t = 1; nextPedMove(p, r); if (r.chance(0.22f)) p.wait = r.range(1.5f, 5.f); }
        base = Vector2Lerp(p.from, p.to, clampf(p.t, 0, 1));
        if (Vector2Length(Vector2Subtract(p.to, p.from)) > 0.1f) routeDir = Vector2Normalize(Vector2Subtract(p.to, p.from));
        base = Vector2Add(base, w.stoopDetour(base.x, base.y, routeDir));
    } else if (p.mode == 1) {
        const Path& P = w.pedPaths[p.path];
        if (!hold) p.s += p.pdir * p.speed * dt;
        if (p.s > P.len) { p.s = P.len; p.pdir = -1; }
        if (p.s < 0) { p.s = 0; p.pdir = 1; }
        Vector2 dir;
        base = P.at(p.s, &dir);
        dir = Vector2Scale(dir, (float)p.pdir);
        base = Vector2Add(base, Vector2Scale({-dir.y, dir.x}, p.lane));
        routeDir = dir;
    } else {
        base = p.from;
        p.idleTurn -= dt;
        if (p.idleTurn < 0 && p.gait < 0.2f && !evading) { p.idleTurn = r.range(2, 7); p.yaw += r.range(-1.2f, 1.2f); }
    }
    bool slowSk = pl.hspeed() < 2.f && fabsf(pl.pos.y - p.pos.y) < 1.4f;
    if (slowSk && !evading && dP2 < 4.f * 4.f && (routeDir.x != 0 || routeDir.y != 0)) {
        const float R = 0.8f;
        Vector2 at = {base.x + p.dodge.x - pp.x, base.y + p.dodge.y - pp.z};
        Vector2 side = {-routeDir.y, routeDir.x};
        float ahead = -Vector2DotProduct(at, routeDir), lat = Vector2DotProduct(at, side);
        if (ahead > -0.3f && ahead < 2.5f && fabsf(lat) < R) {
            float sg = fabsf(lat) > 0.05f ? (lat > 0 ? 1.f : -1.f) : ((hashu((int)(p.phase * 1000.f), (int)pi, 43) & 1) ? 1.f : -1.f);
            Vector2 to = {pp.x + side.x * sg * (R + 0.3f), pp.z + side.y * sg * (R + 0.3f)};
            float g = w.terrain(to.x, to.y);
            if (w.solidAt({to.x, std::max(prevGround, g) + 0.6f, to.y}) || w.isWater(to.x, to.y, g)) sg = -sg;
            float need = sg * lat > 0 ? R - fabsf(lat) : R + fabsf(lat);
            p.dodge = Vector2Add(p.dodge, Vector2Scale(side, sg * std::min(need, 1.4f * dt)));
        }
    }
    float x = base.x + p.dodge.x, z = base.y + p.dodge.y;
    if (slowSk && p.evade != EV_DIVE) {
        const float BODY = 0.6f;
        float ox = x - pp.x, oz = z - pp.z, d = sqrtf(ox * ox + oz * oz);
        if (d < BODY) {
            Vector2 n = d > 0.01f ? Vector2{ox / d, oz / d} : (routeDir.x != 0 || routeDir.y != 0) ? Vector2{-routeDir.y, routeDir.x} : Vector2{1, 0};
            Vector2 push = Vector2Scale(n, BODY - d);
            p.dodge = Vector2Add(p.dodge, push);
            x += push.x; z += push.y;
        }
    }
    if (p.mode == 2 && !evading && p.evY == 0.f && fabsf(x - prev.x) < 1e-5f && fabsf(z - prev.z) < 1e-5f) {
        p.gait = lerpf(p.gait, 0.f, 1 - expf(-dt * 10));
        return;
    }
    float yRef = std::max(w.terrain(x, z), prevGround);
    float y = w.ground(x, z, yRef);
    if (dP2 < 250 * 250) {
        Vector3 c = {x, y, z};
        if (w.collide(c, 0.32f, y, 1.7f, nullptr)) {
            Vector2 push = {c.x - x, c.z - z}, keep = push;
            if (routeDir.x != 0 || routeDir.y != 0) {
                float back = Vector2DotProduct(push, routeDir);
                keep = Vector2Subtract(push, Vector2Scale(routeDir, back));
                if (back < 0 && Vector2Length(keep) < -back * 0.5f) {
                    Vector2 side = {-routeDir.y, routeDir.x};
                    float sg = Vector2DotProduct(keep, side) < 0 ? -1.f : 1.f;
                    keep = Vector2Add(keep, Vector2Scale(side, sg * -back * 0.5f));
                }
            }
            p.dodge = Vector2Add(p.dodge, keep);
            float L = Vector2Length(p.dodge);
            if (L > 4.f) p.dodge = Vector2Scale(p.dodge, 4.f / L);
            if (evading) { p.evTo = Vector2Add(p.evTo, keep); p.evFrom = Vector2Add(p.evFrom, keep); }
            x = c.x; z = c.z;
            y = w.ground(x, z, std::max(w.terrain(x, z), yRef));
        }
    }
    {
        float mx = x - prev.x, mz = z - prev.z, d = sqrtf(mx * mx + mz * mz);
        float vmax = (evading ? 9.f : 4.f) * dt;
        if (d > vmax && d < 30.f) {
            x = prev.x + mx * vmax / d; z = prev.z + mz * vmax / d;
            y = w.ground(x, z, std::max(w.terrain(x, z), yRef));
            Vector3 c = {x, y, z};
            if (dP2 < 250 * 250 && w.collide(c, 0.32f, y, 1.7f, nullptr)) { x = c.x; z = c.z; y = w.ground(x, z, std::max(w.terrain(x, z), yRef)); }
        }
    }
    p.pos = {x, y + p.evY, z};
    Vector2 v = {(p.pos.x - prev.x) / std::max(dt, 1e-4f), (p.pos.z - prev.z) / std::max(dt, 1e-4f)};
    float vs = Vector2Length(v);
    if (vs > 8.f) vs = 0, v = {0, 0};
    p.gait = lerpf(p.gait, vs, 1 - expf(-dt * 10));
    if (p.evade == EV_BACK) {
        p.yaw = lerpAngle(p.yaw, atan2f(pp.z - p.pos.z, pp.x - p.pos.x), 1 - expf(-dt * 8));
        p.phase -= dt * vs * 5.2f;
    } else {
        if (vs > 0.3f && p.evTilt < 0.5f && !(p.evade == EV_DIVE && p.evT > p.evMove))
            p.yaw = lerpAngle(p.yaw, atan2f(v.y, v.x), 1 - expf(-dt * (evading ? 12.f : 6.f)));
        p.phase += dt * vs * 5.2f;
    }
}

void Traffic::updatePedsAndDogs(float dt, World& w, const Player& pl) {
    RNG& r = rng;
    Vector3 pp = pl.pos;
    Vector2 skV = pl.state == Player::AIR ? Vector2{pl.vel.x, pl.vel.z} : Vector2{cosf(pl.yaw) * pl.speed, sinf(pl.yaw) * pl.speed};
    float skSp = Vector2Length(skV);
    Vector2 skDir = skSp > 0.1f ? Vector2Scale(skV, 1.f / skSp) : Vector2{1, 0};
    const bool hasCamera = view.x < 1e5f;
    const float PED_NEAR = hasCamera ? 245.f : 300.f;
    const int FAR_SLICES = hasCamera ? 32 : 16;
    farTurn = (farTurn + 1) % FAR_SLICES;
    if ((int)pedHead.size() != PED_HASH_SIZE) pedHead.assign(PED_HASH_SIZE, -1);
    else std::fill(pedHead.begin(), pedHead.end(), -1);
    if (pedNext.size() != peds.size()) {
        pedNext.resize(peds.size());
        pedCellKey.resize(peds.size());
    }
    pedHashCenter = pp;
    pedHashReady = true;
    if (!dogListBuilt) {
        dogPedIdx.clear();
        for (int pi = 0; pi < (int)peds.size(); pi++)
            if (peds[pi].pet) dogPedIdx.push_back(pi);
        dogListBuilt = true;
    }
    for (size_t pi = 0; pi < peds.size(); pi++) {
        Ped& p = peds[pi];
        float dP2 = sq(p.pos.x - pp.x) + sq(p.pos.z - pp.z);
        if (std::min(dP2, sq(p.pos.x - view.x) + sq(p.pos.z - view.z)) > PED_NEAR * PED_NEAR) {
            p.lag += dt;
            if ((int)(pi % FAR_SLICES) == farTurn) { farPedUpdate(p, p.lag, w, r); p.lag = 0; }
        } else {
            if (p.lag > 0) { farPedUpdate(p, p.lag, w, r); p.lag = 0; }
            if (p.knock > 0) { p.knock -= dt; }
            else if (p.mode != 3) { updateNearPed(pi, p, dt, w, pl, skDir, skSp, r); }
        }
        if (dP2 < 460.f * 460.f) {
            int cx = (int)floorf(p.pos.x / PED_HASH_CELL), cz = (int)floorf(p.pos.z / PED_HASH_CELL);
            uint32_t b = pedHashBucket(cx, cz);
            pedCellKey[pi] = trafficCellKey(cx, cz);
            pedNext[pi] = pedHead[b];
            pedHead[b] = (int)pi;
        }
    }
    const float dogK = 1.f - expf(-dt * 10.f);
    for (int pi : dogPedIdx) {
        Ped& p = peds[pi];
        if (!p.pet) continue;
        if (std::min(sq(p.pos.x - pp.x) + sq(p.pos.z - pp.z), sq(p.pos.x - view.x) + sq(p.pos.z - view.z)) > 160 * 160) continue;
        Vector3 to = dogSpot(p, w);
        Vector2 off = {to.x - p.pos.x, to.z - p.pos.z}, go = Vector2Subtract(off, p.dogOff);
        if (sq(to.x - p.dog.x) + sq(to.z - p.dog.z) > 3 * 3 || Vector2LengthSqr(go) < 1e-4f) { p.dogOff = off; p.dog = to; continue; }
        p.dogOff = Vector2Add(p.dogOff, Vector2Scale(go, dogK));
        float x = p.pos.x + p.dogOff.x, z = p.pos.z + p.dogOff.y;
        p.dog = {x, w.ground(x, z, std::max(w.terrain(x, z), to.y)), z};
    }
}

void Traffic::updateTrains(float dt, const World& w) {
    float lineEnd = w.railLen() - 25, lineStart = w.stations.empty() ? 0 : w.stations[0].s;
    for (auto& t : trains) {
        if (t.dwell > 0) { t.dwell -= dt; continue; }
        float stop = t.dir > 0 ? lineEnd : lineStart;
        for (auto& st : w.stations)
            if ((st.s - t.s) * t.dir > 2 && fabsf(st.s - t.s) < fabsf(stop - t.s)) stop = st.s;
        float dist = (stop - t.s) * t.dir;
        float vt = std::min(38.f, sqrtf(2 * 1.1f * std::max(dist, 0.f)));
        t.v += clampf(vt - t.v, -1.6f * dt, 0.9f * dt);
        t.v = std::max(t.v, dist > 1 ? 1.5f : 0.f);
        t.s += t.dir * t.v * dt;
        if (dist < 0.6f) {
            t.s = stop; t.v = 0; t.dwell = 16;
            if (stop == lineEnd || stop == lineStart) { t.dir = -t.dir; t.dwell = 30; }
        }
    }
}

void Traffic::update(float dt, World& w, Player& pl) {
    evHonk = false;
    clock += dt;
    int skitchIdx = pl.state == Player::SKITCH ? pl.skitch.car : -1;
    for (int ci = 0; ci < (int)cars.size(); ci++) {
        Car& c = cars[ci];
        if (ci == rideCar || ci == skitchIdx || sq(c.pos.x - pl.pos.x) + sq(c.pos.z - pl.pos.z) < 60.f * 60.f) {
            c.lastPos = c.pos; c.lastYaw = c.yaw; c.lastPitch = c.pitch; c.lastRoll = c.roll; c.lastPlaced = c.placed;
        }
    }
    updateCats(dt, w, pl);
    updateCars(dt, w, pl);
    updatePedsAndDogs(dt, w, pl);
    carrySkitch(pl, w);
    carryRider(pl, dt);
    publishRoofs(w, pl.pos);
    updateTrains(dt, w);
}
