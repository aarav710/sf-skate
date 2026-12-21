#include "birds.h"
#include "instance.h"

// How far a gull's circle can reach from its home: the center wanders up to 25 m each way and the radius swells by a
// quarter (see update).
static float gullReach(const Bird& b) { return 25.f * 1.415f + b.radius * 1.25f + 2.f; }

// Lift each gull's circle clear of anything it would cut through: the hills under it, and any building or deck in
// the band it flies in (it rises and dips 3 m). Decks well above the band (a bridge it wheels under) stay overhead.
static void clearGulls(std::vector<Bird>& birds, const World& w) {
    std::vector<int> near;
    for (size_t i = 0; i < birds.size(); i++) {
        Bird& b = birds[i];
        if (!b.gull) continue;
        float R = gullReach(b), R2 = R * R, hill = -1e9f;
        for (float x = -R; x <= R; x += 8)
            for (float z = -R; z <= R; z += 8)
                if (x * x + z * z <= R2) hill = std::max(hill, w.terrain(b.home.x + x, b.home.z + z));
        b.alt = std::max(b.alt, hill + 6.f);
        near.clear();
        if (!w.pgrid.empty()) {
            int i0 = std::max((int)floorf((b.home.x - R - World::PG_X0) / World::PG_CELL), 0);
            int i1 = std::min((int)floorf((b.home.x + R - World::PG_X0) / World::PG_CELL), w.pgW - 1);
            int j0 = std::max((int)floorf((b.home.z - R - World::PG_Z0) / World::PG_CELL), 0);
            int j1 = std::min((int)floorf((b.home.z + R - World::PG_Z0) / World::PG_CELL), w.pgH - 1);
            for (int j = j0; j <= j1; j++)
                for (int i = i0; i <= i1; i++)
                    for (int k : w.pgrid[(size_t)j * w.pgW + i]) {
                        const Platform& pl = w.plats[k];
                        if (pl.kind != PK_BUILDING && pl.kind != PK_DECK) continue;
                        if (std::max(pl.h0, pl.h1) < 8.f) continue;   // lower than any gull flies
                        float cx = clampf(b.home.x, pl.x0, pl.x1), cz = clampf(b.home.z, pl.z0, pl.z1);
                        if (sq(cx - b.home.x) + sq(cz - b.home.z) < R2) near.push_back(k);
                    }
            std::sort(near.begin(), near.end());
            near.erase(std::unique(near.begin(), near.end()), near.end());
        }
        // Raising it can bring the next roof into its band, so go round again, but only count a roof that actually
        // lifts it: in float, (top + 5) - 5 can come out a hair under top, so the roof it was just lifted over still
        // "overlaps" and would set the same altitude forever. Every lift is strictly higher and lands on one of the
        // roofs' top + 5, so this ends within near.size() + 1 passes; the cap is only a backstop.
        for (size_t pass = 0; pass <= near.size(); pass++) {
            bool moved = false;
            for (int k : near) {
                const Platform& pl = w.plats[k];
                float top = std::max(pl.h0, pl.h1);
                if (pl.base < b.alt + 5.f && top > b.alt - 5.f && top + 5.f > b.alt) { b.alt = top + 5.f; moved = true; }
            }
            if (!moved) break;
        }
    }
}

// Can a pigeon fly from a to b and wheel round b (it loops about 8 m out) without going through a wall?
static bool clearFlight(const World& w, Vector3 a, Vector3 b) {
    int n = (int)(Vector3Distance(a, b) / 4.f) + 1;
    for (int s = 1; s <= n; s++)
        if (w.solidAt(Vector3Lerp(a, b, (float)s / n))) return false;
    for (int s = 0; s < 8; s++) {
        float t = s * TAU_F / 8;
        for (float r : {5.f, 10.f})
            if (w.solidAt({b.x + cosf(t) * r, b.y, b.z + sinf(t) * r})) return false;
    }
    return true;
}

static void pickPigeonTarget(const World& w, Bird& o) {
    float a0 = o.scatterA0;
    float far0 = 35 + 20 * fabsf(sinf(o.phase * 3)), up = 10 + 4 * sinf(o.phase);
    Vector3 from = Vector3Add(o.home, {0, 1.5f, 0});
    float a = a0;
    o.target = Vector3Add(o.home, {0, up, 0});
    for (int tr = 0; tr < 27; tr++) {
        float aa = a0 + ((tr % 9 + 1) / 2) * (tr % 2 ? 0.7f : -0.7f), far = far0 * (1 - 0.3f * (tr / 9));
        Vector3 t = {o.home.x + cosf(aa) * far, o.home.y + up, o.home.z + sinf(aa) * far};
        if (clearFlight(w, from, t)) { a = aa; o.target = t; break; }
    }
    o.vel.x = cosf(a) * 6.f;
    o.vel.z = sinf(a) * 6.f;
    o.pendingTarget = false;
}

void Birds::init(const World& w) {
    RNG r(8080);
    // gulls: a few over each stretch of waterfront (Pier 39 and its sea lions, the Wharf, the Ferry Building, the
    // Embarcadero piers, Crissy Field, Ocean Beach, under the Golden Gate)
    const Vector3 GULLS[] = {{1000, 0, -1210}, {970, 0, -1265}, {700, 0, -1175}, {490, 0, -1210}, {1300, 0, -200}, {1330, 0, -600},
                             {1320, 0, 250}, {-500, 0, -1120}, {-1460, 0, -60}, {-1460, 0, 520}, {-1090, 0, -1500}, {1240, 0, 700}};
    for (auto& g : GULLS)
        for (int k = 0; k < 6; k++) {
            Bird b;
            b.gull = true;
            b.home = {g.x + r.range(-40, 40), 0, g.z + r.range(-40, 40)};
            b.radius = r.range(14, 45);
            b.alt = r.range(12, 38);
            b.speed = r.range(0.18f, 0.32f) * (r.chance(0.5f) ? 1.f : -1.f);   // turn rate, either way round
            b.phase = r.range(0, TAU_F);
            b.t = r.range(0, 100);
            birds.push_back(b);
        }
    // pigeons: flocks on the open paving of Union Square, Embarcadero Plaza and Civic Center
    struct Flock { float x, z, spread; int n; };
    const Flock FLOCKS[] = {{(gx(19) + gx(20)) / 2 - 12, (gz(6) + gz(7)) / 2 + 6, 9, 22}, {(gx(19) + gx(20)) / 2 + 14, (gz(6) + gz(7)) / 2 - 8, 6, 12},
                            {1188, -255, 10, 24}, {1215, -230, 7, 12},
                            {(gx(14) + gx(15)) / 2, (gz(12) + gz(13)) / 2, 6, 18}, {(gx(14) + gx(15)) / 2 - 2, (gz(12) + gz(13)) / 2 + 40, 5, 10}};
    for (auto& f : FLOCKS)
        for (int k = 0; k < f.n; k++) {
            Bird b;
            float x = f.x + r.range(-f.spread, f.spread), z = f.z + r.range(-f.spread, f.spread);
            b.home = {x, w.ground(x, z, w.terrain(x, z) + 1.f), z};
            b.pos = b.home;
            b.yaw = r.range(0, TAU_F);
            b.phase = r.range(0, TAU_F);
            b.t = r.range(0, 5);
            birds.push_back(b);
        }
    // gulls wheeling round Alcatraz, which is famous for them (their own stream, so the flocks above stay put)
    RNG ar(1859);
    for (Vector3 g : {Vector3{300, 0, -1900}, Vector3{420, 0, -1890}, Vector3{220, 0, -1910}})
        for (int k = 0; k < 7; k++) {
            Bird b;
            b.gull = true;
            b.home = {g.x + ar.range(-40, 40), 0, g.z + ar.range(-30, 30)};
            b.radius = ar.range(14, 45);
            b.alt = ar.range(40, 70);   // high enough to clear the cellhouse and the water tower
            b.speed = ar.range(0.18f, 0.32f) * (ar.chance(0.5f) ? 1.f : -1.f);
            b.phase = ar.range(0, TAU_F);
            b.t = ar.range(0, 100);
            birds.push_back(b);
        }
    clearGulls(birds, w);
}

void Birds::update(float dt, const World& w, Vector3 sk, float skSpeed) {
    evScatter = false;
    int targetBudget = 4;
    for (auto& b : birds) {
        b.t += dt;
        if (b.gull) {   // wheel round in a lazy circle that wanders, rising and dipping on the breeze
            b.phase += b.speed * dt;
            if (sq(b.home.x - sk.x) + sq(b.home.z - sk.z) > 520.f * 520.f && Vector3LengthSqr(b.pos) > 0) continue;
            float r = b.radius * (1 + 0.25f * sinf(b.t * 0.13f));
            Vector3 c = {b.home.x + sinf(b.t * 0.05f) * 25, 0, b.home.z + cosf(b.t * 0.043f) * 25};
            Vector3 np = {c.x + cosf(b.phase) * r, b.alt + sinf(b.t * 0.4f) * 3, c.z + sinf(b.phase) * r};
            if (Vector3LengthSqr(b.pos) > 0) b.vel = Vector3Scale(Vector3Subtract(np, b.pos), 1.f / std::max(dt, 1e-3f));
            b.pos = np;
            b.yaw = atan2f(b.vel.z, b.vel.x);
            continue;
        }
        float dx = b.pos.x - sk.x, dz = b.pos.z - sk.z, d2 = dx * dx + dz * dz;
        if (b.state == 0) {
            if (d2 > 200.f * 200.f) continue;
            // pecking about: little steps, turning now and then
            if (fmodf(b.t + b.phase, 2.3f) < dt * 1.5f) b.yaw += sinf(b.phase * 7 + b.t) * 1.4f;
            if (fmodf(b.t * 1.7f + b.phase, 3.f) < 0.6f) {
                float nx = b.pos.x + cosf(b.yaw) * 0.35f * dt, nz = b.pos.z + sinf(b.yaw) * 0.35f * dt;
                // follow the paving up and down the slope, but turn back from a kerb or ledge too tall to hop
                float ny = w.ground(nx, nz, b.pos.y);
                Vector3 np = {nx, ny, nz};
                if (sq(nx - b.home.x) + sq(nz - b.home.z) < 64 && fabsf(ny - b.pos.y) < 0.3f && !w.collide(np, 0.1f, ny, 0.3f, nullptr))
                    b.pos = {nx, ny, nz};
                else b.yaw += PI * 0.7f;
            }
            // something on wheels comes through: everyone nearby goes up at once
            if ((d2 < 6.5f * 6.5f && skSpeed > 2.f) || d2 < 2.2f * 2.2f) {
                if (fabsf(sk.y - b.pos.y) < 3.f) {
                    for (auto& o : birds)
                        if (!o.gull && o.state == 0 && Vector3Distance(o.home, b.home) < 22) {
                            o.state = 1;
                            o.t = 0;
                            Vector3 away = Vector3Normalize({o.pos.x - sk.x + 0.01f, 0, o.pos.z - sk.z});
                            float a0 = atan2f(away.z, away.x) + sinf(o.phase * 13) * 0.7f;
                            float up = 10 + 4 * sinf(o.phase);
                            o.scatterA0 = a0;
                            o.target = Vector3Add(o.home, {0, up, 0});
                            o.vel = {cosf(a0) * 6.f, 5.5f + 1.5f * sinf(o.phase * 5), sinf(a0) * 6.f};
                            o.pendingTarget = true;
                            if (targetBudget > 0) { pickPigeonTarget(w, o); targetBudget--; }
                        }
                    evScatter = true;
                }
            }
        } else if (b.state == 1) {
            if (b.pendingTarget && targetBudget > 0) { pickPigeonTarget(w, b); targetBudget--; }
            // climb away, swing round in a loop over the plaza, then head back
            float back = b.t > 9.f + 3.f * fabsf(sinf(b.phase)) ? 1.f : 0.f;
            Vector3 goal = back > 0 ? Vector3Add(b.home, {0, 2.5f, 0}) : b.target;
            Vector3 want = Vector3Subtract(goal, b.pos);
            float L = Vector3Length(want);
            Vector3 dv = L > 0.1f ? Vector3Scale(want, (back > 0 ? 7.f : 9.f) / L) : Vector3Zero();
            if (back == 0 && L < 8) { dv = {-want.z, 0, want.x}; dv = Vector3Scale(Vector3Normalize(dv), 8.f); } // circle the target
            float turn = 1.6f;
            // something solid half a second ahead (a column, the corner of a building as it loops round): bank
            // hard to whichever side is open, or pull up over it
            auto blocked = [&](Vector3 v) {
                for (float s : {0.1f, 0.25f, 0.5f})
                    if (w.solidAt(Vector3Add(b.pos, Vector3Scale(v, s)))) return true;
                return false;
            };
            if (blocked(b.vel)) {
                float v = std::max(Vector3Length({b.vel.x, 0, b.vel.z}), 6.f), h = atan2f(b.vel.z, b.vel.x);
                float side = b.vel.x * want.z - b.vel.z * want.x >= 0 ? 1.f : -1.f;   // the side its goal is on first
                dv = {0, 7.f, 0};
                for (float da : {1.1f, -1.1f, 1.9f, -1.9f}) {
                    Vector3 sw = {cosf(h + side * da) * v, b.vel.y, sinf(h + side * da) * v};
                    if (!blocked(sw)) { dv = sw; break; }
                }
                turn = 8.f;
            }
            b.vel = Vector3Lerp(b.vel, dv, 1 - expf(-dt * turn));
            b.pos = Vector3Add(b.pos, Vector3Scale(b.vel, dt));
            b.yaw = atan2f(b.vel.z, b.vel.x);
            if (back > 0 && L < 3.f) { b.state = 2; b.t = 0; }
        } else {
            // flutter down onto the paving
            Vector3 want = Vector3Subtract(b.home, b.pos);
            b.vel = Vector3Lerp(b.vel, Vector3Scale(want, 1.6f), 1 - expf(-dt * 3.f));
            b.pos = Vector3Add(b.pos, Vector3Scale(b.vel, dt));
            if (b.pos.y - b.home.y < 0.05f || b.t > 3.f) { b.pos = b.home; b.state = 0; b.t = 0; }
        }
    }
}

void Birds::draw(Vector3 cam, Vector3 camFwd, bool nearPass) const {
    float now = (float)GetTime();
    for (auto& b : birds) {
        if (!nearPass && !b.gull) continue;   // pigeons max out at 150 m (near pass only)
        Vector3 d = Vector3Subtract(b.pos, cam);
        float d2 = Vector3LengthSqr(d);
        if (b.gull) {
            if (nearPass ? d2 > 280.f * 280.f : (d2 < 240.f * 240.f || d2 > 420.f * 420.f)) continue;
        } else {
            if (d2 > 150.f * 150.f) continue;
        }
        if (Vector3DotProduct(d, camFwd) < -2) continue;
        inst::push();
        inst::translate(b.pos.x, b.pos.y, b.pos.z);
        inst::rotate(-b.yaw * RAD2DEG, 0, 1, 0);
        if (b.gull) {
            // mostly gliding on stiff wings with a slow flap now and then, banking into the turn
            float flap = fmodf(b.t + b.phase, 7.f) < 1.6f ? sinf(b.t * 9.f) * 0.55f : 0.08f * sinf(b.t * 1.3f);
            inst::rotate(-b.speed * 70.f, 1, 0, 0);
            Color white = {238, 238, 236, 255}, grey = {150, 156, 165, 255}, tip = {30, 30, 32, 255};
            inst::cube({0, 0, 0}, 0.55f, 0.13f, 0.14f, white);
            inst::cube({0.31f, 0.03f, 0}, 0.11f, 0.1f, 0.1f, white);                       // head
            inst::cube({0.4f, 0.02f, 0}, 0.08f, 0.025f, 0.03f, {240, 190, 40, 255});        // beak
            inst::cube({-0.32f, 0.01f, 0}, 0.14f, 0.03f, 0.13f, grey);                     // tail
            for (int s = -1; s <= 1; s += 2) {
                inst::push();
                inst::translate(0.03f, 0.04f, s * 0.07f);
                inst::rotate(s * flap * RAD2DEG, 1, 0, 0);
                inst::cube({0, 0, s * 0.33f}, 0.24f, 0.02f, 0.62f, grey);
                inst::cube({-0.03f, 0, s * 0.68f}, 0.16f, 0.018f, 0.12f, tip);
                inst::pop();
            }
        } else {
            Color body = {120, 122, 134, 255}, neck = {88, 104, 110, 255}, wing = {150, 152, 162, 255};
            if (b.state == 0) {
                float peck = fmodf(b.t * 1.3f + b.phase, 2.f) < 0.5f ? -0.07f : 0.f;   // head down to the ground
                float bob = sinf(b.t * 8.f + b.phase) * 0.01f;
                inst::cube({0, 0.12f, 0}, 0.26f, 0.13f, 0.13f, body);
                inst::cube({-0.15f, 0.12f, 0}, 0.1f, 0.03f, 0.1f, {80, 82, 92, 255});
                inst::cube({0.12f + bob, 0.21f + peck, 0}, 0.08f, 0.09f, 0.08f, neck);
                inst::cube({0.17f + bob, 0.21f + peck, 0}, 0.03f, 0.02f, 0.02f, {60, 50, 50, 255});
                for (int s = -1; s <= 1; s += 2) inst::cube({0.02f, 0.03f, s * 0.035f}, 0.02f, 0.07f, 0.02f, {200, 100, 100, 255});
            } else {
                float flap = sinf(now * 22.f + b.phase) * 0.9f;
                inst::cube({0, 0, 0}, 0.28f, 0.12f, 0.12f, body);
                inst::cube({0.17f, 0.03f, 0}, 0.08f, 0.08f, 0.08f, neck);
                inst::cube({-0.18f, 0, 0}, 0.12f, 0.02f, 0.12f, {80, 82, 92, 255});
                for (int s = -1; s <= 1; s += 2) {
                    inst::push();
                    inst::translate(0, 0.03f, s * 0.05f);
                    inst::rotate(s * flap * RAD2DEG, 1, 0, 0);
                    inst::cube({0, 0, s * 0.17f}, 0.17f, 0.015f, 0.32f, wing);
                    inst::pop();
                }
            }
        }
        inst::pop();
    }
}
