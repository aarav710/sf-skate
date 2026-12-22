#include "player.h"
#include <cstdio>

static const Color C_GOLD = {255, 205, 60, 255};
static const Color C_RED = {255, 80, 70, 255};

// A sample past a drop edge is not a slope (a flat deck near its edge would pull the skater over it,
// and a climb off a kicker is not a plunge): continue the surface under the board from the other sample.
static inline void reflectDropEdge(float refY, float& hF, float& hB) {
    bool edgeF = hF < refY - STEP_UP, edgeB = hB < refY - STEP_UP;
    if (edgeF && edgeB) hF = hB = refY;
    else if (edgeF) hF = 2 * refY - hB;
    else if (edgeB) hB = 2 * refY - hF;
}

// How fast the surface a board at p (on ground height g) rolls on falls away (-) or rises (+) going along dir at
// speed spd, m/s, measured the way a rolling board feels it: a ledge or stair it isn't on doesn't count (only what
// it could roll onto from here, ROLL_UP measured at p), and a sample past a drop edge continues the surface instead
// (the climb off a kicker isn't a plunge, a deck near its edge isn't a slope)
static float surfaceRate(World& w, Vector3 p, float g, Vector3 dir, float spd) {
    Vector2 at = {p.x, p.z};
    float hF = w.skaterGround(p.x + dir.x * 0.5f, p.z + dir.z * 0.5f, g, ROLL_UP, &at);
    float hB = w.skaterGround(p.x - dir.x * 0.5f, p.z - dir.z * 0.5f, g, ROLL_UP, &at);
    reflectDropEdge(g, hF, hB);
    return clampf(spd * (hF - hB), -30, 30);
}

// How high a board at p can roll to going dist along dir: steps along over each surface it can ride onto from
// where it is (a curb-sized lip, the low edge of a ramp, on up the ramp and onto the deck it tops out on) and
// returns the highest point reached. A stair riser or a ledge stops the climb.
static float rollReach(World& w, Vector3 p, Vector3 dir, float dist) {
    int n = std::max(1, (int)ceilf(dist / 0.1f));
    Vector2 prev = {p.x, p.z};
    float y = p.y, top = p.y;
    for (int i = 1; i <= n; i++) {
        Vector2 q = {p.x + dir.x * dist * i / n, p.z + dir.z * dist * i / n};
        y = w.skaterGround(q.x, q.y, y, ROLL_UP, &prev);   // (each lip measured at the previous step)
        top = std::max(top, y);
        prev = q;
    }
    return top;
}

// rise per metre of the ground under a board at p heading along f, as the ride physics feels it
static float boardSlope(World& w, Vector3 p, Vector3 f) {
    float hF = w.skaterGround(p.x + f.x * 0.7f, p.z + f.z * 0.7f, p.y + 0.2f);
    float hB = w.skaterGround(p.x - f.x * 0.7f, p.z - f.z * 0.7f, p.y + 0.2f);
    reflectDropEdge(p.y, hF, hB);
    return clampf((hF - hB) / 1.4f, -1.5f, 1.5f);
}

// A heading near `yaw` that a board standing still at p stays at rest on with no input: `yaw` itself if its
// slope is below the rolling drag, else the contour direction (across the fall line) nearest to it.
// Returns false (with *restYaw = the best try) if even that would roll.
static bool restHeading(World& w, Vector3 p, float yaw, float* restYaw) {
    const float REST = 0.01f;   // the ride's rolling drag (0.15 m/s^2) holds a board on slopes below ~0.015
    *restYaw = yaw;
    if (fabsf(boardSlope(w, p, {cosf(yaw), 0, sinf(yaw)})) <= REST) return true;
    float gx = w.skaterGround(p.x + 0.7f, p.z, p.y + 0.2f) - w.skaterGround(p.x - 0.7f, p.z, p.y + 0.2f);
    float gz = w.skaterGround(p.x, p.z + 0.7f, p.y + 0.2f) - w.skaterGround(p.x, p.z - 0.7f, p.y + 0.2f);
    if (gx * gx + gz * gz < 1e-8f) return false;
    float y = wrapPi(atan2f(gz, gx) + PI / 2);
    if (fabsf(wrapPi(y - yaw)) > PI / 2) y = wrapPi(y + PI);
    *restYaw = y;
    return fabsf(boardSlope(w, p, {cosf(y), 0, sinf(y)})) <= REST;
}

// Is p a good place to put the skater back after a splash? It must be clear of water all around, and the
// board must have a heading (near `yaw`) it stays at rest on, or a respawn on a shore that slopes toward
// the water just rolls straight back in. On success *restYaw gets that heading.
static bool safeSpot(World& w, Vector3 p, float yaw, float* restYaw) {
    if (!restHeading(w, p, yaw, restYaw)) return false;
    for (int k = 0; k < 12; k++)   // no water (bay, lake, fountain, pool) within 6 m
        for (float r = 2; r <= 6; r += 2) {
            float x = p.x + cosf(k * PI / 6) * r, z = p.z + sinf(k * PI / 6) * r;
            if (w.isWater(x, z, w.ground(x, z, p.y + 1.f))) return false;
        }
    return true;
}

// Back to the last safe spot. That may be one nobody checked (where the skater spawned, or stepped off a jet
// ski or seaplane, right by the water), so stand the board across the slope there rather than rolling back in.
void Player::respawnSafe(World& w) {
    float y;
    restHeading(w, safePos, safeYaw, &y);
    spawn(safePos, y);
}

// Step ashore from a jet ski or seaplane at `shore` (the nearest dry land, right at the waterline), facing `inland`.
// The waterline itself is a bad place to stand: the shore slopes down to the water and the first push or turn rolls
// the board in. So look inland (a short way either side too) for a spot on bare ground (not a deck, prop or house, no
// wall on the way there), clear of anything solid, where the board has a
// heading it stays at rest on, and take the one with the most dry land around it and the gentlest slope. If there's
// nowhere (a pier, a seawall), stay at the shore with the board turned across the slope.
void Player::spawnAshore(World& w, Vector3 shore, float inland) {
    float bestScore = -1e9f, bestYaw = inland;
    Vector3 best = shore;
    bool found = false;
    for (float d = 2; d <= 16; d += 1)
        for (float turn : {0.f, 0.6f, -0.6f, 1.2f, -1.2f}) {
            float a = inland + turn, x = shore.x + cosf(a) * d, z = shore.z + sinf(a) * d;
            float h = w.terrain(x, z);
            if (h < 0.5f || !w.inPlay(x, z) || w.isWater(x, z, h)) continue;
            Vector3 q = {x, w.ground(x, z, h + 2), z}, c = q;
            // bare ground only: not on a pier deck, a porch or a prop (ground() sees those up to 2 m over the terrain)
            if (q.y > h + 0.3f || w.overPier(x, z) || w.houseAt(x, z, q.y) >= 0) continue;
            bool walled = false;   // and no wall between the shore and here
            for (float t = 1; t < d && !walled; t += 1) {
                float px = shore.x + cosf(a) * t, pz = shore.z + sinf(a) * t;
                walled = w.solidAt({px, w.terrain(px, pz) + 0.8f, pz});
            }
            if (walled) continue;
            if (w.solidAt({x, h + 1.2f, z}) || (w.collide(c, 0.45f, q.y, 1.8f, nullptr) && sq(c.x - q.x) + sq(c.z - q.z) > 1e-4f)) continue;
            float ry;
            if (!restHeading(w, q, inland, &ry)) continue;
            float clear = 12;   // metres to the nearest water, up to 12
            for (int k = 0; k < 16 && clear > 2; k++)
                for (float r = 1; r < clear; r += 1)
                    if (w.isWater(q.x + cosf(k * PI / 8) * r, q.z + sinf(k * PI / 8) * r, q.y)) { clear = r; break; }
            if (clear < 2) continue;
            float gx = w.skaterGround(x + 0.7f, z, q.y + 0.2f) - w.skaterGround(x - 0.7f, z, q.y + 0.2f);
            float gz = w.skaterGround(x, z + 0.7f, q.y + 0.2f) - w.skaterGround(x, z - 0.7f, q.y + 0.2f);
            float score = clear - 15 * sqrtf(gx * gx + gz * gz) / 1.4f - 0.1f * d;
            if (score > bestScore) { bestScore = score; best = q; bestYaw = ry; found = true; }
        }
    if (!found) restHeading(w, shore, inland, &bestYaw);
    spawn(best, bestYaw);
}

void Player::spawn(Vector3 p, float y) {
    pos = p; yaw = y; speed = 0; vel = {0, 0, 0}; vy = 0; rideVy = 0;
    brakePose = pushAmt = lean = 0.f;
    crouch = .12f;
    parked = true;   // several spots (Twin Peaks, Union Square...) are on steep hills: don't roll off before the first input
    state = RIDE; flipT = shoveT = -1; flipAngle = shoveAngle = 0; combo.clear(); comboPts = 0;
    rail = -1; splashed = false; airClip = false; bailT = 0; pitch = 0;
    grindIntensity = 0; grindTruckPos = p; grindDir = fwd();
    slide = {};
    slide.wheelFront = slide.wheelRear = p;
    skitch = {};
    skitch.handPos = p;
    fx = {};
    ev = {};
    safePos = p; safeYaw = y;
}

void Player::addTrick(const std::string& n, float pts) {
    combo.push_back(n);
    comboPts += pts;
}

void Player::bankCombo() {
    if (combo.empty()) return;
    int mult = (int)combo.size();
    long long total = (long long)(comboPts * mult);
    score += total;
    bestCombo = std::max(bestCombo, (int)total);
    std::string s;
    for (size_t i = 0; i < combo.size(); i++) {
        if (i) s += " + ";
        s += combo[i];
        if (s.size() > 70) { s += " ..."; break; }
    }
    char buf[64];
    if (mult > 1) snprintf(buf, sizeof buf, "+%lld  (x%d)", total, mult);
    else snprintf(buf, sizeof buf, "+%lld", total);
    if (!landNote.empty()) s += "   " + landNote;
    say(buf, C_GOLD, s);
    combo.clear();
    comboPts = 0;
}

void Player::bail(const char* why) {
    if (state == BAIL) return;
    float preSpd = hspeed();
    airClip = false;
    // grinding: fall along the rail travel, not back up it (fakie 50-50) or off its side (boardslide)
    if (state == GRIND) yaw = atan2f(railTravel.y, railTravel.x);
    if (state == SKITCH) {
        skitch.lastCar = skitch.car;
        skitch.car = -1;
        skitch.graceT = 0.65f;
        skitch.cooldown = 0.22f;
    }
    slide.clear();
    grindIntensity = 0;
    Vector3 f = state == AIR ? vel : Vector3Scale(fwd(), speed);
    float kick = state != AIR && speed < 0 ? -1.5f : 1.5f; // rolling backwards: travel is opposite the facing
    if (state == AIR) {
        float hv = sqrtf(vel.x * vel.x + vel.z * vel.z);
        if (hv > 0.5f) yaw = atan2f(vel.z, vel.x);
        speed = hv * 0.6f;
    }
    if (state == GRIND) vy = 0;
    state = BAIL;
    bailT = 0;
    boardPos = pos;
    boardVel = Vector3Add(Vector3Scale(f, 0.8f), Vector3Scale(fwd(), kick)); // kick the way the rider travels, not world +x
    boardVel.y = 3.0f;
    if (Vector3Length(boardVel) < 0.1f) boardVel = Vector3Scale(fwd(), 2);
    boardYaw = yaw;
    say("BAILED!", C_RED, why);
    combo.clear();
    comboPts = 0;
    rail = -1;
    ev.bail = true;
    if (!splashed && preSpd > 6.5f) fx.hitstopT = std::max(fx.hitstopT, 0.040f);
}

void Player::ollie(float strength) {
    vel = Vector3Scale(fwd(), speed);
    vy = strength;
    state = AIR;
    airTime = 0;
    spinAccum = 0;
    grabbed = false;
    grabT = 0;
    slide.clear();
    addTrick("Ollie", 100);
    ev.pop = true;
}

void Player::beginSkitch(int carIdx, Vector3 p, Vector3 handPos, float y, float pt, float carSpeed, const char* label, bool fromPress) {
    state = SKITCH;
    parked = false;
    slide.clear();
    grindIntensity = 0;
    skitch.car = carIdx;
    skitch.lastCar = carIdx;
    skitch.t = 0.f;
    skitch.weave = 0.f;
    skitch.speed = carSpeed;
    skitch.handPos = handPos;
    skitch.label = label ? label : "Vehicle";
    skitch.release = fromPress ? SkitchReleaseMode::ToggleArmed : SkitchReleaseMode::HoldOnly;
    pos = p;
    yaw = y;
    pitch = pt;
    speed = carSpeed;
    vel = Vector3Scale(fwd(), speed);
    vy = 0;
    rideVy = sinf(pt) * carSpeed;
    balance = 0.f;
    balanceVel = (GetRandomValue(0, 1) ? 1.f : -1.f) * 0.22f;
    addTrick("Skitch", 150);
    ev.skitchGrab = true;
}

void Player::syncSkitchPose(Vector3 p, Vector3 handPos, float y, float pt, float carSpeed, bool carValid, World& w) {
    if (state != SKITCH) return;
    if (!carValid) {
        endSkitch(w, false, false);
        return;
    }
    pos = p;
    skitch.handPos = handPos;
    yaw = y;
    pitch = pt;
    speed = carSpeed;
    skitch.speed = carSpeed;
    vel = Vector3Scale(fwd(), speed);
    rideVy = sinf(pt) * carSpeed;
    updateTelemetry(w);
}

void Player::endSkitch(World& w, bool boost, bool jump) {
    if (state != SKITCH) return;
    skitch.lastCar = skitch.car;
    skitch.car = -1;
    skitch.graceT = 0.65f;
    skitch.cooldown = 0.22f;
    float baseSpd = std::max(speed, skitch.speed);
    if (boost) {
        float extra = clampf(3.8f + skitch.t * 2.2f, 3.8f, 8.0f);
        speed = clampf(baseSpd + extra, 6.f, 36.f);
        addTrick("Skitch Launch", 300);
        fx.hitstopT = std::max(fx.hitstopT, 0.032f);
    } else {
        speed = clampf(baseSpd * 0.9f, 0.f, 36.f);
    }
    ev.skitchRelease = true;
    state = RIDE;
    float g = w.skaterGround(pos.x, pos.z, pos.y + 0.5f);
    if (fabsf(g - pos.y) < 0.8f) pos.y = g;
    rideVy = surfaceRate(w, pos, pos.y, fwd(), speed);
    if (jump) {
        ollie(7.6f + clampf(fabsf(speed) * 0.03f, 0.f, 0.7f));
        vy += std::max(rideVy, 0.f);
    } else {
        bankCombo();
    }
    updateTelemetry(w);
}

void Player::updateTelemetry(const World& w) {
    float byaw = activeBoardYaw();
    float cp = cosf(pitch), sp = sinf(pitch);
    Vector3 bf = {cosf(byaw) * cp, sp, sinf(byaw) * cp};
    slide.wheelFront = {pos.x + bf.x * 0.26f, pos.y + 0.03f + bf.y * 0.26f, pos.z + bf.z * 0.26f};
    slide.wheelRear = {pos.x - bf.x * 0.26f, pos.y + 0.03f - bf.y * 0.26f, pos.z - bf.z * 0.26f};
    if (state == GRIND && rail >= 0 && rail < (int)w.rails.size()) {
        grindIntensity = clampf((fabsf(speed) - 1.5f) / 14.f, 0.2f, 1.f);
        grindTruckPos = {pos.x, pos.y + 0.05f, pos.z};
        const Rail& r = w.rails[rail];
        Vector3 d = Vector3Subtract(r.b, r.a);
        float L = Vector3Length(d);
        grindDir = L > 1e-4f ? Vector3Scale(d, (float)railDir / L) : fwd();
    } else {
        grindIntensity = 0.f;
    }
}

void Player::update(float dt, const Input& in, World& w, float wetness, bool trackSafe) {
    float braking = state == RIDE && in.brake ? clampf(speed * 0.25f, -1.f, 1.f) : 0.f;
    brakePose = lerpf(brakePose, braking, 1.f - expf(-dt * 9.f));
    popupT -= dt;
    if (skitch.graceT > 0.f) skitch.graceT = std::max(0.f, skitch.graceT - dt);
    if (skitch.cooldown > 0.f) skitch.cooldown = std::max(0.f, skitch.cooldown - dt);
    if (fx.hitstopT > 0.f) fx.hitstopT = std::max(0.f, fx.hitstopT - dt);
    fx.stompAmt = 0.f;
    fx.landImpact = 0.f;
    ev = {};
    Vector3 before = pos;
    if (state != AIR) bouncing = ollieQueued = grabbing = false;
    if (state == RIDE && flipT < 0) flipAngle = 0;
    if (state != RIDE) slide.clear();
    switch (state) {
    case RIDE: ride(dt, in, w, wetness); break;
    case AIR: air(dt, in, w); break;
    case GRIND: grind(dt, in, w); break;
    case BAIL: bailUpdate(dt, w); break;
    case SKITCH: skitchUpdate(dt, in, w); break;
    }
    updateTelemetry(w);
    // keep inside the playable world
    if (!w.inPlay(pos.x, pos.z) && w.inPlay(before.x, before.z)) {
        pos.x = before.x; pos.z = before.z;
        if (state == RIDE) speed *= 0.5f;
        if (state == AIR) vel = Vector3Scale(vel, 0.3f);
    } else if (!w.inPlay(pos.x, pos.z) && w.inPlay(safePos.x, safePos.z)) {
        respawnSafe(w);   // already outside (dropped off out there somehow): back to the last safe spot
        return;
    }
    if (!trackSafe) return;
    // remember the last safe spot for respawns after a splash
    safeT += dt;
    float restYaw;
    // never on top of a vehicle in traffic: it may have driven off (or a taller one pulled up) by the respawn
    bool onVehicle = state == RIDE && w.skaterGround(pos.x, pos.z, pos.y) > w.ground(pos.x, pos.z, pos.y) + 0.05f;
    if (state == RIDE && !onVehicle && safeT > 0.5f && w.terrain(pos.x, pos.z) > 1.0f && fabsf(speed) < 20 && w.inPlay(pos.x, pos.z)) {
        if (safeSpot(w, pos, yaw, &restYaw)) {
            safeT = 0;
            safePos = pos;
            safeYaw = restYaw;
        } else {
            if (!w.onBridge(pos.x, pos.z)) safeT = 0.4f;   // not here: look again in 0.1 s, not every frame
        }
    }
    if (state == RIDE && !onVehicle && w.onBridge(pos.x, pos.z) && safeT > 0.5f && w.inPlay(pos.x, pos.z)) {
        safeT = 0;
        safePos = pos;
        safeYaw = yaw;
    }
}

void Player::ride(float dt, const Input& in, World& w, float wetness) {
    float spd = fabsf(speed);
    // powerslide / speed-check drift: brake + steer at speed, or dedicated slide key
    bool wasSliding = slide.active;
    bool wantSlide = !parked && ((in.brake && fabsf(in.steer) > 0.15f) || in.slide);
    if (!slide.active) {
        if (wantSlide && spd > 5.5f) {
            slide.active = true;
            slide.dir = fabsf(in.steer) > 0.1f ? (in.steer > 0.f ? 1.f : -1.f) : (slide.dir != 0.f ? (slide.dir > 0.f ? 1.f : -1.f) : 1.f);
            slide.t = 0.f;
            slide.peakSpeed = spd;
            slide.scored = false;
            ev.slideStart = true;
        }
    } else if (!wantSlide || spd < 2.0f) {
        slide.active = false;
    }
    if (slide.active) {
        if (fabsf(in.steer) > 0.15f) {
            float targetDir = in.steer > 0.f ? 1.f : -1.f;
            slide.dir = lerpf(slide.dir, targetDir, 1 - expf(-dt * 10));
        }
        slide.t += dt;
        slide.peakSpeed = std::max(slide.peakSpeed, spd);
        float targetAmt = clampf((spd - 1.5f) / 5.5f, 0.25f, 1.f);
        slide.amt = lerpf(slide.amt, targetAmt, 1 - expf(-dt * 12));
    } else {
        if (wasSliding && !slide.scored && slide.t >= 0.35f && slide.peakSpeed >= 8.0f) {
            slide.scored = true;
            if (slide.t >= 0.70f && slide.peakSpeed >= 10.5f) addTrick("Powerslide", 250);
            else addTrick("Speed Check", 150);
            if (!in.ollie) bankCombo();
        }
        slide.amt = lerpf(slide.amt, 0.f, 1 - expf(-dt * 11));
        if (slide.amt < 0.01f) slide.amt = 0.f;
    }
    slide.angle = slide.dir * slide.amt * (72.f * DEG2RAD);
    slide.speed = spd * slide.amt;

    float turnRate = spd < 0.6f ? 2.4f : lerpf(2.6f, 1.1f, clampf(spd / 34.f, 0, 1));
    turnRate *= lerpf(1.f, 0.42f, slide.amt);
    yaw = wrapPi(yaw + in.steer * turnRate * dt);
    float targetLean = lerpf(in.steer * clampf(spd / 6.f, 0, 1), -slide.dir * (0.65f + 0.3f * slide.amt), slide.amt);
    lean = lerpf(lean, targetLean, 1 - expf(-dt * 8));

    Vector3 f = fwd();
    float slope = boardSlope(w, pos, f);
    pitch = lerpf(pitch, atanf(slope), 1 - expf(-dt * 14));
    float acc = -9.8f * slope / sqrtf(1 + slope * slope);
    bool pushing = in.push && !slide.active && speed < 17.f && speed > -1.f;
    if (pushing) acc += 8.0f;
    pushAmt = lerpf(pushAmt, pushing ? 1.f : 0.f, 1 - expf(-dt * 6));
    if (pushAmt > 0.05f) pushPhase += dt * 5.5f;
    if (parked && (in.push || in.tuck || in.ollie || in.ollieHeld || in.kickflip || in.heelflip || in.shove || in.grab || speed != 0))
        parked = false;
    if (parked) speed = acc = 0;
    float wet = clampf(wetness, 0.f, 1.f);
    if (in.brake) {
        if (fabsf(speed) < 0.5f) speed = acc = 0;
        else acc += speed > 0 ? -8.f * lerpf(1.f, 0.78f, wet * slide.amt) : 8.f * lerpf(1.f, 0.78f, wet * slide.amt);
    }
    if (slide.amt > 0.02f && fabsf(speed) > 0.5f) {
        float wetK = lerpf(1.0f, 0.55f, wet);
        float extraBrake = in.brake ? 0.f : 6.f * slide.amt * wetK;
        float scrub = (11.5f * sinf(fabsf(slide.angle)) * slide.amt + 0.014f * speed * speed * slide.amt) * wetK + extraBrake;
        acc += speed > 0 ? -scrub : scrub;
    }
    float drag = (in.tuck ? 0.0010f : 0.0026f) * speed * speed + 0.15f;
    float speed0 = speed;
    speed += acc * dt;
    if (fabsf(speed) > 0.01f) speed -= copysignf(std::min(drag * dt, fabsf(speed)), speed);
    speed = clampf(speed, std::max(-40.f, std::min(-9.f, speed0)), 40);
    float targetCrouch = in.tuck ? 0.85f : (in.ollieHeld ? 0.6f : 0.12f);
    targetCrouch = std::max(targetCrouch, slide.amt * 0.76f);
    crouch = lerpf(crouch, targetCrouch, 1 - expf(-dt * 10));

    // a rolling board only rides up curb-sized lips (ROLL_UP): stair risers and ledges are walls until you ollie.
    // `feet` is how high it can roll to over this frame's move and the collision radius beyond it (up a ramp, onto
    // the deck or step a ramp tops out on); anything standing over that by more than a curb is a wall
    Vector3 np = Vector3Add(pos, Vector3Scale(f, speed * dt));
    Vector2 n, from = {pos.x, pos.z};
    float feet = rollReach(w, pos, speed < 0 ? Vector3Negate(f) : f, fabsf(speed) * dt + 0.35f);
    if (w.collideSwept(pos, np, 0.35f, feet, 1.7f, &n, nullptr, ROLL_UP, true)) {
        Vector3 v = Vector3Scale(f, speed);
        float into = -(v.x * n.x + v.z * n.y);
        if (into > 8.5f) { pos = np; bail("Slammed into a wall"); return; }
        if (into > 0) {
            v.x += n.x * into; v.z += n.y * into;
            float s = sqrtf(v.x * v.x + v.z * v.z);
            if (s > 0.5f) {
                float ny = atan2f(v.z, v.x);
                if (speed < 0) ny = wrapPi(ny + PI);
                yaw = lerpAngle(yaw, ny, 1 - perFrame60(0.5f, dt));
            }
            speed = copysignf(s * perFrame60(0.85f, dt), speed);   // scraping along a wall
        }
    }
    float g = w.skaterGround(np.x, np.z, feet, ROLL_UP, &from);
    float predicted = pos.y + rideVy * dt - 0.5f * GRAVITY * dt * dt;
    if (g < predicted - 0.06f && (fabsf(speed) > 1.5f || g < pos.y - STEP_UP)) {
        // the ground dropped away: we're flying (ramp lip, stairs, crest, or rolling slowly off a real drop)
        pos = np;
        pos.y = predicted;
        vel = Vector3Scale(f, speed);
        vy = rideVy;
        state = AIR;
        airTime = 0;
        spinAccum = 0;
        grabbed = false;   // rolling fakie keeps its yaw: the air and the landing read it from yaw vs velocity
        slide.clear();
        return;
    }
    // (the slope the board is on: a lip ahead it can't roll up isn't a climb, and the edge rule keeps the climb off
    // a kicker from reading as a huge plunge and the roll-off as a "Way too much drop" bail)
    rideVy = surfaceRate(w, {np.x, g, np.z}, g, fwd(), speed);
    pos = np;
    pos.y = g;

    if (w.isWater(pos.x, pos.z, pos.y)) {
        splashed = true;
        ev.splash = true;
        bail(("Splash! Into the " + std::string(w.waterKind(pos.x, pos.z, pos.y))).c_str());
        return;
    }
    if (in.ollie && fabsf(speed) < 40) {
        if (slide.active && !slide.scored && slide.t >= 0.30f && slide.peakSpeed >= 7.5f) {
            slide.scored = true;
            addTrick("Powerslide", 200);
        }
        ollie(7.4f + clampf(fabsf(speed) * 0.03f, 0, 0.6f));
        vy += std::max(rideVy, 0.f);
    }
}

void Player::skitchUpdate(float dt, const Input& in, World& w) {
    skitch.t += dt;
    crouch = lerpf(crouch, 0.54f, 1 - expf(-dt * 10));
    comboPts += (180.f + skitch.speed * 12.f) * dt;

    if (fabsf(in.steer) > 0.05f) skitch.weave = clampf(skitch.weave + in.steer * 1.55f * dt, -1.f, 1.f);
    else skitch.weave *= expf(-dt * 1.5f);

    float speedFactor = clampf(skitch.speed / 10.f, 0.45f, 1.4f);
    float bump = (GetRandomValue(-100, 100) / 100.f) * 1.55f * speedFactor;
    balanceVel += (bump + balance * 1.9f + in.steer * 4.0f) * dt;
    balanceVel *= expf(-dt * 0.6f);
    balance += balanceVel * dt;
    lean = clampf(balance * 0.85f, -1.f, 1.f);
    if (fabsf(balance) > 1.f) {
        bail("Lost balance skitching!");
        return;
    }

    if (!in.skitch && skitch.release == SkitchReleaseMode::ToggleArmed && skitch.t < 0.28f)
        skitch.release = SkitchReleaseMode::ToggleLatched;
    bool releaseByHold = !in.skitch &&
                         (skitch.release == SkitchReleaseMode::HoldOnly ||
                          (skitch.release == SkitchReleaseMode::ToggleArmed && skitch.t >= 0.28f));
    bool releaseByToggle = skitch.release == SkitchReleaseMode::ToggleLatched && in.skitchPressed;
    if (in.ollie) {
        endSkitch(w, true, true);
        return;
    }
    if (releaseByHold || releaseByToggle) {
        endSkitch(w, true, false);
        return;
    }
    if (in.brake) {
        endSkitch(w, false, false);
        return;
    }
}

void Player::air(float dt, const Input& in, World& w) {
    airTime += dt;
    // bounced off an edge into a real drop: controls back. Hills are fine: the ground is expected to keep its slope under the hop
    if (bouncing && w.skaterGround(pos.x, pos.z, pos.y + 0.2f) < bounceY + bounceRate * airTime - 1.0f) bouncing = ollieQueued = false;
    pitch = lerpf(pitch, 0.f, 1 - expf(-dt * 3));
    float prevY = pos.y;
    Vector3 prevPos = pos;   // walls are checked along the whole move, not just where it ends
    vy -= GRAVITY * dt;
    pos.x += vel.x * dt;
    pos.z += vel.z * dt;
    pos.y += vy * dt;
    // bump your head on ceilings (inside houses, under bridge decks and overhangs)
    float cl = w.ceiling(pos.x, pos.z, prevY);
    if (pos.y + 1.75f > cl) {
        pos.y = cl - 1.75f;
        if (vy > 0) vy = -vy * 0.25f;
    }
    float spin = bouncing ? 0.f : in.steer * 6.0f * dt;
    yaw = wrapPi(yaw + spin);
    spinAccum += spin;
    if (bouncing && in.steer != 0) {
        // a landing hop is no time for a spin, but the rider can still carve it: turn the travel and the board
        // together (no spin scored, nothing for the landing to call sideways), as on the ground but gentler
        float t = in.steer * 1.2f * dt, c = cosf(t), s = sinf(t);
        vel = {vel.x * c - vel.z * s, vel.y, vel.x * s + vel.z * c};
        yaw = wrapPi(yaw + t);
    }
    crouch = lerpf(crouch, in.grab ? 1.0f : 0.55f, 1 - expf(-dt * 10));

    // flip tricks
    if (flipT < 0 && shoveT < 0 && !bouncing) {
        if (in.kickflip) { flipT = 0; flipDir = 1; addTrick("Kickflip", 500); }
        else if (in.heelflip) { flipT = 0; flipDir = -1; addTrick("Heelflip", 500); }
        else if (in.shove) { shoveT = 0; addTrick("Pop Shove-it", 400); }
    }
    if (flipT >= 0) {
        flipT += dt;
        flipAngle = flipDir * 360.f * clampf(flipT / flipDur, 0, 1);
        if (flipT >= flipDur) { flipT = -1; flipAngle = 0; }
    }
    if (shoveT >= 0) {
        shoveT += dt;
        shoveAngle = 180.f * clampf(shoveT / shoveDur, 0, 1);
        if (shoveT >= shoveDur) { shoveT = -1; shoveAngle = 0; }
    }
    grabbing = in.grab && flipT < 0 && shoveT < 0 && !bouncing;
    if (grabbing) {
        if (!grabbed) { grabbed = true; addTrick("Indy Grab", 300); }
        grabT += dt;
        comboPts += 500 * dt;
    }
    if (airTime > 1.1f) comboPts += 350 * dt;

    // walls
    Vector2 n;
    float hitSize;
    // feet height: the higher of the frame's start and end, so a fast drop past a deck edge isn't read as a wall
    // on the earlier, higher sub-steps of the sweep
    if (w.collideSwept(prevPos, pos, 0.35f, std::max(prevY, pos.y), 1.7f, &n, &hitSize)) {
        bool pole = hitSize < 1.2f;
        float into = -(vel.x * n.x + vel.z * n.y);
        if (into > 9.f) { bail(pole ? "Hit a pole" : "Flew into a wall"); return; }
        if (into > 0) {
            float before = atan2f(vel.z, vel.x);
            vel.x += n.x * into; vel.z += n.y * into;
            float turn = wrapPi(atan2f(vel.z, vel.x) - before);
            // slamming a wall at a steep angle is a crash; brushing a pole or glancing off a wall just knocks you aside
            if (!pole && into > 2.f && fabsf(turn) > 0.7f) { bail("Flew into a wall"); return; }
            // turn the board with the deflection (keeping any spin/fakie offset), or the landing reads it as sideways
            if (vel.x * vel.x + vel.z * vel.z > 1.f) yaw = wrapPi(yaw + turn);
            airClip = true;
        }
    }

    // grind snapping: falling onto a rail or ledge edge
    if (vy <= 0) {
        float hv = sqrtf(vel.x * vel.x + vel.z * vel.z);
        for (int i = 0; i < (int)w.rails.size() && hv > 1.5f; i++) {
            const Rail& r = w.rails[i];
            if (fabsf(pos.x - r.a.x) > 400 && fabsf(pos.x - r.b.x) > 400) continue;
            float t;
            float d = distToSeg2D(pos.x, pos.z, r.a.x, r.a.z, r.b.x, r.b.z, &t);
            if (d > 0.6f || t <= 0.001f || t >= 0.999f) continue;
            float ry = lerpf(r.a.y, r.b.y, t);
            if (prevY < ry - 0.12f || pos.y > ry + 0.2f) continue;
            Vector2 rd = Vector2Normalize({r.b.x - r.a.x, r.b.z - r.a.z});
            float al = (vel.x * rd.x + vel.z * rd.y) / hv;
            if (fabsf(al) < 0.35f) continue;
            if (flipT >= 0 || shoveT >= 0) continue; // finish the flip first
            rail = i;
            railT = t;
            railDir = al > 0 ? 1 : -1;
            railTravel = {rd.x * railDir, rd.y * railDir};
            speed = std::max(3.5f, hv * fabsf(al));
            Vector2 bf = {cosf(yaw), sinf(yaw)};
            boardslide = fabsf(bf.x * rd.x + bf.y * rd.y) < 0.6f;
            railFakie = !boardslide && bf.x * vel.x + bf.y * vel.z < 0; // came in backwards: grind fakie rather than snapping round
            balance = 0;
            balanceVel = (GetRandomValue(0, 1) ? 1 : -1) * 0.3f;
            state = GRIND;
            airClip = false;
            std::string nm = boardslide ? "Boardslide" : railFakie ? "Fakie 50-50" : "50-50";
            if (r.name) nm += std::string(" (") + r.name + ")";
            addTrick(nm, 250);
            if (airTime > 0.6f && spinAccum != 0) {
                int halves = (int)roundf(fabsf(spinAccum) / PI);
                if (halves > 0) addTrick(std::string(spinAccum > 0 ? "FS " : "BS ") + std::to_string(halves * 180), 300.f * halves);
            }
            pos = {lerpf(r.a.x, r.b.x, t), ry, lerpf(r.a.z, r.b.z, t)};
            ev.grindStart = true;
            return;
        }
    }

    // landing
    float g = w.skaterGround(pos.x, pos.z, std::max(prevY, pos.y));
    if (pos.y <= g && vy <= 0) {
        bool hop = bouncing, pop = bouncing && (ollieQueued || in.ollie); // Space during a landing bounce pops as it touches down
        bouncing = ollieQueued = false;
        land(w, g, in.brake, hop);
        if (pop && state == RIDE) {   // (a hop's touchdown never bounces again, so this is always a clean roll-away)
            float up = rideVy;   // the slope landed on (land() set it)
            ollie(7.4f + clampf(fabsf(speed) * 0.03f, 0, 0.6f));
            vy += std::max(up, 0.f); // uphill: keep the climb, as ride() does
        }
    }
    else if (pos.y < g) pos.y = g;   // still rising into a steeper hillside: skim along it rather than through it
    if (bouncing && in.ollie) ollieQueued = true;
}

void Player::land(World& w, float g, bool brake, bool hop) {
    pos.y = g;
    if (w.isWater(pos.x, pos.z, g)) {
        splashed = true;
        ev.splash = true;
        bail(("Splash! Into the " + std::string(w.waterKind(pos.x, pos.z, g))).c_str());
        return;
    }
    if (flipT >= 0 && flipT < flipDur * 0.8f) { bail("Didn't finish the flip"); return; }
    if (shoveT >= 0 && shoveT < shoveDur * 0.75f) { bail("Didn't finish the shove-it"); return; }
    float hv = sqrtf(vel.x * vel.x + vel.z * vel.z);
    // the hit is the fall speed against the surface, not against the world: rolling down a hill the board must fall
    // as fast as the road does just to stay on it, and that is no impact at all. A ledge or stair it dropped off
    // behind it isn't the surface (surfaceRate), so real drops still land hard
    Vector3 travel = hv > 0.5f ? Vector3{vel.x / hv, 0, vel.z / hv} : fwd();
    float impact = std::max(surfaceRate(w, pos, g, travel, hv) - vy, 0.f);
    if (impact > 21.f) { bail("Way too much drop"); return; }
    // barely moving: forgive the angle, but keep a backwards drift backwards
    float diff = hv > 1.f ? wrapPi(yaw - atan2f(vel.z, vel.x)) : (vel.x * cosf(yaw) + vel.z * sinf(yaw) < 0 ? PI : 0.f);
    bool fakie = false;
    if (fabsf(diff) > 0.65f) {
        if (fabsf(fabsf(diff) - PI) < 0.65f) {
            // landed backwards: keep the yaw it landed with and roll on fakie (negative speed) rather than snapping
            // the board round. An odd number of half spins (a forwards 180/540) is what brought it round: "to Fakie".
            // No spin (or 360s): it left the ground rolling fakie and simply carries on fakie
            fakie = (int)roundf(fabsf(spinAccum) / PI) % 2;
        }
        else { bail("Landed sideways"); return; }
    }
    flipT = shoveT = -1;
    flipAngle = shoveAngle = 0;
    // how clean was it? lined up and gentle is a stomp, crooked or from a height is sketchy
    float quality = 1.f - clampf(fabsf(fabsf(diff) > PI / 2 ? fabsf(diff) - PI : diff) / 0.5f, 0.f, 1.f) * 0.7f - clampf((impact - 9.f) / 12.f, 0.f, 1.f) * 0.5f;
    bool stomp = quality > 0.85f && impact > 3.f && !airClip, sketchy = quality < 0.45f;
    airClip = false;
    // spins and Big Air are part of the combo too, so add them before the landing scales it
    int halves = (int)roundf(fabsf(spinAccum) / PI);
    if (halves > 0) addTrick(std::string(spinAccum > 0 ? "FS " : "BS ") + std::to_string(halves * 180), 300.f * halves);
    if (airTime > 1.6f) addTrick("Big Air", 400);
    landNote.clear();
    if (stomp) { comboPts *= 1.15f; landNote = "STOMPED +15%"; }
    else if (sketchy) { comboPts *= 0.8f; landNote = "sketchy landing -20%"; }
    landShake = clampf(impact / 18.f, 0.f, 1.f);
    if (!hop) {
        fx.landImpact = clampf(impact / 16.f, 0.f, 1.f);
        if (stomp) {
            fx.stompAmt = clampf((impact - 3.f) / 11.f, 0.25f, 1.f);
            if (impact > 8.8f || airTime > 1.0f) {
                ev.bigStomp = true;
                fx.hitstopT = std::max(fx.hitstopT, clampf(0.030f + std::max(impact - 8.8f, 0.f) * 0.0018f, 0.030f, 0.045f));
            }
        }
    }
    if (fakie && !combo.empty()) combo.back() += " to Fakie";
    speed = hv * cosf(diff) * (sketchy ? 0.78f : 0.97f);
    rideVy = surfaceRate(w, pos, g, fwd(), speed);
    state = RIDE;
    crouch = clampf(0.75f + impact / 40.f, 0.75f, 1.f);
    ev.land = true;
    bool onlyOllie = combo.size() == 1 && combo[0] == "Ollie";
    if (onlyOllie) {
        score += stomp ? 150 : 100;
        if (stomp) say("Stomped!", C_GOLD);
        combo.clear(); comboPts = 0;
    } else bankCombo();
    landNote.clear();
    // the trucks and knees take the hit, then spring back: a real landing bounces, once, off the surface (up off it
    // and on along the hill, so a hop lands as gently as it left and dies out). Holding the brake absorbs it instead
    if (impact > 4.5f && state == RIDE && !brake && !hop) {
        float bv = std::min(impact * (stomp ? 0.3f : 0.22f), 3.4f);
        vel = Vector3Scale(fwd(), speed);
        vy = bv + rideVy;
        state = AIR;
        airTime = 0;
        spinAccum = 0;
        grabbed = false;
        bouncing = true;
        bounceY = g;
        bounceRate = rideVy;
    }
}

void Player::grind(float dt, const Input& in, World& w) {
    const Rail& r = w.rails[rail];
    Vector3 d = Vector3Subtract(r.b, r.a);
    float Lxz = sqrtf(d.x * d.x + d.z * d.z);
    Vector2 dir = {d.x / Lxz, d.z / Lxz};
    float slope = d.y / Lxz * railDir;
    railTravel = {dir.x * railDir, dir.y * railDir};
    pitch = lerpf(pitch, atanf(slope), 1 - expf(-dt * 14));
    speed += (-9.8f * slope * 0.8f - 0.7f) * dt;
    comboPts += 300 * dt;
    crouch = lerpf(crouch, 0.5f, 1 - expf(-dt * 8));
    // balance: tap the opposite direction to stay on (D pushes balance, and the HUD marker, right)
    balanceVel += ((GetRandomValue(-100, 100) / 100.f) * 2.4f + balance * 2.4f + in.steer * 4.2f) * dt;
    balance += balanceVel * dt;
    lean = balance * (railFakie ? -0.8f : 0.8f); // board turned round: mirror, so the rider still tips toward the HUD marker
    if (fabsf(balance) > 1.f) { bail("Lost balance on the rail"); return; }
    if (speed < 1.0f) {
        state = AIR; vel = {dir.x * railDir * 1.5f, 0, dir.y * railDir * 1.5f}; vy = 0; airTime = 0; spinAccum = 0;
        if (boardslide) yaw = atan2f(vel.z, vel.x); // swing the crosswise board round to the travel, as the other exits do
        // step off sideways, to whichever side has floor and no wall (a bridge railing has the bay on one side)
        Vector3 off = pos;
        float best = -1e9f;
        for (int side = 1; side >= -1; side -= 2) {
            Vector3 q = {pos.x - dir.y * 0.6f * side, pos.y, pos.z + dir.x * 0.6f * side};
            float g = w.skaterGround(q.x, q.z, pos.y);
            Vector3 c = q; Vector2 n;
            float score = g - (w.collide(c, 0.35f, g, 1.7f, &n) ? 100.f : 0.f) - (w.isWater(q.x, q.z, g) ? 1000.f : 0.f);
            if (score > best) { best = score; off = q; }
        }
        pos = off;
        return;
    }
    if (!boardslide) yaw = wrapPi(atan2f(dir.y * railDir, dir.x * railDir) + (railFakie ? PI : 0.f));
    railT += railDir * speed * dt / Lxz;
    if (railT >= 1.f || railT <= 0.f) {
        float over = (railT >= 1.f ? (railT - 1.f) : -railT) * Lxz;
        int nextRail = railT >= 1.f ? r.nextB : r.nextA;
        int nextDir = railT >= 1.f ? r.nextBDir : r.nextADir;
        if (nextRail >= 0 && nextRail < (int)w.rails.size()) {
            const Rail& q = w.rails[nextRail];
            Vector3 qd = Vector3Subtract(q.b, q.a);
            float nextLxz = std::max(0.05f, sqrtf(qd.x * qd.x + qd.z * qd.z));
            rail = nextRail;
            railDir = nextDir;
            railT = nextDir > 0 ? clampf(over / nextLxz, 0.f, 0.99f) : clampf(1.f - over / nextLxz, 0.01f, 1.f);
            pos = Vector3Lerp(q.a, q.b, railT);
            return;
        }
        railT = clampf(railT, 0, 1);
        pos = Vector3Lerp(r.a, r.b, railT);
        state = AIR;
        vel = {dir.x * railDir * speed, 0, dir.y * railDir * speed};
        vy = slope * speed + 1.0f;
        airTime = 0; spinAccum = 0; grabbed = false;
        if (boardslide) yaw = atan2f(vel.z, vel.x) + 0.0f;
        return;
    }
    pos = Vector3Lerp(r.a, r.b, railT);
    if (in.ollie) {
        state = AIR;
        Vector2 right = {-dir.y, dir.x};
        float side = in.steer != 0 ? in.steer : (balance > 0 ? 1.f : -1.f);
        vel = {dir.x * railDir * speed + right.x * side * 3.0f, 0, dir.y * railDir * speed + right.y * side * 3.0f};
        vy = 6.5f;
        if (boardslide) yaw = atan2f(vel.z, vel.x);
        airTime = 0; spinAccum = 0; grabbed = false;
        pos.y += 0.05f;
        ev.pop = true;
    }
}

void Player::bailUpdate(float dt, World& w) {
    bailT += dt;
    // board tumbles away
    boardVel.y -= GRAVITY * dt;
    boardPos = Vector3Add(boardPos, Vector3Scale(boardVel, dt));
    Vector2 bn;   // walls: bounce off them (damped) rather than tumbling into the building
    if (w.collide(boardPos, 0.3f, boardPos.y, 0.3f, &bn)) {
        float into = -(boardVel.x * bn.x + boardVel.z * bn.y);
        if (into > 0) { boardVel.x += bn.x * into * 1.4f; boardVel.z += bn.y * into * 1.4f; }
    }
    float bg = w.skaterGround(boardPos.x, boardPos.z, boardPos.y + 0.3f);
    if (boardPos.y < bg) { boardPos.y = bg; boardVel = Vector3Scale(boardVel, 0.6f); boardVel.y = fabsf(boardVel.y) * 0.3f; }
    boardYaw += dt * 6 * clampf(Vector3Length(boardVel) / 5, 0, 1);
    // rider slides and falls
    speed *= expf(-dt * 3);
    if (!splashed) {
        Vector3 np = Vector3Add(pos, Vector3Scale(fwd(), speed * dt));
        Vector2 n;
        w.collideSwept(pos, np, 0.35f, pos.y, 1.7f, &n);
        float g = w.skaterGround(np.x, np.z, pos.y);
        vy -= GRAVITY * dt;
        np.y = pos.y + vy * dt;
        if (np.y < g) { np.y = g; vy = 0; }
        pos = np;
        if (w.isWater(pos.x, pos.z, pos.y)) { splashed = true; ev.splash = true; }
    } else {
        pos.y = std::max(pos.y - dt * 2, -1.5f);
    }
    if (bailT > (splashed ? 1.6f : 1.8f)) {
        if (splashed) {
            respawnSafe(w);
        } else {
            state = RIDE;
            speed = 0;
            vy = 0;
            rideVy = 0;
            flipT = shoveT = -1;
            flipAngle = shoveAngle = 0;
        }
    }
}
