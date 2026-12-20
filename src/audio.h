// Procedurally generated sound: wheel roll, grind, wind, and one-shot effects.
#pragma once
#include "common.h"

struct Sfx {
    bool ok = false;
    Sound pop{}, land{}, bail{}, splash{}, honk{}, token{}, clack{}, gull{}, flutter{}, bell{}, coo{};
    Sound tagged{}, passed{}, finish{};
    Sound skitchGrab{}, skitchRelease{}, stomp{};
    AudioStream loop{};
    void init();
    void startAsyncInit();
    void finishInit();
    void shutdown();
    // continuous sound levels, 0..1 (optional grindSpeed in m/s scales metallic spark crackle)
    void setLevels(float roll, float grind, float wind, float grindSpeed = -1.f);
    // powerslide urethane screech / wet drift hiss (intensity 0..1, speed m/s, wetness 0..1)
    void setSlide(float intensity, float speed, float wetness);
    // skitch hitch/bumper rattle hum (intensity 0..1, speed m/s)
    void setSkitch(float intensity, float speed);
    // one-shot tactile effects
    void playSkitchGrab();
    void playSkitchRelease();
    void playStomp(float strength = 1.f);
    // the city around you, 0..1 each
    struct Ambience {
        float traffic = 0, waves = 0, sealions = 0, windHigh = 0, music = 0, rain = 0;
        float chatter = 0;   // people talking nearby (sidewalks, pedal buses, cable cars and streetcars)
        float voices = 0;    // how many are talking at once, 0..1
        float leaves = 0;    // trees rustling
        float birds = 0;     // songbirds in the trees (daytime)
        float crickets = 0;  // crickets in the grass (night)
    };
    void setAmbience(const Ambience& a);
    void play(Sound& s, float vol = 1.f, float pitch = 1.f);
};

struct World;
struct Traffic;
struct Seaplanes;
struct Birds;
struct Weather;

struct AmbienceDriver {
    float waterK = 0, waterT = 0, treeK = 0;
    float actorT = 0, cachedTraffic = 0, cachedMusic = 0, cachedTalk = 0, cachedBellD = 1e9f;
    float gullT = 3, cooT = 2, bellT = 3;
    void update(float dt, bool title, bool onTrain, Vector3 ear, float skyNight,
                const World& w, const Traffic& t, const Seaplanes& sp,
                const Birds& bi, const Weather& wx, Sfx& sfx);
};
