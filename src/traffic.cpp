// Traffic simulation: vehicle/intersection routing and Caltrain motion.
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
        opts[n] = k; wts[n] = k == d ? 5 : 2; tot += wts[n++];
    }
    if (n == 0) return rev;
    int pick = r.range(0, tot - 1);
    for (int k = 0; k < n; k++) { if (pick < wts[k]) return opts[k]; pick -= wts[k]; }
    return opts[0];
}

// A car's path through intersection node n: the heading it came in on, and the heading it leaves on.
static bool boxMove(const Car& k, int n, int* in, int* out) {
    if (k.mode != 0 || k.nd < 0 || k.pd < 0) return false;
    const Grid& g = *k.g;
    if (k.j * g.ni + k.i == n) { *in = k.pd; *out = k.d; return true; }
    if ((k.j + DJ[k.d]) * g.ni + k.i + DI[k.d] == n) { *in = k.d; *out = k.nd; return true; }
    return false;
}

// Two movements through a grid intersection share the box unless they run in opposite directions (straight or right),
// or turn right from adjacent arms without joining the same exit.
static bool boxClash(int a1, int b1, int a2, int b2) {
    if (a1 == a2) return b1 != b2;                                    // same arm: fine unless one cuts across the other
    if (b1 == b2) return true;                                        // merging into the same exit
    static const int RIGHT[4] = {2, 3, 1, 0};                         // right-hand turn from each heading (+x,-x,+z,-z)
    if (a1 == (a2 ^ 1)) return (b1 != a1 && b1 != RIGHT[a1]) || (b2 != a2 && b2 != RIGHT[a2]);
    if (b1 == RIGHT[a1] && b2 == RIGHT[a2]) return false;
    return true;
}

static inline float stopApproachSpeed(float dist) {
    return dist > 0.4f ? sqrtf(2.f * 4.5f * dist) - 0.6f : 0.f;
}

static inline float brakingDist(float speed) {
    return speed * speed / 28.f;
}

static inline int carGridIdx(const Car& k, const World& w) {
    return k.g == &w.sf ? 0 : k.g == &w.oak ? 1 : 2;
}

static inline int carBoxKey(const Car& k, int n, const World& w) {
    return (carGridIdx(k, w) << 20) | n;
}

static bool carInWay(const Car& a, const Car& b, bool gap, float fwd, float from = 0.f) {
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
}

void Traffic::rebuildCarSpatialIndex(const World& w) {
    if ((int)carHead.size() != CAR_HASH_SIZE) carHead.assign(CAR_HASH_SIZE, -1);
    else std::fill(carHead.begin(), carHead.end(), -1);
    if (carNext.size() != cars.size()) {
        carNext.resize(cars.size());
        carCellKey.resize(cars.size());
    }
    for (int k = 0; k < (int)cars.size(); k++) {
        if (!cars[k].placed) continue;
        int cx = (int)floorf(cars[k].pos.x / CAR_HASH_CELL), cz = (int)floorf(cars[k].pos.z / CAR_HASH_CELL);
        uint32_t b = carHashBucket(cx, cz);
        carCellKey[k] = trafficCellKey(cx, cz);
        carNext[k] = carHead[b];
        carHead[b] = k;
    }
    carHashReady = true;
    for (int gi = 0; gi < 3; gi++) std::fill(exitTail[gi].begin(), exitTail[gi].end(), 1e9f);
    for (auto& k : cars)
        if (k.mode == 0 && (k.speed < 2 || (k.speed < 5 && k.braking))) {
            float& e = exitTail[carGridIdx(k, w)][((size_t)k.j * k.g->ni + k.i) * 4 + k.d];
            e = std::min(e, k.t * k.g->sp - carModel(k.type).halfLen);
        }
}

void Traffic::setCarBox(Car& k, int box, int want, const World& w) {
    int idx = (int)(&k - cars.data());
    for (int n : {k.box, k.wantBox})
        if (n >= 0 && n != box && n != want) {
            auto& v = boxUsers[carBoxKey(k, n, w)];
            v.erase(std::remove(v.begin(), v.end(), idx), v.end());
        }
    for (int n : {box, want})
        if (n >= 0 && n != k.box && n != k.wantBox) boxUsers[carBoxKey(k, n, w)].push_back(idx);
    if (want != k.wantBox) k.boxSince = clock;
    k.box = box; k.wantBox = want;
}

bool Traffic::trainNearRail(float s) const {
    for (auto& t : trains) {
        float ahead = (s - t.s) * t.dir;
        if (ahead > -(TRAIN_LEN + 6) && ahead < 6) return true;
        if (ahead >= 6 && t.dwell < 4 && (ahead < 150 || ahead < t.v * 20)) return true;
    }
    return false;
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
    rebuildCarSpatialIndex(w);

    auto loopPos = [&](const Car& k, float* loop) {
        float L = w.carPaths[k.path].len, Lu = PI * std::max(k.lane, 1.f);
        *loop = 2 * (L + Lu);
        return k.pdir > 0 ? (k.uturn >= 0 ? L + k.uturn : k.s) : (k.uturn >= 0 ? 2 * L + Lu + k.uturn : L + Lu + L - k.s);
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
            if (through || (c.box != next && c.box != c.j * g.ni + c.i)) setCarBox(c, -1, c.wantBox, w);
            if (nearMain[carGridIdx(c, w)][next]) next = -1;
        }
        float holdD = -1e9f, crossEnd = 0;
        Vector2 crossA{}, crossN{}, crossE{};
        bool mainStopped = false, gapWait = false;
        if (c.mode == 0 && c.nd >= 0) {
            const Grid& g = *c.g;
            int gi = carGridIdx(c, w), nn = (c.j + DJ[c.d]) * g.ni + c.i + DI[c.d];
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
            forEachCarNear(c.pos, 1, [&](int oi) {
                Car& o = cars[oi];
                if (&o == &c) return;
                float rx = o.pos.x - c.pos.x, rz = o.pos.z - c.pos.z;
                bool sameLane = c.mode == 1 && o.mode == 1 && c.path == o.path && c.type != CT_STREETCAR && o.type != CT_STREETCAR;
                if (sameLane && c.lane != o.lane) return;
                if (fabsf(rx) > CAR_HASH_CELL || fabsf(rz) > CAR_HASH_CELL || (!sameLane && fabsf(o.pos.y - c.pos.y) >= 3)) return;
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
                        tailAhead = std::min(tailAhead, road - carModel(o.type).halfLen + brakingDist(o.speed));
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
                        if (carInWay(c, o, false, o.queued && o.speed < 0.3f ? 0 : ACROSS)) {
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
                        bool cNow = carInWay(c, o, false, 0, carModel(c.type).halfLen * 0.5f);
                        bool oNow = carInWay(o, c, false, c.queued && c.speed < 0.3f ? 0 : ACROSS);
                        bool across = clock - c.acrossT < 0.25f, passed = o.passing && c.still > 5;
                        if (cNow && (!oNow || o.stopT > 0) && !passed) target = 0;
                        else if (!across && !oNow && carInWay(c, o, true, 0)) {
                            if (holding && holdD > 0.3f) gapWait = true;
                            else target = 0;
                        }
                    }
                }
            });
        }
        if (!passing) c.passing = false;
        if (c.mode == 1 && c.uturn < 0 && laneAheadCar && laneAhead < 150) {
            float hl = carModel(c.type).halfLen, x = c.pdir > 0 ? c.s : -c.s;
            float room = x + laneAhead - carModel(laneAheadCar->type).halfLen + brakingDist(laneAheadCar->speed) - 2.5f;
            float stop = 1e9f;
            for (Vector2 iv : pathCross[c.path * 2 + (c.pdir > 0)]) {
                float x0 = c.pdir > 0 ? iv.x : -iv.y, x1 = c.pdir > 0 ? iv.y : -iv.x;
                if (x0 > x + hl - 0.5f && x0 < room && x1 + 2 * hl > room) stop = std::min(stop, x0 - 1);
            }
            float d = stop - x - hl;
            if (stop < 1e8f && (c.speed < 1 || d > brakingDist(c.speed) + 0.3f))
                target = std::min(target, stopApproachSpeed(d));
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
                    target = std::min(target, stopApproachSpeed(dist));
                    sigHold = true;
                }
            }
        }
        if (c.mode == 0 && !railX[carGridIdx(c, w)].empty()) {
            const Grid& g = *c.g;
            int gi = carGridIdx(c, w);
            float u = c.t * g.sp, hl = carModel(c.type).halfLen, stop = 1e9f;
            const RailCrossing& x = railX[gi][((size_t)c.j * g.ni + c.i) * 4 + c.d];
            if (x.stop < 1e8f && u + hl < x.stop + 0.3f) {
                float tail = u + tailAhead, et = exitTail[gi][((size_t)c.j * g.ni + c.i) * 4 + c.d];
                if (et > u + hl) tail = std::min(tail, et);
                if (trainNearRail(x.s) || tail < x.clear + 2 * hl + 2.5f) stop = x.stop;
            } else if (c.nd >= 0) {
                int nn = (c.j + DJ[c.d]) * g.ni + c.i + DI[c.d];
                const RailCrossing& y = railX[gi][(size_t)nn * 4 + c.nd];
                if (y.stop < 10 + 2 * hl + 2.5f && trainNearRail(y.s)) stop = g.sp - 11.5f;
            }
            float d = stop - u - hl;
            if (stop < 1e8f && d > -0.3f && (c.speed < 1 || d > brakingDist(c.speed) + 0.3f))
                target = std::min(target, stopApproachSpeed(d));
        }
        if (c.mode == 0) {
            float hl = carModel(c.type).halfLen;
            float dist = c.g->sp - 11.5f - c.t * c.g->sp - hl;
            bool canStop = dist > brakingDist(c.speed) + 0.3f;
            auto stopAtLine = [&] { target = std::min(target, stopApproachSpeed(dist)); };
            if (holding && (c.speed < 1 || holdD > brakingDist(c.speed) + 0.3f)) {
                const Grid& g = *c.g;
                int gi = carGridIdx(c, w), nn = (c.j + DJ[c.d]) * g.ni + c.i + DI[c.d];
                float u = c.t * g.sp, tail = u + tailAhead, et = exitTail[gi][((size_t)c.j * g.ni + c.i) * 4 + c.d];
                if (et > u + hl) tail = std::min(tail, et);
                tail = std::min(tail, g.sp + exitTail[gi][(size_t)nn * 4 + c.nd]);
                bool full = tail < crossEnd + 2 * hl + 2.5f;
                if (full) queued = true;
                if ((full || mainStopped || gapWait) && clock - c.acrossT > 0.25f)
                    target = std::min(target, stopApproachSpeed(holdD));
            }
            bool exitFull = next >= 0 && exitTail[carGridIdx(c, w)][(size_t)next * 4 + c.nd] < 10 + 2 * hl + 2.5f;
            if (next >= 0 && c.box == next) {
                if (c.speed > 0.3f || !canStop) c.boxSince = clock;
                if (canStop && (sigHold || exitFull || clock - c.boxSince > 3)) { setCarBox(c, -1, -1, w); stopAtLine(); }
            } else if (next < 0 || sigHold || dist > 4 + c.speed * c.speed / 9) setCarBox(c, c.box, -1, w);
            else {
                bool held = exitFull, waitedOn = false, laneCleared = false;
                float since = c.wantBox == next && c.boxSince < 1e8f ? c.boxSince : clock;
                auto it = boxUsers.find(carBoxKey(c, next, w));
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
                if (!held && !(waitedOn && !laneCleared)) { setCarBox(c, next, -1, w); c.boxSince = clock; }
                else {
                    setCarBox(c, c.box, next, w);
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
