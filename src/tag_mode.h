#pragma once
#include "player.h"
#include <array>

struct Traffic;

struct TagMode {
    static constexpr int count = 10;
    static constexpr double duration = 300;
    static constexpr float radius = 215.f;
    enum class Action { Cruise, Chase, Flee, Escape, Return };
    struct Bot {
        Action action = Action::Cruise;
        Player rider;
        Vector2 goal{};
        float rethink = 0;
    };
    std::array<Bot, count - 1> bots{};
    std::array<float, count> immunity{};
    std::array<double, count> seconds{};
    std::array<int, count> tags{};
    std::array<float, count> outside{}, recent{};
    double remaining = duration;
    int zone = 0, target = -1;
    float pursuit = 0;
    int lastTagger = -1;
    float notice = 0;
    std::array<int, count> starts{};
    Vector3 contact{};
    float tagLock = 0;
    Vector2 center{};
    bool finished() const { return active() && remaining <= 0; }
    int rank(int id) const;
    int it = -1; // 0 is the local skater
    bool active() const { return it >= 0; }
    void reset() {
        it = -1; remaining = duration; target = -1; pursuit = 0;
        lastTagger = -1; notice = 0; tagLock = 0;
        immunity.fill(0); outside.fill(0); recent.fill(0);
    }
    const Player& rider(int i, const Player& human) const { return i ? bots[i - 1].rider : human; }
    void start(World& w, Player& human, uint32_t seed, int district = 0, bool shuffle = true);
    void update(float dt, World& w, Player& human, float wet, Traffic* traffic, Bot* autoPilot = nullptr);
    void resolveTags(float dt, const World& w, Player& human);
    void draw(const World& w) const;
    void draw(const World& w, Vector3 refPos, Vector3 camFwd, bool shadow = false, float maxDist = 260.f, float minDist = 0.f) const;
    void drawStatus(Camera3D cam, int width, int height, const Player& human) const;

private:
    RNG rng;
    void selectTarget(const World& w, Player& human);
    void spawnRider(int id, Player& p, World& w);
    Player& rider(int i, Player& human) { return i ? bots[i - 1].rider : human; }
    Input drive(Bot& bot, int id, float dt, World& w, Player& human);
};
