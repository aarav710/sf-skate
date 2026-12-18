#pragma once
// Shared harness for headless gameplay checks split across tests/sim*.cpp.
#include "../src/world.h"
#include "../src/world_internal.h"
#include "../src/player.h"
#include "../src/traffic.h"
#include "../src/models.h"
#include "../src/seaplane.h"
#include "../src/jetski.h"
#include "../src/gondola.h"
#include "../src/birds.h"
#include "../src/instance.h"
#include "../src/skybasis.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <string>
#include <unordered_set>

extern World W;
extern int fails;

void check(bool ok, const char* name, const char* detail);
std::string decodeSignText(const FacadeSign& sg);

struct Sim {
    Player p;
    void spawn(float x, float z, float yaw, float speed = 0) {
        p.spawn({x, W.ground(x, z, 500), z}, yaw);
        p.speed = speed;
    }
    // run n frames with input; returns true if `stop` became true
    template <class F> bool run(int n, Input in, F stop) {
        for (int i = 0; i < n; i++) {
            p.update(1.f / 60, in, W);
            in.ollie = in.kickflip = in.heelflip = in.shove = false; // presses last one frame
            if (stop(p)) return true;
        }
        return false;
    }
    bool run(int n, Input in) { return run(n, in, [](Player&) { return false; }); }
};

bool rideRoute(Sim& s, const House& hs, bool fromStreet);

void testCore();
void testWorld();
void testCity();
void testTraffic();
void testVehicles();
void testFeatures();
