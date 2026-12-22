// Traffic pedestrian, dog, and cat simulation.
#include "traffic_internal.h"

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

bool Traffic::stepPedRoute(Ped& p, float dt, World& w, RNG& r, bool hold, bool canIdleTurn, Vector2& outBase, Vector2& outRouteDir) {
    outRouteDir = {0, 0};
    bool walking = false;
    if (p.mode == 0) {
        if (p.wait > 0) p.wait -= dt;
        else if (!hold) { p.t += p.speed * dt / p.len; walking = true; }
        if (p.t >= 1) { p.t = 1; nextPedMove(p, r); if (r.chance(0.22f)) p.wait = r.range(1.5f, 5.f); }
        outBase = Vector2Lerp(p.from, p.to, clampf(p.t, 0, 1));
        if (Vector2Length(Vector2Subtract(p.to, p.from)) > 0.1f) outRouteDir = Vector2Normalize(Vector2Subtract(p.to, p.from));
        outBase = Vector2Add(outBase, w.stoopDetour(outBase.x, outBase.y, outRouteDir));   // round the front of a house's steps
    } else if (p.mode == 1) {
        const Path& P = w.pedPaths[p.path];
        if (!hold) { p.s += p.pdir * p.speed * dt; walking = true; }
        if (p.s > P.len) { p.s = P.len; p.pdir = -1; }
        if (p.s < 0) { p.s = 0; p.pdir = 1; }
        Vector2 dir;
        outBase = P.at(p.s, &dir);
        dir = Vector2Scale(dir, (float)p.pdir);
        outBase = Vector2Add(outBase, Vector2Scale({-dir.y, dir.x}, p.lane));
        outRouteDir = dir;
    } else {
        outBase = p.from;
        p.idleTurn -= dt;
        if (p.idleTurn < 0 && canIdleTurn) { p.idleTurn = r.range(2, 7); p.yaw += r.range(-1.2f, 1.2f); }
    }
    return walking;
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
    Vector2 base{}, routeDir{};
    bool walking = stepPedRoute(p, dt, w, r, false, true, base, routeDir);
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

    Vector2 base{}, routeDir{};
    stepPedRoute(p, dt, w, r, evading, p.gait < 0.2f && !evading, base, routeDir);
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
