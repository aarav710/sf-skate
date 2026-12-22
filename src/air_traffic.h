// SFO runway air traffic (takeoff/landing loop) and AirTrain shuttle helpers.
#pragma once
#include "common.h"
#include "models.h"
#include <algorithm>
#include <cmath>

struct Jet { Vector3 pos{}; float yaw = 0, pitch = 0; bool visible = false; Color livery{}; };

// One jet takes off west on runway 28R and one lands on 28L, on a 75 second loop.
inline void evalAirTraffic(float t, Jet out[2]) {
    const float Y = AIRPORT_Y;
    float a = fmodf(t, 75.f);
    {
        Jet& j = out[0];
        j.livery = {30, 60, 140, 255};
        j.yaw = PI;
        float x, alt = 0, pitch = 0;
        if (a < 28) {
            x = 2600 - 0.5f * 2.2f * a * a;
            if (a > 22) { alt = sq(a - 22) * 0.45f; pitch = 0.1f * (a - 22) / 6; }
        } else {
            x = 2600 - 0.5f * 2.2f * 28 * 28 - 62 * (a - 28);
            alt = sq(6) * 0.45f + 13 * (a - 28);
            pitch = 0.2f;
        }
        j.pos = {x, Y + alt, 2262};
        j.pitch = pitch;
        j.visible = true;
    }
    {
        Jet& j = out[1];
        j.livery = {190, 30, 40, 255};
        j.yaw = PI;
        float b = fmodf(t + 30, 75.f);
        float x, alt;
        if (b < 30) { x = 2560 + 70 * (30 - b); alt = (x - 2560) * 0.052f; j.pitch = 0.04f; }
        else { float tau = std::min(b - 30, 27.f); x = 2560 - (70 * tau - 0.5f * 2.6f * tau * tau); alt = 0; j.pitch = 0; }
        j.pos = {x, Y + alt, 2182};
        j.visible = b < 62;
    }
}

inline void drawAirportMovers(const Jet jets[2], float airT, Vector3 camPos, bool nearPass) {
    for (int i = 0; i < 2; i++) {
        const Jet& j = jets[i];
        if (!j.visible) continue;
        float d2 = Vector3DistanceSqr(j.pos, camPos);
        if (nearPass ? d2 > 310.f * 310.f : d2 < 230.f * 230.f) continue;
        drawCarModel(CT_PLANE, j.livery, j.pos, j.yaw, j.pitch, false);
    }
    for (int k = 0; k < 2; k++) {
        float ph = fmodf(airT + k * 38.f, 76.f);
        const float stops[4] = {1460, 1640, 2000, 2165};
        int leg = (int)(ph / 19.f);
        float u = clampf((fmodf(ph, 19.f) - 5.f) / 14.f, 0, 1);
        u = u * u * (3 - 2 * u);
        const int order[4][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}};
        float x = lerpf(stops[order[leg][0]], stops[order[leg][1]], u);
        Vector3 ap = {x, AIRPORT_Y + 10, 1785};
        float d2 = Vector3DistanceSqr(ap, camPos);
        if (nearPass ? d2 > 295.f * 295.f : d2 < 230.f * 230.f) continue;
        drawCarModel(CT_AIRTRAIN, WHITE, ap, 0, 0, false);
    }
}
