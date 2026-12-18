// Headless checks: powerslides, skitching, tactile telemetry, enterable shops, neighborhoods, Menlo Santa Cruz Ave.
#include "sim_harness.h"

void testFeatures() {
    char b[256];
    {
        std::vector<std::pair<float, int>> indexed, reference;
        int compared = 0, mismatches = 0;
        for (size_t k = 0; k < W.interiorSrc.size(); k += 53) {
            const House& anchor = W.houses[W.interiorSrc[k].houseIdx];
            Vector3 cam = {anchor.x0, anchor.floorY + 1.f, anchor.z0};
            W.nearbyRooms(cam, indexed);
            reference.clear();
            for (int i = 0; i < (int)W.interiorSrc.size(); ++i) {
                const House& h = W.houses[W.interiorSrc[i].houseIdx];
                if (fabsf((h.x0 + h.x1) * .5f - cam.x) > INTERIOR_LOAD + 20.f ||
                    fabsf((h.z0 + h.z1) * .5f - cam.z) > INTERIOR_LOAD + 20.f) continue;
                float dx = std::max({h.x0 - cam.x, 0.f, cam.x - h.x1});
                float dz = std::max({h.z0 - cam.z, 0.f, cam.z - h.z1});
                float dy = std::max({h.floorY - cam.y, 0.f, cam.y - (h.floorY + 3.6f)});
                float d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (d < INTERIOR_LOAD) reference.emplace_back(d, i);
            }
            std::sort(reference.begin(), reference.end());
            mismatches += indexed != reference;
            ++compared;
        }
        snprintf(b, sizeof b, "%d mismatches at %d cameras", mismatches, compared);
        check(compared > 0 && !mismatches, "room selection matches full scan in order", b);
    }
    // powerslides / speed-check drifts: scrub speed faster than coasting and plain braking, tilt board, set slideAmt/wheels,
    // award Speed Check / Powerslide on clean exit, drift longer on wet streets, and work on hills and via dedicated slide key
    {
        auto runFlat = [&](Input in, int frames, float wet, float& peakAmt, float& peakAng, float& peakSpd, bool& evStart, float& wheelDist) {
            Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 16.f);
            s.p.parked = false;
            peakAmt = peakAng = peakSpd = wheelDist = 0; evStart = false;
            for (int f = 0; f < frames; f++) {
                s.p.update(1.f / 60, in, W, wet);
                peakAmt = std::max(peakAmt, s.p.slide.amt);
                peakAng = std::max(peakAng, fabsf(s.p.slide.angle));
                peakSpd = std::max(peakSpd, s.p.slide.speed);
                evStart |= s.p.ev.slideStart;
                wheelDist = std::max(wheelDist, Vector3Distance(s.p.slide.wheelFront, s.p.slide.wheelRear));
            }
            return s;
        };
        float a0, ang0, sp0, wd0; bool ev0;
        Sim sCoast = runFlat(Input{}, 45, 0.f, a0, ang0, sp0, ev0, wd0);
        Input brk; brk.brake = true;
        Sim sBrake = runFlat(brk, 45, 0.f, a0, ang0, sp0, ev0, wd0);
        float braking = sBrake.p.brakePose;
        Sim released = sBrake; released.run(30, Input{});
        check(braking > .85f && fabsf(released.p.brakePose) < .02f && sCoast.p.brakePose == 0.f,
              "braking pose loads and releases", "");
        Input sl; sl.brake = true; sl.steer = 1.f;
        float peakAmt = 0, peakAng = 0, peakSlideSpd = 0, wheelDist = 0; bool evSlideStart = false;
        Sim sDry = runFlat(sl, 45, 0.f, peakAmt, peakAng, peakSlideSpd, evSlideStart, wheelDist);
        float drySpd = sDry.p.speed;
        // release powerslide and verify clean recovery to straight ride + speed-check / powerslide scoring
        sDry.run(40, Input{});
        bool cleanExit = sDry.p.state == Player::RIDE && sDry.p.slide.amt < 0.05f && fabsf(sDry.p.slide.angle) < 0.08f;
        bool scoredSlide = sDry.p.score >= 150 &&
            (sDry.p.subPopup.find("Powerslide") != std::string::npos || sDry.p.subPopup.find("Speed Check") != std::string::npos ||
             sDry.p.popup.find("Powerslide") != std::string::npos || sDry.p.popup.find("Speed Check") != std::string::npos);

        // wet street drift: slipperier / scrubs slower than dry, still scrubs faster than coasting
        float wAmt = 0, wAng = 0, wSpd = 0, wWd = 0; bool wEv = false;
        Sim sWet = runFlat(sl, 45, 1.f, wAmt, wAng, wSpd, wEv, wWd);
        float wetSpd = sWet.p.speed;

        // dedicated slide input (Ctrl/X) without brake key
        Input ded; ded.slide = true; ded.steer = -1.f;
        float dAmt = 0, dAng = 0, dSpd = 0, dWd = 0; bool dEv = false;
        Sim sDed = runFlat(ded, 30, 0.f, dAmt, dAng, dSpd, dEv, dWd);
        bool dedNegAngle = sDed.p.slide.angle < -0.5f;
        sDed.run(35, Input{});

        // downhill speed-check on Twin Peaks hill
        Sim sHillCoast; sHillCoast.spawn(-282, 878, -0.6f, 10.f); sHillCoast.p.parked = false;
        sHillCoast.run(60, Input{});
        Sim sHillSlide; sHillSlide.spawn(-282, 878, -0.6f, 10.f); sHillSlide.p.parked = false;
        sHillSlide.run(20, Input{});
        sHillSlide.run(40, sl);
        float hillSlideSpd = sHillSlide.p.hspeed();
        sHillSlide.run(30, Input{});

        snprintf(b, sizeof b, "coast=%.1f brake=%.1f drySlide=%.1f wetSlide=%.1f amt=%.2f ang=%.0fdeg ev=%d wDist=%.2f score=%lld hill=%.1f vs %.1f",
                 sCoast.p.speed, sBrake.p.speed, drySpd, wetSpd, peakAmt, peakAng * RAD2DEG, evSlideStart, wheelDist, sDry.p.score, hillSlideSpd, sHillCoast.p.hspeed());
        check(evSlideStart && peakAmt > 0.7f && peakAng > 45.f * DEG2RAD && peakSlideSpd > 5.f && wheelDist > 0.35f &&
              drySpd < sCoast.p.speed - 5.f && drySpd < sBrake.p.speed - 1.5f && cleanExit && scoredSlide &&
              wetSpd > drySpd + 0.5f && wetSpd < sCoast.p.speed - 3.f &&
              dEv && dAmt > 0.6f && dedNegAngle && sDed.p.state == Player::RIDE &&
              hillSlideSpd < sHillCoast.p.hspeed() - 3.f && sHillSlide.p.state == Player::RIDE,
              "powerslide / speed-check drift", b);
    }
    // skitching: rear-bumper detection, attach + evSkitchGrab, uphill/forward tow without collision,
    // balance weaving + bail when pegged, and Space / E-release slingshot launch with boost, trick & grace window
    {
        Traffic T; T.init(W);
        Player dummy; dummy.spawn({0, 500, 0}, 0);
        for (int f = 0; f < 90; f++) T.update(1.f / 60, W, dummy);

        // Find a moving car (preferring one climbing or moving briskly on an open road)
        int targetCar = -1, uphillCar = -1;
        for (int k = 0; k < (int)T.cars.size(); k++) {
            const Car& c = T.cars[k];
            if (!c.placed || c.speed < 5.0f || c.uturn >= 0.f) continue;
            if (targetCar < 0) targetCar = k;
            if (c.pitch > 0.03f && uphillCar < 0) uphillCar = k;
        }
        int carIdx = uphillCar >= 0 ? uphillCar : targetCar;
        Traffic T2 = T, T3 = T; // identical post-warmup traffic snapshots for E-release and balance-bail subtests
        bool foundValid = false, grabbed = false, evGrab = false, towedClean = false;
        bool spaceLaunched = false, spaceBoosted = false, spaceTrick = false, spaceGraceSafe = false, spaceHitstop = false, spaceEvRel = false;
        bool relLaunched = false, relBoosted = false, relGraceSafe = false;
        int relEndState = -1; std::string relEndWhy;
        bool balWeaved = false, balBailed = false;
        float distTowed = 0, dyTowed = 0, launchSpd = 0, carSpdBefore = 0;
        const char* carLabel = "";

        if (carIdx >= 0) {
            // 1) Attach, get towed while balancing, then slingshot launch with Space
            auto placeBehind = [&](Traffic& tr, int idx, Player& pl) {
                Vector3 pos{}, hand{}; float yaw = 0, pitch = 0, spd = 0;
                if (!tr.skitchPose(idx, 0.f, W, pos, hand, yaw, pitch, spd)) return false;
                pl.spawn(pos, yaw);
                pl.parked = false;
                pl.speed = spd;
                return true;
            };
            SetRandomSeed(7100);
            Player pl;
            if (placeBehind(T, carIdx, pl)) {
                SkitchTarget st = T.findSkitchTarget(pl.pos, pl.yaw);
                foundValid = st.valid() && st.carIdx == carIdx && st.label && st.label[0] != '\0';
                carLabel = st.label ? st.label : "";

                Input grabIn; grabIn.skitch = true; grabIn.skitchPressed = true;
                pl.update(1.f / 60, grabIn, W);
                grabbed = T.trySkitch(grabIn, W, pl);
                evGrab = pl.ev.skitchGrab;
                T.update(1.f / 60, W, pl);
                T.interact(pl);

                Vector3 p0 = pl.pos;
                bool crashedDuringTow = false;
                for (int f = 0; f < 90 && pl.state == Player::SKITCH; f++) {
                    Input in; in.skitch = true;
                    in.steer = pl.balance > 0.08f ? -1.f : (pl.balance < -0.08f ? 1.f : 0.f);
                    if (fabsf(pl.skitch.weave) > 0.02f) balWeaved = true;
                    carSpdBefore = std::max(carSpdBefore, pl.skitch.speed);
                    pl.update(1.f / 60, in, W);
                    T.update(1.f / 60, W, pl);
                    T.interact(pl);
                    if (pl.state == Player::BAIL || T.evCrash) crashedDuringTow = true;
                }
                distTowed = Vector3Distance(p0, pl.pos);
                dyTowed = pl.pos.y - p0.y;
                towedClean = pl.state == Player::SKITCH && !crashedDuringTow && distTowed > 4.f;

                if (pl.state == Player::SKITCH) {
                    float preSpd = pl.skitch.speed;
                    Input launchIn; launchIn.ollie = true; launchIn.ollieHeld = true;
                    pl.update(1.f / 60, launchIn, W);
                    spaceEvRel = pl.ev.skitchRelease;
                    spaceHitstop = pl.fx.hitstopT >= 0.025f;
                    spaceLaunched = pl.state == Player::AIR;
                    launchSpd = pl.hspeed();
                    spaceBoosted = launchSpd > preSpd + 2.5f;
                    for (const auto& tn : pl.combo)
                        if (tn.find("Skitch") != std::string::npos) spaceTrick = true;
                    bool graceBail = false;
                    // Run through grace window right behind/past the car with T.interact active
                    for (int f = 0; f < 35; f++) {
                        pl.update(1.f / 60, Input{}, W);
                        T.update(1.f / 60, W, pl);
                        T.interact(pl);
                        if (pl.state == Player::BAIL || T.evCrash) graceBail = true;
                    }
                    spaceGraceSafe = !graceBail;
                }
            }

            // 2) Separate traffic snapshot: E hold-and-release slingshot launch (no Space)
            {
                SetRandomSeed(7200);
                Player p2;
                if (placeBehind(T2, carIdx, p2)) {
                    Input hold; hold.skitch = true;
                    p2.update(1.f / 60, hold, W);
                    T2.trySkitch(hold, W, p2);
                    T2.update(1.f / 60, W, p2);
                    T2.interact(p2);
                    for (int f = 0; f < 40 && p2.state == Player::SKITCH; f++) {
                        Input in; in.skitch = true;
                        in.steer = p2.balance > 0.08f ? -1.f : (p2.balance < -0.08f ? 1.f : 0.f);
                        p2.update(1.f / 60, in, W);
                        T2.update(1.f / 60, W, p2);
                        T2.interact(p2);
                    }
                    if (p2.state == Player::SKITCH) {
                        float preSpd = p2.skitch.speed;
                        p2.update(1.f / 60, Input{}, W); // release E after >= 0.28s hold
                        relLaunched = p2.state == Player::RIDE && p2.ev.skitchRelease && p2.skitch.graceT > 0.4f;
                        relBoosted = p2.speed > preSpd + 2.5f;
                        bool bailed = false;
                        for (int f = 0; f < 30; f++) {
                            p2.update(1.f / 60, Input{}, W);
                            T2.update(1.f / 60, W, p2);
                            T2.interact(p2);
                            if (p2.state == Player::BAIL || T2.evCrash) bailed = true;
                        }
                        relGraceSafe = !bailed;
                        relEndState = p2.state; relEndWhy = p2.subPopup;
                    } else { relEndState = p2.state; relEndWhy = p2.subPopup; }
                }
            }

            // 3) Pegging balance during skitch bails cleanly
            {
                SetRandomSeed(7300);
                Player p3;
                if (placeBehind(T3, carIdx, p3)) {
                    Input hold; hold.skitch = true;
                    p3.update(1.f / 60, hold, W);
                    T3.trySkitch(hold, W, p3);
                    T3.update(1.f / 60, W, p3);
                    for (int f = 0; f < 240 && p3.state == Player::SKITCH; f++) {
                        Input lean; lean.skitch = true; lean.steer = 1.f; // push hard one way to peg balance
                        p3.update(1.f / 60, lean, W);
                        T3.update(1.f / 60, W, p3);
                        T3.interact(p3);
                    }
                    balBailed = p3.state == Player::BAIL && p3.subPopup.find("skitching") != std::string::npos;
                }
            }
        }
        W.vehicleTops.clear();
        snprintf(b, sizeof b, "car=%d(%s) found=%d grab=%d ev=%d tow=%.1fm(dy=%.2f) weave=%d balBail=%d spLaunch=%d(%.1f vs %.1f) trick=%d hs=%d evRel=%d grace=%d rel=%d/%d/%d(st=%d '%s')",
                 carIdx, carLabel, foundValid, grabbed, evGrab, distTowed, dyTowed, balWeaved, balBailed,
                 spaceLaunched, launchSpd, carSpdBefore, spaceTrick, spaceHitstop, spaceEvRel, spaceGraceSafe,
                 relLaunched, relBoosted, relGraceSafe, relEndState, relEndWhy.c_str());
        check(foundValid && grabbed && evGrab && towedClean && balWeaved && balBailed &&
              spaceLaunched && spaceBoosted && spaceTrick && spaceHitstop && spaceEvRel && spaceGraceSafe &&
              relLaunched && relBoosted && relGraceSafe,
              "skitching grab, tow, balance, launch", b);
    }
    // tactile feedback events: big stomp sets hitstopT + evBigStomp + stompAmt; tiny hop does not;
    // rail grind sets grindIntensity > 0, valid grindTruckPos & unit grindDir
    {
        // Big clean stomp (high fall speed + long air time)
        Sim big; big.spawn(1045 + 2.4f, -80, PI / 2);
        big.p.state = Player::AIR; big.p.pos.y += 0.1f;
        big.p.vel = Vector3Scale(big.p.fwd(), 10.f); big.p.vy = -10.5f;
        big.p.combo = {"Ollie"}; big.p.comboPts = 100; big.p.airTime = 1.3f;
        bool sawBigStomp = false; float maxHs = 0, maxStomp = 0, maxImpact = 0;
        big.run(20, Input{}, [&](Player& q) {
            sawBigStomp |= q.ev.bigStomp;
            maxHs = std::max(maxHs, q.fx.hitstopT);
            maxStomp = std::max(maxStomp, q.fx.stompAmt);
            maxImpact = std::max(maxImpact, q.fx.landImpact);
            return q.ev.land;
        });

        // Tiny hop: should NOT trigger ev.bigStomp or fx.hitstopT
        Sim tiny; tiny.spawn(1045 + 2.4f, -80, PI / 2, 6.f);
        tiny.p.state = Player::AIR; tiny.p.pos.y += 0.08f;
        tiny.p.vel = Vector3Scale(tiny.p.fwd(), 6.f); tiny.p.vy = -2.2f;
        tiny.p.airTime = 0.25f;
        bool tinyBigStomp = false; float tinyHs = 0;
        tiny.run(20, Input{}, [&](Player& q) {
            tinyBigStomp |= q.ev.bigStomp;
            tinyHs = std::max(tinyHs, q.fx.hitstopT);
            return q.ev.land;
        });

        // Grind spark telemetry on Embarcadero flat bar
        Sim gr; gr.spawn(1186, -238, 0, 8.f);
        gr.run(60, Input{}, [](Player& q) { return q.pos.x > 1193.5f; });
        Input pop; pop.ollie = true; gr.run(1, pop);
        bool enteredGrind = gr.run(90, Input{}, [](Player& q) { return q.state == Player::GRIND; });
        float peakGrindInt = 0, dirLen = 0, truckDist = 99;
        for (int f = 0; f < 15 && gr.p.state == Player::GRIND; f++) {
            Input bal; bal.steer = gr.p.balance > 0.1f ? -1.f : (gr.p.balance < -0.1f ? 1.f : 0.f);
            gr.run(1, bal);
            peakGrindInt = std::max(peakGrindInt, gr.p.grindIntensity);
            dirLen = Vector3Length(gr.p.grindDir);
            truckDist = std::min(truckDist, Vector3Distance(gr.p.grindTruckPos, gr.p.pos));
        }

        snprintf(b, sizeof b, "bigStomp=%d hs=%.3fs stomp=%.2f imp=%.2f | tinyStomp=%d tinyHs=%.3f | grind=%d int=%.2f dirLen=%.2f truckD=%.2f",
                 sawBigStomp, maxHs, maxStomp, maxImpact, tinyBigStomp, tinyHs, enteredGrind, peakGrindInt, dirLen, truckDist);
        check(sawBigStomp && maxHs >= 0.028f && maxHs <= 0.050f && maxStomp > 0.5f && maxImpact > 0.5f &&
              !tinyBigStomp && tinyHs == 0.f &&
              enteredGrind && peakGrindInt > 0.2f && fabsf(dirLen - 1.f) < 0.02f && truckDist < 0.4f,
              "tactile feedback telemetry & events", b);
    }
    // enterable shops & cafes: all 5 commercial interior kinds exist, front doors are unobstructed by outdoor props,
    // and skaters can roll straight inside cleanly without falling through floors, snagging on doorway props, or popping through ceilings
    {
        int totalShops = 0, byKind[6] = {0};
        std::vector<int> shopIdx;
        for (int i = 0; i < (int)W.houses.size(); i++) {
            const House& h = W.houses[i];
            if (h.shopKind >= 1 && h.shopKind <= 5) {
                totalShops++;
                byKind[h.shopKind]++;
                shopIdx.push_back(i);
            }
        }
        int doorPropBlock = 0;
        for (int idx : shopIdx) {
            const House& h = W.houses[idx];
            Vector2 mouth = {(h.doorOut.x + h.doorIn.x) * 0.5f, (h.doorOut.y + h.doorIn.y) * 0.5f};
            for (const StaticPropInst& sp : W.staticProps) {
                if (sp.kind != inst::SP_CAFETABLE && sp.kind != inst::SP_PARKLET &&
                    sp.kind != inst::SP_MENU_AFRAME && sp.kind != inst::SP_PLANTER) continue;
                float minClear = (sp.kind == inst::SP_PARKLET) ? 1.4f : (sp.kind == inst::SP_CAFETABLE ? 1.15f : 0.75f);
                if (Vector2Distance({sp.x, sp.z}, mouth) < minClear || Vector2Distance({sp.x, sp.z}, h.doorOut) < minClear) {
                    doorPropBlock++;
                    break;
                }
            }
        }
        int tried = 0, enteredOk = 0, floorOk = 0, ollieOk = 0;
        int stride = std::max(1, (int)shopIdx.size() / 36);
        for (int k = 0; k < (int)shopIdx.size() && tried < 36; k += stride) {
            int idx = shopIdx[k];
            const House& h = W.houses[idx];
            tried++;
            Sim s;
            Vector2 st = h.nRoute >= 2 ? h.route[0] : h.doorOut;
            Vector2 nx = h.nRoute >= 2 ? h.route[1] : h.doorIn;
            s.spawn(st.x, st.y, atan2f(nx.y - st.y, nx.x - st.x), 3.2f);
            bool in = rideRoute(s, h, true);
            if (!in) continue;
            enteredOk++;
            float minY = s.p.pos.y, maxY = s.p.pos.y;
            bool fell = false;
            // Roll deeper into the shop interior and check floor integrity
            Input roll; roll.push = false;
            s.run(45, roll, [&](Player& p) {
                minY = std::min(minY, p.pos.y);
                maxY = std::max(maxY, p.pos.y);
                if (p.pos.y < h.floorY - 0.25f) fell = true;
                return p.state == Player::BAIL;
            });
            if (!fell && fabsf(s.p.pos.y - h.floorY) < 0.25f && s.p.state != Player::BAIL) floorOk++;
            // Ollie inside: stays under the ceiling and lands back on the shop floor
            float oy0 = s.p.pos.y, oPeak = oy0;
            Input oj; oj.ollie = true; s.run(1, oj);
            s.run(90, Input{}, [&](Player& p) { oPeak = std::max(oPeak, p.pos.y); return false; });
            if (W.houseAt(s.p.pos.x, s.p.pos.z, s.p.pos.y) >= 0 && oPeak - oy0 < 2.2f && s.p.pos.y >= h.floorY - 0.2f)
                ollieOk++;
        }
        bool allKinds = byKind[1] > 0 && byKind[2] > 0 && byKind[3] > 0 && byKind[4] > 0 && byKind[5] > 0;
        snprintf(b, sizeof b, "%d shops (cafe=%d bak=%d book=%d rec=%d skate=%d), doorPropBlock=%d, entered=%d/%d floorOk=%d/%d ollieOk=%d/%d",
                 totalShops, byKind[1], byKind[2], byKind[3], byKind[4], byKind[5], doorPropBlock, enteredOk, tried, floorOk, tried, ollieOk, tried);
        check(totalShops >= 50 && allKinds && doorPropBlock == 0 && enteredOk >= tried - 1 && floorOk == enteredOk && ollieOk >= enteredOk - 1,
              "enterable shops & cafes skate cleanly", b);
    }
    // Pier 39, Chinatown, North Beach & Mission storefronts, multi-style/CJK signage, and boardwalk clearance
    {
        int p39Signs = 0, nbSigns = 0, misSigns = 0, ctSigns = 0, ctCjkChars = 0;
        int styleCnt[3] = {0, 0, 0}, vertSigns = 0;
        for (const FacadeSign& s : W.signs) {
            int st = s.flags & SIGN_STYLE_MASK;
            if (st < 3) styleCnt[st]++;
            if (s.flags & SIGN_VERTICAL) vertSigns++;
            float x = s.origin.x, y = s.origin.y, z = s.origin.z;
            if (x >= 990.f && x <= 1060.f && z >= -1300.f && z <= -1105.f && y >= 2.0f) p39Signs++;
            if (x > 580.f && x <= 1160.f && z >= -985.f && z < -655.f) nbSigns++;
            if (x > -100.f && x <= 420.f && z > 640.f && z < 1200.f) misSigns++;
            if (x > 580.f && x <= 835.f && z >= -655.f && z < -435.f) {
                ctSigns++;
                for (uint16_t k = 0; k < s.textLen && s.textOff + k < W.signChars.size(); k++) {
                    uint8_t ch = W.signChars[s.textOff + k];
                    if (ch >= 48 && ch <= 63) ctCjkChars++;
                }
            }
        }
        int p39Props = 0, p39CenterBlocked = 0, nbProps = 0, misProps = 0, ctLanterns = 0;
        for (const StaticPropInst& sp : W.staticProps) {
            bool isDining = sp.kind == inst::SP_CAFETABLE || sp.kind == inst::SP_PARKLET ||
                            sp.kind == inst::SP_MENU_AFRAME || sp.kind == inst::SP_PLANTER;
            if (sp.x >= 990.f && sp.x <= 1060.f && sp.z >= -1300.f && sp.z <= -1105.f && isDining) {
                p39Props++;
                if (sp.x > 1011.f && sp.x < 1039.f) p39CenterBlocked++;
            }
            if (sp.x > 580.f && sp.x <= 1160.f && sp.z >= -985.f && sp.z < -655.f && isDining) nbProps++;
            if (sp.x > -100.f && sp.x <= 420.f && sp.z > 640.f && sp.z < 1200.f && isDining) misProps++;
            if (sp.x > 580.f && sp.x <= 835.f && sp.z >= -655.f && sp.z < -435.f && sp.kind == inst::SP_LANTERN) ctLanterns++;
        }
        snprintf(b, sizeof b, "P39 signs=%d props=%d(ctrBlk=%d) | NB signs=%d props=%d | Mis signs=%d props=%d | CT signs=%d cjk=%d lant=%d | styles=%d/%d/%d vert=%d",
                 p39Signs, p39Props, p39CenterBlocked, nbSigns, nbProps, misSigns, misProps, ctSigns, ctCjkChars, ctLanterns,
                 styleCnt[0], styleCnt[1], styleCnt[2], vertSigns);
        check(p39Signs >= 15 && p39Props >= 15 && p39CenterBlocked == 0 &&
              nbSigns >= 25 && nbProps >= 15 && misSigns >= 25 && misProps >= 15 &&
              ctSigns >= 40 && ctCjkChars >= 100 && ctLanterns >= 30 &&
              styleCnt[0] > 50 && styleCnt[1] > 50 && styleCnt[2] > 50 && vertSigns > 50,
              "Pier 39, NB, Mission & Chinatown shops", b);
    }
    // Menlo Park Santa Cruz Ave: curb trees stay clear of road & awnings, buildings clear signboard height, authentic local signs
    {
        const float SCA = W.mp.node(0, 4).y;
        const float dx0 = W.mp.node(3, 0).x, dx1 = W.mp.node(7, 0).x - 8.f;
        int scaTrees = 0, badTreePos = 0;
        int scaBldgs = 0, shortBldgs = 0;
        float minBldgH = 999.f;
        for (const Platform& pl : W.plats) {
            float cx = (pl.x0 + pl.x1) * 0.5f, cz = (pl.z0 + pl.z1) * 0.5f;
            float wx = pl.x1 - pl.x0, wz = pl.z1 - pl.z0;
            if (pl.kind == PK_POLE && cx >= dx0 && cx <= dx1 && fabsf(cz - SCA) < 9.5f &&
                wx >= 0.40f && wx <= 1.6f && wz >= 0.40f && wz <= 1.6f && fabsf(pl.h0 - pl.base - 6.f) < 0.05f) {
                scaTrees++;
                float off = fabsf(cz - SCA);
                // Curb strip is ~5.7 m: must stay clear of asphalt (<=5.0 m) and 1.7 m awnings reaching SCA +- 7.3 m
                if (off < 5.2f || off > 6.3f) badTreePos++;
            }
            if (pl.kind == PK_BUILDING && cx >= dx0 && cx <= dx1 &&
                ((pl.z1 >= SCA - 10.5f && pl.z1 <= SCA - 8.0f) || (pl.z0 >= SCA + 8.0f && pl.z0 <= SCA + 10.5f))) {
                float h = pl.h0 - W.terrain(cx, cz);
                scaBldgs++;
                minBldgH = std::min(minBldgH, h);
                if (h < 5.30f) shortBldgs++;
            }
        }
        int menloSigns = 0, badSfNames = 0, menloProps = 0;
        for (const FacadeSign& s : W.signs) {
            if (s.origin.z <= 3400.f) continue;
            menloSigns++;
            std::string txt = decodeSignText(s);
            if (txt.find("NORTH BEACH") != std::string::npos || txt.find("FISHERMAN") != std::string::npos ||
                txt.find("CHINATOWN") != std::string::npos || txt.find("DOLORES") != std::string::npos)
                badSfNames++;
        }
        for (const StaticPropInst& sp : W.staticProps) {
            if (sp.z > 8800.f && (sp.kind == inst::SP_CAFETABLE || sp.kind == inst::SP_PLANTER || sp.kind == inst::SP_MENU_AFRAME))
                menloProps++;
        }
        snprintf(b, sizeof b, "SCA trees=%d(bad=%d), bldgs=%d(short=%d, minH=%.2fm), Menlo signs=%d(sfNames=%d) props=%d",
                 scaTrees, badTreePos, scaBldgs, shortBldgs, minBldgH, menloSigns, badSfNames, menloProps);
        check(scaTrees >= 10 && badTreePos == 0 && scaBldgs >= 10 && shortBldgs == 0 &&
              menloSigns >= 20 && badSfNames == 0 && menloProps >= 10,
              "Menlo Park Santa Cruz Ave shops & trees", b);
    }
    // House & shop interiors: zero coplanar overlapping quads (prevents z-fighting / wall color flicker on movement)
    {
        struct AQuad { int ax; float c, u0, u1, v0, v1; };
        int rooms = 0, shops = 0, houses = 0, overlaps = 0;
        int seenKind[6] = {0};
        std::string firstHit;
        for (size_t i = 0; i < W.interiorSrc.size(); i++) {
            const InteriorSrc& s = W.interiorSrc[i];
            const House& h = W.houses[s.houseIdx];
            int sk = (int)h.shopKind;
            int lim = (sk == SHOP_NONE) ? 20 : 4;
            if (sk < 0 || sk >= 6 || seenKind[sk] >= lim) continue;
            seenKind[sk]++;
            MeshBuilder m;
            m.smooth = SMOOTH_FLAT;
            RNG hr = s.hr;
            W.buildHouseInteriorMesh(h, s.base, s.top, s.doorU, hr, m);
            rooms++;
            if (h.shopKind != SHOP_NONE) shops++; else houses++;
            std::vector<AQuad> qs;
            size_t nv = m.count();
            for (size_t vi = 0; vi + 5 < nv; vi += 6) {
                float mn[3] = {1e9f, 1e9f, 1e9f}, mx[3] = {-1e9f, -1e9f, -1e9f};
                for (size_t k = 0; k < 6; k++)
                    for (int a = 0; a < 3; a++) {
                        float val = m.v[(vi + k) * 3 + a];
                        mn[a] = std::min(mn[a], val);
                        mx[a] = std::max(mx[a], val);
                    }
                int flat = -1;
                for (int a = 0; a < 3; a++) if (mx[a] - mn[a] < 1e-4f) flat = a;
                if (flat < 0) continue;
                int a1 = (flat + 1) % 3, a2 = (flat + 2) % 3;
                qs.push_back({flat, 0.5f * (mn[flat] + mx[flat]), mn[a1], mx[a1], mn[a2], mx[a2]});
            }
            for (size_t a = 0; a < qs.size(); a++)
                for (size_t b2 = a + 1; b2 < qs.size(); b2++) {
                    if (qs[a].ax != qs[b2].ax || fabsf(qs[a].c - qs[b2].c) >= 0.005f) continue;
                    float ou = std::min(qs[a].u1, qs[b2].u1) - std::max(qs[a].u0, qs[b2].u0);
                    float ov = std::min(qs[a].v1, qs[b2].v1) - std::max(qs[a].v0, qs[b2].v0);
                    if (ou > 0.002f && ov > 0.002f) {
                        if (overlaps++ == 0) {
                            char tmp[128];
                            snprintf(tmp, sizeof tmp, " (first: shop=%d ax=%d c=%.3f ou=%.2f ov=%.2f)",
                                     (int)h.shopKind, qs[a].ax, qs[a].c, ou, ov);
                            firstHit = tmp;
                        }
                    }
                }
        }
        snprintf(b, sizeof b, "%d rooms (%d houses, %d shops): %d coplanar quad overlaps%s",
                 rooms, houses, shops, overlaps, firstHit.c_str());
        check(rooms >= 20 && houses > 0 && shops > 0 && overlaps == 0,
              "Interiors have no coplanar z-fighting quads", b);
    }
}
