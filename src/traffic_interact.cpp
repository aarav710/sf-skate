// Traffic skater interactions: vehicle roofs, skitching, collisions, and vehicle/ped/train rendering.
#include "traffic_internal.h"
#include "instance.h"
#include "models.h"
#include "surface_fx.h"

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
    auto visitCar = [&](const Car& c) {
        if (!c.placed) return;
        const CarModel& m = carModel(c.type);
        if (sq(c.pos.x - at.x) + sq(c.pos.z - at.z) > sq(40 + m.halfLen)) return;   // the skater covers < 1 m a frame
        w.vehicleTops.push_back(roofOf(c));
    };
    if (carHashReady && (int)carHead.size() == CAR_HASH_SIZE && carNext.size() == cars.size()) {
        int cx0 = (int)floorf(at.x / CAR_HASH_CELL), cz0 = (int)floorf(at.z / CAR_HASH_CELL);
        for (int dz = -2; dz <= 2; dz++)
            for (int dx = -2; dx <= 2; dx++) {
                uint32_t key = trafficCellKey(cx0 + dx, cz0 + dz);
                for (int k = carHead[carHashBucket(cx0 + dx, cz0 + dz)]; k >= 0; k = carNext[k])
                    if (carCellKey[k] == key) visitCar(cars[k]);
            }
    } else {
        for (const Car& c : cars) visitCar(c);
    }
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
    auto checkCar = [&](int k) {
        const Car& c = cars[k];
        if (!c.lastPlaced) return;
        const CarModel& m = carModel(c.type);
        float dx = pl.pos.x - c.lastPos.x, dz = pl.pos.z - c.lastPos.z;
        if (dx * dx + dz * dz > sq(m.halfLen + m.halfWid + 1)) return;   // (cheap cull, before building the roof)
        float h = roofBefore(c).at(pl.pos.x, pl.pos.z);
        if (h < -1e8f || fabsf(pl.pos.y - h) >= 0.15f) return;
        if (k == was) h += 1e3f;
        if (h > best) { best = h; on = k; }
    };
    if (carHashReady && (int)carHead.size() == CAR_HASH_SIZE && carNext.size() == cars.size()) {
        int cx0 = (int)floorf(pl.pos.x / CAR_HASH_CELL), cz0 = (int)floorf(pl.pos.z / CAR_HASH_CELL);
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                uint32_t key = trafficCellKey(cx0 + dx, cz0 + dz);
                for (int k = carHead[carHashBucket(cx0 + dx, cz0 + dz)]; k >= 0; k = carNext[k])
                    if (carCellKey[k] == key) checkCar(k);
            }
    } else {
        for (int k = 0; k < (int)cars.size(); k++) checkCar(k);
    }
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
    auto checkCar = [&](int k) {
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
    };
    if (carHashReady && (int)carHead.size() == CAR_HASH_SIZE && carNext.size() == cars.size()) {
        int cx0 = (int)floorf(pos.x / CAR_HASH_CELL), cz0 = (int)floorf(pos.z / CAR_HASH_CELL);
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                uint32_t key = trafficCellKey(cx0 + dx, cz0 + dz);
                for (int k = carHead[carHashBucket(cx0 + dx, cz0 + dz)]; k >= 0; k = carNext[k])
                    if (carCellKey[k] == key) checkCar(k);
            }
    } else {
        for (int k = 0; k < (int)cars.size(); k++) checkCar(k);
    }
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
    auto hitCar = [&](int ci) -> bool {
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
    };
    if (carHashReady && (int)carHead.size() == CAR_HASH_SIZE && carNext.size() == cars.size()) {
        int cx0 = (int)floorf(pl.pos.x / CAR_HASH_CELL), cz0 = (int)floorf(pl.pos.z / CAR_HASH_CELL);
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                uint32_t key = trafficCellKey(cx0 + dx, cz0 + dz);
                for (int ci = carHead[carHashBucket(cx0 + dx, cz0 + dz)]; ci >= 0; ci = carNext[ci])
                    if (carCellKey[ci] == key && hitCar(ci)) return;
            }
    } else {
        for (int ci = 0; ci < (int)cars.size(); ci++)
            if (hitCar(ci)) return;
    }
    if (pl.hspeed() < 2.0f) return;
    auto hitPed = [&](Ped& p) -> bool {
        if (p.knock > 0 || p.evade == EV_DIVE || p.evY > 0.25f) return false;   // mid-leap or sprawled: already out of the way
        float dx = pl.pos.x - p.pos.x, dz = pl.pos.z - p.pos.z;
        if (dx * dx + dz * dz > 0.55f * 0.55f || fabsf(pl.pos.y - p.pos.y) > 1.4f) return false;
        p.knock = 4.0f;
        if (pl.hspeed() > 7.5f) pl.bail("Ran into a pedestrian");
        else { pl.speed *= 0.4f; pl.vel = Vector3Scale(pl.vel, 0.4f); pl.say("Sorry!", {255, 160, 120, 255}, "Watch where you're rolling"); }
        return true;
    };
    if (pedHashReady && (int)pedHead.size() == PED_HASH_SIZE && pedNext.size() == peds.size() &&
        sq(pl.pos.x - pedHashCenter.x) + sq(pl.pos.z - pedHashCenter.z) < 440.f * 440.f) {
        int cx0 = (int)floorf(pl.pos.x / PED_HASH_CELL), cz0 = (int)floorf(pl.pos.z / PED_HASH_CELL);
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                uint32_t key = trafficCellKey(cx0 + dx, cz0 + dz);
                for (int pi = pedHead[pedHashBucket(cx0 + dx, cz0 + dz)]; pi >= 0; pi = pedNext[pi])
                    if (pedCellKey[pi] == key && hitPed(peds[pi])) return;
            }
    } else {
        for (auto& p : peds)
            if (hitPed(p)) return;
    }
}

// The people, pets and riders below draw through inst:: (instance.h): every box, sphere and cylinder is queued as an
// instance and the whole pass is drawn at once by inst::flush (in main), instead of vertex by vertex.

// The riders of a pedal bus: ten on stools facing the bar, pedalling, and a driver steering up front.
static void drawPedalRiders(const Car& c, int seed) {
    static const Color SKIN[] = {{240, 205, 175, 255}, {214, 170, 134, 255}, {170, 120, 85, 255}, {120, 80, 55, 255}};
    static const Color SHIRT[] = {{200, 50, 50, 255}, {40, 90, 170, 255}, {240, 240, 235, 255}, {240, 200, 60, 255}, {60, 140, 90, 255},
                                  {150, 80, 160, 255}, {230, 120, 40, 255}, {30, 30, 35, 255}};
    Color pants = {50, 56, 80, 255}, shoe = {35, 35, 38, 255};
    inst::push();
    inst::translate(c.pos.x, c.pos.y, c.pos.z);
    inst::rotate(-c.yaw * RAD2DEG, 0, 1, 0);
    inst::rotate(c.pitch * RAD2DEG, 0, 0, 1);
    if (c.roll != 0.f) inst::rotate(c.roll * RAD2DEG, 1, 0, 0);
    auto limb = [](Vector3 a, Vector3 b, float r, Color k) { inst::cylinder(a, b, r, r * 0.85f, 5, k); };
    for (int k = 0; k < 10; k++) {
        uint32_t h = hashu(seed, k, 5);
        if ((h & 7) == 0) continue;                       // the odd empty stool
        float sx = -2.0f + (k / 2) * 0.9f, sd = (k & 1) ? 1.f : -1.f;   // sd: which side of the bar
        Color skin = SKIN[(h >> 3) % 4], shirt = SHIRT[(h >> 6) % 8];
        float bob = 0.03f * sinf(c.pedal * 2 + k);
        Vector3 hip = {sx, 1.1f + bob, sd * 0.98f};
        Vector3 sh = {sx, 1.62f + bob, sd * 0.88f};      // leaning in toward the bar
        limb(hip, sh, 0.17f, shirt);
        inst::sphere({sx, 1.84f + bob, sd * 0.84f}, 0.12f, 5, 6, skin);
        for (int a = -1; a <= 1; a += 2) {                // forearms on the bar
            Vector3 s = {sx + a * 0.18f, 1.55f + bob, sd * 0.86f}, hand = {sx + a * 0.16f, 1.3f, sd * 0.45f};
            limb(s, hand, 0.045f, shirt);
        }
        // legs on the cranks under the bar, the two pedals half a turn apart
        float ph = c.pedal + (h % 628) * 0.01f;
        for (int f = 0; f < 2; f++) {
            float ang = ph + f * PI;
            Vector3 foot = {sx + (f ? 0.11f : -0.11f), 0.6f + 0.16f * sinf(ang), sd * (0.62f - 0.16f * cosf(ang))};
            Vector3 hp = {hip.x + (f ? 0.1f : -0.1f), hip.y, hip.z};
            Vector3 knee = {(hp.x + foot.x) * 0.5f, (hp.y + foot.y) * 0.5f + 0.22f, (hp.z + foot.z) * 0.5f - sd * 0.12f};
            limb(hp, knee, 0.075f, pants);
            limb(knee, foot, 0.06f, pants);
            inst::cube(foot, 0.12f, 0.07f, 0.2f, shoe);
        }
    }
    // the driver, steering
    Color ds = {40, 40, 44, 255};
    limb({2.55f, 1.1f, 0}, {2.62f, 1.7f, 0}, 0.17f, ds);
    inst::sphere({2.66f, 1.92f, 0}, 0.12f, 5, 6, SKIN[seed % 4]);
    inst::cube({2.66f, 2.03f, 0}, 0.26f, 0.07f, 0.26f, {200, 40, 40, 255});
    for (int a = -1; a <= 1; a += 2) {
        limb({2.62f, 1.62f, a * 0.2f}, {2.95f, 1.32f, a * 0.3f}, 0.045f, ds);
        limb({2.55f, 1.1f, a * 0.12f}, {2.95f, 0.75f, a * 0.15f}, 0.07f, pants);
    }
    inst::pop();
}

// A dog on a leash, trotting a little ahead of its walker (sitting beside them when they stand still).
static void drawDog(const Ped& p, float now) {
    float s = p.petS, cy = cosf(p.yaw), sy = sinf(p.yaw);
    bool sit = p.mode == 2 || p.knock > 0;
    auto W = [&](float x, float y, float z) { return Vector3{p.pos.x + x * cy - z * sy, p.pos.y + y, p.pos.z + x * sy + z * cy}; };
    Vector3 at = p.dog;   // on the ground there and clear of walls: see dogSpot
    inst::push();
    inst::translate(at.x, at.y, at.z);
    inst::rotate(-p.yaw * RAD2DEG, 0, 1, 0);
    float sw = sit ? 0.f : sinf(p.phase * 1.6f) * 0.55f;
    for (int i = 0; i < 4; i++) {   // legs: diagonal pairs swing together
        float lx = (i & 1) ? 0.24f * s : -0.24f * s, lz = (i & 2) ? 0.09f * s : -0.09f * s;
        float a = ((i == 0 || i == 3) ? sw : -sw) * RAD2DEG;
        inst::push();
        inst::translate(lx, 0.3f * s, lz);
        inst::rotate(sit && lx < 0 ? 70.f : a, 0, 0, 1);
        inst::cube({0, -0.15f * s, 0}, 0.08f * s, 0.3f * s, 0.08f * s, p.petC);
        inst::pop();
    }
    inst::push();
    if (sit) { inst::translate(-0.2f * s, 0, 0); inst::rotate(28, 0, 0, 1); inst::translate(0.2f * s, -0.06f * s, 0); }
    inst::cube({0, 0.42f * s, 0}, 0.66f * s, 0.26f * s, 0.25f * s, p.petC);                 // body
    inst::cube({0.4f * s, 0.6f * s, 0}, 0.24f * s, 0.22f * s, 0.2f * s, p.petC);            // head
    inst::cube({0.56f * s, 0.55f * s, 0}, 0.14f * s, 0.1f * s, 0.12f * s, p.petC2);         // muzzle
    inst::cube({0.63f * s, 0.58f * s, 0}, 0.03f * s, 0.05f * s, 0.06f * s, {20, 20, 20, 255});
    for (int e = -1; e <= 1; e += 2) inst::cube({0.36f * s, 0.73f * s, e * 0.08f * s}, 0.06f * s, 0.12f * s, 0.06f * s, p.petC2);
    float wag = sinf(now * 13.f + p.phase) * 0.12f * s;
    inst::cylinder({-0.32f * s, 0.5f * s, 0}, {-0.48f * s, 0.72f * s, wag}, 0.035f * s, 0.02f * s, 4, p.petC);   // tail
    inst::pop();
    inst::pop();
    // the leash, from the walker's hand to the collar, sagging a little
    float ps = p.scale;
    Vector3 hand = W(0.12f * ps, 0.86f * ps, 0.27f * ps);
    Vector3 collar = {at.x + 0.3f * s * cy, at.y + (sit ? 0.62f : 0.6f) * s, at.z + 0.3f * s * sy};
    Vector3 mid = Vector3Lerp(hand, collar, 0.5f);
    mid.y -= 0.12f;
    DrawLine3D(hand, mid, {150, 30, 40, 255});
    DrawLine3D(mid, collar, {150, 30, 40, 255});
}

static void drawCat(const Cat& c) {
    inst::push();
    inst::translate(c.pos.x, c.pos.y, c.pos.z);
    inst::rotate(-c.yaw * RAD2DEG, 0, 1, 0);
    Color pink = {220, 150, 150, 255};
    float swish = sinf(c.t * 2.3f) * 0.08f;
    if (c.pose == 2) {   // running flat out, tail up
        float sw = sinf(c.t * 22.f) * 0.7f;
        for (int i = 0; i < 4; i++) {
            float lx = (i & 1) ? 0.14f : -0.14f, lz = (i & 2) ? 0.05f : -0.05f;
            inst::push();
            inst::translate(lx, 0.17f, lz);
            inst::rotate((lx > 0 ? sw : -sw) * RAD2DEG, 0, 0, 1);
            inst::cube({0, -0.08f, 0}, 0.05f, 0.17f, 0.05f, c.c);
            inst::pop();
        }
        inst::cube({0, 0.2f, 0}, 0.42f, 0.13f, 0.13f, c.c);
        inst::cube({0.02f, 0.25f, 0}, 0.2f, 0.04f, 0.12f, c.patch);
        inst::cube({0.27f, 0.25f, 0}, 0.14f, 0.12f, 0.13f, c.c);
        inst::cylinder({-0.2f, 0.24f, 0}, {-0.34f, 0.44f, swish}, 0.022f, 0.016f, 4, c.c);
        for (int e = -1; e <= 1; e += 2) inst::cube({0.27f, 0.33f, e * 0.04f}, 0.03f, 0.05f, 0.03f, c.c);
    } else if (c.pose == 1) {   // loafing: a compact lump with the paws tucked in
        inst::cube({0, 0.08f, 0}, 0.34f, 0.15f, 0.2f, c.c);
        inst::cube({-0.03f, 0.15f, 0}, 0.2f, 0.04f, 0.18f, c.patch);
        inst::cube({0.18f, 0.16f, 0}, 0.13f, 0.12f, 0.13f, c.c);
        for (int e = -1; e <= 1; e += 2) inst::cube({0.18f, 0.24f, e * 0.04f}, 0.03f, 0.05f, 0.03f, c.c);
        inst::cylinder({-0.16f, 0.03f, 0.06f}, {0.05f, 0.03f, 0.14f + swish * 0.3f}, 0.02f, 0.016f, 4, c.c);
    } else {   // sitting up, now and then dipping its head to groom
        float groom = fmaxf(0.f, sinf(c.t * 0.7f)) > 0.8f ? sinf(c.t * 9.f) * 0.03f - 0.06f : 0.f;
        inst::push();
        inst::rotate(35, 0, 0, 1);
        inst::cube({0, 0.14f, 0}, 0.3f, 0.15f, 0.16f, c.c);
        inst::cube({0, 0.2f, 0}, 0.2f, 0.04f, 0.15f, c.patch);
        inst::pop();
        inst::cube({0.08f, 0.04f, 0}, 0.05f, 0.08f, 0.12f, c.c);                         // front paws
        inst::cube({0.1f, 0.33f + groom, 0}, 0.14f, 0.13f, 0.14f, c.c);                  // head
        for (int e = -1; e <= 1; e += 2) {
            inst::cube({0.1f, 0.42f + groom, e * 0.045f}, 0.03f, 0.06f, 0.03f, c.c);     // ears
            inst::cube({0.11f, 0.42f + groom, e * 0.045f}, 0.01f, 0.03f, 0.015f, pink);
        }
        inst::cylinder({-0.12f, 0.02f, 0}, {-0.22f, 0.02f, 0.14f + swish}, 0.022f, 0.016f, 4, c.c);   // tail round the feet
    }
    inst::pop();
}

// A pedestrian in three levels of detail. Up close: jointed arms and legs, a round head with a hair style, shoulders,
// whatever they carry, and when standing a little idle routine (waiting, chatting, on a call, arms folded).
// Further out the same figure in plain boxes, and far away just a handful of them.
static void drawPerson(const Ped& p, float dist2, float now) {
    inst::push();
    inst::translate(p.pos.x, p.pos.y, p.pos.z);
    inst::rotate(-p.yaw * RAD2DEG, 0, 1, 0);
    if (p.knock > 0) {
        inst::translate(0, 0.15f, 0);
        inst::rotate(-85.f * clampf((4.0f - p.knock) / 0.3f, 0, 1), 0, 0, 1);
    } else if (p.evTilt > 0) {   // diving out of the way: pitching forward to land flat, then pushing back up
        inst::translate(0, 0.15f * p.evTilt, 0);
        inst::rotate(-88.f * p.evTilt, 0, 0, 1);
    }
    float s = p.scale;
    bool seated = p.mode == 3 && p.knock <= 0;
    if (seated) {
        if (p.grass) {   // a picnic blanket on the lawn
            static const Color BLANKET[] = {{196, 58, 52, 255}, {52, 96, 168, 255}, {226, 186, 64, 255}, {70, 140, 96, 255}, {236, 232, 220, 255}};
            Color bc = BLANKET[(int)(p.phase * 10.f) % 5];
            inst::cube({0.3f, 0.015f, 0}, 1.7f, 0.03f, 1.25f, bc);
            if (dist2 < 35 * 35) inst::cube({0.3f, 0.032f, 0}, 1.7f, 0.004f, 0.18f, scaleC(bc, 0.75f));   // a stripe across it
        }
        inst::translate(0, (p.grass ? 0.12f : 0.06f) - 0.92f * s, 0);   // drop the hips (0.92 m up when standing) onto the seat
    }
    inst::scale(s, s, s);
    Color shoe = {40, 40, 40, 255};
    bool standing = p.knock > 0 || p.gait < 0.35f;   // walking whenever they're actually on the move
    float stride = clampf(p.gait / 1.3f, 0.7f, 1.6f);  // a brisk step out of the way takes longer strides
    bool hop = p.evade == EV_HOP, dive = p.evade == EV_DIVE, inAir = (hop || dive) && p.evT < p.evMove;
    bool laptop = p.carry == CARRY_LAPTOP && p.knock <= 0;
    float sh = 0.19f * p.build;   // shoulder half-width
    if (dist2 > 110 * 110) {      // far away: legs, body, head
        float sw = standing ? 0.f : sinf(p.phase) * 0.5f;
        for (int side = -1; side <= 1; side += 2) {
            if (seated) {   // thighs forward along the seat, shins down (bench) or out along the lawn
                inst::cube({0.22f, 0.92f, side * 0.1f}, 0.45f, 0.15f, 0.15f, p.pants);
                if (p.grass) inst::cube({0.66f, 0.9f, side * 0.1f}, 0.45f, 0.13f, 0.13f, p.pants);
                else inst::cube({0.44f, 0.7f, side * 0.1f}, 0.15f, 0.45f, 0.15f, p.pants);
                continue;
            }
            inst::push();
            inst::translate(0, 0.9f, side * 0.1f);
            inst::rotate(sw * side * RAD2DEG, 0, 0, 1);
            inst::cube({0, -0.45f, 0}, 0.15f, 0.9f, 0.15f, p.pants);
            inst::pop();
        }
        inst::cube({0, 1.2f, 0}, 0.24f, 0.56f, sh * 2 + 0.06f, p.shirt);
        inst::cube({0, 1.66f, 0}, 0.2f, 0.26f, 0.19f, p.hairStyle == HAIR_BALD ? p.skin : p.hair);
        inst::pop();
        return;
    }
    bool close = dist2 < 35 * 35;
    float t = now * 1.0f + p.phase * 3.1f;
    // pose: arm swing / out / elbow per side (-1 left, +1 right), head yaw and pitch, body sway
    float swing[2], out[2] = {0.06f, 0.06f}, elbow[2], headYaw = 0, headPitch = 0, sway = 0, bob = 0;
    bool phoneHand = false, phoneEar = false;
    if (!standing) {
        for (int k = 0; k < 2; k++) {
            float sd = k ? 1.f : -1.f;
            swing[k] = -sinf(p.phase) * 0.42f * sd * stride;
            elbow[k] = 0.25f + 0.2f * std::max(0.f, swing[k]);
        }
        bob = fabsf(sinf(p.phase)) * 0.035f;
        if (p.carry == CARRY_PHONE) { swing[1] = 0.45f; elbow[1] = 1.45f; out[1] = 0.12f; headPitch = 0.35f; phoneHand = true; }
        if (p.carry == CARRY_SHOPPING) { swing[1] *= 0.35f; elbow[1] = 0.1f; }
        if (laptop) {   // walking along with the laptop open in both hands, eyes on the screen
            swing[0] = swing[1] = 0.35f; elbow[0] = elbow[1] = 1.0f; out[0] = out[1] = -0.15f; headPitch = 0.4f;
        }
    } else {
        for (int k = 0; k < 2; k++) { swing[k] = 0.04f; elbow[k] = 0.12f; }
        int idle = p.knock > 0 ? -1 : (p.carry == CARRY_PHONE && p.idle == IDLE_WAIT ? (int)IDLE_ARMS : p.idle);
        sway = sinf(t * 0.55f) * 0.025f;
        if (idle == IDLE_WAIT) {            // looking up the street now and then, shifting weight
            headYaw = sinf(t * 0.35f) * 0.6f * smooth01(0.2f, 0.7f, fabsf(sinf(t * 0.17f)));
        } else if (idle == IDLE_CHAT) {     // talking with their hands, nodding along
            swing[1] = 0.35f + 0.25f * sinf(t * 1.9f);
            elbow[1] = 1.1f + 0.45f * sinf(t * 2.7f);
            out[1] = 0.2f;
            swing[0] = 0.2f; elbow[0] = 1.0f; out[0] = 0.5f;   // other hand on the hip
            headPitch = sinf(t * 2.3f) * 0.08f;
            headYaw = sinf(t * 0.5f) * 0.25f;
        } else if (idle == IDLE_CALL) {     // phone to the ear, pacing a little
            swing[1] = 0.25f; out[1] = 0.35f; elbow[1] = 2.5f;
            headPitch = -0.05f; headYaw = sinf(t * 0.4f) * 0.3f;
            phoneEar = true;
        } else if (idle == IDLE_ARMS) {     // arms folded, or both hands on a phone
            swing[0] = swing[1] = 0.5f; elbow[0] = elbow[1] = 1.55f; out[0] = out[1] = -0.32f;
            if (p.carry == CARRY_PHONE) { out[0] = out[1] = -0.2f; headPitch = 0.4f; phoneHand = true; }
        }
        if (laptop) {   // typing away: forearms out over the keyboard, head down, glancing up now and then
            swing[0] = swing[1] = 0.35f; elbow[0] = elbow[1] = 1.0f; out[0] = out[1] = -0.15f;
            elbow[0] += 0.05f * sinf(t * 9.f); elbow[1] += 0.05f * sinf(t * 8.f + 1.f);
            headPitch = 0.4f - 0.35f * smooth01(0.85f, 0.95f, sinf(t * 0.3f));
            headYaw = 0; phoneHand = phoneEar = false;
        } else if (seated) {
            if (p.carry == CARRY_PHONE) { swing[0] = swing[1] = 0.5f; elbow[0] = elbow[1] = 1.55f; out[0] = out[1] = -0.2f; headPitch = 0.4f; phoneHand = true; phoneEar = false; }
            else { swing[0] = swing[1] = 0.45f; elbow[0] = elbow[1] = 0.5f; out[0] = out[1] = 0.f; headPitch = 0.05f; }   // hands on the knees, watching the world go by
        }
    }
    // hop and dive poses: arms flung up and legs tucked in the air, a crouch on landing; arms out ahead in a dive
    if (hop) {
        for (int k = 0; k < 2; k++) {
            if (inAir) { swing[k] = 0.7f; out[k] = 0.75f; elbow[k] = 0.5f; }
            else { swing[k] = 0.35f; out[k] = 0.35f; elbow[k] = 0.4f; }
        }
        headYaw = 0; headPitch = -0.1f; phoneHand = phoneEar = false;
    } else if (dive) {
        float upK = 1.f - p.evTilt;   // 0 flat on the ground, 1 back on their feet
        for (int k = 0; k < 2; k++) {
            swing[k] = lerpf(2.9f, 0.4f, upK); out[k] = 0.15f; elbow[k] = lerpf(0.1f, 0.9f, upK);
        }
        headYaw = 0; headPitch = -0.3f * p.evTilt; phoneHand = phoneEar = false;
    }
    inst::translate(0, bob, sway);
    // legs: thigh and shin, the knee bending as the leg comes through
    for (int k = 0; k < 2; k++) {
        float sd = k ? 1.f : -1.f;
        float lp = p.phase + (k ? 0.f : PI);
        float th = standing ? (k ? 0.03f : -0.02f) : sinf(lp) * 0.42f * stride;
        float knee = standing ? 0.04f : 0.12f + std::max(0.f, cosf(lp)) * 0.55f * stride;
        if (hop) {
            if (inAir) { th = k ? 0.65f : -0.3f; knee = k ? 1.1f : 0.8f; }   // knees tucked up mid-hop
            else { float c = 1.f - smooth01(p.evMove, p.evDur, p.evT); th = 0.55f * c; knee = 1.0f * c; }   // landing crouch
        } else if (dive) {
            float upK = 1.f - p.evTilt;
            th = lerpf(-0.08f, 0.9f, upK * (1 - upK) * 4.f * (p.evT > p.evMove ? 1.f : 0.f));   // a knee comes under as they push up
            knee = lerpf(0.1f, 1.3f, upK * (1 - upK) * 4.f * (p.evT > p.evMove ? 1.f : 0.f));
            if (k == 0) th *= 0.5f;
        }
        if (seated) { th = PI / 2; knee = p.grass ? 0.25f + 0.1f * k : PI / 2 - 0.15f * k; }
        inst::push();
        inst::translate(0, 0.92f, sd * 0.1f);
        inst::rotate(th * RAD2DEG, 0, 0, 1);
        if (close) {
            inst::cylinder({0, 0, 0}, {0, -.45f, 0}, .093f, .093f * .9f, 6, p.pants);
            inst::sphere({0, -.45f, 0}, .082f, 4, 6, p.pants);
        } else inst::cube({0, -0.22f, 0}, 0.16f, 0.46f, 0.16f, p.pants);
        inst::translate(0, -0.45f, 0);
        inst::rotate(-knee * RAD2DEG, 0, 0, 1);
        if (close) {
            inst::cylinder({0, 0, 0}, {0, -.42f, 0}, .074f, .074f * .9f, 6, p.pants);
            inst::cube({.05f, -.46f, 0}, .265f, .020f, .125f, {173, 168, 154, 255});
        } else inst::cube({0, -0.21f, 0}, 0.13f, 0.43f, 0.13f, p.pants);
        inst::cube({0.05f, -0.43f, 0}, 0.26f, 0.08f, 0.12f, shoe);
        inst::pop();
    }
    // hips, waist, chest and rounded shoulders
    inst::cube({0, 0.96f, 0}, 0.21f, 0.16f, 0.3f, p.pants);
    inst::cube({0, 1.1f, 0}, 0.2f, 0.2f, 0.32f + 0.02f * p.build, p.shirt);
    inst::cube({0, 1.32f, 0}, 0.24f, 0.28f, sh * 2, p.shirt);
    if (close) {
        inst::zcylinder(1.43f, sh - 0.02f, 0.08f, 6, p.shirt);
        inst::cube({0, 1.025f, 0}, .217f, .033f, .326f + .02f * p.build, scaleC(p.shirt, .68f));
        inst::cylinder({0, 1.45f, 0}, {0, 1.50f, 0}, .093f, .093f * .9f, 6, scaleC(p.shirt, .74f));
    }
    inst::cube({0, 1.5f, 0}, 0.09f, 0.1f, 0.09f, p.skin);   // neck
    // carried things on the body
    if (p.carry == CARRY_BACKPACK) {
        inst::cube({-0.2f, 1.24f, 0}, 0.15f, 0.4f, 0.3f, p.extra);
        if (close) inst::cube({-0.28f, 1.18f, 0}, 0.04f, 0.16f, 0.22f, scaleC(p.extra, 0.8f));
    } else if (p.carry == CARRY_SHOULDER) {
        inst::cube({0.0f, 0.98f, -(sh + 0.05f)}, 0.27f, 0.22f, 0.08f, p.extra);
        if (close) inst::cube({0.0f, 1.25f, -(sh - 0.04f)}, 0.035f, 0.34f, 0.03f, scaleC(p.extra, 0.7f));   // strap
    }
    // arms: upper arm, forearm, hand (and whatever is in it)
    for (int k = 0; k < 2; k++) {
        float sd = k ? 1.f : -1.f;
        inst::push();
        inst::translate(0, 1.43f, sd * (sh + 0.03f));
        inst::rotate(swing[k] * RAD2DEG, 0, 0, 1);
        inst::rotate(-sd * out[k] * RAD2DEG, 1, 0, 0);
        if (close) {
            inst::sphere({0, 0, 0}, .072f, 4, 6, p.shirt);
            inst::cylinder({0, 0, 0}, {0, -.31f, 0}, .067f, .067f * .9f, 6, p.shirt);
        } else inst::cube({0, -0.15f, 0}, 0.1f, 0.3f, 0.1f, p.shirt);
        inst::translate(0, -0.29f, 0);
        inst::rotate(elbow[k] * RAD2DEG, 0, 0, 1);
        if (close) {
            inst::cylinder({0, .025f, 0}, {0, -.26f, 0}, .056f, .056f * .9f, 6, p.shirt);
            inst::cylinder({0, -.23f, 0}, {0, -.263f, 0}, .054f, .054f * .9f, 6, scaleC(p.shirt, .76f));
        } else inst::cube({0, -0.13f, 0}, 0.085f, 0.26f, 0.085f, p.shirt);
        inst::cube({0, -0.29f, 0}, 0.075f, 0.09f, 0.06f, p.skin);
        if (k == 1 && (phoneHand || phoneEar)) {
            inst::cube({0.02f, -0.31f, 0}, 0.025f, 0.14f, 0.07f, {25, 25, 28, 255});
            if (close) inst::cube({0.035f, -0.31f, 0}, 0.006f, 0.12f, 0.06f, {150, 190, 255, M_EMISSIVE});   // the screen
        }
        if (k == 1 && p.carry == CARRY_SHOPPING) {
            inst::rotate(-(swing[k] + elbow[k]) * RAD2DEG, 0, 0, 1);   // the bag hangs straight down
            inst::cube({0, -0.5f, 0}, 0.3f, 0.32f, 0.12f, p.extra);
            if (close) inst::cube({0, -0.32f, 0}, 0.02f, 0.06f, 0.1f, scaleC(p.extra, 0.6f));
        }
        inst::pop();
    }
    if (laptop) {   // the laptop: open on the lap, or held out in front, the screen glowing toward its owner
        float by = seated ? 1.01f : 1.06f;
        Color shell = (int)(p.phase * 7.f) % 3 ? Color{176, 178, 184, 255} : Color{46, 48, 54, 255};
        inst::cube({0.37f, by, 0}, 0.24f, 0.02f, 0.33f, shell);
        inst::push();
        inst::translate(0.49f, by + 0.01f, 0);
        inst::rotate(-14.f, 0, 0, 1);   // the screen tipped back a little
        inst::cube({0, 0.11f, 0}, 0.014f, 0.22f, 0.33f, shell);
        if (close) inst::cube({-0.009f, 0.11f, 0}, 0.004f, 0.19f, 0.29f, {170, 200, 245, M_EMISSIVE});
        inst::pop();
    }
    // head and hair
    inst::push();
    inst::translate(0, 1.56f, 0);
    inst::rotate(headYaw * RAD2DEG, 0, 1, 0);
    inst::rotate(-headPitch * RAD2DEG, 0, 0, 1);
    Vector3 hc = {0.01f, 0.13f, 0};
    Color hair = p.hairStyle == HAIR_CAP ? p.extra : p.hair;
    if (close) {
        inst::push();
        inst::translate(hc.x, hc.y, hc.z);
        inst::scale(1.f, 1.16f, 0.95f);
        inst::sphere({0, 0, 0}, 0.11f, 5, 8, p.skin);
        inst::pop();
        Color eye = {30, 26, 24, 255};
        for (int e = -1; e <= 1; e += 2) inst::cube({hc.x + 0.1f, hc.y + 0.015f, e * 0.038f}, 0.012f, 0.018f, 0.022f, eye);
        inst::cube({hc.x + 0.112f, hc.y - 0.015f, 0}, 0.02f, 0.035f, 0.025f, scaleC(p.skin, 0.92f));   // nose
        if (p.hairStyle != HAIR_BALD) {   // a cap of hair over the crown and the back of the head
            inst::push();
            float big = p.hairStyle == HAIR_CURLY ? 1.22f : 1.f;
            inst::translate(hc.x - 0.014f, hc.y + 0.045f, 0);
            inst::scale(1.03f * big, (p.hairStyle == HAIR_CAP ? 0.55f : 0.66f) * big, 1.03f * big);
            inst::sphere({0, 0, 0}, 0.118f, 4, 8, hair);
            inst::pop();
        }
    } else {
        inst::cube({hc.x, hc.y, 0}, 0.2f, 0.25f, 0.19f, p.skin);
        if (p.hairStyle != HAIR_BALD) inst::cube({hc.x - 0.015f, hc.y + 0.11f, 0}, 0.23f, 0.06f, 0.22f, hair);
    }
    switch (p.hairStyle) {
    case HAIR_SHORT: if (!close) inst::cube({hc.x - 0.1f, hc.y + 0.03f, 0}, 0.04f, 0.15f, 0.2f, hair); break;
    case HAIR_LONG:
        inst::cube({hc.x - 0.09f, hc.y - 0.09f, 0}, 0.07f, 0.32f, 0.21f, hair);
        if (close) for (int e = -1; e <= 1; e += 2) inst::cube({hc.x - 0.02f, hc.y - 0.06f, e * 0.1f}, 0.12f, 0.24f, 0.03f, hair);
        break;
    case HAIR_BUN:
        if (close) inst::sphere({hc.x - 0.1f, hc.y + 0.08f, 0}, 0.055f, 4, 6, hair);
        else inst::cube({hc.x - 0.11f, hc.y + 0.07f, 0}, 0.08f, 0.08f, 0.08f, hair);
        break;
    case HAIR_CAP: inst::cube({hc.x + 0.12f, hc.y + 0.065f, 0}, 0.12f, 0.018f, 0.17f, scaleC(p.extra, 0.8f)); break;   // the brim
    case HAIR_CURLY: if (!close) inst::cube({hc.x - 0.02f, hc.y + 0.06f, 0}, 0.26f, 0.16f, 0.26f, hair); break;
    }
    inst::pop();
    inst::pop();
}

// Cable car riders, drawn in the person's own frame (x = the way they face, origin at the feet or the seat).
enum { R_HANG, R_BENCH, R_INSIDE, R_GRIP };
static void drawRider(const Ped& p, int pose, int side, float t) {
    float sc = pose == R_INSIDE ? std::min(p.scale, 1.0f) : p.scale;
    inst::scale(sc, sc, sc);
    Color shoe = {40, 40, 40, 255};
    if (pose == R_HANG || pose == R_GRIP) {
        if (pose == R_HANG) inst::rotate(side * (9 + 3 * sinf(t * 1.7f + p.phase)), 1, 0, 0); // lean out over the street
        for (int k = -1; k <= 1; k += 2) {
            inst::cube({0, 0.46f, k * 0.1f}, 0.15f, 0.88f, 0.15f, p.pants);
            inst::cube({0.05f, 0.04f, k * 0.1f}, 0.24f, 0.07f, 0.13f, shoe);
        }
    } else if (pose == R_BENCH) {
        for (int k = -1; k <= 1; k += 2) {
            inst::cube({0.22f, 0.02f, k * 0.1f}, 0.45f, 0.15f, 0.15f, p.pants);   // thighs
            inst::cube({0.44f, -0.23f, k * 0.1f}, 0.15f, 0.46f, 0.15f, p.pants);  // shins
            inst::cube({0.49f, -0.47f, k * 0.1f}, 0.24f, 0.07f, 0.13f, shoe);
        }
        inst::translate(0, -0.89f, 0);   // same body as standing, from the hips up
    } else inst::translate(0, -0.89f, 0);
    inst::cube({0, 1.18f, 0}, 0.24f, 0.58f, 0.4f, p.shirt);
    inst::cube({0, 1.6f, 0}, 0.2f, 0.24f, 0.2f, p.skin);
    inst::cube({-0.02f, 1.74f, 0}, 0.23f, 0.06f, 0.22f, p.hair);
    for (int k = -1; k <= 1; k += 2) {
        inst::push();
        inst::translate(0, 1.43f, k * 0.25f);
        if (pose == R_HANG && k == -side) inst::rotate(side * 150.f, 1, 0, 0);            // inner hand up on the pole
        else if (pose == R_HANG) inst::rotate(-side * (15 + 10 * sinf(t * 0.9f + p.phase)), 1, 0, 0);
        else if (pose == R_GRIP) inst::rotate(35.f, 0, 0, 1);                               // both hands on the grip lever
        else if (pose == R_BENCH) inst::rotate(25.f, 0, 0, 1);                              // hands in the lap
        inst::cube({0, -0.28f, 0}, 0.11f, 0.58f, 0.11f, p.shirt);
        inst::cube({0, -0.6f, 0}, 0.1f, 0.1f, 0.1f, p.skin);
        inst::pop();
    }
}

// The usual crowd on a cable car: people hanging off the running boards, sitting out on the end benches,
// passengers inside and the gripman at the front. Who is aboard is fixed per car.
static void drawCableRiders(const Car& c, int idx) {
    RNG r(9137 + idx * 7919);
    float t = (float)GetTime();
    inst::push();
    inst::translate(c.pos.x, c.pos.y, c.pos.z);
    inst::rotate(-c.yaw * RAD2DEG, 0, 1, 0);
    inst::rotate(c.pitch * RAD2DEG, 0, 0, 1);
    if (c.roll != 0.f) inst::rotate(c.roll * RAD2DEG, 1, 0, 0);
    auto place = [&](float x, float y, float z, float face, int pose, int side) {
        Ped p; colorPed(p, r);
        inst::push();
        inst::translate(x, y, z);
        inst::rotate(face, 0, 1, 0);
        drawRider(p, pose, side, t);
        inst::pop();
    };
    for (int s = -1; s <= 1; s += 2)
        for (float x : {-3.5f, -2.7f, 2.7f, 3.5f})
            if (r.chance(0.6f)) place(x, 0.66f, s * 1.5f, x > 0 ? 0.f : 180.f, R_HANG, x > 0 ? s : -s);
    for (int s = -1; s <= 1; s += 2)
        for (float x : {-3.85f, -3.15f, 3.15f, 3.85f})
            if (r.chance(0.65f)) place(x, 1.54f, s * 0.3f, -90.f * s, R_BENCH, s);
    for (int s = -1; s <= 1; s += 2)
        for (float x : {-1.5f, -0.75f, 0.f, 0.75f, 1.5f})
            if (r.chance(0.5f)) place(x, 1.65f, s * 0.75f, 90.f * s, R_INSIDE, s);
    place(2.45f, 1.04f, 0, 0, R_GRIP, 0);
    inst::cube({2.85f, 1.45f, 0}, 0.06f, 0.9f, 0.06f, {60, 60, 64, 255});    // grip lever
    inst::pop();
}

void Traffic::drawShadows(Vector3 cam, Texture2D soft, bool cascades) const {
    // Short contact shadows complement the directional cascades. On Low
    // these are the only shadows, so keep the wider draw range.
    const float carRange = cascades ? 52.f : 140.f, pedRange = cascades ? 30.f : 70.f;
    rlSetTexture(soft.id);
    for (auto& c : cars) {
        float d2 = Vector3DistanceSqr(c.pos, cam);
        if (d2 >= sq(carRange)) continue;
        const CarModel& m = carModel(c.type);
        float cy = cosf(c.yaw), sy = sinf(c.yaw);
        Vector3 fwd = Vector3Scale({cy, tanf(c.pitch), sy}, m.halfLen * 1.9f);
        Vector3 right = Vector3Scale({-sy, -tanf(c.roll), cy}, m.halfWid * 2.1f);
        float fade = 1 - smooth01(.5f, 1.f, d2 / sq(carRange));
        softPatch(Vector3Add(c.pos, {0, .105f, 0}), fwd, right, {0, 0, 0, (unsigned char)(fade * (cascades ? 94 : 152))});
    }
    for (auto& p : peds) {
        float d2 = Vector3DistanceSqr(p.pos, cam);
        if (d2 >= sq(pedRange) || p.knock > 0) continue;
        float fade = 1 - smooth01(.5f, 1.f, d2 / sq(pedRange));
        softPatch(Vector3Add(p.pos, {0, .12f, 0}), {.72f, 0, 0}, {0, 0, .72f}, {0, 0, 0, (unsigned char)(90 * fade)});
    }
    rlSetTexture(0);
}

void Traffic::draw(Vector3 cam, Vector3 camFwd, bool nearPass) const {
    for (auto& c : cars) {
        Vector3 d = Vector3Subtract(c.pos, cam);
        float dist2 = d.x * d.x + d.z * d.z;
        if (dist2 > 420 * 420) continue;
        float forward = Vector3DotProduct(d, camFwd);
        if (forward < -15.f || (nearPass && forward > 285.f) || (!nearPass && forward < 235.f)) continue;
        drawCarModel(c.type, c.body, c.pos, c.yaw, c.pitch, c.brakeLight, c.roll, dist2 < 90 * 90,
                     dist2 < 90 * 90 ? c.steering : 0.f, dist2 < 90 * 90 ? c.bodyPitch : 0.f);
        if (c.type == CT_CABLECAR && dist2 < 170 * 170) drawCableRiders(c, (int)(&c - cars.data()));
        if (c.type == CT_PEDALBUS && dist2 < 140 * 140) drawPedalRiders(c, (int)(&c - cars.data()));
    }
    if (!nearPass) return;   // people and pets never reach the far pass (250 m+)
    float now = (float)GetTime();
    for (auto& p : peds) {
        Vector3 d = Vector3Subtract(p.pos, cam);
        float dist2 = d.x * d.x + d.z * d.z;
        if (dist2 > 230 * 230) continue;
        if (Vector3DotProduct(d, camFwd) < -5) continue;
        drawPerson(p, dist2, now);
        if (p.pet && dist2 < 150 * 150) drawDog(p, now);
    }
    for (auto& c : cats) {
        Vector3 d = Vector3Subtract(c.pos, cam);
        if (d.x * d.x + d.z * d.z > 90 * 90 || Vector3DotProduct(d, camFwd) < -3) continue;
        drawCat(c);
    }
}

void Traffic::drawCasters(Vector3 c, float rCars, float rPeds) const {
    for (auto& k : cars) {
        float dist2 = sq(k.pos.x - c.x) + sq(k.pos.z - c.z);
        if (dist2 > rCars * rCars) continue;
        drawCarModel(k.type, k.body, k.pos, k.yaw, k.pitch, 0.f, k.roll, false, k.steering, k.bodyPitch);
        if (k.type == CT_PEDALBUS && dist2 < 60 * 60) drawPedalRiders(k, (int)(&k - cars.data()));
    }
    if (rPeds <= 0) return;
    float now = (float)GetTime();
    for (auto& p : peds) {
        float dist2 = sq(p.pos.x - c.x) + sq(p.pos.z - c.z);
        if (dist2 > rPeds * rPeds) continue;
        drawPerson(p, 1e9f, now);   // the far (cheap) version is plenty for a shadow
        if (p.pet && dist2 < 40 * 40) drawDog(p, now);
    }
}

void Traffic::drawTrain(const World& w, float s, int dir, Vector3 cam, float minDist, float maxDist) {
    float min2 = minDist * minDist, max2 = maxDist * maxDist;
    for (int k = 0; k < 5; k++) {
        float sc = s - dir * (k * 25.8f + 12.9f);
        if (sc < 0 || sc > w.railLen()) continue;
        Vector2 d;
        Vector3 c = w.trackPoint(sc, 2.4f * dir, &d);
        float d2 = Vector3DistanceSqr(c, cam);
        if (d2 > max2 || (minDist > 0.f && d2 < min2)) continue;
        float yaw = atan2f(d.y * dir, d.x * dir);
        float pitch = atan2f((w.railGrade(sc + 10 * dir) - w.railGrade(sc - 10 * dir)), 20);
        bool cab = k == 0 || k == 4;
        if (k == 4) yaw += PI, pitch = -pitch;
        drawCarModel(cab ? CT_CALTRAIN_CAB : CT_CALTRAIN, WHITE, {c.x, c.y + 0.3f, c.z}, yaw, pitch, false);
    }
}

void Traffic::drawSignals(const World& w, Vector3 cam) const {
    static const Color ON[3] = {{60, 255, 120, M_EMISSIVE}, {255, 190, 30, M_EMISSIVE}, {255, 40, 30, M_EMISSIVE}};
    static const Color OFF[3] = {{24, 44, 32, 255}, {54, 44, 20, 255}, {54, 22, 20, 255}};
    for (auto& h : w.signalHeads) {
        if (sq(h.pos.x - cam.x) + sq(h.pos.z - cam.z) > 240.f * 240.f) continue;
        int st = signalState(h.node, h.axis, clock);
        bool x = fabsf(h.face.x) > 0.5f;
        float sx = x ? 0.04f : 0.22f, sz = x ? 0.22f : 0.04f;
        for (int k = 0; k < 3; k++) {   // red on top, then yellow, green at the bottom
            int lamp = 2 - k;
            Vector3 p = {h.pos.x, h.pos.y + 0.36f - k * 0.36f, h.pos.z};
            inst::cube(p, sx, 0.22f, sz, st == lamp ? ON[lamp] : OFF[lamp]);
        }
    }
}

void Traffic::drawTrains(const World& w, Vector3 cam, float minDist, float maxDist) const {
    for (auto& t : trains) drawTrain(w, t.s, t.dir, cam, minDist, maxDist);
}
