// Tactile skate VFX: grind sparks, powerslide urethane dust/skids/wet spray, and landing bursts.
#pragma once
#include "common.h"

struct Renderer;

struct SkateFx {
    void emitSparks(Vector3 pos, Vector3 vel, float intensity, float dt);
    void emitSlide(Vector3 wheelL, Vector3 wheelR, Vector3 vel, float intensity, float wetness, float dt);
    void emitLanding(Vector3 pos, float strength, float wetness);
    void clear();
    void update(float dt);
    void draw(const Camera3D& cam, float night, Texture2D puffTex, Renderer& R) const;

private:
    static constexpr int SPARK_CAP = 192;
    static constexpr int PUFF_CAP  = 192;
    static constexpr int SKID_CAP  = 256;

    struct Spark {
        Vector3 pos{}, vel{};
        float life = 0, maxLife = 0, hot = 0;
    };
    struct FxPuff {
        Vector3 pos{}, vel{};
        float life = 0, maxLife = 0, size0 = 0, size1 = 0;
        uint8_t kind = 0;   // 0 = dry dust, 1 = wet mist, 2 = landing puff, 3 = wet spray droplet streak
        uint8_t pad[3]{};
    };
    struct SkidSeg {
        Vector3 a{}, b{}, right{};
        float life = 0, maxLife = 0, alpha = 0, width = 0;
    };

    Spark sparks[SPARK_CAP]{};
    FxPuff puffs[PUFF_CAP]{};
    SkidSeg skids[SKID_CAP]{};
    int sparkHead = 0, puffHead = 0, skidHead = 0;
    float sparkAcc = 0, slideDustAcc = 0, slideSprayAcc = 0, slideIdleT = 1.f;
    bool hasPrevWheels = false;
    Vector3 prevWheelL{}, prevWheelR{};
    RNG rng{2463534242u};

    void pushSpark(Vector3 pos, Vector3 vel, float maxLife, float hot);
    void pushPuff(Vector3 pos, Vector3 vel, float maxLife, float size0, float size1, uint8_t kind);
    void pushSkid(Vector3 a, Vector3 b, float alpha, float width);
};
