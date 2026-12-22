// Internal batching and building-job structs shared only by world_city.cpp and world_buildings.cpp.
#pragma once
#include "world_internal.h"
#include <vector>

// Everything victorianFrontEmit() needs to emit a Victorian/Edwardian facade in parallel.
struct VicPlan {
    float x0, z0, x1, z1, L0, top, gLow, cDoor, cBay, hw, fhw, D, by0, by1, gd, H, doorY, tread;
    float uA, uL, yStart, lu0, lu1, chimneyU;
    float cs[8];
    int facing, nc, ns;
    Color sideC, trim, doorC, accent, plinth, shingle, roofC, gdoor;
    bool sunset, lady, doorFirst, turret, hasBay, enter, side, gable, hasPediment, hasChimney;
};

struct BuildingJob {
    float x0, z0, x1, z1, base, top, L0, cDoor, roofCx, roofCz;
    Color side, roof, trim, doorC;
    int style, facing;
    uint8_t roofKind;   // 0 none, 1 water tank, 2 AC unit
    ShopKind shopKind;  // SHOP_NONE or enterable commercial shop interior kind
    bool rowhouse, victorian, enter, hasShop;
    VicPlan vic;
};

extern const Color STONE[8];
void emitBuildingMesh(World& w, MeshBuilder& m, MeshBuilder* mDet, MeshBuilder* mNoSh, const BuildingJob& j,
                      std::vector<Platform>* deferPlats, std::vector<Seat>* deferSeats);
bool cityBatchBuilding(World& w, float x, float z, const BuildingJob& bj, size_t estMainVerts);
bool cityBatchShop(World& w, float x0, float z0, float x1, float z1, float top, int facing);
