#include "fx.h"
#include "render.h"

void SkateFx::pushSpark(Vector3 pos, Vector3 vel, float maxLife, float hot) {
    Spark& s = sparks[sparkHead];
    sparkHead = (sparkHead + 1) % SPARK_CAP;
    s = {pos, vel, maxLife, maxLife, hot};
}

void SkateFx::pushPuff(Vector3 pos, Vector3 vel, float maxLife, float size0, float size1, uint8_t kind) {
    FxPuff& p = puffs[puffHead];
    puffHead = (puffHead + 1) % PUFF_CAP;
    p = {pos, vel, maxLife, maxLife, size0, size1, kind, {0, 0, 0}};
}

void SkateFx::pushSkid(Vector3 a, Vector3 b, float alpha, float width) {
    float dx = b.x - a.x, dz = b.z - a.z;
    float len2 = dx * dx + dz * dz;
    if (len2 < 1e-4f) return;
    float invL = 1.f / sqrtf(len2);
    Vector3 right = {-dz * invL, 0.f, dx * invL};
    SkidSeg& seg = skids[skidHead];
    skidHead = (skidHead + 1) % SKID_CAP;
    seg.a = {a.x, a.y + 0.025f, a.z};
    seg.b = {b.x, b.y + 0.025f, b.z};
    seg.right = right;
    seg.life = 4.0f;
    seg.maxLife = 4.0f;
    seg.alpha = alpha;
    seg.width = width;
}

void SkateFx::clear() {
    for (int i = 0; i < SPARK_CAP; i++) sparks[i].life = 0.f;
    for (int i = 0; i < PUFF_CAP; i++) puffs[i].life = 0.f;
    for (int i = 0; i < SKID_CAP; i++) skids[i].life = 0.f;
    sparkAcc = slideDustAcc = slideSprayAcc = 0.f;
    slideIdleT = 1.f;
    hasPrevWheels = false;
}

void SkateFx::emitSparks(Vector3 pos, Vector3 vel, float intensity, float dt) {
    float k = clampf(intensity, 0.f, 1.f);
    if (k <= 0.02f || dt <= 0.f) return;
    float spd = Vector3Length(vel);
    Vector3 back = spd > 0.5f ? Vector3Scale(vel, -1.f / spd) : V3(-1.f, 0.f, 0.f);
    Vector3 side = {-back.z, 0.f, back.x};
    float sl = sqrtf(side.x * side.x + side.z * side.z);
    if (sl > 1e-3f) side = Vector3Scale(side, 1.f / sl);
    else side = {0.f, 0.f, 1.f};

    float rate = (55.f + 165.f * k) * clampf(0.45f + spd / 12.f, 0.45f, 1.85f);
    sparkAcc += rate * dt;
    int n = std::min((int)sparkAcc, 14);
    sparkAcc -= (float)n;
    if (sparkAcc > 4.f) sparkAcc = 4.f;

    for (int i = 0; i < n; i++) {
        Vector3 sp = {
            pos.x + side.x * rng.range(-0.05f, 0.05f) + back.x * rng.range(-0.04f, 0.06f),
            pos.y + rng.range(0.01f, 0.06f),
            pos.z + side.z * rng.range(-0.05f, 0.05f) + back.z * rng.range(-0.04f, 0.06f)
        };
        float backSpd = rng.range(2.2f, 6.4f) + spd * rng.range(0.18f, 0.42f);
        float latSpd = rng.range(-3.4f, 3.4f) * (0.6f + 0.5f * k);
        float upSpd = rng.range(0.8f, 3.8f) * (0.65f + 0.45f * k);
        Vector3 sv = {
            back.x * backSpd + side.x * latSpd,
            back.y * backSpd + upSpd,
            back.z * backSpd + side.z * latSpd
        };
        float life = rng.range(0.16f, 0.44f);
        float hot = rng.range(0.55f, 1.0f);
        pushSpark(sp, sv, life, hot);
    }
}

void SkateFx::emitSlide(Vector3 wheelL, Vector3 wheelR, Vector3 vel, float intensity, float wetness, float dt) {
    float k = clampf(intensity, 0.f, 1.f);
    float w = clampf(wetness, 0.f, 1.f);
    if (k <= 0.02f || dt <= 0.f) {
        hasPrevWheels = false;
        return;
    }
    if (slideIdleT > 0.12f) hasPrevWheels = false;
    slideIdleT = 0.f;

    float hspd = sqrtf(vel.x * vel.x + vel.z * vel.z);
    Vector3 fwd = hspd > 0.4f ? V3(vel.x / hspd, 0.f, vel.z / hspd) : V3(1.f, 0.f, 0.f);
    Vector3 right = {-fwd.z, 0.f, fwd.x};

    // Persistent ground skid ribbons on dry/damp streets
    float drySkidK = 1.f - smooth01(0.25f, 0.90f, w);
    if (drySkidK > 0.08f && hspd > 1.8f) {
        if (!hasPrevWheels) {
            prevWheelL = wheelL;
            prevWheelR = wheelR;
            hasPrevWheels = true;
        } else {
            float dL = Vector3Distance(prevWheelL, wheelL);
            float dR = Vector3Distance(prevWheelR, wheelR);
            if (dL > 2.2f || dR > 2.2f) {
                prevWheelL = wheelL;
                prevWheelR = wheelR;
            } else {
                float al = clampf(k * drySkidK * clampf(hspd / 8.5f, 0.35f, 1.f), 0.15f, 0.68f);
                float wid = 0.044f + 0.024f * k;
                if (dL >= 0.14f) { pushSkid(prevWheelL, wheelL, al, wid); prevWheelL = wheelL; }
                if (dR >= 0.14f) { pushSkid(prevWheelR, wheelR, al, wid); prevWheelR = wheelR; }
            }
        }
    } else {
        hasPrevWheels = false;
    }

    float spdFactor = clampf(hspd / 10.f, 0.3f, 1.55f);

    // Dry urethane dust puffs
    float dryDustK = 1.f - smooth01(0.20f, 0.80f, w);
    if (dryDustK > 0.05f) {
        slideDustAcc += (24.f + 46.f * k) * spdFactor * dryDustK * dt;
        int n = std::min((int)slideDustAcc, 8);
        slideDustAcc -= (float)n;
        if (slideDustAcc > 3.f) slideDustAcc = 3.f;
        for (int i = 0; i < n; i++) {
            Vector3 base = (i & 1) ? wheelL : wheelR;
            Vector3 p = {
                base.x + rng.range(-0.08f, 0.08f),
                base.y + rng.range(0.05f, 0.12f),
                base.z + rng.range(-0.08f, 0.08f)
            };
            float lat = rng.range(-1.3f, 1.3f);
            float back = rng.range(0.4f, 1.6f) + hspd * 0.08f;
            Vector3 pv = {
                -fwd.x * back + right.x * lat + vel.x * 0.25f,
                rng.range(0.35f, 1.15f),
                -fwd.z * back + right.z * lat + vel.z * 0.25f
            };
            pushPuff(p, pv, rng.range(0.38f, 0.72f), rng.range(0.16f, 0.26f), rng.range(0.48f, 0.88f), 0);
        }
    }

    // Wet streets (> 0.15): translucent water spray droplets and misty plumes fanning off wheels
    if (w > 0.15f) {
        float wetK = smooth01(0.15f, 0.90f, w);
        slideSprayAcc += (38.f + 85.f * k) * spdFactor * wetK * dt;
        int n = std::min((int)slideSprayAcc, 12);
        slideSprayAcc -= (float)n;
        if (slideSprayAcc > 4.f) slideSprayAcc = 4.f;
        for (int i = 0; i < n; i++) {
            bool isL = (i & 1) != 0;
            Vector3 base = isL ? wheelL : wheelR;
            Vector3 outDir = Vector3Subtract(base, isL ? wheelR : wheelL);
            outDir.y = 0.f;
            float ol = sqrtf(outDir.x * outDir.x + outDir.z * outDir.z);
            if (ol > 1e-3f) outDir = Vector3Scale(outDir, 1.f / ol);
            else outDir = isL ? right : Vector3Scale(right, -1.f);

            bool droplet = (i % 3 != 0);
            Vector3 p = {
                base.x + rng.range(-0.06f, 0.06f),
                base.y + rng.range(0.04f, 0.10f),
                base.z + rng.range(-0.06f, 0.06f)
            };
            if (droplet) {
                float outSpd = rng.range(1.2f, 3.6f) * (0.6f + 0.5f * spdFactor);
                float backSpd = rng.range(0.6f, 2.4f) + hspd * 0.12f;
                Vector3 pv = {
                    outDir.x * outSpd - fwd.x * backSpd + right.x * rng.range(-0.8f, 0.8f) + vel.x * 0.35f,
                    rng.range(1.1f, 3.2f) * (0.6f + 0.45f * k),
                    outDir.z * outSpd - fwd.z * backSpd + right.z * rng.range(-0.8f, 0.8f) + vel.z * 0.35f
                };
                pushPuff(p, pv, rng.range(0.22f, 0.46f), rng.range(0.016f, 0.026f), 0.f, 3);
            } else {
                float outSpd = rng.range(0.6f, 1.8f);
                float backSpd = rng.range(0.5f, 1.5f);
                Vector3 pv = {
                    outDir.x * outSpd - fwd.x * backSpd + vel.x * 0.22f,
                    rng.range(0.45f, 1.35f),
                    outDir.z * outSpd - fwd.z * backSpd + vel.z * 0.22f
                };
                pushPuff(p, pv, rng.range(0.32f, 0.62f), rng.range(0.18f, 0.28f), rng.range(0.55f, 1.05f), 1);
            }
        }
    }
}

void SkateFx::emitLanding(Vector3 pos, float strength, float wetness) {
    float k = clampf(strength, 0.f, 1.f);
    if (k <= 0.05f) return;
    float w = clampf(wetness, 0.f, 1.f);
    bool isWet = w > 0.15f;
    int nPuffs = (int)(10.f + 12.f * k);
    for (int i = 0; i < nPuffs; i++) {
        float ang = (i + rng.range(-0.35f, 0.35f)) * (TAU_F / nPuffs);
        float rSpd = rng.range(1.4f, 3.6f) * (0.55f + 0.65f * k);
        Vector3 p = {
            pos.x + cosf(ang) * rng.range(0.08f, 0.22f),
            pos.y + rng.range(0.06f, 0.14f),
            pos.z + sinf(ang) * rng.range(0.08f, 0.22f)
        };
        Vector3 pv = {cosf(ang) * rSpd, rng.range(0.35f, 1.15f) * (0.6f + 0.5f * k), sinf(ang) * rSpd};
        float s0 = rng.range(0.18f, 0.30f) * (0.8f + 0.35f * k);
        float s1 = rng.range(0.55f, 1.05f) * (0.8f + 0.45f * k);
        pushPuff(p, pv, rng.range(0.34f, 0.66f), s0, s1, isWet ? 1 : 2);
    }
    if (isWet) {
        int nDrops = (int)(8.f + 14.f * k * w);
        for (int i = 0; i < nDrops; i++) {
            float ang = rng.range(0.f, TAU_F);
            float rSpd = rng.range(1.5f, 4.2f) * (0.6f + 0.55f * k);
            Vector3 p = {pos.x + cosf(ang) * 0.14f, pos.y + 0.08f, pos.z + sinf(ang) * 0.14f};
            Vector3 pv = {cosf(ang) * rSpd, rng.range(1.5f, 4.0f) * (0.65f + 0.5f * k), sinf(ang) * rSpd};
            pushPuff(p, pv, rng.range(0.24f, 0.48f), rng.range(0.018f, 0.028f), 0.f, 3);
        }
    }
}

void SkateFx::update(float dt) {
    if (dt <= 0.f) return;
    slideIdleT += dt;
    if (slideIdleT > 0.12f) hasPrevWheels = false;

    float sparkDrag = expf(-1.6f * dt);
    for (int i = 0; i < SPARK_CAP; i++) {
        Spark& s = sparks[i];
        if (s.life <= 0.f) continue;
        s.life -= dt;
        if (s.life <= 0.f) continue;
        s.vel.y -= GRAVITY * 0.72f * dt;
        s.vel.x *= sparkDrag;
        s.vel.z *= sparkDrag;
        s.pos.x += s.vel.x * dt;
        s.pos.y += s.vel.y * dt;
        s.pos.z += s.vel.z * dt;
    }

    float puffDrag = expf(-3.4f * dt);
    float dropDrag = expf(-1.2f * dt);
    for (int i = 0; i < PUFF_CAP; i++) {
        FxPuff& p = puffs[i];
        if (p.life <= 0.f) continue;
        p.life -= dt;
        if (p.life <= 0.f) continue;
        if (p.kind == 3) {
            p.vel.y -= GRAVITY * 0.82f * dt;
            p.vel.x *= dropDrag;
            p.vel.z *= dropDrag;
        } else {
            p.vel.x *= puffDrag;
            p.vel.z *= puffDrag;
            p.vel.y = p.vel.y * puffDrag + 0.25f * dt;
        }
        p.pos.x += p.vel.x * dt;
        p.pos.y += p.vel.y * dt;
        p.pos.z += p.vel.z * dt;
    }

    for (int i = 0; i < SKID_CAP; i++) {
        if (skids[i].life > 0.f) skids[i].life -= dt;
    }
}

void SkateFx::draw(const Camera3D& cam, float night, Texture2D puffTex, Renderer& R) const {
    Vector3 camFwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    Vector3 camRight = Vector3CrossProduct(camFwd, cam.up);
    float crLen = Vector3Length(camRight);
    camRight = crLen > 1e-4f ? Vector3Scale(camRight, 1.f / crLen) : V3(1.f, 0.f, 0.f);
    Vector3 camUp = Vector3CrossProduct(camRight, camFwd);
    float nightK = clampf(night, 0.f, 1.f);

    // 1) Persistent ground skid ribbons (subtle chalky urethane thane lines hovering ~2.5 cm above ground)
    bool anySkid = false;
    for (int i = 0; i < SKID_CAP; i++) {
        if (skids[i].life > 0.f) { anySkid = true; break; }
    }
    if (anySkid) {
        unsigned char sr = 216, sg = 213, sb = 205;
        rlSetTexture(0);
        rlBegin(RL_QUADS);
        for (int i = 0; i < SKID_CAP; i++) {
            const SkidSeg& s = skids[i];
            if (s.life <= 0.f) continue;
            float u = clampf(s.life / s.maxLife, 0.f, 1.f);
            float fade = u * u;
            unsigned char al = (unsigned char)clampf(s.alpha * fade * 135.f, 0.f, 255.f);
            if (al < 2) continue;
            Vector3 wv = Vector3Scale(s.right, s.width);
            rlColor4ub(sr, sg, sb, al);
            rlVertex3f(s.a.x - wv.x, s.a.y, s.a.z - wv.z);
            rlVertex3f(s.a.x + wv.x, s.a.y, s.a.z + wv.z);
            rlVertex3f(s.b.x + wv.x, s.b.y, s.b.z + wv.z);
            rlVertex3f(s.b.x - wv.x, s.b.y, s.b.z - wv.z);
        }
        rlEnd();
    }

    // 2) Dust & wet mist billboard puffs
    bool anyPuff = false, anyDrop = false;
    for (int i = 0; i < PUFF_CAP; i++) {
        if (puffs[i].life <= 0.f) continue;
        if (puffs[i].kind == 3) anyDrop = true;
        else anyPuff = true;
    }
    if (anyPuff && puffTex.id != 0) {
        rlSetTexture(puffTex.id);
        rlBegin(RL_QUADS);
        for (int i = 0; i < PUFF_CAP; i++) {
            const FxPuff& p = puffs[i];
            if (p.life <= 0.f || p.kind == 3) continue;
            float age = 1.f - clampf(p.life / p.maxLife, 0.f, 1.f);
            float env = smooth01(0.f, 0.16f, age) * (1.f - smooth01(0.22f, 1.f, age));
            float halfSz = 0.5f * lerpf(p.size0, p.size1, sqrtf(age));
            unsigned char r, g, b, al;
            if (p.kind == 1) {
                r = 222; g = 232; b = 245;
                al = (unsigned char)clampf(env * 125.f, 0.f, 255.f);
            } else {
                r = 228; g = 224; b = 216;
                al = (unsigned char)clampf(env * (p.kind == 2 ? 140.f : 115.f), 0.f, 255.f);
            }
            if (al < 2) continue;
            Vector3 rx = Vector3Scale(camRight, halfSz);
            Vector3 uy = Vector3Scale(camUp, halfSz);
            rlColor4ub(r, g, b, al);
            rlTexCoord2f(0.f, 0.f); rlVertex3f(p.pos.x - rx.x - uy.x, p.pos.y - rx.y - uy.y, p.pos.z - rx.z - uy.z);
            rlTexCoord2f(1.f, 0.f); rlVertex3f(p.pos.x + rx.x - uy.x, p.pos.y + rx.y - uy.y, p.pos.z + rx.z - uy.z);
            rlTexCoord2f(1.f, 1.f); rlVertex3f(p.pos.x + rx.x + uy.x, p.pos.y + rx.y + uy.y, p.pos.z + rx.z + uy.z);
            rlTexCoord2f(0.f, 1.f); rlVertex3f(p.pos.x - rx.x + uy.x, p.pos.y - rx.y + uy.y, p.pos.z - rx.z + uy.z);
        }
        rlEnd();
        rlSetTexture(0);
    }

    // 3) Wet water spray droplet streaks
    if (anyDrop) {
        unsigned char dr = 228, dg = 240, db = 252;
        rlSetTexture(0);
        rlBegin(RL_QUADS);
        for (int i = 0; i < PUFF_CAP; i++) {
            const FxPuff& p = puffs[i];
            if (p.life <= 0.f || p.kind != 3) continue;
            float u = clampf(p.life / p.maxLife, 0.f, 1.f);
            float spd = Vector3Length(p.vel);
            if (spd < 0.2f) continue;
            Vector3 dir = Vector3Scale(p.vel, 1.f / spd);
            float len = clampf(spd * 0.036f, 0.06f, 0.34f);
            Vector3 tail = Vector3Subtract(p.pos, Vector3Scale(dir, len));
            Vector3 toCam = Vector3Subtract(cam.position, p.pos);
            Vector3 perp = Vector3CrossProduct(dir, toCam);
            float pl = Vector3Length(perp);
            perp = pl > 1e-4f ? Vector3Scale(perp, p.size0 / pl) : Vector3Scale(camRight, p.size0);
            unsigned char al = (unsigned char)clampf(u * 175.f, 0.f, 255.f);
            rlColor4ub(dr, dg, db, al);
            rlVertex3f(p.pos.x - perp.x, p.pos.y - perp.y, p.pos.z - perp.z);
            rlVertex3f(p.pos.x + perp.x, p.pos.y + perp.y, p.pos.z + perp.z);
            rlColor4ub(dr, dg, db, 0);
            rlVertex3f(tail.x + perp.x * 0.4f, tail.y + perp.y * 0.4f, tail.z + perp.z * 0.4f);
            rlVertex3f(tail.x - perp.x * 0.4f, tail.y - perp.y * 0.4f, tail.z - perp.z * 0.4f);
        }
        rlEnd();
    }

    // 4) Hot glowing rail-grind sparks (unlit HDR emissive additive, blend state managed by Renderer)
    bool anySpark = false;
    for (int i = 0; i < SPARK_CAP; i++) {
        if (sparks[i].life > 0.f) { anySpark = true; break; }
    }
    if (anySpark) {
        R.setFxMode(FxMode::Emissive);
        rlSetTexture(0);
        rlBegin(RL_QUADS);
        for (int i = 0; i < SPARK_CAP; i++) {
            const Spark& s = sparks[i];
            if (s.life <= 0.f) continue;
            float u = clampf(s.life / s.maxLife, 0.f, 1.f);
            float spd = Vector3Length(s.vel);
            Vector3 dir = spd > 0.1f ? Vector3Scale(s.vel, 1.f / spd) : V3(0.f, 1.f, 0.f);
            float len = clampf(spd * (0.032f + 0.022f * u), 0.10f, 0.62f);
            Vector3 tail = Vector3Subtract(s.pos, Vector3Scale(dir, len));
            Vector3 toCam = Vector3Subtract(cam.position, s.pos);
            Vector3 perp = Vector3CrossProduct(dir, toCam);
            float pl = Vector3Length(perp);
            Vector3 pn = pl > 1e-4f ? Vector3Scale(perp, 1.f / pl) : camRight;

            float temp = clampf(s.hot * (0.35f + 0.65f * u), 0.f, 1.f);
            unsigned char gGlow = (unsigned char)lerpf(110.f, 215.f, temp);
            unsigned char bGlow = (unsigned char)lerpf(18.f, 95.f, temp * temp);
            unsigned char aGlow = (unsigned char)clampf((0.70f + 0.30f * nightK) * (0.35f + 0.65f * u) * 245.f, 0.f, 255.f);
            float wOuter = (0.022f + 0.012f * u);
            Vector3 po = Vector3Scale(pn, wOuter);

            rlColor4ub(255, gGlow, bGlow, aGlow);
            rlVertex3f(s.pos.x - po.x, s.pos.y - po.y, s.pos.z - po.z);
            rlVertex3f(s.pos.x + po.x, s.pos.y + po.y, s.pos.z + po.z);
            rlColor4ub(255, 85, 12, 0);
            rlVertex3f(tail.x + po.x * 0.35f, tail.y + po.y * 0.35f, tail.z + po.z * 0.35f);
            rlVertex3f(tail.x - po.x * 0.35f, tail.y - po.y * 0.35f, tail.z - po.z * 0.35f);

            unsigned char gCore = (unsigned char)lerpf(185.f, 252.f, temp);
            unsigned char bCore = (unsigned char)lerpf(75.f, 225.f, temp);
            unsigned char aCore = (unsigned char)clampf((0.82f + 0.18f * nightK) * u * 255.f, 0.f, 255.f);
            Vector3 pi = Vector3Scale(pn, 0.009f + 0.005f * u);
            Vector3 midTail = Vector3Subtract(s.pos, Vector3Scale(dir, len * 0.62f));
            rlColor4ub(255, gCore, bCore, aCore);
            rlVertex3f(s.pos.x - pi.x, s.pos.y - pi.y, s.pos.z - pi.z);
            rlVertex3f(s.pos.x + pi.x, s.pos.y + pi.y, s.pos.z + pi.z);
            rlColor4ub(255, 195, 70, 0);
            rlVertex3f(midTail.x + pi.x * 0.3f, midTail.y + pi.y * 0.3f, midTail.z + pi.z * 0.3f);
            rlVertex3f(midTail.x - pi.x * 0.3f, midTail.y - pi.y * 0.3f, midTail.z - pi.z * 0.3f);
        }
        rlEnd();
        R.setFxMode(FxMode::Lit);
    }
}
