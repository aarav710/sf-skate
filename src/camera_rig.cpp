// Third-person chase, vehicle, and title camera rig.
#include "camera_rig.h"
#include "world.h"
#include "player.h"
#include "seaplane.h"
#include <algorithm>
#include <cmath>

static constexpr float CAM_D[3] = {5.2f, 9.0f, 3.0f};
static constexpr float CAM_H[3] = {2.1f, 3.4f, 1.1f};

void CameraRig::init(Vector3 p, float y) {
    cam = {};
    cam.up = {0, 1, 0};
    cam.fovy = 65.f;
    cam.projection = CAMERA_PERSPECTIVE;
    yaw = y;
    pos = {p.x - 6.f, p.y + 3.f, p.z};
    cam.position = pos;
    lastCam = pos;
    camSpd = 0.f;
}

void CameraRig::resetJuice() {
    fovBase = 62.f;
    cam.fovy = 62.f;
    slideLat = 0.f;
    skitchK = 0.f;
    stompDip = 0.f;
    launchKick = 0.f;
    landKick = 0.f;
    squeezeYaw = 0.f;
}

void CameraRig::cycleMode() {
    mode = (mode + 1) % 3;
    resetJuice();
}

void CameraRig::snap(Vector3 p, float y) {
    yaw = y;
    orbit = 0.f;
    orbitPitch = 0.f;
    orbitHold = 0.f;
    squeezeYaw = 0.f;
    wantSqueeze = 0.f;
    planeCamWas = false;
    pos = {p.x - cosf(y) * 6.f, p.y + 3.f, p.z - sinf(y) * 6.f};
    lastCam = pos;
    camSpd = 0.f;
    resetJuice();
}

void CameraRig::update(float dt, float now, float titleT, bool title, bool running, bool autotest,
                       const CaltrainRide& ride, const World& w, Player& p, const Seaplanes& sp, const Input& in) {
    cam.up = {0, 1, 0};
    float spd = p.hspeed();
    if (title) {
        float a = titleT * 0.05f + 0.6f;
        cam.position = {250.f + cosf(a) * 1700.f, 420.f, -300.f + sinf(a) * 1700.f};
        cam.target = {250.f, 20.f, -350.f};
        cam.fovy = 55.f;
    } else if (ride.on) {
        // trackside chase camera, a little above and beside the leading car
        Vector2 d;
        Vector3 lead = w.trackPoint(ride.s, 2.4f * ride.dir, &d);
        Vector2 f = Vector2Scale(d, (float)ride.dir), rr = {-f.y, f.x};
        Vector3 want = {lead.x - f.x * 45.f - rr.x * 24.f, lead.y + 11.f, lead.z - f.y * 45.f - rr.y * 24.f};
        float gy = w.terrain(want.x, want.z) + 4.f;
        if (want.y < gy) want.y = gy;
        pos = Vector3Lerp(pos, want, 1.f - expf(-dt * 3.f));
        cam.position = pos;
        cam.target = {lead.x - f.x * 30.f, lead.y + 3.f, lead.z - f.y * 30.f};
        cam.fovy = lerpf(cam.fovy, 60.f, 1.f - expf(-dt * 3.f));
    } else if (sp.riding && !sp.grounded()) {
        // chasing the seaplane through any attitude (loops, rolls, upside down): sit behind along its nose and above along
        // its up, both smoothed, and give the camera that same smoothed up. Nothing here depends on "which way is up in
        // the world", so there is no flip when the nose passes the vertical; a loop simply rolls the world past.
        pZoom = clampf(pZoom - GetMouseWheelMove() * 0.1f, 0.5f, 3.0f);
        Vector3 f = sp.nose(), u = sp.up();
        if (!planeCamWas) { planeF = f; planeU = u; }
        auto follow = [&](Vector3 cur, Vector3 want, float rate) {
            Vector3 n = Vector3Add(cur, Vector3Scale(Vector3Subtract(want, cur), 1.f - expf(-dt * rate)));
            return Vector3Length(n) > 1e-3f ? Vector3Normalize(n) : want;
        };
        planeF = follow(planeF, f, 4.5f);
        planeU = follow(planeU, u, 3.f);
        planeU = Vector3Normalize(Vector3Subtract(planeU, Vector3Scale(planeF, Vector3DotProduct(planeU, planeF))));
        float dist = CAM_D[mode] * pZoom * 3.2f, hgt = CAM_H[mode] * pZoom * 1.8f;
        Vector3 target = Vector3Add(p.pos, Vector3Scale(planeU, 1.2f));
        Vector3 want = Vector3Add(Vector3Subtract(p.pos, Vector3Scale(planeF, dist)), Vector3Scale(planeU, hgt));
        want.y = std::max(want.y, w.terrain(want.x, want.z) + 1.0f);
        pos = Vector3Lerp(pos, want, 1.f - expf(-dt * 14.f));
        pos.y = std::max(pos.y, w.terrain(pos.x, pos.z) + 1.0f);
        cam.position = pos;
        cam.target = target;
        Vector3 vd = Vector3Normalize(Vector3Subtract(target, cam.position));
        Vector3 cu = Vector3Subtract(planeU, Vector3Scale(vd, Vector3DotProduct(planeU, vd)));
        cam.up = Vector3Length(cu) > 0.1f ? Vector3Normalize(cu) : Vector3{0, 1, 0};
        cam.fovy = lerpf(cam.fovy, 64.f + clampf(sp.speed, 0.f, 40.f) * 0.5f, 1.f - expf(-dt * 3.f));
        yaw = p.yaw;
    } else {
        float targetYaw = yaw;
        if (p.state == Player::AIR) {
            float hv = sqrtf(p.vel.x * p.vel.x + p.vel.z * p.vel.z);
            if (hv > 1.f) targetYaw = atan2f(p.vel.z, p.vel.x);
        } else if (p.state == Player::GRIND) {
            const Rail& r = w.rails[p.rail];
            targetYaw = atan2f((r.b.z - r.a.z) * p.railDir, (r.b.x - r.a.x) * p.railDir);
        } else if (p.state == Player::SKITCH) {
            targetYaw = p.yaw;
        } else if (p.state == Player::RIDE) {
            targetYaw = p.speed < -0.5f ? wrapPi(p.yaw + PI) : p.yaw;
            if (fabsf(p.speed) < 0.3f) targetYaw = yaw;
        }
        float yawRate = p.state == Player::SKITCH ? 6.5f : 3.5f;
        yaw = lerpAngle(yaw, targetYaw, 1.f - expf(-dt * yawRate));
        if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
            Vector2 md = GetMouseDelta();
            orbit += md.x * 0.006f;
            orbitPitch = clampf(orbitPitch + md.y * 0.004f, -0.3f, 1.1f);
            orbitHold = 1.5f;
        } else {
            orbitHold -= dt;
            if (orbitHold < 0.f) { orbit *= expf(-dt * 2.f); orbitPitch *= expf(-dt * 2.f); }
        }
        zoom = clampf(zoom - GetMouseWheelMove() * 0.1f, 0.5f, 3.0f);
        skitchK = lerpf(skitchK, p.state == Player::SKITCH ? 1.f : 0.f, 1.f - expf(-dt * 6.f));
        float planeK = sp.riding ? 3.2f : 1.f;
        float dist = CAM_D[mode] * zoom * planeK + skitchK * 0.85f;
        float hgt = CAM_H[mode] * zoom * (sp.riding ? 1.8f : 1.f) + orbitPitch * dist + skitchK * 0.28f;
        // powerslide camera drift: gently sway camera opposite the slide direction, and subtle weave sway during skitch
        float wantSlideLat = 0.f;
        if (running && p.state == Player::RIDE && p.slide.amt > 0.01f)
            wantSlideLat = -p.slide.dir * p.slide.amt * smooth01(4.f, 16.f, p.slide.speed) * 0.95f;
        else if (running && p.state == Player::SKITCH)
            wantSlideLat = p.skitch.weave * 0.35f;
        slideLat = lerpf(slideLat, wantSlideLat, 1.f - expf(-dt * 7.f));
        Vector3 target = {p.pos.x, p.pos.y + 1.2f, p.pos.z};
        // squeezed against a wall (tight rooms): swing round to whichever side has the most room
        auto freeFrac = [&](float cyy) {
            Vector3 d = {-cosf(cyy) * dist, hgt - 1.2f, -sinf(cyy) * dist};
            for (int i = 1; i <= 14; i++)
                if (w.solidAt(Vector3Add(target, Vector3Scale(d, i / 14.f)), true)) return (i - 1) / 14.f;
            return 1.f;
        };
        float curFree = 1.f;
        {
            float base = yaw + orbit;
            curFree = freeFrac(base + squeezeYaw);
            squeezeT -= dt;
            if (curFree < 0.55f && !IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
                if (squeezeT <= 0.f) {
                    squeezeT = 1.f / 15.f;
                    wantSqueeze = squeezeYaw;
                    float bestF = curFree;
                    for (int k = -8; k <= 8; k++) {
                        float a = k * PI / 8.f, f = freeFrac(base + a) - fabsf(a) * 0.03f;
                        if (f > bestF + 0.05f) { bestF = f; wantSqueeze = a; }
                    }
                }
            } else if (fabsf(squeezeYaw) < 1e-4f) {
                if (curFree > 0.9f) wantSqueeze = 0.f;
            } else if (freeFrac(base) > 0.9f) {
                wantSqueeze = 0.f;
            }
            squeezeYaw += wrapPi(wantSqueeze - squeezeYaw) * (1.f - expf(-dt * 3.f));
        }
        float cy = yaw + orbit + squeezeYaw;
        Vector3 camRt = {-sinf(cy), 0.f, cosf(cy)};
        Vector3 desired = {p.pos.x - cosf(cy) * dist + camRt.x * slideLat, p.pos.y + hgt,
                           p.pos.z - sinf(cy) * dist + camRt.z * slideLat};
        // pull the camera in front of walls (reuse freeFrac when angle & lateral drift are unchanged)
        Vector3 dir = Vector3Subtract(desired, target);
        float best = 1.f;
        if (fabsf(squeezeYaw) < 1e-4f && fabsf(slideLat) < 1e-3f) {
            best = curFree < 1.f ? std::max(0.12f, curFree) : 1.f;
        } else {
            for (int i = 1; i <= 14; i++) {
                float t = i / 14.f;
                if (w.solidAt(Vector3Add(target, Vector3Scale(dir, t)), true)) { best = std::max(0.12f, (i - 1) / 14.f); break; }
            }
        }
        desired = Vector3Add(target, Vector3Scale(dir, best));
        if (best < 0.6f) {
            // squeezed in a small room: rise toward the ceiling and look down instead of sitting inside the skater
            float cl = w.ceiling(desired.x, desired.z, p.pos.y);
            float lift = std::min(1.7f, 0.9f + (0.6f - best) * 1.6f);
            desired.y = std::max(desired.y, std::min(p.pos.y + lift, cl - 0.25f));
        }
        // keep the hill out of the shot: lift the camera until its sightline to the skater clears the ground
        for (int i = 1; i <= 16; i++) {
            float t = i / 16.f;
            float gx = lerpf(target.x, desired.x, t), gz = lerpf(target.z, desired.z, t);
            float need = w.terrain(gx, gz) + 0.5f;
            float lineY = lerpf(target.y, desired.y, t);
            if (lineY < need) desired.y = target.y + (need - target.y) / t;
        }
        float gy = w.terrain(desired.x, desired.z) + 0.6f;
        if (desired.y < gy) desired.y = gy;
        pos = Vector3Lerp(pos, desired, 1.f - expf(-dt * 12.f));
        if (best < 0.99f) pos = Vector3Lerp(pos, desired, 1.f - perFrame60(0.5f, dt));
        float posTerr = w.terrain(pos.x, pos.z);
        pos.y = std::max(pos.y, posTerr + 0.6f);
        // a hard landing or big stomp dips the camera and punches the field of view, then it settles
        if (p.landShake > 0.f) { landKick = std::max(landKick, p.landShake); p.landShake = 0.f; }
        landKick *= expf(-dt * 6.5f);
        stompDip *= expf(-dt * 9.5f);
        launchKick *= expf(-dt * 5.8f);
        cam.position = pos;
        float dipAmt = landKick * 0.42f + stompDip * 0.28f;
        cam.position.y = std::max(cam.position.y - dipAmt, posTerr + 0.4f);
        // fine micro-rumble during fast grinds, powerslides, skitching, and heavy impacts
        if (running && !autotest) {
            float rumble = 0.f;
            if (p.state == Player::GRIND) rumble = std::max(rumble, p.grindIntensity * 0.032f);
            if (p.state == Player::RIDE && p.slide.amt > 0.05f)
                rumble = std::max(rumble, p.slide.amt * smooth01(5.f, 20.f, p.slide.speed) * 0.028f);
            if (p.state == Player::SKITCH)
                rumble = std::max(rumble, smooth01(3.f, 20.f, p.skitch.speed) * 0.020f);
            rumble = std::max(rumble, landKick * 0.035f);
            if (rumble > 1e-4f) {
                float rx = (sinf(now * 67.f) + 0.5f * cosf(now * 113.f)) * rumble;
                float ry = (cosf(now * 83.f) + 0.45f * sinf(now * 131.f)) * rumble * 0.7f;
                cam.position.x += camRt.x * rx;
                cam.position.z += camRt.z * rx;
                cam.position.y = std::max(cam.position.y + ry, w.terrain(cam.position.x, cam.position.z) + 0.4f);
            }
        }
        cam.target = Vector3Add(target, Vector3Scale(camRt, slideLat * 0.22f));
        // dynamic speed FOV kick: expands with speed/tuck/skitch, compresses gently during powerslides
        float speedKick = clampf(spd, 0.f, 30.f) * 0.55f + smooth01(14.f, 34.f, spd) * 4.5f;
        if (running && in.tuck && p.state == Player::RIDE && spd > 6.f)
            speedKick += smooth01(6.f, 22.f, spd) * 4.5f;
        if (p.state == Player::SKITCH)
            speedKick += 3.5f + smooth01(6.f, 22.f, p.skitch.speed) * 3.5f;
        float slideCompress = (p.state == Player::RIDE) ? p.slide.amt * smooth01(4.f, 18.f, p.slide.speed) * 4.5f : 0.f;
        float targetFovy = clampf(62.f + speedKick - slideCompress, 57.f, 84.f);
        fovBase = lerpf(fovBase, targetFovy, 1.f - expf(-dt * 4.0f));
        cam.fovy = clampf(fovBase + landKick * 4.5f + launchKick * 4.0f, 55.f, 88.f);
    }
    planeCamWas = !title && !ride.on && sp.riding && !sp.grounded();
}

float CameraRig::updateSpeedBlur(float dt, bool title, bool paused, bool running, bool autotest,
                                 const Player& p, const Input& in) {
    float moved = Vector3Distance(cam.position, lastCam);
    lastCam = cam.position;
    if (moved < 6.f && dt > 0.f) camSpd = lerpf(camSpd, moved / dt, 1.f - expf(-dt * 5.f));
    if (title || paused) return 0.f;
    float spd = p.hspeed();
    float speedBlur = smooth01(14.f, 45.f, camSpd) * 0.012f;
    if (running && !autotest) {
        speedBlur += launchKick * 0.008f;
        if (in.tuck && p.state == Player::RIDE && spd > 18.f)
            speedBlur += smooth01(18.f, 34.f, spd) * 0.003f;
    }
    return speedBlur;
}
