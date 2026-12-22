// Internal helpers shared across traffic_init.cpp, traffic.cpp, and traffic_interact.cpp.
#pragma once
#include "traffic.h"

constexpr float TRAIN_LEN = 5 * 25.8f;
constexpr float RAIL_CLEAR = 7.5f;
constexpr float CAR_HASH_CELL = 40.f;
constexpr float PED_HASH_CELL = 16.f;

inline uint32_t trafficCellKey(int cx, int cz) { return ((uint32_t)(cx + 2048) << 12) | (uint32_t)(cz + 2048); }
inline uint32_t carHashBucket(int cx, int cz) {
    return (((uint32_t)cx * 73856093u) ^ ((uint32_t)cz * 19349663u)) & (Traffic::CAR_HASH_SIZE - 1);
}
inline uint32_t pedHashBucket(int cx, int cz) {
    return (((uint32_t)cx * 73856093u) ^ ((uint32_t)cz * 19349663u)) & (Traffic::PED_HASH_SIZE - 1);
}

Vector2 cornerPos(Vector2 v, Vector2 din, Vector2 dout, float off, float u, float R, Vector2* tan);
Vector2 pathLane(const Path& P, float s, float off, Vector2* tan);
int pickGridDir(const Grid& g, int i, int j, int d, RNG& r);
void colorPed(Ped& p, RNG& r);
VehicleTop roofAt(int type, Vector3 pos, float yaw, float pitch, float roll);
