// Internal helpers shared across traffic_init.cpp, traffic.cpp, and traffic_interact.cpp.
#pragma once
#include "traffic.h"

constexpr float TRAIN_LEN = 5 * 25.8f;
constexpr float RAIL_CLEAR = 7.5f;

Vector2 cornerPos(Vector2 v, Vector2 din, Vector2 dout, float off, float u, float R, Vector2* tan);
Vector2 pathLane(const Path& P, float s, float off, Vector2* tan);
int pickGridDir(const Grid& g, int i, int j, int d, RNG& r);
void colorPed(Ped& p, RNG& r);
