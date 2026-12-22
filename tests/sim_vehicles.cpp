// Headless checks: seaplanes, Telegraph Hill, City Hall, piers, gulls, far roads, bay windows, sky basis.
#include "sim_harness.h"

void testVehicles() {
    char b[256];
    {   // A wake should follow the route, then fade out even after liftoff.
        WaterWake wake;
        for (int i = 0; i < 600; ++i)
            wake.update({i * .5f, .05f, 0}, 0, true, 1.f / 60);
        size_t count = wake.samples.size();
        bool spaced = count > 95 && count < 105;
        wake.update({300, .05f, 0}, PI / 2, true, 1.f / 60);
        bool bends = wake.samples.front().dir.x > .99f && wake.samples.back().dir.z > .99f;
        for (int i = 0; i < 310; ++i) wake.update({}, 0, false, 1.f / 60);
        snprintf(b, sizeof b, "%zu samples at 30 m/s, %zu after stopping", count, wake.samples.size());
        check(spaced && bends && wake.samples.empty(), "water wakes follow turns and expire", b);
    }
    {   // seaplane: climbing out says why it can't (#68) -- next to a shore outside the play area it must not say "slow down"
        Seaplanes SP;
        SP.place(W);
        check(SP.moored.size() == 3, "seaplanes moored", "");
        auto tryAt = [&](float x, float z, float spd, bool water, Player& q) {
            Seaplanes t = SP;
            t.mount(0, q);
            t.pos = {x, 0, z}; t.speed = spd; t.onWater = water;
            if (!water) t.pos.y = 80;
            bool ok = t.dismount(q, W);
            return std::make_pair(ok, t);
        };
        // the moored plane's own spot: slow climbs out onto the play area, fast is told to slow down, airborne to land
        Player q;
        Vector3 m = SP.moored.empty() ? Vector3{} : SP.moored[0].pos;
        auto fast = tryAt(m.x, m.z, 12, true, q);
        auto air = tryAt(m.x, m.z, 30, false, q);
        auto slow = tryAt(m.x, m.z, 2, true, q);
        snprintf(b, sizeof b, "fast=%d/%d air=%d/%d slow=%d at %.0f,%.0f in play=%d", fast.first, fast.second.refusal, air.first,
                 air.second.refusal, slow.first, q.pos.x, q.pos.z, W.inPlay(q.pos.x, q.pos.z));
        check(!fast.first && fast.second.refusal == Seaplanes::REF_TOO_FAST && !air.first && air.second.refusal == Seaplanes::REF_FLYING &&
              slow.first && slow.second.refusal == Seaplanes::REF_NONE && W.inPlay(q.pos.x, q.pos.z), "seaplane climb-out at moorings", b);
        // all over the bay: slow, on the water, by a shore that's only outside the play area -> "can't go ashore here"
        int oob = 0, oobFast = 0, slowDown = 0, wrong = 0;
        for (float x = WX0 + 120; x < WX1 - 120; x += 40)
            for (float z = WZ0 + 120; z < WZ1 - 120; z += 40) {
                if (W.terrain(x, z) >= 0.05f || W.solidAt({x, 0.8f, z})) continue;
                Player r;
                auto res = tryAt(x, z, 2, true, r);
                if (res.first) { if (!W.inPlay(r.pos.x, r.pos.z)) wrong++; continue; }
                const char* msg = res.second.refusalMsg();
                if (strstr(msg, "Slow down")) slowDown++;   // slow already: telling them to slow down is the bug
                if (res.second.refusal != Seaplanes::REF_OUT_OF_PLAY) continue;
                oob++;
                if (!strstr(msg, "Can't go ashore")) wrong++;
                if (tryAt(x, z, 12, true, r).second.refusal == Seaplanes::REF_OUT_OF_PLAY) oobFast++;   // slowing down wouldn't help
            }
        snprintf(b, sizeof b, "%d out-of-play shores (%d fast), %d slow-down, %d wrong", oob, oobFast, slowDown, wrong);
        check(oob > 20 && oobFast == oob && slowDown == 0 && wrong == 0, "seaplane: no shore leave outside play", b);
    }
    {   // seaplane vs the things you can fly through: Alcatraz's towers, the Golden Gate's main cables and suspenders. The
        // whole plane counts (a wingtip clipping a cable), and a fast plane can't skip a 0.9 m cable between frames
        Seaplanes SP;
        SP.place(W);
        // flies level at the given speed from (x, y, z) heading yaw; true if the ride ended in a crash within `secs`
        auto flies = [&](float x, float y, float z, float yaw, float spd, float secs, float dt) {
            Seaplanes t = SP;
            Player q;
            t.mount(0, q);
            t.pos = {x, y, z}; t.yaw = yaw; t.speed = spd; t.onWater = false; t.pitch = t.roll = 0;
            t.throttle = 0.0036f * spd * spd / 15.f;   // holds the speed
            Input in;
            for (float tm = 0; tm < secs && t.riding; tm += dt) t.update(dt, in, false, false, q, W);
            return !t.riding;
        };
        const float GX = -1100;
        auto ggCableY = [&](float z) { float u = (-1250 - z) / 880.f; return 150 - 440 * u * (1 - u); };   // the main span's cable
        // Alcatraz: the lighthouse (366, -1884) from the east at 10 m over the rock's top; and the guard tower out in the
        // water by the pier (449.5, -1897.5), which has no collision of its own, at 6 m from the north
        bool lh = flies(410, AZ_TOP + 10, -1884, PI, 40, 3, 1.f / 60);
        snprintf(b, sizeof b, "crashed=%d", lh);
        check(lh, "seaplane crashes into Alcatraz's lighthouse", b);
        bool gt = flies(449.5f, 6, -1830, -PI / 2, 40, 3, 1.f / 60);
        snprintf(b, sizeof b, "crashed=%d", gt);
        check(gt, "seaplane crashes into Alcatraz's water guard tower", b);
        // Golden Gate: through the main cable at mid-span (x = GX+15, y ~40), at 40 m/s and 60 fps, and at 10 fps (4 m a frame)
        float cy = ggCableY(-1700);
        bool c60 = flies(GX, cy - 2.9f, -1700, 0, 40, 3, 1.f / 60), c10 = flies(GX, cy - 2.9f, -1700, 0, 40, 3, 0.1f);
        snprintf(b, sizeof b, "cable y=%.1f 60fps=%d 10fps=%d", cy, c60, c10);
        check(c60 && c10, "seaplane crashes into a Golden Gate main cable", b);
        // suspenders: the 20th one up the main span, between the deck (34.5) and the cable (50.6), flown through at 40 m
        float sz = -1250 - 20 * 880.f / 58, sy = 150 - 440 * (20 / 58.f) * (1 - 20 / 58.f);
        bool sus = flies(GX, 40, sz, 0, 40, 3, 1.f / 60), between = flies(GX, 40, sz - 7.6f, 0, 40, 3, 1.f / 60);
        snprintf(b, sizeof b, "suspender (cable at %.1f) hit=%d, between two hit=%d", sy, sus, between);
        check(sus && !between, "seaplane crashes into Golden Gate suspenders", b);
        // a wingtip alone: flying -z beside the cable, 5.4 m off, only the right wingtip (5.75 m out) reaches it
        bool tip = flies(GX + 15 - 5.4f, cy - 2.9f, -1700, -PI / 2, 40, 1.5f, 1.f / 60);
        bool clear = flies(GX + 15 - 8.f, cy - 2.9f, -1700, -PI / 2, 40, 1.5f, 1.f / 60);
        snprintf(b, sizeof b, "wingtip in cable=%d, 2.25 m clear=%d", tip, clear);
        check(tip && !clear, "seaplane wingtip clipping a cable crashes", b);
        // under the deck through the middle of the span: no crash, and nor does flying along the cable's side clear of it
        bool under = flies(GX - 100, 6, -1700, 0, 40, 5, 1.f / 60);
        snprintf(b, sizeof b, "crashed=%d", under);
        check(!under, "seaplane flies under the Golden Gate deck", b);
        // the skater never meets the cables: no platform stands at a cable or suspender
        check(W.aerials.size() > 500 && !W.solidAt({GX + 15, cy, -1700}) && !W.solidAt({GX + 15, 45, sz}), "aerial obstacles are not platforms",
              "");
    }
    {   // seaplane stunts: the plane's attitude is a quaternion, so it pitches and rolls through any angle (loops, barrel rolls,
        // inverted flight), turns by banking, only levels itself off gently once the stick is idle, and the whole plane
        // (wings, roof, tail) counts when it touches the ground or the sea
        Seaplanes SP;
        SP.place(W);
        const float DT = 1.f / 60;
        // a plane in the air over the bay (open water, -14 m deep) at (x, y, z), heading yaw, at the given speed with the throttle that holds it
        auto fly = [&](float x, float y, float z, float spd, float thr, Player& q) {
            Seaplanes t = SP;
            t.mount(0, q);
            t.pos = {x, y, z}; t.onWater = false; t.setPose(0, 0, 0); t.speed = spd; t.throttle = thr; t.dir = t.nose();
            return t;
        };
        // the attitude poseQuat gives is the Euler composition drawPlane has always used: yaw about Y, then pitch about z, then roll about x
        {
            float worst = 0;
            for (float yw : {0.f, 1.f, -2.2f}) for (float pt : {0.f, 0.4f, -0.5f}) for (float rl : {0.f, 0.7f, -1.2f}) for (Vector3 l : {Vector3{0.7f, 2.88f, 5.75f}, Vector3{-3.95f, 3.5f, 0}, Vector3{3.2f, 0.4f, -1.4f}}) {
                float cr = cosf(rl), sr = sinf(rl), cp = cosf(pt), sp = sinf(pt), cy = cosf(yw), sy = sinf(yw);
                float y1 = l.y * cr - l.z * sr, z1 = l.y * sr + l.z * cr, x2 = l.x * cp - y1 * sp, y2 = l.x * sp + y1 * cp;
                Vector3 old = {x2 * cy - z1 * sy, y2, x2 * sy + z1 * cy};
                worst = std::max(worst, Vector3Distance(old, Seaplanes::toWorld({0, 0, 0}, Seaplanes::poseQuat(yw, pt, rl), l)));
            }
            snprintf(b, sizeof b, "worst %.5f m", worst);
            check(worst < 1e-4f, "seaplane attitude matches the draw order", b);
        }
        {   // holding Space pitches the nose up round and round, with no clamp: a loop that comes back near where it started, scored as a Loop
            Player q;
            Seaplanes t = fly(700, 300, -1700, 45, 1.f, q);
            float y1 = -1, up1 = 0, maxPitch = 0;
            for (int i = 0; i < 60 * 14 && t.riding && t.loops < 1; i++) {
                t.update(DT, Input{}, true, false, q, W);
                maxPitch = std::max(maxPitch, t.pitch);
            }
            if (t.loops >= 1) { y1 = t.pos.y; up1 = t.upY(); }
            bool tagged = std::find(q.combo.begin(), q.combo.end(), "Loop") != q.combo.end() || std::find(q.combo.begin(), q.combo.end(), "Low Loop") != q.combo.end();
            snprintf(b, sizeof b, "riding=%d loops=%d back at y=%.0f (from 300) upright=%.2f max nose %.2f rad, combo %zu", t.riding, t.loops, y1, up1, maxPitch, q.combo.size());
            check(t.riding && t.loops == 1 && tagged && fabsf(y1 - 300) < 40.f && up1 > 0.9f && maxPitch > 1.5f, "seaplane: holding pull loops", b);
            // let go: it levels off gently and the stunts bank on their own once nothing new is happening
            long long before = q.score;
            for (int i = 0; i < 60 * 12 && t.riding; i++) t.update(DT, Input{}, false, false, q, W);
            snprintf(b, sizeof b, "riding=%d score +%lld combo left %zu", t.riding, q.score - before, q.combo.size());
            check(t.riding && q.score > before && q.combo.empty(), "seaplane: stunt combo banks", b);
        }
        {   // pull at low speed with no power: it stalls out (the nose falls toward the ground) instead of looping
            Player q;
            Seaplanes t = fly(700, 300, -1700, 24, 0.f, q);
            float minNose = 9;
            for (int i = 0; i < 60 * 8 && t.riding; i++) { t.update(DT, Input{}, true, false, q, W); minNose = std::min(minNose, t.nose().y); }
            snprintf(b, sizeof b, "loops=%d lowest nose %.2f speed %.1f", t.loops, minNose, t.speed);
            check(t.loops == 0 && minNose < -0.3f, "seaplane: pulling at low speed stalls", b);
        }
        {   // holding a roll goes right round, scored as a barrel roll; and heading holds roughly
            Player q;
            Seaplanes t = fly(700, 300, -1700, 40, 0.3f, q);
            Input in; in.steer = 1;
            float minUp = 1;
            for (int i = 0; i < 60 * 5 && t.riding && t.rolls < 1; i++) { t.update(DT, in, false, false, q, W); minUp = std::min(minUp, t.upY()); }
            bool tagged = std::find(q.combo.begin(), q.combo.end(), "Barrel Roll") != q.combo.end() || std::find(q.combo.begin(), q.combo.end(), "Low Barrel Roll") != q.combo.end();
            snprintf(b, sizeof b, "riding=%d rolls=%d went down to up.y=%.2f, y=%.0f", t.riding, t.rolls, minUp, t.pos.y);
            check(t.riding && t.rolls == 1 && tagged && minUp < -0.95f && fabsf(t.pos.y - 300) < 30.f, "seaplane: holding roll barrel-rolls", b);
        }
        {   // upside down, hands off: it carries on (sinking gently), and scores for it
            Player q;
            Seaplanes t = fly(700, 300, -1700, 40, 0.3f, q);
            t.setPose(0, 0, PI); t.dir = t.nose();
            float worstUp = -1;
            for (int i = 0; i < 60 * 5 && t.riding; i++) { t.update(DT, Input{}, false, false, q, W); worstUp = std::max(worstUp, t.upY()); }
            snprintf(b, sizeof b, "riding=%d up.y<=%.2f after 5 s, y=%.0f, inverted scored %d", t.riding, worstUp, t.pos.y, t.inverts);
            check(t.riding && worstUp < -0.9f && t.pos.y > 250 && t.inverts == 1, "seaplane: inverted flight is sustainable", b);
        }
        {   // banking turns it, and it comes back wings-level on its own once the stick is idle
            Player q;
            Seaplanes t = fly(700, 300, -1700, 40, 0.3f, q);
            Input in; in.steer = 1;
            for (int i = 0; i < 24; i++) t.update(DT, in, false, false, q, W);
            float bank = t.roll;
            for (int i = 0; i < 60 * 8; i++) t.update(DT, Input{}, false, false, q, W);
            snprintf(b, sizeof b, "bank %.2f, heading turned %.2f, bank after 8 s idle %.2f", bank, t.yaw, t.roll);
            check(bank > 0.6f && t.yaw > 0.4f && fabsf(t.roll) < 0.1f && t.riding, "seaplane: bank turns, then levels", b);
        }
        {   // the auto-level never fights a stunt in progress: on its side (where it pulls hardest), holding pull keeps it on its side;
            // let go and it waits about a second before it starts to right itself
            Player q;
            Seaplanes t = fly(700, 300, -1700, 45, 0.5f, q);
            t.setPose(0, 0, PI / 2); t.dir = t.nose();
            for (int i = 0; i < 60 * 3; i++) t.update(DT, Input{}, true, false, q, W);
            float held = t.upY(), idleHeld = t.stickIdle;
            for (int i = 0; i < 48; i++) t.update(DT, Input{}, false, false, q, W);
            float soon = t.upY();
            for (int i = 0; i < 60 * 4; i++) t.update(DT, Input{}, false, false, q, W);
            snprintf(b, sizeof b, "up.y held %.2f (idle %.1f s), 0.8 s after release %.2f, 4 s later %.2f", held, idleHeld, soon, t.upY());
            check(fabsf(held) < 0.1f && idleHeld == 0 && fabsf(soon) < 0.1f && t.upY() > 0.5f, "seaplane: auto-level waits for the stick", b);
        }
        {   // takeoff from a mooring (full throttle, Space held to rotate) gets airborne and stays airborne: the floats leaving the
            // water are not a touchdown, at 60 and 30 fps; then a whole flight like SFSKATE_FLY=2: climb, cruise, throttle back, glide in and land
            int airOk = 0, tries = 0, cycleOk = 0, cycleTries = 0;
            float worstAlt = 1e9f;
            for (int m = 0; m < (int)SP.moored.size(); m++)
                for (float dt : {1.f / 60, 1.f / 30}) {
                    Player q;
                    Seaplanes t = SP;
                    t.mount(m, q);
                    bool air = false; int splashAfter = 0;
                    for (float tm = 0; tm < 14 && t.riding; tm += dt) {
                        Input in; in.push = true;
                        t.update(dt, in, tm > 1 && t.pitch < 0.3f, false, q, W);
                        if (!t.onWater) air = true;
                        if (t.evSplash && air) splashAfter++;
                        t.evSplash = false;
                    }
                    tries++;
                    worstAlt = std::min(worstAlt, t.altitude(W));
                    airOk += t.riding && air && !t.onWater && splashAfter == 0 && t.altitude(W) > 20;
                }
            for (int m = 0; m < 2 && m < (int)SP.moored.size(); m++) {
                Player q;
                Seaplanes t = SP;
                t.mount(m, q);
                bool landed = false;
                for (float tm = 0; tm < 150 && t.riding && !landed; tm += DT) {
                    bool land = tm > 25;
                    Input in; in.push = !land; in.brake = land;
                    bool climb = t.speed > 24 && t.altitude(W) < 80 && t.pitch < 0.25f && !land, dive = false;
                    if (land) { climb = t.pitch < -0.12f; dive = t.pitch > -0.08f && t.altitude(W) > 6; }
                    t.update(DT, in, climb, dive, q, W);
                    landed = land && t.onWater;
                }
                cycleTries++;
                cycleOk += landed && t.riding;
            }
            snprintf(b, sizeof b, "%d/%d takeoffs stay up (lowest %.0f m after 14 s); %d/%d full flights land", airOk, tries, worstAlt, cycleOk, cycleTries);
            check(tries == 6 && airOk == tries && cycleOk == cycleTries, "seaplane: takeoff, climb, glide, land", b);
        }
        {   // landing: upright, level and gentle works; the same touch upside down (or steeply banked) crashes
            auto touch = [&](float pitch, float roll, float spd) {
                Player q;
                Seaplanes t = fly(700, 12, -1700, spd, 0.3f, q);
                t.setPose(0, pitch, roll); t.dir = t.nose();
                for (int i = 0; i < 60 * 6 && t.riding && !t.onWater; i++) t.update(DT, Input{}, false, false, q, W);
                return std::make_pair(t.onWater && t.riding, !t.riding);
            };
            auto up = touch(-0.12f, 0, 35), inv = touch(-0.12f, PI, 35), invSlow = touch(0.f, PI, 22), bank = touch(-0.12f, 1.3f, 35);
            snprintf(b, sizeof b, "upright landed=%d, upside down crashed=%d (slow: %d), steep bank crashed=%d", up.first, inv.second, invSlow.second, bank.second);
            check(up.first && inv.second && invSlow.second && bank.second, "seaplane: upside-down touch crashes", b);
        }
        {   // Fly the same shallow approach over the bay and SFO runway 28R.
            int bay = 0, runway = 0, parked = 0, departed = 0, crashes = 0;
            for (float dt : {1.f / 30, 1.f / 60, 1.f / 120}) {
                const float x = 1650, z = 2262, ground = W.terrain(x, z);
                auto approach = [&](Player& rider, bool dry, float pitch) {
                    auto t = dry ? fly(x, ground + 5, z, 30, .2f, rider) : fly(700, 5, -1700, 30, .2f, rider);
                    rider.addTrick("Roll", 100);
                    t.setPose(0, pitch, 0);
                    for (float time = 0; time < 4 && t.riding && !t.grounded(); time += dt)
                        t.update(dt, Input{}, false, false, rider, W);
                    return t;
                };
                Player swimmer, pilot, diver;
                auto wet = approach(swimmer, false, -.1f);
                bay += wet.riding && wet.onWater && !wet.onLand && wet.evSplash && !wet.evLand && swimmer.score == 100;
                auto steep = approach(diver, true, -.8f);
                crashes += !steep.riding && steep.evCrash && !steep.evLand && diver.score == 0;
                auto t = approach(pilot, true, -.1f);
                if (!t.riding || !t.onLand || t.onWater || !t.evLand || t.evSplash || t.evCrash ||
                    pilot.score != 100 || !pilot.combo.empty() || t.dismount(pilot, W) || t.refusal != Seaplanes::REF_TOO_FAST) continue;
                ++runway;
                Input brake;
                brake.brake = true;
                for (float time = 0; time < 12 && t.riding && t.speed > .1f; time += dt)
                    t.update(dt, brake, false, false, pilot, W);
                Vector3 stop = t.pos;
                if (!t.riding || !t.onLand || t.speed > .1f || !t.spray.empty() ||
                    fabsf(stop.y - ground) > .6f || !t.dismount(pilot, W) || t.nearest(pilot.pos, 16) != 0) continue;
                t.mount(0, pilot);
                if (!t.onLand || t.onWater || Vector3Distance(t.pos, stop) > .01f) continue;
                ++parked;
                Input throttle;
                throttle.push = true;
                for (float time = 0; time < 7 && t.riding; time += dt)
                    t.update(dt, throttle, t.pitch < .25f, false, pilot, W);
                departed += t.riding && !t.grounded() && t.altitude(W) > 10;
            }
            snprintf(b, sizeof b, "bay %d/3, runway %d/3, steep crashes %d/3", bay, runway, crashes);
            check(bay == 3 && runway == 3 && crashes == 3, "seaplane: surface and descent matter", b);
            snprintf(b, sizeof b, "parked and remounted %d/3, airborne again %d/3", parked, departed);
            check(parked == 3 && departed == 3, "seaplane: brake, park and take off at SFO", b);
        }
        {   // This Pacific Heights street used to stop the plane 14 m past the intersection.
            float x = gx(14), z = gz(1);
            Player pilot;
            auto t = fly(x, W.terrain(x, z) + 1.2f, z, 25, .15f, pilot);
            t.setPose(0, -.09f, 0);
            for (int i = 0; i < 80 && t.riding && !t.grounded(); ++i) t.update(DT, {}, false, false, pilot, W);
            Input gas, brake;
            gas.push = brake.brake = true;
            for (int i = 0; i < 90 && t.riding && t.onLand; ++i) t.update(DT, gas, false, false, pilot, W);
            snprintf(b, sizeof b, "%.1f m along the road", t.pos.x - x);
            check(t.riding && t.onLand && !t.evCrash && t.pos.x > x + 30, "seaplane: taxi across a changing grade", b);
            for (int i = 0; i < 360 && t.riding; ++i) t.update(DT, brake, false, false, pilot, W);
            Vector3 stop = t.pos;
            for (int i = 0; i < 60 && t.riding; ++i) t.update(DT, brake, false, false, pilot, W);
            bool held = t.speed == 0 && Vector3Distance(t.pos, stop) < .01f;
            for (int i = 0; i < 120 && t.riding; ++i) t.update(DT, brake, false, true, pilot, W);
            snprintf(b, sizeof b, "brake held=%d, backed up %.1f m", held, stop.x - t.pos.x);
            check(held && t.onLand && t.riding && t.speed < 0 && stop.x - t.pos.x > 4.f,
                  "seaplane: deliberate pushback only", b);
        }
        {   // Flying inverted a few metres over flat ground, the wing (the plane's
            // highest part, now the lowest) hits long before the origin is near; on its side, the wingtip does. A flat stretch of
            // park or beach with nothing over it is found first.
            float fx = 0, fz = 0, g0 = 0;
            bool found = false;
            for (float z = -900; z <= 900 && !found; z += 40)
                for (float x = -1400; x <= 1400 && !found; x += 40) {
                    float c = W.terrain(x, z);
                    bool ok = c > 1.f;
                    for (float dx = 0; dx <= 30 && ok; dx += 3)
                        for (float dz = -8; dz <= 8 && ok; dz += 4) {
                            ok = fabsf(W.terrain(x + dx, z + dz) - c) < 0.12f;
                            for (float hh = 0.3f; hh <= 14 && ok; hh += 1.5f) ok = !W.solidAt({x + dx, c + hh, z + dz});
                        }
                    if (ok) { found = true; fx = x; fz = z; g0 = c; }
                }
            auto skim = [&](float roll, float h) {
                Player q;
                Seaplanes t = fly(fx, g0 + h, fz, 25, 0.1f, q);
                t.setPose(0, 0, roll); t.dir = t.nose();
                for (int i = 0; i < 18 && t.riding; i++) t.update(DT, Input{}, false, false, q, W);   // 0.3 s, 7 m
                return !t.riding;
            };
            bool invLow = skim(PI, 3.0f), invHigh = skim(PI, 4.6f), sideLow = skim(PI / 2, 5.2f), sideHigh = skim(PI / 2, 7.f), uprightLow = skim(0, 2.0f);
            snprintf(b, sizeof b, "flat ground at (%.0f,%.0f) %.1f m: inverted 3.0 m up crashed=%d, 4.6 m=%d; on its side 5.2 m=%d, 7 m=%d; upright 2 m=%d",
                     fx, fz, g0, invLow, invHigh, sideLow, sideHigh, uprightLow);
            check(found && invLow && !invHigh && sideLow && !sideHigh && !uprightLow, "seaplane: inverted wing/wingtip hits the ground", b);
            Player pilot;
            auto t = fly(fx + 6, g0 + 1.2f, fz, 25, .1f, pilot);
            t.setPose(0, -.1f, 0);
            for (int i = 0; i < 40 && t.riding && !t.grounded(); ++i) t.update(DT, Input{}, false, false, pilot, W);
            check(found && t.onLand && t.riding && !t.evCrash, "seaplane: flat terrain away from SFO", W.district(fx, fz));
        }
    }
    {   // Telegraph Hill: the asphalt lies on the ground mesh all over (no grass breaking up through it on the steep
        // climb), and no street runs into Coit Tower's base
        const Color gridAsphalt = withMat(C_ASPHALT, M_STREET);
        int tris = 0, under = 0;
        float worst = 1e9f;
        for (auto& kv : W.builders) {
            const MeshBuilder& m = kv.second;
            size_t r = 0;
            for (size_t t = 0; t + 2 < m.count(); t += 3) {
                while (r < m.c.size() && m.c[r].end <= t) r++;
                if (r == m.c.size() || (memcmp(m.c[r].d, &C_ASPHALT, 4) && memcmp(m.c[r].d, &gridAsphalt, 4))) continue;
                Vector3 P[3];
                for (int k = 0; k < 3; k++) P[k] = {m.v[3 * (t + k)], m.v[3 * (t + k) + 1], m.v[3 * (t + k) + 2]};
                float cx = (P[0].x + P[1].x + P[2].x) / 3, cz = (P[0].z + P[1].z + P[2].z) / 3;
                if (cx < 770 || cx > 990 || cz < -990 || cz > -760) continue;
                tris++;
                for (int a = 0; a <= 4; a++)
                    for (int c = 0; a + c <= 4; c++) {   // points spread over the triangle
                        float u = a / 4.f, v = c / 4.f, w0 = 1 - u - v;
                        Vector3 q = {P[0].x * w0 + P[1].x * u + P[2].x * v, P[0].y * w0 + P[1].y * u + P[2].y * v,
                                     P[0].z * w0 + P[1].z * u + P[2].z * v};
                        float d = q.y - W.terrain(q.x, q.z);
                        worst = std::min(worst, d);
                        if (d < 0.03f) under++;
                    }
            }
        }
        int intoBase = 0;   // street centerline samples within a half street width of the base block (880, -880) +-14
        for (int j = 0; j < W.sf.nj; j++)
            for (int i = 0; i < W.sf.ni; i++)
                for (int d = 0; d < 4; d += 2) {
                    if (!W.sf.nodeOk(i, j) || !W.sf.edge(i, j, d)) continue;
                    Vector2 a = W.sf.node(i, j), e = W.sf.node(i + DI[d], j + DJ[d]);
                    for (int k = 0; k <= 20; k++) {
                        float x = a.x + (e.x - a.x) * k / 20, z = a.y + (e.y - a.y) * k / 20;
                        if (fabsf(x - 880) < 14 + W.sf.roadHalf && fabsf(z + 880) < 14 + W.sf.roadHalf) intoBase++;
                    }
                }
        snprintf(b, sizeof b, "%d tris, %d samples under, lowest %.3f m; %d into Coit base", tris, under, worst, intoBase);
        check(tris > 100 && under == 0 && intoBase == 0, "Telegraph Hill road on the ground", b);
    }
    {   // City Hall: riding south from Civic Center, the front columns and the portico behind them stop the skater
        // (they were mesh only, so the skater rode through the column line at z 351 into the portico at z 352..358)
        float cx = (gx(14) + gx(15)) / 2, cz = (gz(13) + gz(14)) / 2;
        float worst = -1e9f, worstCol = -1e9f;
        for (int lane = 0; lane < 2; lane++) {   // between the middle two columns, then straight at one
            float x = lane == 0 ? cx : cx - 2.5f;
            Sim s; s.spawn(x, cz - 48, PI / 2, 6);
            float maxZ = -1e9f;
            for (int f = 0; f < 60 * 5; f++) {
                Input in; in.push = s.p.speed < 5.f && s.p.state == Player::RIDE;
                s.p.update(1.f / 60, in, W);
                maxZ = std::max(maxZ, s.p.pos.z);
            }
            if (lane == 0) worst = maxZ; else worstCol = maxZ;
        }
        snprintf(b, sizeof b, "between columns reached z %.2f (portico face %.1f), at a column z %.2f (column face %.1f)", worst, cz - 38,
                 worstCol, cz - 39.8f);
        check(worst < cz - 38 && worstCol < cz - 39.8f, "City Hall portico and columns solid", b);
    }
    {   // every Embarcadero pier deck stands out of the bay, and you can skate onto it from the promenade (issue #64:
        // the northernmost one, at z -800, was built a metre under the bay where the shore has run out past the seawall)
        int piers = 0, dry = 0, rides = 0, rode = 0;
        float worstX = 1e9f;
        for (const Platform& p : W.plats) {
            if (p.kind != PK_PIER || p.x1 != 1480 || p.z1 - p.z0 != 30) continue;
            piers++;
            float zc = (p.z0 + p.z1) * 0.5f;
            if (p.h0 > 2.f && !W.isWater(1300, zc + 14.2f, p.h0) && W.ground(1300, zc + 14.2f, p.h0 + 1) > p.h0 - 0.1f) dry++;
            // the open strips of deck either side of the shed (clear of the promenade benches: at 14.2 m one lane grazed
            // the end of one, a knee-high ledge a rolling board doesn't climb)
            for (float z : {zc - 13.8f, zc + 13.8f}) {
                rides++;
                Sim s; s.spawn(1260, z, 0, 3);   // on the promenade (the Embarcadero roadway, south of its north end)
                bool bad = false;
                for (int f = 0; f < 60 * 15 && s.p.pos.x < 1305; f++) {
                    Input in; in.push = s.p.speed < 5.f && s.p.state == Player::RIDE;
                    s.p.update(1.f / 60, in, W);
                    bad |= s.p.state == Player::BAIL || s.p.splashed;
                }
                worstX = std::min(worstX, s.p.pos.x);
                if (!bad && s.p.pos.x >= 1305 && s.p.pos.y > p.h0 - 0.1f) rode++;
            }
        }
        snprintf(b, sizeof b, "%d piers, %d decks above the water, %d of %d rides from the promenade onto the deck (least x %.1f)", piers, dry,
                 rode, rides, worstX);
        check(piers == 7 && dry == piers && rode == rides, "Embarcadero piers skateable from shore", b);
    }
    {   // gulls get lifted clear of the roofs around their circles, and that finishes: a roof whose (top + 5) - 5
        // rounds a hair under its top (the 31.89 m block by the {1240, 700} flock) once kept Birds::init lifting the
        // gull to the same altitude forever and hung the game at startup. Run it on a thread so a hang fails, not stalls.
        static Birds BD;
        auto done = std::async(std::launch::async, [] { BD.init(W); });
        if (done.wait_for(std::chrono::seconds(60)) != std::future_status::ready) {
            check(false, "gull init finishes", "Birds::init still running after 60 s");
            printf("\nSOME CHECKS FAILED (%d failed)\n", fails);
            fflush(stdout);
            std::_Exit(1);
        }
        int gulls = 0, hit = 0;
        char det[160] = "";
        for (const Bird& g : BD.birds) {
            if (!g.gull) continue;
            gulls++;
            float reach = 25.f * 1.415f + g.radius * 1.25f + 2.f;   // as gullReach in birds.cpp
            for (const Platform& pl : W.plats) {
                if (pl.kind != PK_BUILDING && pl.kind != PK_DECK) continue;
                float top = std::max(pl.h0, pl.h1);
                if (top < 8.f) continue;
                float cx = clampf(g.home.x, pl.x0, pl.x1), cz = clampf(g.home.z, pl.z0, pl.z1);
                if (sq(cx - g.home.x) + sq(cz - g.home.z) >= sq(reach)) continue;
                if (pl.base < g.alt + 5.f - 1e-3f && top > g.alt - 5.f + 1e-3f) {   // its band cuts the roof
                    hit++;
                    snprintf(det, sizeof det, " (gull at %.0f,%.0f alt %.2f vs roof %.2f..%.2f)", g.home.x, g.home.z, g.alt, pl.base, top);
                }
            }
        }
        snprintf(b, sizeof b, "%d gulls, %d roof clashes%s", gulls, hit, det);
        check(gulls >= 30 && hit == 0, "gull init finishes clear of roofs", b);
    }
    {   // roads far from the origin are draped whole: strips laid in Menlo Park (El Camino Real), Oakland and out east,
        // straight and diagonal, wide and paint-thin, cover their full area on the ground (float rounding in world
        // coordinates once dropped pieces there). Runs last: it adds geometry to the world.
        struct Strip { Vector2 a, b; float half; };
        const float ecr = W.mp.node(6, 0).x;
        const Strip strips[] = {{{ecr, 8800}, {ecr, 10400}, 11}, {{ecr - 300, 9000}, {ecr + 500, 9700}, 11},
                                {{4093, 0}, {4093, 900}, 0.06f}, {{4080, 500}, {4600, 820}, 7}, {{6000, 3000}, {6300, 3000}, 0.06f},
                                {{4088.5f, 500}, {4091.1f, 500}, 0.3f}};
        int bad = 0;
        char det[96] = "";
        for (auto& kv : W.builders) kv.second.frozen = false;   // generation is over (no bake here): these strips may go anywhere
        for (int k = 0; k < (int)(sizeof strips / sizeof strips[0]); k++) {
            const Strip& st = strips[k];
            Color mark = col(1, 2, 3 + k, M_GROUND);   // a color nothing else uses
            roadStrip(W, st.a, st.b, st.half, st.half, 0, 0.08f, mark);
            double area = 0;
            int under = 0;
            for (auto& kv : W.builders) {
                const MeshBuilder& m = kv.second;
                size_t r = 0;
                for (size_t t = 0; t + 2 < m.count(); t += 3) {
                    while (r < m.c.size() && m.c[r].end <= t) r++;
                    if (r == m.c.size() || memcmp(m.c[r].d, &mark, 4)) continue;
                    double ax = m.v[3 * t], az = m.v[3 * t + 2];
                    double ux = m.v[3 * (t + 1)] - ax, uz = m.v[3 * (t + 1) + 2] - az, vx = m.v[3 * (t + 2)] - ax, vz = m.v[3 * (t + 2) + 2] - az;
                    area += (ux * vz - vx * uz) / 2;
                    for (int q = 0; q < 3; q++)
                        if (m.v[3 * (t + q) + 1] - W.terrain(m.v[3 * (t + q)], m.v[3 * (t + q) + 2]) < 0.05f) under++;
                }
            }
            double want = Vector2Distance(st.a, st.b) * 2 * st.half;
            if (fabs(area - want) > want * 0.002 + 0.01 || under) {
                bad++;
                snprintf(det, sizeof det, " (strip %d: %.2f of %.2f m2, %d under)", k, area, want, under);
            }
        }
        snprintf(b, sizeof b, "%d of %d strips short%s", bad, (int)(sizeof strips / sizeof strips[0]), det);
        check(bad == 0, "far-off roads draped whole", b);
    }
    {   // #137: Victorian bay windows are solid: a skater rolling into one stops at its face, one riding past is not held
        int tried = 0, stopped = 0, stoppedOk = 0, passTried = 0, passOk = 0;
        float worstOff = 0;
        char det[160] = "";
        int nb = (int)W.bayPlats.size(), stride = std::max(1, nb / 60);
        for (int k = 0; k < nb && tried < 60; k += stride) {
            Platform& pl = W.plats[W.bayPlats[k].first];
            Vector2 out = W.bayPlats[k].second, tg = {-out.y, out.x};
            float hd = (out.x != 0 ? pl.x1 - pl.x0 : pl.z1 - pl.z0) / 2;   // half the projection: center to face
            Vector2 mid = {(pl.x0 + pl.x1) / 2, (pl.z0 + pl.z1) / 2};
            auto at = [&](float o, float t) { return Vector2{mid.x + out.x * o + tg.x * t, mid.y + out.y * o + tg.y * t}; };
            // only bays with a clear street in front and along them, judged with the bay itself taken away
            float savedBase = pl.base;
            pl.base = 1e9f;
            auto clearAt = [&](float o, float t) {
                Vector2 q2 = at(o, t);
                Vector3 q = {q2.x, W.ground(q2.x, q2.y, 500), q2.y};
                return !W.collide(q, 0.45f, q.y, 1.7f, nullptr) && W.houseAt(q.x, q.z, q.y) < 0;
            };
            bool clrIn = true, clrAlong = true;
            for (float o = hd; o <= 9.f + hd && clrIn; o += 0.5f) clrIn = clearAt(o, 0);
            for (float t = -6.f; t <= 6.f && clrAlong; t += 0.5f) clrAlong = clearAt(hd + 0.9f, t);
            pl.base = savedBase;
            tried++;
            bool hover = pl.base > W.terrain(mid.x, mid.y) + 1.5f;   // a Sunset bay on its brackets: you pass under it
            if (clrIn && !hover) {   // ride at the bay from the street
                Vector2 s0 = at(hd + 9.f, 0);
                Sim s;
                s.spawn(s0.x, s0.y, atan2f(-out.y, -out.x), 5.f);
                Input in; in.push = true;
                s.run(60 * 6, in);
                float dist = (s.p.pos.x - mid.x) * out.x + (s.p.pos.z - mid.y) * out.y - hd;   // rider's distance from the face
                stopped++;
                worstOff = std::max(worstOff, fabsf(dist - 0.4f));
                if (dist > 0.1f && dist < 0.7f) stoppedOk++;
            }
            if (clrAlong) {   // ride along the sidewalk past the bay (where the same ride without the bay gets through)
                Vector2 s0 = at(hd + 0.9f, -6.f);
                auto ride = [&]() {
                    Sim s;
                    s.spawn(s0.x, s0.y, atan2f(tg.y, tg.x), 4.f);
                    Input in; in.push = true;
                    s.run(60 * 2, in);
                    return (s.p.pos.x - s0.x) * tg.x + (s.p.pos.z - s0.y) * tg.y > 6.f;
                };
                pl.base = 1e9f;
                bool openRide = ride();
                pl.base = savedBase;
                if (openRide) { passTried++; if (ride()) passOk++; }
            }
        }
        snprintf(det, sizeof det, "%d bay boxes; %d/%d rides stop at the face (worst %.2f m off), %d/%d rides along pass", nb, stoppedOk, stopped, worstOff, passOk, passTried);
        check(nb > 100 && stopped >= 5 && stoppedOk == stopped, "bay windows stop a skater", det);
        check(passTried >= 5 && passOk == passTried, "ride past bay windows not blocked", det);
    }
    // the sky basis follows the camera's own up: a rolled or inverted seaplane camera turns the sky with the world,
    // and a nose-straight-up camera (or a zero up) still gives an orthonormal basis
    {
        char det[200] = "";
        bool ok = true; float worst = 0;
        auto test = [&](Vector3 f, Vector3 u, bool expectUp) {
            f = Vector3Normalize(f);
            Vector3 r, up; skyBasis(f, u, r, up);
            float o = fabsf(Vector3Length(r) - 1) + fabsf(Vector3Length(up) - 1) + fabsf(Vector3DotProduct(r, f)) + fabsf(Vector3DotProduct(up, f)) + fabsf(Vector3DotProduct(r, up));
            if (!(o < 1e-3f)) ok = false;
            if (expectUp) {
                Vector3 want = Vector3Subtract(u, Vector3Scale(f, Vector3DotProduct(u, f)));
                worst = std::max(worst, Vector3Length(Vector3Subtract(up, Vector3Normalize(want))));
            }
        };
        Vector3 f{0.6f, 0.2f, 0.77f};
        for (int deg = 0; deg < 360; deg += 15) {   // roll the camera about its view direction through a full turn
            Vector3 r0 = Vector3Normalize(Vector3CrossProduct(f, {0, 1, 0}));
            Vector3 u0 = Vector3CrossProduct(r0, f);
            test(f, Vector3RotateByAxisAngle(u0, Vector3Normalize(f), deg * DEG2RAD), true);
        }
        test({0, 1, 0}, {0, 1, 0}, false); test({0, -1, 0}, {0, 1, 0}, false); test({0, 1, 0}, {0, 0, 0}, false);   // exactly vertical
        test({0, 1, 0}, {1, 0, 0}, true);
        Vector3 r, up; skyBasis(Vector3Normalize({1, 0, 0}), {0, -1, 0}, r, up);   // inverted flight: sky-up points at the ground
        bool inv = up.y < -0.99f;
        snprintf(det, sizeof det, "orthonormal %d, matches cam.up within %.4f, inverted up.y %.2f", ok, worst, up.y);
        check(ok && worst < 1e-3f && inv, "sky basis follows the rolled camera up", det);
    }
    // releasing Shift during land pushback decelerates smoothly instead of snapping negative speed straight to 0
    {
        Seaplanes sp;
        Seaplanes::Moor m{};
        m.pos = {1520.f, AIRPORT_Y, 2200.f};
        m.yaw = 0.f; m.onLand = true;
        sp.moored.push_back(m);
        Player p;
        sp.mount(0, p);
        sp.speed = -2.5f;
        sp.throttle = 0.f;
        Input in{};
        in.brake = true;
        sp.update(0.05f, in, false, false, p, W);
        bool smooth = sp.speed < -0.5f && sp.speed > -2.5f;
        char det[128];
        snprintf(det, sizeof det, "after 0.05s release speed=%.2f (from -2.50)", sp.speed);
        check(smooth, "Seaplane pushback release decelerates smoothly", det);
    }
    // boarding a seaplane mid-air over water must not trap the skater over water when the plane crashes
    {
        Seaplanes sp;
        sp.place(W);
        Player p;
        Vector3 dry = W.spots[0].pos;
        p.spawn(dry, W.spots[0].yaw);
        p.safePos = dry;
        // Simulate mid-air boarding right next to a moored seaplane over the bay
        p.state = Player::AIR;
        p.pos = {sp.moored[0].pos.x, sp.moored[0].pos.y + 1.5f, sp.moored[0].pos.z};
        sp.mount(0, p);
        // Crash into water nose-down at high speed
        sp.pos = {sp.moored[0].pos.x, 1.0f, sp.moored[0].pos.z};
        sp.onWater = false;
        sp.onLand = false;
        sp.speed = 35.f;
        sp.setPose(sp.yaw, -0.8f, 0.f);
        sp.update(0.1f, Input{}, false, false, p, W);
        bool crashed = sp.evCrash && !sp.riding;
        bool onDry = !W.isWater(p.pos.x, p.pos.z, p.pos.y) && p.pos.y >= 0.f;
        char det[160];
        snprintf(det, sizeof det, "crashed=%d pos=(%.1f,%.1f,%.1f) water=%d", (int)crashed, p.pos.x, p.pos.y, p.pos.z,
                 (int)W.isWater(p.pos.x, p.pos.z, p.pos.y));
        check(crashed && onDry, "Seaplane mid-air over-water mount respawns on dry land after crash", det);
    }
}
