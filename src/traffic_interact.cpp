// Traffic skater interactions: vehicle roofs, skitching, and collisions.
#include "traffic_internal.h"
#include "models.h"

// The roof of a vehicle as the skater lands on it: the whole footprint, 0.1 m below the top of the model (as the
// PK_CAR platforms of parked cars), tilted with the body as it's drawn (yaw, pitch, then roll about its center).
VehicleTop roofAt(int type, Vector3 pos, float yaw, float pitch, float roll) {
    const CarModel& m = carModel(type);
    float cp = cosf(pitch), cr = cosf(roll);
    float rSlope = roll != 0.f ? -tanf(roll) / std::max(cp, 0.2f) : 0.f;
    return {pos.x, pos.z, cosf(yaw), sinf(yaw), m.halfLen * cp, m.halfWid * cr, pos.y + (m.height - 0.1f) * cp * cr, tanf(pitch), rSlope};
}
static VehicleTop roofOf(const Car& c) { return roofAt(c.type, c.pos, c.yaw, c.pitch, c.roll); }
static VehicleTop roofBefore(const Car& c) { return roofAt(c.type, c.lastPos, c.lastYaw, c.lastPitch, c.lastRoll); }   // (at the start of this update)

void Traffic::publishRoofs(World& w, Vector3 at) const {
    w.vehicleTops.clear();
    forEachCarNear(at, 2, [&](int k) {
        const Car& c = cars[k];
        if (!c.placed) return;
        const CarModel& m = carModel(c.type);
        if (sq(c.pos.x - at.x) + sq(c.pos.z - at.z) > sq(40 + m.halfLen)) return;   // the skater covers < 1 m a frame
        w.vehicleTops.push_back(roofOf(c));
    });
}

// A skater riding on a car's roof goes where the car goes. The roofs the skater rode on were published at the end of
// the last update, i.e. at each car's lastPos/lastYaw/lastPitch; the car has since moved on, so take the skater's spot
// on the old roof (in the car's frame) to the same spot on the new one, turning with the car about its centre. Speed
// stays relative to the car: landing on a moving roof takes the car's velocity off the skater's, and riding along
// adds nothing to it. Done after the cars move and before the roofs are republished (the player updates first, on
// last frame's roofs), so the roof is under the skater's feet next frame: no lag to jitter or slide off at speed.
void Traffic::carryRider(Player& pl, float dt) {
    int was = rideCar;
    rideCar = -1;
    if (pl.state != Player::RIDE) return;
    // the car whose old roof is under the skater's feet: the one they were on if it still is, else the highest (as
    // skaterGround has them standing), not just the first in the list that overlaps there
    int on = -1;
    float best = -1e9f;
    forEachCarNear(pl.pos, 1, [&](int k) {
        const Car& c = cars[k];
        if (!c.lastPlaced) return;
        const CarModel& m = carModel(c.type);
        float dx = pl.pos.x - c.lastPos.x, dz = pl.pos.z - c.lastPos.z;
        if (dx * dx + dz * dz > sq(m.halfLen + m.halfWid + 1)) return;   // (cheap cull, before building the roof)
        float h = roofBefore(c).at(pl.pos.x, pl.pos.z);
        if (h < -1e8f || fabsf(pl.pos.y - h) >= 0.15f) return;
        if (k == was) h += 1e3f;
        if (h > best) { best = h; on = k; }
    });
    rideCar = on;
    if (on < 0) return;
    const Car& c = cars[on];
    float dyaw = wrapPi(c.yaw - c.lastYaw);
    Vector3 d = Vector3Subtract(c.pos, c.lastPos);
    if (!c.placed || fabsf(dyaw) > 0.5f || d.x * d.x + d.z * d.z > 6 * 6) return;   // (jumped, not driven)
    VehicleTop r0 = roofBefore(c), r1 = roofOf(c);
    float dx = pl.pos.x - r0.x, dz = pl.pos.z - r0.z;
    float lx = dx * r0.fx + dz * r0.fz, lz = -dx * r0.fz + dz * r0.fx;
    if (was != on) pl.speed -= (d.x * cosf(pl.yaw) + d.z * sinf(pl.yaw)) / std::max(dt, 1e-4f);   // just landed
    pl.pos.x = r1.x + lx * r1.fx - lz * r1.fz;
    pl.pos.z = r1.z + lx * r1.fz + lz * r1.fx;
    pl.pos.y += (r1.y + lx * r1.slope + lz * r1.rSlope) - (r0.y + lx * r0.slope + lz * r0.rSlope);
    pl.yaw = wrapPi(pl.yaw + dyaw);
}

const char* Traffic::vehicleLabel(int type) {
    switch (type) {
    case CT_TAXI: return "Taxi";
    case CT_BUS: return "Muni Bus";
    case CT_CABLECAR: return "Cable Car";
    case CT_STREETCAR:
    case CT_LRV: return "Streetcar";
    case CT_PEDALBUS: return "Pedal Bus";
    default: return "Car";
    }
}

SkitchTarget Traffic::findSkitchTarget(Vector3 pos, float yaw, int ignoreCar) const {
    SkitchTarget best;
    float bestScore = 1e9f;
    float py0 = cosf(yaw), py1 = sinf(yaw);
    forEachCarNear(pos, 1, [&](int k) {
        if (k == ignoreCar) return;
        const Car& c = cars[k];
        if (!c.placed || c.speed < 2.0f) return;
        const CarModel& m = carModel(c.type);
        float dx = pos.x - c.pos.x, dz = pos.z - c.pos.z;
        float maxR = m.halfLen + 4.8f;
        if (dx * dx + dz * dz > maxR * maxR) return;
        float cf = cosf(c.yaw), sf = sinf(c.yaw);
        float align = py0 * cf + py1 * sf;
        if (align < 0.25f) return;   // roughly facing the vehicle's travel direction
        float lx = dx * cf + dz * sf;
        float lz = -dx * sf + dz * cf;
        float behind = -m.halfLen - lx;   // 0 at rear bumper, positive behind it
        if (behind < -0.5f || behind > 4.0f) return;
        if (fabsf(lz) > m.halfWid + 1.4f) return;
        float expY = c.pos.y - sinf(c.pitch) * (m.halfLen + std::max(behind, 0.f));
        if (fabsf(pos.y - expY) > 2.2f) return;
        float score = sq(behind - 0.9f) + sq(lz) * 1.5f;
        if (score < bestScore) {
            bestScore = score;
            best.carIdx = k;
            best.bumperPos = {c.pos.x - cf * m.halfLen, expY, c.pos.z - sf * m.halfLen};
            best.yaw = c.yaw;
            best.pitch = c.pitch;
            best.speed = c.speed;
            best.halfWid = m.halfWid;
            best.label = vehicleLabel(c.type);
        }
    });
    return best;
}

bool Traffic::skitchPose(int carIdx, float latFrac, World& w, Vector3& outPos, Vector3& outHandPos, float& outYaw, float& outPitch, float& outSpeed) const {
    if (carIdx < 0 || carIdx >= (int)cars.size()) return false;
    const Car& c = cars[carIdx];
    if (!c.placed || c.speed < 0.8f) return false;
    if (c.lastPlaced) {
        float dyaw = wrapPi(c.yaw - c.lastYaw);
        if (fabsf(dyaw) > 0.7f || sq(c.pos.x - c.lastPos.x) + sq(c.pos.z - c.lastPos.z) > 6 * 6) return false;
    }
    const CarModel& m = carModel(c.type);
    float cf = cosf(c.yaw), sf = sinf(c.yaw), cp = cosf(c.pitch), sp = sinf(c.pitch);
    float cr = cosf(c.roll), sr = sinf(c.roll);
    Vector3 f3 = {cf * cp, sp, sf * cp};
    Vector3 u0 = {-cf * sp, cp, -sf * sp};
    Vector3 r0 = {-sf, 0, cf};
    Vector3 up3 = Vector3Add(Vector3Scale(u0, cr), Vector3Scale(r0, sr));
    Vector3 rt3 = Vector3Add(Vector3Scale(u0, -sr), Vector3Scale(r0, cr));
    float lat = clampf(latFrac, -1.f, 1.f) * m.halfWid * 0.75f;
    float back = m.halfLen + 0.90f;
    float px = c.pos.x - cf * back + r0.x * lat;
    float pz = c.pos.z - sf * back + r0.z * lat;
    float expY = c.pos.y - sp * back + rt3.y * lat;
    float g = w.skaterGround(px, pz, expY + 0.6f);
    float py = fabsf(g - expY) < 0.65f ? g : expY;
    outPos = {px, py, pz};
    if (w.collide(outPos, 0.30f, outPos.y, 1.7f, nullptr)) {
        float g2 = w.skaterGround(outPos.x, outPos.z, expY + 0.6f);
        outPos.y = fabsf(g2 - expY) < 0.65f ? g2 : expY;
    }
    float bh = (c.type == CT_SEDAN || c.type == CT_TAXI) ? 0.68f : (c.type == CT_SUV || c.type == CT_VAN) ? 0.85f : 0.98f;
    outHandPos = Vector3Add(Vector3Add(c.pos, Vector3Scale(f3, -(m.halfLen + 0.02f))),
                            Vector3Add(Vector3Scale(up3, bh), Vector3Scale(rt3, lat * 0.72f)));
    outYaw = c.yaw;
    outPitch = c.pitch;
    outSpeed = c.speed;
    return true;
}

bool Traffic::trySkitch(const Input& in, World& w, Player& pl) {
    if (pl.state != Player::RIDE) return false;
    if (pl.ev.skitchRelease || pl.skitch.cooldown > 0.f) return false;
    if (!in.skitchPressed && !in.skitch) return false;
    int ignore = pl.skitch.graceT > 0.f ? pl.skitch.lastCar : -1;
    SkitchTarget st = findSkitchTarget(pl.pos, pl.yaw, ignore);
    if (!st.valid()) return false;
    Vector3 pos{}, handPos{};
    float yaw = 0, pitch = 0, spd = 0;
    if (!skitchPose(st.carIdx, 0.f, w, pos, handPos, yaw, pitch, spd)) return false;
    pl.beginSkitch(st.carIdx, pos, handPos, yaw, pitch, spd, st.label, in.skitchPressed);
    return true;
}

void Traffic::carrySkitch(Player& pl, World& w) {
    if (pl.state != Player::SKITCH) return;
    Vector3 pos{}, handPos{};
    float yaw = 0, pitch = 0, spd = 0;
    bool ok = skitchPose(pl.skitch.car, pl.skitch.weave, w, pos, handPos, yaw, pitch, spd);
    pl.syncSkitchPose(pos, handPos, yaw, pitch, spd, ok, w);
}

void Traffic::interact(Player& pl) {
    evCrash = false;
    if (pl.state == Player::BAIL) return;
    for (auto& t : trains) {
        for (int k = 0; k < 5; k++) {
            float sc = t.s - t.dir * (k * 25.8f + 12.9f);
            Vector2 d;
            Vector3 c = trainWorld->trackPoint(sc, 2.4f * t.dir, &d);
            float dx = pl.pos.x - c.x, dz = pl.pos.z - c.z;
            if (dx * dx + dz * dz > 400) continue;
            float lx = dx * d.x + dz * d.y, lz = -dx * d.y + dz * d.x;
            if (fabsf(lx) > 13.3f || fabsf(lz) > 1.95f || pl.pos.y > c.y + 5.2f) continue;
            if (t.v > 1) { pl.bail("Hit by Caltrain!"); evHonk = true; evCrash = true; return; }
            float push = 1.95f - fabsf(lz), sgn = lz > 0 ? 1.f : -1.f;
            pl.pos.x += -d.y * push * sgn; pl.pos.z += d.x * push * sgn;
            pl.speed *= 0.5f;
        }
    }
    if (forEachCarNearUntil(pl.pos, 1, [&](int ci) -> bool {
        Car& c = cars[ci];
        if (pl.state == Player::SKITCH && ci == pl.skitch.car) return false;
        float dx = pl.pos.x - c.pos.x, dz = pl.pos.z - c.pos.z;
        const CarModel& m = carModel(c.type);
        if (dx * dx + dz * dz > sq(m.halfLen + m.halfWid + 1)) return false;   // the whole body, corners too (an LRV is 22 m long)
        float f0 = cosf(c.yaw), f1 = sinf(c.yaw);
        float lx = dx * f0 + dz * f1, lz = -dx * f1 + dz * f0;
        float px = m.halfLen + 0.35f - fabsf(lx), pz = m.halfWid + 0.35f - fabsf(lz);
        if (px <= 0 || pz <= 0) return false;
        if (pl.skitch.graceT > 0.f && ci == pl.skitch.lastCar) {
            pl.skitch.graceT = std::max(pl.skitch.graceT, 0.15f);   // keep grace alive until clear of the released vehicle
            return false;
        }
        // on (or over) the roof: riding on top, not into the side. The roof is ground for the skater (see
        // World::skaterGround), so a drop onto it lands there rather than sinking into the body
        VehicleTop roof = roofOf(c);
        float roofH = roof.y + clampf(lx, -roof.halfLen, roof.halfLen) * roof.slope
                            + clampf(lz, -roof.halfWid, roof.halfWid) * roof.rSlope;
        if (pl.pos.y > roofH - 0.2f || pl.pos.y < c.pos.y - 1.5f) return false;
        Vector2 pv = pl.state == Player::AIR ? Vector2{pl.vel.x, pl.vel.z} : Vector2{cosf(pl.yaw) * pl.speed, sinf(pl.yaw) * pl.speed};
        Vector2 cv = {f0 * c.speed, f1 * c.speed};
        float rel = Vector2Length(Vector2Subtract(pv, cv));
        if (rel > 4.5f || c.speed > 4) {
            pl.bail(c.type == CT_CABLECAR ? "Hit by a cable car!" : c.type == CT_BUS ? "Hit by a Muni bus!" : c.type == CT_PEDALBUS ? "Hit by a pedal bus!" : c.type == CT_LRV ? "Hit by a Muni streetcar!" : "Hit by a car!");
            c.stopT = 3;
            c.speed = 0;
            evHonk = true;
            evCrash = true;
            return true;
        }
        // slow bump: push out
        if (px < pz) { float s = lx > 0 ? 1.f : -1.f; pl.pos.x += f0 * px * s; pl.pos.z += f1 * px * s; }
        else { float s = lz > 0 ? 1.f : -1.f; pl.pos.x += -f1 * pz * s; pl.pos.z += f0 * pz * s; }
        pl.speed *= 0.5f;
        return false;
    })) return;
    if (pl.hspeed() < 2.0f) return;
    forEachPedNearUntil(pl.pos, 1, [&](Ped& p) -> bool {
        if (p.knock > 0 || p.evade == EV_DIVE || p.evY > 0.25f) return false;   // mid-leap or sprawled: already out of the way
        float dx = pl.pos.x - p.pos.x, dz = pl.pos.z - p.pos.z;
        if (dx * dx + dz * dz > 0.55f * 0.55f || fabsf(pl.pos.y - p.pos.y) > 1.4f) return false;
        p.knock = 4.0f;
        if (pl.hspeed() > 7.5f) pl.bail("Ran into a pedestrian");
        else { pl.speed *= 0.4f; pl.vel = Vector3Scale(pl.vel, 0.4f); pl.say("Sorry!", {255, 160, 120, 255}, "Watch where you're rolling"); }
        return true;
    });
}
