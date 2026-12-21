// Skater and skateboard procedural instanced rendering (extracted from player.cpp).
#include "player.h"
#include "instance.h"
#include <algorithm>
#include <cmath>

static void limb(Vector3 a, Vector3 b, float r, Color c) { inst::cylinder(a, b, r, r * 0.9f, 6, c); }

// Grid asphalt is draped above terrain. Decks, rails and bare ground already
// have a physical surface at the simulation height.
static float pavementLift(const World& w, Vector3 p) {
    if (!w.nearGridStreet(p.x, p.z, -2.f)) return 0.f;
    return clampf(w.terrain(p.x, p.z) + .08f - p.y, 0.f, .08f);
}

void Player::draw(const World& w, Color shirt, bool detail) const {
    Color skin = {214, 170, 134, 255}, pants = {50, 52, 60, 255};
    Color shoe = {235, 235, 235, 255}, cap = {200, 40, 40, 255};
    Color deck = {30, 30, 32, 255}, deckBottom = {210, 120, 40, M_WOOD}, wheel = {240, 238, 225, 255}, truck = {150, 150, 155, M_METAL};

    // Reuse the existing sphere mesh for rounded clothing, caps and hardware.
    auto oval = [](Vector3 center, float x, float y, float z, Color color) {
        inst::push();
        inst::translate(center.x, center.y, center.z);
        inst::scale(x, y, z);
        inst::sphere({0, 0, 0}, 1.f, 6, 8, color);
        inst::pop();
    };
    auto drawHead = [&](Vector3 center) {
        inst::push();
        inst::translate(center.x, center.y, center.z);
        Color hair = {52, 35, 28, 255};
        oval({0, 0, 0}, .109f, .137f, .10f, skin);
        oval({-.012f, .083f, 0}, .13f, .09f, .117f, cap);
        oval({.115f, .063f, 0}, .11f, .012f, .103f, scaleC(cap, .82f));
        if (detail) {
            oval({-.057f, .018f, 0}, .068f, .112f, .101f, hair);
            for (int side : {-1, 1}) {
                oval({-.012f, -.008f, side * .097f}, .019f, .030f, .013f, skin);
                inst::cube({.101f, .009f, side * .036f}, .011f, .012f, .017f, hair);
            }
            oval({.106f, -.016f, 0}, .018f, .022f, .015f, scaleC(skin, .94f));
            oval({-.012f, .172f, 0}, .014f, .008f, .014f, cap);
        }
        inst::pop();
    };
    auto drawBoard = [&]() {
        if (!detail) {
            inst::cube({0, .114f, 0}, .80f, .022f, .21f, deck);
            for (int i : {-1, 1}) {
                float x = i * .26f;
                inst::cube({x, .055f, 0}, .065f, .06f, .18f, truck);
                for (int side : {-1, 1})
                    inst::cylinder({x, .034f, side * .066f}, {x, .034f, side * .101f}, .034f, .034f, 8, wheel);
            }
            return;
        }
        inst::cube({0, .111f, 0}, .61f, .018f, .21f, deckBottom);
        inst::cube({0, .122f, 0}, .61f, .006f, .21f, deck);
        for (int i : {-1, 1}) {
            // Raised rounded nose and tail, hinged at the flat part of the deck.
            inst::push();
            inst::translate(i * .303f, .111f, 0);
            inst::rotate(i * 16.f, 0, 0, 1);
            inst::cube({i * .031f, 0, 0}, .065f, .018f, .209f, deckBottom);
            inst::cube({i * .031f, .011f, 0}, .065f, .006f, .209f, deck);
            oval({i * .062f, 0, 0}, .061f, .010f, .105f, deckBottom);
            oval({i * .062f, .010f, 0}, .060f, .005f, .104f, deck);
            inst::pop();
            float x = i * .26f;
            inst::cube({x, .085f, 0}, .067f, .035f, .063f, truck);
            inst::cube({x, .056f, 0}, .032f, .043f, .036f, truck);
            inst::cylinder({x, .034f, -.102f}, {x, .034f, .102f}, .012f, .012f, 10, truck);
            for (int side : {-1, 1}) {
                inst::cylinder({x, .034f, side * .066f}, {x, .034f, side * .101f}, .034f, .034f, 10, wheel);
                inst::cylinder({x, .034f, side * .101f}, {x, .034f, side * .107f}, .011f, .011f, 10, truck);
                for (int bolt : {-1, 1})
                    inst::cube({x + bolt * .022f, .125f, side * .024f}, .009f, .002f, .009f, truck);
            }
        }
    };

    if (state == BAIL) {
        inst::push();
        inst::translate(boardPos.x, boardPos.y + pavementLift(w, boardPos), boardPos.z);
        inst::rotate(-boardYaw * RAD2DEG, 0, 1, 0);
        inst::rotate(bailT * 400.f * (bailT < 0.6f ? 1.f : 0.f), 1, 0, 0);
        drawBoard();
        inst::pop();
        if (splashed && bailT > 0.3f) return;
        float fall = clampf(bailT / 0.35f, 0, 1);
        inst::push();
        inst::translate(pos.x, pos.y + 0.05f, pos.z);
        inst::rotate(-yaw * RAD2DEG, 0, 1, 0);
        inst::rotate(-85.f * fall, 0, 0, 1);
        limb({0, 0, -0.12f}, {0, 0.9f, -0.1f}, 0.07f, pants);
        limb({0, 0, 0.12f}, {0.1f, 0.85f, 0.1f}, 0.07f, pants);
        limb({0, 0.9f, 0}, {0, 1.45f, 0}, 0.16f, shirt);
        limb({0, 1.35f, -0.2f}, {0.3f, 1.0f, -0.5f}, 0.05f, shirt);
        limb({0, 1.35f, 0.2f}, {-0.2f, 1.1f, 0.55f}, 0.05f, shirt);
        limb({0, 1.4f, 0}, {0, 1.6f, 0}, .063f, skin);
        drawHead({0, 1.65f, 0});
        inst::pop();
        return;
    }

    inst::push();
    float rootY = pos.y + (state == GRIND ? 0.f : pavementLift(w, pos));
    inst::translate(pos.x, rootY, pos.z);
    inst::rotate(-yaw * RAD2DEG, 0, 1, 0);

    float lift = (flipT >= 0 || shoveT >= 0) ? 0.25f * sinf(PI * clampf((flipT >= 0 ? flipT / flipDur : shoveT / shoveDur), 0, 1)) : 0.f;
    float boardSlide = activeBoardYaw() - yaw;
    float sAmt = (state == RIDE) ? slide.amt : 0.f;

    inst::push();
    inst::rotate(pitch * RAD2DEG, 0, 0, 1);
    if (fabsf(boardSlide) > 1e-3f) inst::rotate(-boardSlide * RAD2DEG, 0, 1, 0);
    inst::translate(0, 0.1f + lift * 0.4f, 0);
    inst::rotate(shoveAngle, 0, 1, 0);
    inst::rotate(flipAngle, 1, 0, 0);
    inst::translate(0, -0.1f, 0);
    drawBoard();
    inst::pop();

    // Transfer weight to the planted foot during the power stroke. Keep the
    // axles level while the rider banks into the turn.
    bool grab = state == AIR && grabbing && flipT < 0 && shoveT < 0;
    float push = state == RIDE && sAmt < .1f ? pushAmt : 0.f;
    float stroke = sinf(pushPhase);
    float c = grab ? 1.f : clampf(crouch + .20f * fabsf(brakePose) + push * (.32f - .10f * stroke), 0.f, 1.f);
    float hipY = 0.98f - 0.38f * c + lift;
    float shift = .09f * push - .11f * brakePose - .20f * sAmt;
    Vector3 hip = {shift, hipY, .105f * lean};
    float footY = 0.13f + lift;
    float ca = cosf(boardSlide), sa = sinf(boardSlide);
    Vector3 stance = {.1f * ca, 0, .1f * sa};
    Vector3 hipF = Vector3Add(hip, stance), hipB = Vector3Subtract(hip, stance);
    Vector3 footF = {0.24f * ca, footY, 0.24f * sa};
    Vector3 footB = {-0.22f * ca, footY, -0.22f * sa};
    if (push > .05f) {
        // Plant on the backward stroke and lift the shoe during recovery.
        float recovery = std::max(0.f, cosf(pushPhase));
        Vector3 kick = {-.24f + .27f * stroke, .006f + .15f * recovery, .22f};
        footB = Vector3Lerp(footB, kick, push);
    }
    float cp = cosf(pitch), sp = sinf(pitch);
    auto boardPoint = [&](Vector3 p) {
        return V3(p.x * cp - p.y * sp, p.x * sp + p.y * cp, p.z);
    };
    footF = boardPoint(footF);
    footB = boardPoint(footB);

    // Lower the pelvis to accommodate a steep deck or a planted push foot.
    // Clamping the feet instead would lift the shoes off the surface.
    constexpr float SEG = .43f;
    auto hipLimit = [](Vector3 joint, Vector3 foot) {
        float span = sq(joint.x - foot.x) + sq(joint.z - foot.z);
        return foot.y + sqrtf(std::max(0.f, sq(2.f * SEG - .005f) - span));
    };
    hipY = std::min({hipY, hipLimit(hipF, footF), hipLimit(hipB, footB)});
    hip.y = hipF.y = hipB.y = hipY;
    auto legIK = [&](Vector3 hip, Vector3 foot, float side) {
        Vector3 d = Vector3Subtract(foot, hip);
        float dist = Vector3Length(d);
        Vector3 axis = Vector3Scale(d, 1.f / std::max(dist, 1e-4f));
        Vector3 hint = {0.08f * side * ca - sa, 0.f, 0.08f * side * sa + ca};
        Vector3 bend = Vector3Normalize(Vector3Subtract(hint, Vector3Scale(axis, Vector3DotProduct(hint, axis))));
        float h = sqrtf(std::max(0.f, SEG * SEG - dist * dist * 0.25f));
        return Vector3Add(Vector3Add(hip, Vector3Scale(d, 0.5f)), Vector3Scale(bend, h));
    };
    Vector3 kneeF = legIK(hipF, footF, 1.f);
    Vector3 kneeB = legIK(hipB, footB, -1.f);
    auto drawLeg = [&](Vector3 h, Vector3 knee, Vector3 f, float toeAngle) {
        limb(h, knee, .093f, pants);
        if (detail) inst::sphere(knee, .084f, 5, 8, pants);
        Vector3 ankle = Vector3Lerp(f, knee, .15f);
        limb(knee, ankle, .078f, pants);
        if (detail) limb(Vector3Lerp(f, knee, .22f), ankle, .074f, scaleC(pants, 1.22f));
        inst::push();
        inst::translate(f.x, f.y, f.z);
        inst::rotate(pitch * RAD2DEG, 0, 0, 1);
        inst::rotate(-boardSlide * RAD2DEG + toeAngle, 0, 1, 0);
        inst::cube({0, .009f, .029f}, .114f, .025f, .257f, shoe);
        if (detail) {
            oval({0, .038f, .029f}, .064f, .037f, .139f, deck);
            oval({0, .058f, -.025f}, .064f, .046f, .078f, deck);
            for (int lace = 0; lace < 3; ++lace)
                inst::cube({0, .075f - .003f * lace, .025f + .021f * lace}, .076f, .007f, .008f, shoe);
        } else {
            inst::cube({0, .040f, .020f}, .110f, .048f, .235f, deck);
        }
        inst::pop();
    };
    drawLeg(hipF, kneeF, footF, 22.f);
    drawLeg(hipB, kneeB, footB, -6.f);

    Vector3 chest = {0.03f - 0.30f * sAmt, hipY + 0.55f - 0.08f * c - 0.06f * sAmt, 0.06f + 0.16f * c};
    chest.x += .18f * push - .14f * brakePose + .12f * c;
    chest.z += .27f * lean;
    // Fold at the waist to bring the shoulder within reach of the deck or bumper.
    if (grab) chest = {-.06f, hipY + .14f, .405f};
    if (state == SKITCH) chest = {.37f, hipY + .26f, .02f};
    if (detail) oval(hip, .188f, .108f, .139f, pants);
    limb(chest, hip, .161f, shirt);
    Color trim = scaleC(shirt, .63f);
    if (detail) {
        limb(Vector3Lerp(hip, chest, .085f), hip, .16f, trim);
        oval(Vector3Lerp(hip, chest, .82f), .206f, .165f, .166f, shirt);
        oval({chest.x, chest.y + .013f, chest.z - .089f}, .168f, .085f, .124f, trim);
    }
    Vector3 head = {chest.x + .04f, chest.y + .20f, chest.z + .02f};
    limb(chest, head, .065f, skin);
    drawHead(head);

    float armWave = sinf((float)GetTime() * 2.f) * 0.05f;
    Vector3 shF = {chest.x + 0.16f, chest.y - 0.02f, chest.z}, shB = {chest.x - 0.16f, chest.y - 0.02f, chest.z};
    Vector3 handF = {0.55f, chest.y - 0.3f + armWave + lean * 0.2f, 0.12f};
    Vector3 handB = {-0.55f, chest.y - 0.25f - armWave - lean * 0.2f, 0.05f};
    if (grab) handF = boardPoint({.08f, .16f + lift, .11f});
    if (push > .05f) handB = Vector3Lerp(handB, {-.33f - .16f * stroke, chest.y - .42f, .25f}, push);
    if (state == RIDE) {
        float absorb = smooth01(.55f, 1.f, c) * (1.f - sAmt);
        handF.y += .19f * absorb;
        handB.y += .19f * absorb;
    }
    if (sAmt > 0.05f && state == RIDE) {
        Vector3 slideHandF = {chest.x + 0.45f, chest.y + 0.05f, chest.z + 0.28f * slide.dir};
        Vector3 slideHandB = {chest.x - 0.38f, hipY - 0.18f, chest.z - 0.28f * slide.dir};
        handF = Vector3Lerp(handF, slideHandF, sAmt);
        handB = Vector3Lerp(handB, slideHandB, sAmt);
    }
    if (state == SKITCH) {
        Vector3 rel = Vector3Subtract(skitch.handPos, {pos.x, rootY, pos.z});
        float cy = cosf(yaw), sy = sinf(yaw);
        Vector3 tgt = {rel.x * cy + rel.z * sy, rel.y, -rel.x * sy + rel.z * cy};
        handF = tgt;
        handB = {chest.x - 0.52f, chest.y - 0.16f - lean * 0.25f, chest.z + 0.26f};
    }
    // Solve the bend around the current hand target so grabs and skitching still connect.
    auto drawArm = [&](Vector3 shoulder, Vector3 hand, float side) {
        Vector3 reach = Vector3Subtract(hand, shoulder);
        constexpr float segment = .32f;
        Vector3 axis = Vector3Normalize(reach);
        if (Vector3LengthSqr(reach) > 4.f * segment * segment) {
            reach = Vector3Scale(axis, 2.f * segment);
            hand = Vector3Add(shoulder, reach);
        }
        Vector3 hint = {side * .25f, -.65f, -.65f};
        Vector3 bend = Vector3Normalize(Vector3Subtract(hint, Vector3Scale(axis, Vector3DotProduct(axis, hint))));
        float depth = sqrtf(std::max(0.f, segment * segment - .25f * Vector3LengthSqr(reach)));
        Vector3 elbow = Vector3Add(Vector3Lerp(shoulder, hand, .5f), Vector3Scale(bend, depth));
        Vector3 wrist = Vector3Lerp(elbow, hand, .88f);
        if (detail) inst::sphere(shoulder, .078f, 5, 8, shirt);
        limb(shoulder, elbow, .073f, shirt);
        if (detail) inst::sphere(elbow, .066f, 5, 8, shirt);
        limb(elbow, wrist, .06f, shirt);
        if (detail) limb(Vector3Lerp(elbow, hand, .77f), wrist, .058f, trim);
        limb(wrist, hand, .038f, skin);
        if (detail) inst::sphere(hand, .053f, 5, 8, skin);
    };
    drawArm(shF, handF, 1.f);
    drawArm(shB, handB, -1.f);
    inst::pop();
}

void Player::drawContactShadow(const World& w, Texture2D shadowTex, bool hasCascades) const {
    if (state == BAIL && splashed) return;
    Vector3 sp = state == BAIL ? boardPos : pos;
    float gy = w.skaterGround(sp.x, sp.z, sp.y + 0.1f);
    float hgt = sp.y - gy;
    if (hgt >= 12.f) return;
    float k = hasCascades ? 0.60f : 1.f;
    float len = 0.55f + clampf(hgt * 0.045f, 0.f, 0.38f);
    float wid = 0.28f + clampf(hgt * 0.032f, 0.f, 0.28f);
    unsigned char al = (unsigned char)(128.f * k * clampf(1.f - hgt / 8.5f, 0.14f, 1.f));
    float syaw = activeBoardYaw();
    float cy = cosf(syaw), sy = sinf(syaw);
    const float eps = 0.25f;
    float gx = (w.skaterGround(sp.x + eps, sp.z, gy + 0.4f) - w.skaterGround(sp.x - eps, sp.z, gy + 0.4f)) / (2.f * eps);
    float gz = (w.skaterGround(sp.x, sp.z + eps, gy + 0.4f) - w.skaterGround(sp.x, sp.z - eps, gy + 0.4f)) / (2.f * eps);
    gx = clampf(gx, -0.7f, 0.7f);
    gz = clampf(gz, -0.7f, 0.7f);
    Vector3 gn = Vector3Normalize({-gx, 1.f, -gz});
    Vector3 fwd = {cy, 0.f, sy};
    fwd = Vector3Normalize(Vector3Subtract(fwd, Vector3Scale(gn, Vector3DotProduct(fwd, gn))));
    Vector3 right = Vector3CrossProduct(gn, fwd);
    Vector3 cen = {sp.x + gn.x * 0.03f, gy + pavementLift(w, {sp.x, gy, sp.z}) + gn.y * .012f, sp.z + gn.z * 0.03f};
    Vector3 fV = Vector3Scale(fwd, len), rV = Vector3Scale(right, wid);
    Vector3 p0 = Vector3Subtract(Vector3Subtract(cen, fV), rV);
    Vector3 p1 = Vector3Add(Vector3Subtract(cen, fV), rV);
    Vector3 p2 = Vector3Add(Vector3Add(cen, fV), rV);
    Vector3 p3 = Vector3Subtract(Vector3Add(cen, fV), rV);
    rlSetTexture(shadowTex.id);
    rlBegin(RL_QUADS);
    rlColor4ub(0, 0, 0, al);
    rlTexCoord2f(0, 0); rlVertex3f(p0.x, p0.y, p0.z);
    rlTexCoord2f(0, 1); rlVertex3f(p1.x, p1.y, p1.z);
    rlTexCoord2f(1, 1); rlVertex3f(p2.x, p2.y, p2.z);
    rlTexCoord2f(1, 0); rlVertex3f(p3.x, p3.y, p3.z);
    rlEnd();
    rlSetTexture(0);
}
