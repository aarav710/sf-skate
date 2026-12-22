#include "tag_mode.h"
#include "traffic.h"

namespace {
constexpr const char* names[] = {"You", "Alex", "Jamie", "Riley", "Sam", "Casey", "Blake", "Max", "Jordan", "Taylor"};
constexpr Color shirts[] = {ORANGE, LIME, PURPLE, GOLD, MAROON, PINK, SKYBLUE, DARKGREEN, RAYWHITE};
Vector2 flat(Vector3 p) { return {p.x, p.z}; }

bool blocked(const World& w, Vector3 from, Vector3 to) {
    return w.rayBlocked2D(from, to, .28f, from.y + .45f, 1.f);
}

// Use the same eligibility rules for pursuit and contact. Break equal-distance
// ties uniformly so slot zero never wins simply by being checked first.
int nearest(TagMode& game, Player& human, const World& w, RNG& rng, float range) {
    Player& source = game.it ? game.bots[game.it - 1].rider : human;
    if (source.state == Player::BAIL) return -1;
    int result = -1, ties = 0;
    for (int i = 0; i < TagMode::count; ++i) {
        if (i == game.it || game.immunity[i] > 0) continue;
        Player& other = i ? game.bots[i - 1].rider : human;
        float d = Vector3Distance(source.pos, other.pos);
        if (d > range || other.state == Player::BAIL || blocked(w, source.pos, other.pos)) continue;
        if (d < range) ties = 0;
        if (rng.irange(1, ++ties) == 1) result = i;
        range = d;
    }
    return result;
}
}

void TagMode::spawnRider(int id, Player& p, World& w) {
    id = starts[id];
    int d = id % 4;
    float distance = 7.f + 8.f * (id / 4);
    float x = center.x + DI[d] * distance, z = center.y + DJ[d] * distance;
    p.spawn({x, w.ground(x, z, w.terrain(x, z)), z}, atan2f(-DJ[d], -DI[d]));
}

void TagMode::start(World& w, Player& human, uint32_t seed, int district, bool shuffle) {
    *this = TagMode{};
    rng = RNG(seed);
    it = rng.irange(0, count - 1);
    for (int i = 0; i < count; ++i) {
        starts[i] = i;
        if (shuffle) std::swap(starts[i], starts[rng.irange(0, i)]);
    }
    zone = district;
    center = zone ? w.sf.node(14, 18) : w.sf.node(21, 7);
    w.updateRegions({center.x, 0, center.y}, false);
    for (int i = 0; i < count; ++i) spawnRider(i, rider(i, human), w);
    human.say(zone ? "The Mission" : "Financial District", GOLD, "Street Tag   /   Least time as IT wins");
}

int TagMode::rank(int id) const {
    int place = 1;
    for (double t : seconds) if (t < seconds[id]) ++place;
    return place;
}

static Vector2 velocity(const Player& p) {
    return p.state == Player::AIR ? flat(p.vel) : Vector2Scale(flat(p.fwd()), p.speed);
}

void TagMode::selectTarget(const World& w, Player& human) {
    Player& p = rider(it, human);
    int last = target;
    target = -1;
    float total = 0;
    // Weighted reservoir sampling. Every eligible slot participates, even if
    // another rider is slightly closer. Contact itself always uses actual distance.
    for (int i = 0; i < count; ++i) {
        Player& q = rider(i, human);
        if (i == it || immunity[i] > 0 || q.state == Player::BAIL || outside[i] > 0) continue;
        Vector2 delta = Vector2Subtract(flat(q.pos), flat(p.pos));
        float d = Vector2Length(delta);
        float closing = -Vector2DotProduct(Vector2Normalize(delta), velocity(q));
        float near = 1.f / (1.f + d / 20.f);
        float accessible = d < 85 && !blocked(w, p.pos, q.pos) ? 1.f : .22f;
        float weight = near * near * accessible * clampf(1 + closing / 18, .35f, 1.7f);
        weight *= 1 - .8f * recent[i] / 10.f;
        if (i == last) weight *= .25f;
        total += weight;
        if (rng.f() * total < weight) target = i;
    }
    pursuit = 0;
    if (target >= 0) recent[target] = 10.f;
}

// Pick the next intersection along the current street when the direct line
// crosses a block. This also lets runners turn at corners without cutting walls.
static Vector2 streetGoal(const Grid& g, Vector2 here, Vector2 destination) {
    int i = (int)roundf((here.x - g.x0) / g.sp);
    int j = (int)roundf((here.y - g.z0) / g.sp);
    Vector2 node = g.node(i, j), best = node;
    float cost = 1e9f;
    for (int d = 0; d < 4; ++d) {
        if (!g.in(i, j) || !g.edge(i, j, d)) continue;
        Vector2 next = g.node(i + DI[d], j + DJ[d]);
        Vector2 along = Vector2Subtract(here, node);
        if (fabsf(along.x * DJ[d] - along.y * DI[d]) > 6) continue;
        Vector2 end = Vector2DotProduct(along, Vector2{float(DI[d]), float(DJ[d])}) < -5 ? node : next;
        float score = Vector2Distance(here, end) + Vector2Distance(end, destination);
        if (score < cost) { cost = score; best = end; }
    }
    return best;
}

Input TagMode::drive(Bot& bot, int id, float dt, World& w, Player& human) {
    Player& p = rider(id, human);
    Vector2 here = flat(p.pos), threat = flat(rider(it, human).pos);
    float distance = Vector2Distance(here, center);
    Action previous = bot.action;
    bool fleeing = previous == Action::Flee || previous == Action::Escape;
    if (distance > radius - 15) bot.action = Action::Return;
    else if (id == it && target >= 0) bot.action = Action::Chase;
    else if (immunity[id] > 0) bot.action = Action::Escape;
    else if (id != it && Vector2Distance(here, threat) < (fleeing ? 29 : 17)) bot.action = Action::Flee;
    else bot.action = Action::Cruise;

    bot.rethink -= dt;
    if (bot.action == Action::Chase) {
        Player& q = rider(target, human);
        float lead = clampf(Vector2Distance(here, flat(q.pos)) / 18.f, 0, 1.35f);
        Vector2 predicted = Vector2Add(flat(q.pos), Vector2Scale(velocity(q), lead));
        Vector3 point{predicted.x, q.pos.y, predicted.y};
        bot.goal = Vector2Distance(here, predicted) < 85 && !blocked(w, p.pos, point)
                 ? predicted : streetGoal(w.sf, here, predicted);
    } else if (bot.action != previous || bot.rethink <= 0 || Vector2Distance(here, bot.goal) < 4) {
        if (bot.action == Action::Return) {
            bot.goal = streetGoal(w.sf, here, center);
            bot.rethink = 1;
        } else if (bot.action == Action::Cruise) {
            bot.goal = center;
            if (distance < 9) {
                int d = rng.irange(0, 3);
                float reach = rng.range(35, 115), lane = rng.range(-2, 2);
                bot.goal = {center.x + DI[d]*reach - DJ[d]*lane, center.y + DJ[d]*reach + DI[d]*lane};
            } else if (fabsf(here.x - center.x) > 7 && fabsf(here.y - center.y) > 7) {
                bot.goal = streetGoal(w.sf, here, center);
            }
            bot.rethink = 11;
        } else {
            float best = -1e9f;
            for (int d = 0; d < 4; ++d) {
                Vector2 dir{float(DI[d]), float(DJ[d])};
                Vector2 exit = Vector2Add(here, Vector2Scale(dir, 21));
                float score = Vector2Distance(exit, threat) + 9 * Vector2DotProduct(dir, flat(p.fwd()));
                score -= 3 * std::max(0.f, Vector2Distance(exit, center) - radius + 20);
                if (blocked(w, p.pos, {exit.x, p.pos.y, exit.y})) score -= 80;
                score += rng.range(-2, 2);
                if (score > best) { best = score; bot.goal = exit; }
            }
            bot.rethink = .65f;
        }
    }
    Vector2 aim = bot.goal;
    float turn = wrapPi(atan2f(aim.y-here.y, aim.x-here.x)-p.yaw);
    Vector3 probe = Vector3Add(p.pos, Vector3Scale(p.fwd(), clampf(p.speed*.55f, 2, 7)));
    if (blocked(w, p.pos, probe)) {
        turn = (turn < 0 ? -1 : 1)*1.6f;
        bot.rethink = 0;
    }
    float targetSpeed = fabsf(turn) > .85f ? 2.f : bot.action == Action::Chase ? 15.f :
                        bot.action == Action::Cruise ? 6.f + starts[id] % 4 : 11.f;
    Input in;
    in.steer = clampf(turn*2.5f, -1, 1);
    in.brake = p.speed > targetSpeed+1 || p.speed < -.5f;
    in.push = !in.brake && p.speed < targetSpeed && fabsf(turn) < 1.3f;
    return in;
}

void TagMode::resolveTags(float dt, const World& w, Player& human) {
    if (!active() || finished()) return;
    for (float& t : immunity) t = std::max(0.f, t-dt);
    notice = std::max(0.f, notice - dt);
    tagLock = std::max(0.f, tagLock - dt);
    if (tagLock > 0) return;
    int next = nearest(*this, human, w, rng, 1.8f);
    if (next < 0) return;
    if (next == 0) human.say("You're IT!", ORANGE, "Catch another skater");
    if (it == 0) human.say(TextFormat("Tagged %s!", names[next]), SKYBLUE, "Protected for 4 seconds");
    // A single crossing in a crowd should produce one readable exchange.
    tagLock = .45f;
    notice = 2.f;
    lastTagger = it;
    contact = rider(next, human).pos;
    ++tags[it];
    target = -1;
    pursuit = 0;
    immunity[it] = 4.f;
    it = next;
}

void TagMode::update(float dt, World& w, Player& human, float wet, Traffic* traffic, Bot* autoPilot) {
    if (!active() || finished() || dt <= 0) return;
    double step = std::min(remaining, double(dt));
    seconds[it] += step;
    remaining -= step;
    if (finished()) return;

    for (int i = 0; i < count; ++i) {
        Player& p = rider(i, human);
        recent[i] = std::max(0.f, recent[i] - dt);
        outside[i] = Vector2Distance(flat(p.pos), center) > radius ? outside[i] + dt : 0.f;
        if (outside[i] >= 3.f) {
            spawnRider(i, p, w);
            outside[i] = 0;
            if (i) bots[i - 1].rethink = 0;
            else human.say("Back in bounds", GOLD);
        }
    }
    pursuit += dt;
    if ((it || autoPilot) && (target < 0 || pursuit >= 5.f || immunity[target] > 0 ||
               outside[target] > 0 || rider(target, human).state == Player::BAIL))
        selectTarget(w, human);
    bool crash = traffic && traffic->evCrash;
    bool honk = traffic && traffic->evHonk;
    Input inputs[count]{};
    // Headless balance runs can drive the local slot through the same controller.
    if (autoPilot) inputs[0] = drive(*autoPilot, 0, dt, w, human);
    for (int i = 1; i < count; ++i) inputs[i] = drive(bots[i - 1], i, dt, w, human);
    for (int i = autoPilot ? 0 : 1; i < count; ++i) {
        Player& p = rider(i, human);
        p.update(dt, inputs[i], w, wet, i == 0);
        if (traffic) traffic->interact(p);
    }
    if (traffic) { traffic->evCrash = crash; traffic->evHonk = honk; }
    resolveTags(dt, w, human);
}

void TagMode::draw(const World& w) const {
    if (!active()) return;
    for (int i = 1; i < count; ++i) bots[i - 1].rider.draw(w, shirts[i - 1], true);
}

void TagMode::draw(const World& w, Vector3 refPos, Vector3 camFwd, bool shadow, float maxDist, float minDist) const {
    if (!active()) return;
    float minD2 = minDist * minDist, maxD2 = maxDist * maxDist;
    for (int i = 1; i < count; ++i) {
        const Player& r = bots[i - 1].rider;
        Vector3 d = Vector3Subtract(r.pos, refPos);
        float d2 = Vector3LengthSqr(d);
        if (d2 > maxD2 || (minDist > 0.f && d2 < minD2)) continue;
        if (!shadow && Vector3DotProduct(d, camFwd) < -3.f) continue;
        r.draw(w, shirts[i - 1], !shadow && d2 < 38.f * 38.f);
    }
}

void TagMode::drawStatus(Camera3D cam, int width, int height, const Player& human) const {
    if (!active()) return;
    auto label = [](const char* text, int x, int y, Color bg) {
        int half = MeasureText(text, 18)/2;
        DrawRectangle(x-half-9, y-4, half*2+18, 26, bg);
        DrawText(text, x-half, y, 18, WHITE);
    };
    Color red = {187, 39, 36, 245};
    if (finished()) {
        int x = width / 2 - 214, y = height / 2 - 207;
        DrawRectangle(0, 0, width, height, {0, 0, 0, 155});
        DrawRectangle(x, y, 428, 414, {15, 23, 35, 250});
        DrawText("STREET TAG", x + 20, y + 16, 26, GOLD);
        DrawText(zone ? "The Mission" : "Financial District", x + 228, y + 21, 17, WHITE);
        DrawText("Least time as IT wins", x + 20, y + 52, 17, LIGHTGRAY);
        DrawText("RANK     SKATER", x + 20, y + 86, 16, SKYBLUE);
        DrawText("TIME AS IT     TAGS", x + 224, y + 86, 16, SKYBLUE);
        int row = y + 110;
        for (int place = 1; place <= count; ++place) {
            for (int i = 0; i < count; ++i) {
                if (rank(i) != place) continue;
                if (!i) DrawRectangle(x + 10, row - 3, 408, 24, {36, 75, 110, 255});
                Color ink = place == 1 ? GOLD : WHITE;
                DrawText(TextFormat("%d", place), x + 24, row, 18, ink);
                DrawText(names[i], x + 88, row, 18, ink);
                DrawText(TextFormat("%.2fs", seconds[i]), x + 230, row, 18, ink);
                DrawText(TextFormat("%d", tags[i]), x + 370, row, 18, ink);
                row += 25;
            }
        }
        DrawText("ENTER  Replay    TAB  Zones    Q  Free Skate", x + 19, y + 378, 16, SKYBLUE);
        return;
    }
    const Color ink{12, 22, 36, 232};
    float age = 2.f - notice;
    Vector2 forward = Vector2Normalize(Vector2Subtract(flat(cam.target), flat(cam.position)));
    if (Vector2LengthSqr(forward) < .01f) forward = flat(human.fwd());
    if (age < .55f) {
        float fade = 1 - age / .55f;
        Color tint = it == 0 ? RED : SKYBLUE;
        if (!it || lastTagger == 0) {
            Color glow = Fade(tint, fade * .62f);
            DrawRectangleGradientH(0, 0, width/8, height, glow, BLANK);
            DrawRectangleGradientH(width - width/8, 0, width/8, height, BLANK, glow);
            DrawRectangleGradientV(0, 0, width, height/9, glow, BLANK);
            DrawRectangleGradientV(0, height - height/9, width, height/9, BLANK, glow);
        }
        Vector3 point = Vector3Add(contact, {0, 1, 0});
        if (Vector3DotProduct(Vector3Subtract(point, cam.position), Vector3Subtract(cam.target, cam.position)) > 0) {
            Vector2 screen = GetWorldToScreenEx(point, cam, width, height);
            float radiusPx = 12 + 90 * (1 - fade);
            DrawRing(screen, radiusPx - 4, radiusPx, 0, 360, 64, Fade(tint, fade));
        }
    }

    // Reserve space for IT first when several riders cross the same sightline.
    Rectangle labels[count]{};
    int used = 0;
    bool itVisible = false;
    float popupWidth = human.popupT > 0 ? (float)std::max(MeasureText(human.popup.c_str(), 48),
                                                         MeasureText(human.subPopup.c_str(), 22)) : 0;
    Rectangle popup{(width - popupWidth)/2, height/2.f - 146, popupWidth, 94};
    for (int k = 0; k < count; ++k) {
        int i = (it + k) % count;
        if (!i) continue;
        Vector3 point = bots[i - 1].rider.pos;
        point.y += 2.25f;
        if (Vector3DotProduct(Vector3Subtract(point, cam.position), Vector3Subtract(cam.target, cam.position)) <= 0) continue;
        Vector2 s = GetWorldToScreenEx(point, cam, width, height);
        if (s.x < 0 || s.x > width || s.y < 44 || s.y > height) continue;
        Rectangle box{s.x - 55, s.y - 4, 110, 36};
        if (popupWidth && CheckCollisionRecs(box, popup)) {
            if (i != it) continue;
            s.y = popup.y - 38;
            box.y = s.y - 4;
        }
        bool overlaps = (s.x < 330 && s.y < 155) || (s.x > width - 305 && s.y < 260) ||
                        (s.y < 86 && fabsf(s.x - width/2.f) < 180);
        for (int j = 0; j < used; ++j) overlaps |= CheckCollisionRecs(box, labels[j]);
        if (overlaps) continue;
        labels[used++] = box;
        if (i == it) {
            itVisible = true;
            DrawTriangle({s.x - 8, s.y + 22}, {s.x, s.y + 32}, {s.x + 8, s.y + 22}, red);
        }
        label(i == it ? TextFormat("IT  %s", names[i]) : names[i], s.x, s.y,
              i == it ? red : immunity[i] > 0 ? BLUE : Color{16, 22, 32, 185});
    }
    // Match information replaces the Free Skate score in the upper left.
    int clock = (int)ceil(remaining);
    DrawRectangle(16, 16, 276, 112, ink);
    DrawRectangle(16, 16, 5, 112, it ? GOLD : RED);
    DrawText("STREET TAG", 34, 28, 18, GOLD);
    DrawText(TextFormat("%d:%02d", clock/60, clock%60), 197, 25, 24, clock <= 10 ? ORANGE : WHITE);
    DrawText(TextFormat("#%d", rank(0)), 32, 55, 32, WHITE);
    DrawText(TextFormat("%.1fs IT", seconds[0]), 111, 61, 19, WHITE);
    DrawText(TextFormat("%d tag%s", tags[0], tags[0] == 1 ? "" : "s"), 209, 61, 17, SKYBLUE);
    DrawText(zone ? "The Mission" : "Financial District", 34, 98, 16, LIGHTGRAY);
    DrawRectangle(16, 126, (int)(276 * remaining / duration), 3, GOLD);

    label(it ? TextFormat("IT   /   %s", names[it]) : "YOU'RE IT", width/2, 22, it ? ink : red);
    if (immunity[0] > 0)
        label(TextFormat("Protected   %.1fs", immunity[0]), width/2, 53, DARKBLUE);
    if (notice > 0 && lastTagger >= 0)
        label(TextFormat("%s tagged %s", names[lastTagger], it ? names[it] : "you"), 154, 144, ink);
    if (it && !itVisible) {
        Vector2 delta = Vector2Subtract(flat(bots[it - 1].rider.pos), flat(human.pos));
        float dist = Vector2Length(delta);
        if (dist < 55) {
            Vector2 dir{forward.x*delta.y - forward.y*delta.x, -Vector2DotProduct(forward, delta)};
            dir = Vector2Normalize(dir);
            Vector2 at = Vector2Add({width*.5f, height*.5f}, Vector2Scale(dir, height*.29f));
            // Keep the warning beside the trick and balance display during a jump.
            if (!human.combo.empty() && at.y > height - 240 && fabsf(at.x - width*.5f) < 170)
                at.x = width*.5f + (dir.x < 0 ? -170.f : 170.f);
            Vector2 tip = Vector2Add(at, Vector2Scale(dir, 49));
            Vector2 side{-dir.y*8, dir.x*8};
            DrawTriangle(Vector2Add(tip, side), Vector2Add(tip, Vector2Scale(dir, 13)), Vector2Subtract(tip, side), red);
            label(TextFormat("IT  %.0fm", dist), at.x, at.y - 9, red);
        }
    }
    float edge = radius - Vector2Distance(flat(human.pos), center);
    if (outside[0] > 0)
        label(TextFormat("Outside zone   /   Returning in %.1fs", 3.f - outside[0]), width/2, height - 60, red);
    else if (edge < 30)
        label(TextFormat("Zone edge   /   %.0f m", std::max(0.f, edge)), width/2, height - 60, DARKBLUE);
}
