#include "sim_harness.h"
#include <ctime>
#include "../src/tag_mode.h"

void testTag() {
    TagMode tag;
    Player human;
    tag.start(W, human, 42, 0, false);
    bool clear = true;
    for (auto& bot : tag.bots) {
        Vector3 p = bot.rider.pos;
        Vector2 normal;
        clear &= !W.collide(p, .35f, p.y, 1.7f, &normal);
        for (auto& other : tag.bots)
            if (&bot != &other) clear &= Vector3Distance(p, other.rider.pos) > 1.8f;
        clear &= Vector3Distance(p, human.pos) > 1.8f;
    }
    check(clear, "tag spawn", "nine separate, unobstructed starts");

    tag.it = 0;
    Player& one = tag.bots[0].rider;
    one.pos = human.pos;
    one.pos.y += 2.f;
    tag.resolveTags(.01f, W, human);
    check(tag.it == 0, "tag height", "vertical separation counts");
    one.pos = human.pos;
    one.pos.x += 1.7f;
    tag.resolveTags(.01f, W, human);
    check(tag.it == 1 && tag.immunity[0] == 4.f, "tag transfer", "human to CPU");
    tag.resolveTags(3.99f, W, human);
    check(tag.it == 1, "tag protection", "no immediate tag back");
    tag.resolveTags(.02f, W, human);
    check(tag.it == 0, "tag expiry", "CPU to human");
    tag.bots[1].rider.pos = human.pos;
    tag.resolveTags(.01f, W, human);
    check(tag.it == 0 && tag.notice > 0 && tag.lastTagger == 1, "tag crowd protection", "one exchange per crossing");
    tag.resolveTags(.46f, W, human);
    check(tag.it == 2 && tag.immunity[1] > 0 && tag.immunity[0] > 0,
          "tag chain", "independent protection across transfers");

    int humanTags = 0;
    one.pos = human.pos;
    tag.bots[1].rider.pos = human.pos;
    for (int trial = 0; trial < 1000; ++trial) {
        tag.it = 1;
        tag.immunity.fill(0);
        tag.tagLock = 0;
        tag.resolveTags(.01f, W, human);
        humanTags += tag.it == 0;
    }
    check(humanTags > 430 && humanTags < 570, "tag equal contact",
          TextFormat("human chosen %d/1000 times against one CPU", humanTags));

    // Compare decisions as well as contacts. Reset the scene between trials
    // so all nine candidates have identical positions, speeds and histories.
    int chosen[10]{}, repeated = 0;
    for (int trial = 1; trial <= 1800; ++trial) {
        tag.start(W, human, hashu(trial, 3, 11), 0, false);
        tag.it = 1;
        for (int j = 1; j < 9; ++j) tag.bots[j].rider = human;
        if (trial > 900) tag.recent[0] = 10;
        tag.update(.01f, W, human, 0, nullptr);
        if (trial <= 900 && tag.target >= 0) ++chosen[tag.target];
        if (trial > 900 && tag.target == 0) ++repeated;
    }
    bool balanced = chosen[1] == 0;
    for (int i = 0; i < 10; ++i)
        if (i != 1) balanced &= chosen[i] >= 65 && chosen[i] <= 135;
    check(balanced && repeated < chosen[0] / 2, "tag pursuit fairness",
          TextFormat("human %d/900, recently chased %d/900", chosen[0], repeated));

    tag.start(W, human, 45, 0, false);
    tag.it = 1;
    tag.immunity.fill(3);
    tag.immunity[0] = tag.immunity[1] = 0;
    human.speed = 6;
    human.yaw = PI/2;
    tag.update(.01f, W, human, 0, nullptr);
    check(tag.target == 0 && tag.bots[0].action == TagMode::Action::Chase &&
          tag.bots[0].goal.y > human.pos.z + 1 && tag.bots[1].action == TagMode::Action::Escape,
          "tag interception", "aim ahead of moving rider, protected CPU escapes");
    tag.immunity.fill(0);
    tag.it = 0;
    tag.target = -1;
    tag.update(.01f, W, human, 0, nullptr);
    check(tag.bots[0].action == TagMode::Action::Flee, "tag evasion", "nearby CPU flees");

    tag.start(W, human, 55, 1, false);
    bool mission = tag.zone == 1 && Vector2Distance(tag.center, W.sf.node(21, 7)) > 500;
    mission &= std::string(W.district(human.pos.x, human.pos.z)) == "The Mission";
    for (auto& bot : tag.bots) {
        Vector3 q = bot.rider.pos;
        Vector2 n;
        mission &= !W.collide(q, .35f, q.y, 1.7f, &n);
    }
    check(mission, "tag zone", "Mission spawn positions clear");
    Vector3 inside = human.pos;
    human.pos.x += 220;
    tag.update(.02f, W, human, 0, nullptr);
    bool started = tag.outside[0] > 0;
    human.pos = inside;
    tag.update(.02f, W, human, 0, nullptr);
    check(started && tag.outside[0] == 0, "tag re-entry", "returning early cancels countdown");

    // Keep both riders outside for the full grace period, even if the CPU
    // turns back on its own. Use the ground elevation at each test position.
    auto holdOutside = [&] {
        float z = tag.center.y;
        float left = tag.center.x - 230, right = tag.center.x + 230;
        one.spawn({left, W.terrain(left, z), z}, 0);
        human.spawn({right, W.terrain(right, z), z}, PI);
        tag.update(1.f/60, W, human, 0, nullptr);
    };
    for (int i = 0; i < 179; ++i) holdOutside();
    bool warning = tag.outside[0] > 2.9f && tag.outside[1] > 2.9f &&
                   tag.bots[0].action == TagMode::Action::Return;
    holdOutside();
    if (tag.outside[0] > 0) holdOutside();
    check(warning && fabsf(human.pos.x - tag.center.x) < 10 && fabsf(one.pos.x - tag.center.x) < 10,
          "tag boundary", TextFormat("warning %d, offsets %.2f %.2f", warning,
                                      human.pos.x - tag.center.x, one.pos.x - tag.center.x));

    tag.start(W, human, 7, 0, false);
    check(tag.seconds[0] == 0 && tag.remaining == 300 && tag.rank(0) == 1 && tag.rank(9) == 1,
          "tag fresh round", "reset scores and shared first place");
    human.pos.x += 200; // no human input or target within chase range
    tag.it = 1;
    Traffic traffic;
    traffic.init(W);
    int passes = 0;
    bool moved[9]{};
    for (int frame = 0; frame < 60*30; ++frame) {
        int before = tag.it;
        traffic.update(1.f/60, W, human);
        tag.update(1.f/60, W, human, 0, &traffic);
        passes += before != tag.it;
        for (int i = 0; i < 9; ++i) moved[i] |= tag.bots[i].rider.speed > 3;
    }
    W.vehicleTops.clear();
    check(std::all_of(moved, moved+9, [](bool b){return b;}), "tag skating", "all CPUs accelerated");
    check(passes >= 3 && tag.it != 0, "tag CPU play", TextFormat("%d passes in 30s", passes));

    // Run the remainder of the five minutes without traffic for a fast clock check.
    for (int i = 0; i < 60*270; ++i) tag.update(1.f/60, W, human, 0, nullptr);
    double sum = 0;
    int totalTags = 0;
    for (int i = 0; i < 10; ++i) { sum += tag.seconds[i]; totalTags += tag.tags[i]; }
    auto finalScores = tag.seconds;
    tag.update(1, W, human, 0, nullptr);
    check(tag.finished() && fabs(sum - 300) < .0001 && totalTags >= passes && tag.seconds == finalScores,
          "tag final scores", TextFormat("%.3fs across ten skaters, %d tags", sum, totalTags));
    tag.seconds.fill(30);
    tag.seconds[4] = tag.seconds[5] = 15;
    check(tag.rank(4) == 1 && tag.rank(5) == 1 && tag.rank(0) == 3,
          "tag ranking", "least time wins, tied skaters share a place");

    // Rotate spawn positions, run both districts and count real catches,
    // including incidental contact. No privileged controller in slot zero.
    int caught[10]{}, starts[10]{}, transfers = 0, cpuPasses = 0;
    double held[10]{};
    for (int k = 0; k < 10000; ++k) {
        tag.start(W, human, hashu(k, 12, 41), k % 2);
        ++starts[tag.it];
    }
    bool fairStarts = true;
    for (int n : starts) fairStarts &= n > 875 && n < 1125;
    check(fairStarts, "tag starting draw", TextFormat("human IT in %d/10000 starts", starts[0]));
    auto startCPU = std::clock();
    for (int zone = 0; zone < 2; ++zone) {
        int minimum = 10000;
        for (int run = 0; run < 5; ++run) {
            tag.start(W, human, hashu(run, zone, 71), zone);
            TagMode::Bot pilot;
            int changes = 0;
            for (int f = 0; f < 9000; ++f) {
                int old = tag.it;
                tag.update(1.f/30, W, human, 0, nullptr, &pilot);
                if (old == tag.it) continue;
                ++changes;
                ++caught[tag.it];
                if (old && tag.it) ++cpuPasses;
            }
            minimum = std::min(minimum, changes);
            transfers += changes;
            for (int i = 0; i < 10; ++i) held[i] += tag.seconds[i];
        }
        check(minimum >= 15, zone ? "Mission tag pace" : "Financial tag pace",
              TextFormat("slowest of five rounds had %d passes", minimum));
    }
    printf("  Tag CPU time per ten-rider step (no traffic): %.3f ms\n",
           1000.0 * (std::clock() - startCPU) / CLOCKS_PER_SEC / 90000);
    bool distributed = true;
    for (int i = 0; i < 10; ++i) {
        printf("  slot %d: %d catches, %.1fs IT\n", i, caught[i], held[i]);
        distributed &= caught[i] > transfers * .04 && caught[i] < transfers * .18;
    }
    check(distributed && cpuPasses > transfers * .7 && cpuPasses < transfers * .9,
          "tag distribution", TextFormat("%d/%d CPU-to-CPU", cpuPasses, transfers));

    // CPU bot colliding with a traffic vehicle must not leak evHonk or evCrash to human audio.
    {
        tag.start(W, human, 12345u, 0);
        Traffic tr;
        Car c{};
        c.type = CT_SEDAN;
        c.placed = true;
        c.pos = tag.bots[0].rider.pos;
        c.yaw = 0.f; c.fwdX = 1.f; c.fwdZ = 0.f;
        c.speed = 8.f;
        tr.cars.push_back(c);
        tr.evHonk = false;
        tr.evCrash = false;
        tag.update(1.f / 60.f, W, human, 0, &tr);
        check(!tr.evHonk && !tr.evCrash, "tag bot traffic collision isolates evHonk/evCrash",
              TextFormat("evHonk=%d evCrash=%d", (int)tr.evHonk, (int)tr.evCrash));
        tag.reset();
        check(!tag.active(), "tag reset clears active state", "");
    }
}
