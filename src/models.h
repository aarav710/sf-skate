// Box-based vehicle models shared by parked cars (static mesh) and moving traffic.
#pragma once
#include "common.h"
#include "mesh.h"

// slot: 0 = fixed color, 1 = body color, 2 = darker body color
struct LBox { Vector3 c, s; Color k; uint8_t slot; float rake = 0; bool wheel = false; };

enum CarType { CT_SEDAN, CT_SUV, CT_VAN, CT_TAXI, CT_BUS, CT_CABLECAR, CT_STREETCAR, CT_LRV, CT_PLANE, CT_AIRTRAIN, CT_CALTRAIN, CT_CALTRAIN_CAB, CT_PEDALBUS, CT_COUNT };

struct CarModel {
    std::vector<LBox> boxes;
    float halfLen, halfWid, height;
};

const CarModel& carModel(int type);
Color randomCarColor(RNG& r);

inline Color boxColor(const LBox& b, Color body) {
    if (b.slot == 1) return withMat(body, b.k.a);
    if (b.slot == 2) return withMat(scaleC(body, 0.75f), b.k.a);
    return b.k;
}

// Add a model to the static mesh (parked cars).
void addCarToMesh(MeshBuilder& mb, int type, Color body, Vector3 pos, float yaw, float pitch);
// Shared local wheel geometry for the parked prefabs and baked vehicles.
void bakeWheel(MeshBuilder& mb, Vector3 center, Vector3 axle, float radius, float halfWidth);
// Queue a moving model, omitting small trim in the distance.
void drawCarModel(int type, Color body, Vector3 pos, float yaw, float pitch, float brake, float roll = 0.f, bool detailed = false,
                  float steer = 0.f, float bodyPitch = 0.f);

// Fits yaw-aligned vehicle center height, pitch, and lateral roll to four wheel ground contacts.
// Rotation convention: R_y(-yaw) * R_z(pitch) * R_x(roll), with local +x forward, +y up, +z right.
template <class HeightFn>
inline void fitVehicleSlope(float x, float z, float yaw, float hx, float hz, HeightFn&& H,
                            float& outY, float& outPitch, float& outRoll, bool allowRoll = true) {
    float cf = cosf(yaw), sf = sinf(yaw);
    float rx = -sf, rz = cf;
    float hFL = H(x + cf * hx - rx * hz, z + sf * hx - rz * hz);
    float hFR = H(x + cf * hx + rx * hz, z + sf * hx + rz * hz);
    float hBL = H(x - cf * hx - rx * hz, z - sf * hx - rz * hz);
    float hBR = H(x - cf * hx + rx * hz, z - sf * hx + rz * hz);
    float gf = ((hFL + hFR) - (hBL + hBR)) / (4.f * hx);
    outPitch = atanf(gf);
    if (allowRoll) {
        float gr = ((hFR + hBR) - (hFL + hBL)) / (4.f * hz);
        outRoll = clampf(atanf(-gr * cosf(outPitch)), -0.45f, 0.45f);
    } else {
        outRoll = 0.f;
    }
    float y4 = 0.25f * (hFL + hFR + hBL + hBR);
    outY = 0.5f * (y4 + H(x, z));
}
