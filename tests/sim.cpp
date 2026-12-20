// Headless gameplay checks: drives the skater with scripted input and checks the outcome.
#include "sim_harness.h"
#include "../src/world_gpu_internal.h"

World W;
int fails = 0;

void check(bool ok, const char* name, const char* detail) {
    printf("%s  %-34s %s\n", ok ? "PASS" : "FAIL", name, detail);
    if (!ok) fails++;
}

static void progress(const char*, float) {}

std::string decodeSignText(const FacadeSign& sg) {
    std::string txt;
    for (uint16_t k = 0; k < sg.textLen && sg.textOff + k < W.signChars.size(); k++) {
        uint8_t c = W.signChars[sg.textOff + k];
        if (c < 43) txt.push_back(SIGN_GLYPH_ALPHABET[c]);
        else if (c == 255) txt.push_back(' ');
    }
    return txt;
}

// Rides a skater along a house's route (street, stair foot, landing, door) like a person steering toward each point.
bool rideRoute(Sim& s, const House& hs, bool fromStreet) {
    int n = hs.nRoute, k = 0;
    for (int f = 0; f < 60 * 25; f++) {
        Vector2 tgt = hs.route[k];
        float want = atan2f(tgt.y - s.p.pos.z, tgt.x - s.p.pos.x);
        Input in;
        in.steer = clampf(wrapPi(want - s.p.yaw) * 3.f, -1.f, 1.f);
        in.push = s.p.speed < (k < n - 2 ? 4.0f : 3.2f);
        s.p.update(1.f / 60, in, W);
        if (sqrtf(sq(tgt.x - s.p.pos.x) + sq(tgt.y - s.p.pos.z)) < 0.9f && k < n - 1) k++;
        if (W.houseAt(s.p.pos.x, s.p.pos.z, s.p.pos.y) >= 0) return true;
        if (s.p.state == Player::BAIL) return false;
    }
    (void)fromStreet;
    return false;
}

void testCore() {
    char b[256];
    {   // Westbound seaplane approaching the Golden Gate. A cable segment lies
        // outside a 270 m sphere but inside the near pass at the right edge.
        Camera3D cam{{-790, 110, -1662}, {-809, 107, -1657}, {0, 1, 0}, 84, CAMERA_PERSPECTIVE};
        Matrix view = MatrixLookAt(cam.position, cam.target, cam.up);
        auto pass = [&](float zNear, float zFar) {
            Matrix projection = MatrixPerspective(cam.fovy * DEG2RAD, 16.0 / 9.0, zNear, zFar);
            return ViewFrustum::fromMVP(cam, MatrixMultiply(view, projection));
        };
        auto close = pass(.3f, 270.f), distant = pass(250.f, 40000.f);
        Vector3 cableMin{-1086, 33, -1919}, cableMax{-1084, 72, -1916};
        float distance = close.testBox(cableMin, cableMax, 0, 270);
        check(distance > 270 && distant.testBox(cableMin, cableMax, 250, 40000) < 0,
              "Golden Gate cable survives angled approach", "near pass keeps off-axis cable and returns radial distance");
        Vector3 deckMin{-1115, 22, -2410}, deckMax{-1085, 38, -960};
        check(close.testBox(deckMin, deckMax, 0, 270) >= 0 && distant.testBox(deckMin, deckMax, 250, 40000) >= 0,
              "Golden Gate deck spans both passes", "both sides of the clip boundary");
    }
    {   // Quantization can collapse two distinct input positions to one packed vertex.
        BakeScratch scratch;
        std::vector<Baked> baked;
        for (bool packed : {true, false}) {
            MeshBuilder mesh;
            Vector3 a{0, 0, 0}, x{packed ? 1.f : 600.f, 0, 0}, z{0, 0, 1};
            Vector3 same{packed ? .001f : 0.f, 0, 0};
            for (Vector3 p : {a, x, z, a, same, x, z, a, a, x, z, x, z, x, a})
                mesh.vertNPre(p, WHITE, 0, 126, 0);
            bakeChunk(W, mesh, baked, scratch);
            const uint16_t expected[] = {0, 1, 2, 2, 1, 0};
            bool ok = baked.size() == 1 && baked[0].ch.packed == packed && baked[0].in == 15 &&
                      baked[0].ch.count == 6 && baked[0].idx.size() == sizeof expected &&
                      !memcmp(baked[0].idx.data(), expected, sizeof expected);
            check(ok, "bake preserves triangle winding", packed ? "packed" : "float");
        }
        MeshBuilder empty;
        for (int i = 0; i < 3; i++) empty.vertNPre({0, 0, 0}, WHITE, 0, 126, 0);
        bakeChunk(W, empty, baked, scratch);
        check(baked.empty(), "collapsed chunk has no draw", "all three indices coincide");
    }
    {   // those cells were frozen at the same point and with the same cutoff as in the game, and nothing wrote to them since
        int frozen = 0;
        size_t verts = 0;
        for (auto& kv : W.builders)
            if (kv.second.frozen) { frozen++; verts += kv.second.count(); }
        snprintf(b, sizeof b, "%d cells, %zu vertices, final before the city is built", frozen, verts);
        check(frozen > 0, "early bake cells are final", b);
    }

    {   // tree leaves: kept as sources and meshed near the camera; they must come out exactly as generated in place
        size_t cells = 0, same = 0, srcs = 0, pieces = 0, badEst = 0, tooBig = 0, rngBad = 0, verts = 0;
        for (const FoliageCell& c : W.folCells) {
            cells++;
            MeshBuilder all;
            for (int i = c.p0; i < c.p0 + c.np; i++) {
                const FoliagePiece& p = W.folPieces[i];
                MeshBuilder m;
                W.meshFoliage(p, m);
                pieces++;
                badEst += m.count() != p.verts;
                tooBig += p.verts > FOLIAGE_PIECE && p.s1 - p.s0 > 1;
                for (int k = p.s0; k < p.s1; k++) all.leafCloud(W.leafSrcs[k]);
            }
            verts += all.count();
            const MeshBuilder& ref = W.builders[c.key + LAYER_DETAIL * LAYER_STRIDE];
            auto eq = [](const auto& x, const auto& y) { return x.size() == y.size() && !memcmp(x.data(), y.data(), x.size() * sizeof(x[0])); };
            same += eq(all.v, ref.v) && eq(all.c, ref.c) && eq(all.n, ref.n);
        }
        size_t detailCells = 0;   // every detail builder belongs to a cell with sources
        for (auto& kv : W.builders)
            if (kv.first / LAYER_STRIDE == LAYER_DETAIL && kv.second.count()) detailCells++;
        for (const LeafSrc& l : W.leafSrcs) {   // skipping a canopy's draws leaves the generator where meshing it does
            srcs++;
            RNG a(1), q(1);
            a.s = q.s = l.rng;
            MeshBuilder m;
            m.leafCloud(l.c, l.rad(), l.count, l.len(), l.width(), l.base, a, l.withCore(), l.autumn());
            MeshBuilder::skipLeafCloud(l.count, l.autumn(), q);
            rngBad += a.s != q.s;
        }
        snprintf(b, sizeof b, "%zu/%zu cells identical (%zu with leaves), %zu canopies, %zu pieces, %.1fM verts, est %zu off, %zu big, rng %zu off",
                 same, cells, detailCells, srcs, pieces, verts / 1e6, badEst, tooBig, rngBad);
        check(cells > 100 && same == cells && detailCells == cells && !badEst && !tooBig && !rngBad, "foliage: sources remake the leaves", b);
    }
    {   // which pieces get meshed near a spot, and which go once it is far away
        std::vector<int> load, drop;
        Vector3 at = {-300, 20, 170};   // Alamo Square
        W.foliagePlan(at, at, load, drop);
        auto cellD = [](const FoliageCell& c, Vector3 p) {
            float dx = std::max(std::max(c.c0.x - p.x, 0.f), p.x - c.c1.x), dz = std::max(std::max(c.c0.y - p.z, 0.f), p.z - c.c1.y);
            return sqrtf(dx * dx + dz * dz);
        };
        std::vector<char> want(W.folPieces.size(), 0);
        int far = 0, missing = 0, order = 0;
        float last = -1;
        for (int i : load) {
            want[i] = 1;
            float d = cellD(W.folCells[W.folPieces[i].cell], at);
            if (d >= FOLIAGE_LOAD) far++;
            if (d < last) order++;
            last = d;
        }
        for (size_t i = 0; i < W.folPieces.size(); i++)
            if (cellD(W.folCells[W.folPieces[i].cell], at) < DETAIL_DIST && !want[i]) missing++;
        // pretend all of them are on the GPU, then move to Menlo Park: everything around Alamo Square may go
        for (auto& p : W.folPieces) p.state = 3;
        Vector3 mp = {2500, 20, 9500};
        W.foliagePlan(mp, mp, load, drop);
        int wrongDrop = 0, keptFar = 0;
        std::vector<char> dropped(W.folPieces.size(), 0);
        for (int i : drop) { dropped[i] = 1; if (cellD(W.folCells[W.folPieces[i].cell], mp) <= FOLIAGE_DROP) wrongDrop++; }
        for (size_t i = 0; i < W.folPieces.size(); i++)
            if (cellD(W.folCells[W.folPieces[i].cell], mp) > FOLIAGE_DROP && !dropped[i]) keptFar++;
        for (auto& p : W.folPieces) p.state = 0;
        snprintf(b, sizeof b, "%zu of %zu pieces wanted at Alamo Sq (%d too far, %d missing, %d out of order); %d dropped wrongly, %d kept",
                 load.size() ? std::count(want.begin(), want.end(), 1) : 0, W.folPieces.size(), far, missing, order, wrongDrop, keptFar);
        check(std::count(want.begin(), want.end(), 1) > 0 && !far && !missing && !order && !wrongDrop && !keptFar && drop.size() > 0,
              "foliage: meshed near, freed far", b);
    }

    {   // pushing on a flat street
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2);
        Input in; in.push = true;
        s.run(180, in);
        snprintf(b, sizeof b, "speed after 3s = %.1f m/s", s.p.speed);
        check(s.p.speed > 13 && s.p.speed < 18.5f && s.p.state == Player::RIDE, "push accelerates", b);
    }
    {   // ollie and land
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 8);
        Input in; in.ollie = true;
        s.run(1, in);
        bool air = s.p.state == Player::AIR;
        float peak = 0, y0 = s.p.pos.y;
        bool landed = s.run(120, Input{}, [&](Player& p) { peak = std::max(peak, p.pos.y - y0); return p.state == Player::RIDE; });
        snprintf(b, sizeof b, "air=%d landed=%d peak=%.2fm score=%lld", air, landed, peak, s.p.score);
        check(air && landed && peak > 1.3f && peak < 2.2f && (s.p.score == 100 || s.p.score == 150), "ollie", b);
    }
    {   // a short tap of I: the grab pose lets go with the key, but the Indy Grab still scores once
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 8);
        Input in; in.ollie = true;
        s.run(1, in);
        Input g; g.grab = true;
        int held = 0, stuck = 0, f = 0;
        s.run(6, g, [&](Player& p) { held += p.grabbing; return p.state != Player::AIR; });
        int indy = 0;
        for (auto& t : s.p.combo) indy += t == "Indy Grab";
        s.run(120, Input{}, [&](Player& p) { if (p.state == Player::AIR && p.grabbing) stuck++; f++; return p.state != Player::AIR; });
        snprintf(b, sizeof b, "pose on %d/6 held frames, %d of %d frames after release; Indy Grab x%d", held, stuck, f, indy);
        check(held == 6 && stuck == 0 && f > 10 && indy == 1, "grab pose follows I", b);
    }
    {   // a landing bounces: the board pops back up a little before rolling out
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 8);
        Input in; in.ollie = true; s.run(1, in);
        bool left = false, hopped = false;
        float hop = 0;
        s.run(240, Input{}, [&](Player& p) {
            if (p.state == Player::AIR && p.vy < 0 && p.pos.y > 0.2f) left = true;
            if (left && p.state == Player::AIR && p.vy > 0.5f) { hopped = true; hop = std::max(hop, p.vy); }
            return false;
        });
        snprintf(b, sizeof b, "hopped=%d launch=%.1f m/s, final state=%d", hopped, hop, s.p.state);
        check(hopped && hop < 3.5f && s.p.state == Player::RIDE, "landing bounce", b);
    }
    {   // the bounce is part of riding: Space pops, steering and flip keys can't bail a clean landing (issue #11)
        // spot: where to ride from; ks: frames after landing to give the input
        auto bounceInput = [&](float x, float z, float yaw, float spd, int warm, std::initializer_list<int> ks, int& popped, int& bails, int& tries) {
            for (int mode = 0; mode < 3; mode++)
                for (int k : ks) {
                    Sim s; s.spawn(x, z, yaw, spd);
                    s.run(warm, Input{});
                    Input in; in.ollie = true; s.run(1, in);
                    s.run(200, Input{}, [](Player& p) { return p.ev.land; });
                    s.run(k - 1, Input{});
                    Input b2;
                    if (mode == 0) b2.ollie = true; else if (mode == 1) b2.steer = 1; else b2.kickflip = true;
                    float peak = 0;
                    bool bailed = s.run(60, b2, [&](Player& p) {
                        peak = std::max(peak, p.pos.y - W.ground(p.pos.x, p.pos.z, p.pos.y + 0.2f));
                        return p.state == Player::BAIL;
                    });
                    tries++;
                    if (bailed) bails++;
                    if (mode == 0 && peak > 1.0f) popped++;
                }
        };
        int popped = 0, bails = 0, tries = 0;
        bounceInput(1045 + 2.4f, -80, PI / 2, 8, 0, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, popped, bails, tries);
        snprintf(b, sizeof b, "flat: Space popped %d of %d, %d bails in %d tries", popped, tries / 3, bails, tries);
        check(popped == tries / 3 && bails == 0, "input during landing bounce", b);
        // downhill (12-30% straight roads): the ground falls away under the hop, so it lasts longer
        int spots = 0; popped = bails = tries = 0;
        for (float x = -3000; x < 3000 && spots < 12; x += 37) for (float z = -3000; z < 3000 && spots < 12; z += 41) {
            if (!W.inPlay(x, z)) continue;
            float g = W.ground(x, z, 500); if (g < 2) continue;
            float gx = (W.ground(x + 1, z, g + 0.5f) - W.ground(x - 1, z, g + 0.5f)) / 2, gz = (W.ground(x, z + 1, g + 0.5f) - W.ground(x, z - 1, g + 0.5f)) / 2;
            float sl = sqrtf(gx * gx + gz * gz); if (sl < 0.12f || sl > 0.3f) continue;
            float yaw = atan2f(-gz, -gx);
            bool ok = true;
            for (int i = 1; i <= 25 && ok; i++) {
                float px = x + cosf(yaw) * i, pz = z + sinf(yaw) * i, gg = W.ground(px, pz, g + 1);
                Vector3 q{px, gg, pz}; Vector2 nn;
                if (fabsf((g - gg) / i - sl) > 0.05f || W.collide(q, 0.5f, gg, 1.7f, &nn)) ok = false;
            }
            if (!ok) continue;
            spots++;
            bounceInput(x, z, yaw, 10, 20, {1, 5, 10, 16}, popped, bails, tries);
        }
        snprintf(b, sizeof b, "%d hills: Space popped %d of %d, %d bails in %d tries", spots, popped, tries / 3, bails, tries);
        check(spots >= 8 && popped == tries / 3 && bails == 0, "input during downhill landing bounce", b);
    }
    {   // kickflip landed cleanly
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 8);
        Input in; in.ollie = true; s.run(1, in);
        Input k; k.kickflip = true; s.run(1, k);
        s.run(120, Input{}, [](Player& p) { return p.state != Player::AIR; });
        snprintf(b, sizeof b, "state=%d score=%lld", s.p.state, s.p.score);
        check(s.p.state == Player::RIDE && s.p.score >= 1000 && s.p.score <= 1400, "kickflip scores ~1200", b);
    }
    {   // late kickflip should bail
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 8);
        Input in; in.ollie = true; s.run(1, in);
        s.run(50, Input{});
        Input k; k.kickflip = true; s.run(1, k);
        s.run(60, Input{}, [](Player& p) { return p.state != Player::AIR; });
        snprintf(b, sizeof b, "state=%d (3 = bail)", s.p.state);
        check(s.p.state == Player::BAIL, "late kickflip bails", b);
    }
    {   // the board flies off the way the skater travels: along the heading, not always east (issue #20),
        // and backwards when rolling backwards (issue #72)
        float worst = 0, worstPos = 0, worstRider = 0;
        for (float spd : {0.f, 8.f, -1.f, -9.f})
            for (int d = 0; d < 4; d++) {
                float yaw = d * PI / 2; // E, S, W, N
                float travel = spd < 0 ? yaw + PI : yaw;
                Sim s; s.spawn(1045 + 2.4f, -80, yaw, spd);
                s.p.bail("test");
                Vector3 bv = s.p.boardVel;
                worst = std::max(worst, fabsf(wrapPi(atan2f(bv.z, bv.x) - travel)));
                Vector3 b0 = s.p.boardPos, r0 = s.p.pos;
                s.run(15, Input{});
                Vector3 db = Vector3Subtract(s.p.boardPos, b0), dr = Vector3Subtract(s.p.pos, r0);
                worstPos = std::max(worstPos, fabsf(wrapPi(atan2f(db.z, db.x) - travel)));
                if (spd != 0) worstRider = std::max(worstRider, fabsf(wrapPi(atan2f(dr.z, dr.x) - travel)));
            }
        {   // boardslide: the heading is across the rail, but board and rider fall along the rail travel
            Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 6);
            s.p.state = Player::GRIND; s.p.boardslide = true; s.p.railTravel = {1, 0};
            s.p.bail("test");
            Vector3 bv = s.p.boardVel;
            worst = std::max(worst, fabsf(wrapPi(atan2f(bv.z, bv.x))));
        }
        snprintf(b, sizeof b, "worst travel error: board velocity %.1f deg, board path %.1f deg, rider path %.1f deg",
                 worst * RAD2DEG, worstPos * RAD2DEG, worstRider * RAD2DEG);
        check(worst < 0.02f && worstPos < 0.02f && worstRider < 0.02f, "bail throws board along travel", b);
    }
    {   // slamming a building wall: the tumbling board bounces off it instead of flying inside (issue #41)
        int slams = 0, inside = 0; float deepest = 0; Vector3 worstAt = {};
        for (float x = 120; x <= 480 && slams < 24; x += 45)
            for (float z = 300; z <= 660 && slams < 24; z += 45)
                for (int d = 0; d < 4; d++) {
                    float yaw = d * PI / 2;
                    Sim s; s.spawn(x, z, yaw, 12);
                    s.run(240, Input{}, [](Player& p) { return p.state != Player::RIDE; });
                    if (s.p.state != Player::BAIL || s.p.subPopup != "Slammed into a wall") continue;
                    slams++;
                    bool in = false;
                    s.run(100, Input{}, [&](Player& p) {
                        Vector3 c = p.boardPos; Vector2 n;
                        if (W.collide(c, 0.01f, p.boardPos.y, 0.3f, &n)) {
                            in = true;
                            float dd = Vector2Length({c.x - p.boardPos.x, c.z - p.boardPos.z});
                            if (dd > deepest) { deepest = dd; worstAt = p.boardPos; }
                        }
                        return p.state != Player::BAIL;
                    });
                    inside += in;
                }
        snprintf(b, sizeof b, "%d of %d slams left the board in a wall, deepest %.2f m at (%.1f, %.1f, %.1f)",
                 inside, slams, deepest, worstAt.x, worstAt.y, worstAt.z);
        check(slams >= 8 && inside == 0, "bail board stays out of walls", b);
    }
    {   // 360 spin
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 8);
        Input in; in.ollie = true; s.run(1, in);
        Input sp; sp.steer = 1; s.run(63, sp, [](Player& p) { return fabsf(p.spinAccum) > 2 * PI; });
        s.run(120, Input{}, [](Player& p) { return p.state != Player::AIR; });
        snprintf(b, sizeof b, "state=%d score=%lld", s.p.state, s.p.score);
        check(s.p.state == Player::RIDE && s.p.score > 100, "FS 360 lands", b);
    }
    {   // brushing the Embarcadero Plaza lamp post mid-ollie turns the board with the deflection (issue #3)
        int ok = 0, deflected = 0; float worst = 0; bool spinTrick = false;
        for (float side : {-0.3f, 0.3f}) {
            float yaw = 0.77f, x = 1185 - cosf(yaw) * 4 - sinf(yaw) * side, z = -222.7f - sinf(yaw) * 4 + cosf(yaw) * side;
            Sim s; s.spawn(x, z, yaw, 10);
            Input in; in.ollie = true; s.run(1, in);
            bool hit = false; float off = 0;
            s.run(120, Input{}, [&](Player& p) {
                if (p.state == Player::AIR && p.hspeed() < 9) hit = true;
                if (p.state == Player::AIR) off = fabsf(wrapPi(p.yaw - atan2f(p.vel.z, p.vel.x)));
                return p.state != Player::AIR;
            });
            for (auto& t : s.p.combo) if (t.rfind("FS ", 0) == 0 || t.rfind("BS ", 0) == 0) spinTrick = true;
            worst = std::max(worst, off);
            deflected += hit;
            ok += hit && s.p.state == Player::RIDE && s.p.score == 100; // lands, but a clipped landing is no stomp
        }
        snprintf(b, sizeof b, "deflected %d of 2, landed clean %d, board off line %.0f deg, spin trick=%d", deflected, ok, worst * RAD2DEG, spinTrick);
        check(deflected == 2 && ok == 2 && worst < 0.05f && !spinTrick, "mid-air pole clip lands", b);
    }
    {   // rolling fakie off the Embarcadero Plaza deck, or ollieing fakie, keeps the board facing the same way (issue #46)
        auto fakie = [&](float x, float z, float yaw, bool pop, const char* name, long long okLo, long long okHi, float spd = -4) {
            Sim s; s.spawn(x, z, yaw, spd);
            float jump = 0, prev = s.p.yaw;
            bool air = false;
            if (pop) { Input in; in.ollie = true; s.run(1, in); air = s.p.state == Player::AIR; jump = fabsf(wrapPi(s.p.yaw - prev)); prev = s.p.yaw; }
            s.run(150, Input{}, [&](Player& p) {   // takeoff, landing and bounce, then rolling on
                air |= p.state == Player::AIR;
                jump = std::max(jump, fabsf(wrapPi(p.yaw - prev)));
                prev = p.yaw;
                return false;
            });
            snprintf(b, sizeof b, "air=%d max yaw step %.2f rad, state=%d speed=%.1f score=%lld %s", air, jump, s.p.state, s.p.speed, s.p.score, s.p.subPopup.c_str());
            check(air && jump < 0.05f && s.p.state == Player::RIDE && s.p.speed < 0 && s.p.score >= okLo && s.p.score <= okHi, name, b);
        };
        fakie(1173, -300, 0, false, "roll off a ledge fakie: no snap", 0, 0);
        fakie(1045 + 2.4f, -80, PI / 2, true, "fakie ollie: no snap, no spin", 100, 150);
        fakie(1045 + 2.4f, -80, PI / 2, true, "slow fakie ollie stays fakie", 100, 150, -0.8f);
    }
    {   // ...a 180 from fakie lands forwards, and it's the 180 that scores, not "to Fakie"
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, -8);
        Input in; in.ollie = true; s.run(1, in);
        Input sp; sp.steer = 1; s.run(63, sp, [](Player& p) { return fabsf(p.spinAccum) >= PI; });
        s.run(120, Input{}, [](Player& p) { return p.state == Player::RIDE; });
        snprintf(b, sizeof b, "state=%d speed=%.1f banked \"%s\"", s.p.state, s.p.speed, s.p.subPopup.c_str());
        check(s.p.state == Player::RIDE && s.p.speed > 0 && s.p.subPopup.find("180") != std::string::npos &&
              s.p.subPopup.find("Fakie") == std::string::npos, "fakie 180 lands forwards", b);
    }
    {   // ...and a forwards 180 lands fakie: keeps the yaw it landed with and rolls on backwards, no snap round (issue #92)
        Sim s; s.spawn(1045 + 2.4f, -80, PI / 2, 8);
        Input in; in.ollie = true; s.run(1, in);
        Input sp; sp.steer = 1; s.run(63, sp, [](Player& p) { return fabsf(p.spinAccum) >= PI; });
        float jump = 0, prev = s.p.yaw;
        bool landed = false;
        s.run(150, Input{}, [&](Player& p) {   // touchdown, landing bounce, then rolling on
            jump = std::max(jump, fabsf(wrapPi(p.yaw - prev)));
            prev = p.yaw;
            landed |= p.ev.land;
            return false;
        });
        snprintf(b, sizeof b, "landed=%d max yaw step %.2f rad, state=%d speed=%.1f banked \"%s\"", landed, jump, s.p.state, s.p.speed, s.p.subPopup.c_str());
        check(landed && jump < 0.05f && s.p.state == Player::RIDE && s.p.speed < -4.f &&
              s.p.subPopup.find("FS 180 to Fakie") != std::string::npos, "forwards 180 rolls away fakie", b);
    }
    {   // ...and ollieing fakie onto the Embarcadero Plaza Flat Bar grinds fakie, then rolls away fakie
        int ok = 0, tries = 6; float worst = 0; char last[200] = "";
        for (int t = 0; t < tries; t++) {
            SetRandomSeed(4600 + t);
            Sim s; s.spawn(1186, -238, PI, -7);
            s.run(60, Input{}, [](Player& p) { return p.pos.x > 1193.5f; });
            float prev = s.p.yaw, jump = 0;
            bool grind = false, settled = false;
            std::string tricks;
            auto track = [&](Player& p) { jump = std::max(jump, fabsf(wrapPi(p.yaw - prev))); prev = p.yaw; };
            Input in; in.ollie = true; s.run(1, in, [&](Player& p) { track(p); return false; });
            for (int f = 0; f < 600 && !settled && s.p.state != Player::BAIL; f++) {
                Input bal; // follow the HUD meter, as in the grind balance check
                if (s.p.state == Player::GRIND) bal.steer = s.p.balance > 0.1f ? -1.f : s.p.balance < -0.1f ? 1.f : 0.f;
                s.run(1, bal, [&](Player& p) { track(p); return false; });
                if (s.p.state == Player::GRIND) { grind = true; tricks = s.p.combo.back(); }
                settled = grind && s.p.state == Player::RIDE && !s.p.bouncing;
            }
            s.run(10, Input{}, [&](Player& p) { track(p); return false; });
            worst = std::max(worst, jump);
            bool good = grind && jump < 0.05f && s.p.state == Player::RIDE && s.p.speed < 0 && tricks.rfind("Fakie 50-50", 0) == 0;
            ok += good;
            if (!good || !last[0]) snprintf(last, sizeof last, " (seed %d: grind=%d \"%s\" yaw step %.2f, state=%d speed=%.1f)", t, grind, tricks.c_str(), jump, s.p.state, s.p.speed);
        }
        snprintf(b, sizeof b, "%d of %d fakie grinds rolled away fakie, worst yaw step %.2f rad%s", ok, tries, worst, last);
        check(ok == tries, "fakie grind: no snap", b);
    }
    {   // ...and losing balance on a fakie 50-50 throws the board and rider on along the rail (+x), not back up it
        SetRandomSeed(4700);
        Sim s; s.spawn(1186, -238, PI, -7);
        s.run(60, Input{}, [](Player& p) { return p.pos.x > 1193.5f; });
        Input in; in.ollie = true; s.run(1, in);
        bool grind = s.run(90, Input{}, [](Player& p) { return p.state == Player::GRIND; });
        Input lean; lean.steer = 1;   // push the balance off the meter
        s.run(240, lean, [](Player& p) { return p.state != Player::GRIND; });
        bool bailed = s.p.state == Player::BAIL;
        Vector3 bv = s.p.boardVel; float x0 = s.p.pos.x;
        s.run(30, Input{});
        snprintf(b, sizeof b, "grind=%d bailed=%d board vel %.1f,%.1f, rider moved %.2f m in x", grind, bailed, bv.x, bv.z, s.p.pos.x - x0);
        check(grind && bailed && bv.x > 1.f && s.p.pos.x - x0 > 0.2f, "fakie grind bail goes along travel", b);
    }
    {   // ...but flying into a building wall at a steep angle is still a crash   (z picked clear of the street trees at this wall)
        int bailed = 0, tot = 0;
        for (float sp : {8.f, 10.f})
            for (float off : {15.f, 30.f, 45.f}) {
                float yaw = off * DEG2RAD, x = 396 - cosf(yaw) * 2.35f, z = -578 - sinf(yaw) * 2;
                Sim s; s.spawn(x, z, yaw, sp);
                Input in; in.ollie = true; s.run(1, in);
                s.run(120, Input{}, [](Player& p) { return p.state != Player::AIR; });
                tot++;
                bailed += s.p.state == Player::BAIL && s.p.subPopup == "Flew into a wall";
            }
        snprintf(b, sizeof b, "%d of %d steep wall hits at 8-10 m/s bailed", bailed, tot);
        check(bailed == tot, "steep mid-air wall hit bails", b);
    }
    {   // a stomped landing scales the spin and Big Air too, not just the tricks done before it
        auto stomped = [](float spin, float air) {
            Sim s; s.spawn(1045 + 2.4f, -80, PI / 2);
            Player& p = s.p;
            p.state = Player::AIR; p.pos.y += 0.05f; p.vel = Vector3Scale(p.fwd(), 8); p.vy = -6;
            p.combo = {"Ollie"}; p.comboPts = 100; p.spinAccum = spin; p.airTime = air;
            s.run(30, Input{}, [](Player& q) { return q.state != Player::AIR; });
            return p.score;
        };
        long long spun = stomped(PI, 0.5f), big = stomped(0, 1.7f);
        snprintf(b, sizeof b, "Ollie+FS 180 +%lld (want 920), Ollie+Big Air +%lld (want ~1160)", spun, big);
        check(spun >= 915 && spun <= 925 && big >= 1140 && big <= 1180, "stomp bonus covers spin & Big Air", b);
    }
    {   // grind the flat bar at Embarcadero Plaza
        Sim s; s.spawn(1186, -238, 0, 7);
        bool ground = s.run(60, Input{}, [](Player& p) { return p.pos.x > 1193.5f; });
        Input in; in.ollie = true; s.run(1, in);
        bool grind = s.run(90, Input{}, [](Player& p) { return p.state == Player::GRIND; });
        snprintf(b, sizeof b, "reached=%d grind=%d pos=%.1f,%.2f,%.1f", ground, grind, s.p.pos.x, s.p.pos.y, s.p.pos.z);
        check(grind, "ollie onto rail starts grind", b);
        Input bal; // try to keep balance with a simple controller
        s.run(200, bal, [](Player& p) { return p.state != Player::GRIND; });
        s.run(120, Input{}, [](Player& p) { return p.state == Player::RIDE || p.state == Player::BAIL; });
        snprintf(b, sizeof b, "state=%d score=%lld", s.p.state, s.p.score);
        check(s.p.score > 0 || s.p.state == Player::BAIL, "grind ends (banked or bailed)", b);
    }
    {   // grind balance follows the HUD meter: pressing away from the marker's side keeps you on the rail
        int lost = 0, tries = 12;
        for (int t = 0; t < tries; t++) {
            SetRandomSeed(1300 + t);
            Sim s; s.spawn(1186, -238, 0, 7);
            s.run(60, Input{}, [](Player& p) { return p.pos.x > 1193.5f; });
            Input in; in.ollie = true; s.run(1, in);
            if (!s.run(90, Input{}, [](Player& p) { return p.state == Player::GRIND; })) { lost++; continue; }
            for (int f = 0; f < 600 && s.p.state == Player::GRIND; f++) {
                Input bal; // marker sits at sw/2 + balance * 115; tap the opposite direction
                bal.steer = s.p.balance > 0.1f ? -1.f : s.p.balance < -0.1f ? 1.f : 0.f;
                s.run(1, bal);
            }
            if (s.p.state == Player::BAIL) lost++;
        }
        snprintf(b, sizeof b, "lost balance %d/%d following the meter", lost, tries);
        check(lost == 0, "grind balance matches HUD meter", b);
    }
    {   // coping only on real lips: never a seam where a ramp meets a deck/box at its own height (issue #38)
        int coping = 0, flat = 0; char where[96] = "";
        for (const Rail& r : W.rails) {
            if (strcmp(r.name, "Coping") != 0) continue;
            coping++;
            bool alongZ = fabsf(r.b.z - r.a.z) > fabsf(r.b.x - r.a.x);
            for (float t : {0.25f, 0.5f, 0.75f}) {
                float x = lerpf(r.a.x, r.b.x, t), z = lerpf(r.a.z, r.b.z, t), y = lerpf(r.a.y, r.b.y, t);
                float g0 = alongZ ? W.ground(x - 0.3f, z, y + 0.2f) : W.ground(x, z - 0.3f, y + 0.2f);
                float g1 = alongZ ? W.ground(x + 0.3f, z, y + 0.2f) : W.ground(x, z + 0.3f, y + 0.2f);
                if (std::min(g0, g1) > y - 0.3f) {   // ground at rail height on both sides: mid-surface
                    if (!flat++) snprintf(where, sizeof where, " first at %.1f,%.2f,%.1f (ground %.2f/%.2f)", x, y, z, g0, g1);
                    break;
                }
            }
        }
        snprintf(b, sizeof b, "%d of %d Coping rails lie mid-surface%s", flat, coping, where);
        check(coping > 0 && flat == 0, "coping only along real lips", b);
        // ride along each Embarcadero seam (deck/bank, funbox top/ramps) and ollie: no grind on flat ground
        int snaps = 0; char got[96] = "";
        for (Vector2 sp : {Vector2{1205, -309}, Vector2{1226, -261.5f}, Vector2{1232, -261.5f}}) {
            Sim s; s.spawn(sp.x, sp.y, PI / 2, 6);
            s.run(8, Input{});
            Input in; in.ollie = true; s.run(1, in);
            if (s.run(90, Input{}, [](Player& p) { return p.state == Player::GRIND && strcmp(W.rails[p.rail].name, "Coping") == 0; })) {
                if (!snaps++) snprintf(got, sizeof got, " first at x=%.1f (%.1f,%.2f,%.1f)", sp.x, s.p.pos.x, s.p.pos.y, s.p.pos.z);
            }
        }
        snprintf(b, sizeof b, "%d of 3 Embarcadero seams gave a Coping grind%s", snaps, got);
        check(snaps == 0, "no grind on Embarcadero flat tops", b);
    }
    {   // #82: a rolling board only rides up curb-sized lips. The Embarcadero stairs (0.32 m risers, x 1176-1199,
        // z -286..-278, deck to the north) and the 0.45 m ledge (z -258..-257.2) stop it until it ollies; ramps still
        // carry it up (the funbox's 1 m ramp tops out flush onto its box at x 1226)
        int climbed = 0, tries = 0; char got[128] = "";
        auto note = [&](const char* what, float v, float dy) {
            if (!got[0]) snprintf(got, sizeof got, " (%s at %.0f m/s: up %.2f m)", what, v, dy);
        };
        for (float v : {3.f, 6.f})
            for (bool push : {false, true}) {   // into the stairs, coasting or pushing
                Sim s; s.spawn(1187, -274, -PI / 2, v);
                float y0 = s.p.pos.y, top = y0;
                Input in; in.push = push;
                s.run(180, in, [&](Player& q) { if (q.state == Player::RIDE) top = std::max(top, q.pos.y); return q.state == Player::BAIL; });
                tries++;
                if (top - y0 > 0.2f) { climbed++; note(push ? "stairs, pushing" : "stairs", v, top - y0); }
            }
        for (float v : {2.f, 4.f, 7.f}) {   // into the 0.45 m ledge
            Sim s; s.spawn(1181, -252, -PI / 2, v);
            float y0 = s.p.pos.y, top = y0;
            s.run(120, Input{}, [&](Player& q) { if (q.state == Player::RIDE) top = std::max(top, q.pos.y); return q.state == Player::BAIL; });
            tries++;
            if (top - y0 > 0.2f) { climbed++; note("0.45 m ledge", v, top - y0); }
        }
        // an ollie still gets onto that ledge: rolling along it, pop and grind its edge
        Sim o; o.spawn(1166, -257.96f, 0, 7);
        o.run(60, Input{}, [](Player& q) { return q.pos.x > 1169.5f; });
        Input pop; pop.ollie = true; o.run(1, pop);
        bool onLedge = o.run(90, Input{}, [](Player& q) { return q.state == Player::GRIND; });
        // and ramps still roll up, slow or fast
        int rampOk = 0;
        for (float v : {10.f, 20.f, 30.f}) {
            Sim s; s.spawn(1212, -256, 0, v);
            float y0 = s.p.pos.y;
            if (s.run(120, Input{}, [&](Player& q) { return q.state == Player::RIDE && q.pos.x > 1227 && q.pos.y > y0 + 0.95f; })) rampOk++;
        }
        snprintf(b, sizeof b, "%d of %d rolls climbed stairs or a ledge%s, ollie onto ledge=%d, %d of 3 funbox ramps ridden up",
                 climbed, tries, got, onLedge, rampOk);
        check(climbed == 0 && onLedge && rampOk == 3, "stairs and ledges take an ollie", b);
    }
    {   // kicker ramp launches you
        Sim s; s.spawn(1233, -241, 0, 9);
        bool air = s.run(90, Input{}, [](Player& p) { return p.state == Player::AIR; });
        snprintf(b, sizeof b, "air=%d x=%.1f vy=%.1f", air, s.p.pos.x, s.p.vy);
        check(air && s.p.pos.x > 1241, "kicker launches", b);
    }
    {   // Marina Green mega kicker: nothing faces the kicker with a wall, and a jump off the lip rides away (#94)
        float wallAt = 0, prev = W.ground(-486, -1046, 1e4f);
        for (float x = -485.9f; x < -425; x += 0.1f) {
            float g = W.ground(x, -1046, 1e4f);
            if (g - prev > 0.3f && !wallAt) wallAt = x;
            prev = g;
        }
        int ok = 0, tot = 0; char got[160] = "";
        for (float v : {12.f, 15.f}) for (bool pop : {true, false}) {
            tot++;
            Sim s; s.spawn(-495, -1046, 0, v);
            bool popped = false, clear = false;
            for (int f = 0; f < 60 * 20 && s.p.state != Player::BAIL && !clear; f++) {
                Input in;
                in.push = s.p.state == Player::RIDE && s.p.pos.x < -484 && s.p.speed < v;   // hold the speed on the run-in, coast up the kicker
                if (pop && !popped && s.p.state == Player::RIDE && s.p.pos.x > -470.5f) in.ollie = popped = true;   // ollie at the lip
                s.p.update(1.f / 60, in, W);
                clear = s.p.pos.x > -428 && s.p.state == Player::RIDE;
            }
            if (clear && popped == pop) ok++;
            else if (!got[0]) snprintf(got, sizeof got, " (%.0f m/s%s: x %.1f, %s '%s')", v, pop ? " ollie" : "", s.p.pos.x,
                                       s.p.state == Player::BAIL ? "bailed" : "stopped", s.p.popup.c_str());
        }
        snprintf(b, sizeof b, "wall facing kicker at x %.1f; %d of %d runs rode clear%s", wallAt, ok, tot, got);
        check(!wallAt && ok == tot, "Marina Green kicker lands clean", b);
    }
    {   // rolling off the Marina Green mega kicker (3.4 m, lip at x -468) without an ollie flies up and out,
        // not slammed down by a slope sample read past the lip (#93)
        int ok = 0; char got[160] = "";
        for (float spd : {12.f, 15.f, 20.f}) {
            Sim s; s.spawn(-495, -1046, 0, spd);
            float vy0 = -99, x0 = 0; bool air = false, landed = false;
            s.run(360, Input{}, [&](Player& q) {
                if (!air && q.state == Player::AIR) { air = true; vy0 = q.vy; x0 = q.pos.x; }
                landed |= air && (q.ev.land || q.state == Player::BAIL);
                return landed;
            });
            bool good = air && landed && vy0 > 0.5f && x0 > -469 && s.p.pos.x > -464 &&
                        !(s.p.state == Player::BAIL && s.p.subPopup == "Way too much drop");
            ok += good;
            if (!good && !got[0]) snprintf(got, sizeof got, " (%.0f m/s: air=%d vy0 %.1f at x %.1f, ended x %.1f, state %d '%s')",
                                           spd, air, vy0, x0, s.p.pos.x, s.p.state, s.p.subPopup.c_str());
        }
        snprintf(b, sizeof b, "%d of 3 roll-offs launched up and forward%s", ok, got);
        check(ok == 3, "roll off a big kicker launches upward", b);
    }
    {   // at rest half a metre from the Embarcadero deck's drop edge (x 1170), facing it or backed up to it: stays put
        int held = 0; char got[96] = "";
        for (float yaw : {PI, 0.f}) {
            Sim s; s.spawn(1170.5f, -300, yaw, 0);
            float y0 = s.p.pos.y;
            s.run(120, Input{});
            if (s.p.state == Player::RIDE && fabsf(s.p.pos.y - y0) < 0.01f && fabsf(s.p.pos.x - 1170.5f) < 0.05f) held++;
            else if (!got[0]) snprintf(got, sizeof got, " (yaw %.1f: x %.2f, dy %.2f, speed %.2f)", yaw, s.p.pos.x, s.p.pos.y - y0, s.p.speed);
        }
        snprintf(b, sizeof b, "%d of 2 rested at the deck edge%s", held, got);
        check(held == 2, "no pull over a drop edge", b);
    }
    {   // rolling slowly off that edge still drops through the air and lands, not a one-frame teleport down
        Sim s; s.spawn(1171.5f, -300, PI, 1.0f);
        float y0 = s.p.pos.y; bool air = false, landed = false;
        s.run(240, Input{}, [&](Player& q) {
            air |= q.state == Player::AIR;
            landed |= air && q.ev.land;
            return landed;
        });
        snprintf(b, sizeof b, "air=%d landed=%d dropped %.2f m", air, landed, y0 - s.p.pos.y);
        check(air && landed && y0 - s.p.pos.y > 1.4f, "slow roll off a drop goes airborne", b);
    }
    {   // ...and rolling slowly off it fakie keeps going away from the edge after landing, not back into the deck (#46)
        int ok = 0; char got[160] = "";
        for (float spd : {-0.6f, -1.0f}) {
            Sim s; s.spawn(1170.4f, -300, 0, spd);
            float y0 = s.p.pos.y; bool air = false;
            s.run(180, Input{}, [&](Player& q) { air |= q.state == Player::AIR; return false; });
            bool good = air && y0 - s.p.pos.y > 1.4f && s.p.state == Player::RIDE && s.p.speed < 0 && s.p.pos.x < 1169.5f;
            ok += good;
            if (!good && !got[0]) snprintf(got, sizeof got, " (%.1f m/s: air=%d dropped %.2f, x %.2f, speed %.2f, state %d)", spd, air, y0 - s.p.pos.y, s.p.pos.x, s.p.speed, s.p.state);
        }
        snprintf(b, sizeof b, "%d of 2 slow fakie roll-offs kept rolling away from the edge%s", ok, got);
        check(ok == 2, "slow fakie roll off a drop", b);
    }
    {   // braking at rest on a steep hill holds without creeping
        Sim s; s.spawn(-282, 878, -0.6f, 0);
        Vector3 p0 = s.p.pos;
        Input in; in.brake = true;
        s.run(180, in);
        float moved = Vector3Distance(p0, s.p.pos);
        snprintf(b, sizeof b, "moved %.3f m in 3 s, speed %.3f", moved, s.p.speed);
        check(moved < 0.01f && s.p.state == Player::RIDE, "brake holds on a hill", b);
    }
    {   // rolling downhill from Twin Peaks gains speed without pushing
        Sim s; s.spawn(-282, 878, -0.6f, 0);
        s.p.parked = false;   // past the spawn hold (#85): it rolls as if the rider had already set off
        s.run(240, Input{});
        snprintf(b, sizeof b, "speed after 4s = %.1f m/s (%s)", s.p.hspeed(), W.district(s.p.pos.x, s.p.pos.z));
        check(s.p.hspeed() > 6, "gravity on hills", b);
    }
}

void testTag();

int main(int argc, char** argv) {
    SetTraceLogLevel(LOG_WARNING);
    W.keepFoliageMesh = true;   // leaves meshed in place too, to check the sources against
    W.freezeEarly = true;       // the cells the game bakes during generation: any later write to one stops the run
    W.generate(progress);
    if (argc == 2 && std::string(argv[1]) == "--tag") { testTag(); return fails ? 1 : 0; }

    testCore();
    testTag();
    testWorld();
    testCity();
    testTraffic();
    testVehicles();
    testFeatures();

    printf("\n%s (%d failed)\n", fails ? "SOME CHECKS FAILED" : "ALL CHECKS PASSED", fails);
    return fails ? 1 : 0;
}
