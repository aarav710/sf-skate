// Instanced drawing for the small moving models (people, pets, cars) and static GPU-instanced props.
#pragma once
#include "common.h"

struct World;

namespace inst {
void init();                       // after the window is open: builds the meshes
void shutdown();                   // before CloseWindow(): releases dynamic instancing GL objects
// the render batch to make active again after building a mesh (nullptr = raylib's default); see main.cpp
void setFrameBatch(rlRenderBatch* b);

// a transform stack of its own, starting at identity (like rlPushMatrix ... rlPopMatrix outside any other push)
void push();
void pop();
void translate(float x, float y, float z);
void rotate(float deg, float x, float y, float z);
void scale(float x, float y, float z);

void cube(Vector3 c, float w, float h, float l, Color k);
void sphere(Vector3 c, float r, int rings, int slices, Color k);
void cylinder(Vector3 a, Vector3 b, float r0, float r1, int sides, Color k);
// DrawCylinderEx({0, y, -h}, {0, y, h}, r, r, sides, k), with one mesh per y and r (used for the shoulders)
void zcylinder(float y, float h, float r, int sides, Color k);

// draw all queued shapes with this shader (the one active for the pass) and the current view / projection
void flush(const Shader& s);

// Shared deterministic geometry + canopy layout for GPU-instanced non-palm tree trunks (types 0, 1, 3, 4, 5).
// Both prop_prefabs.cpp (trunk/limb prefabs) and world_city.cpp (leafSrcs canopy clouds) read this exact layout
// so every canopy cloud stays 100% attached to its instanced branch tips.
struct TreeLimb { Vector3 a, b; float r0, r1; int sides; };
struct TreeCloud { Vector3 pos, rad; int count; float len, width, shade; bool withCore; };
struct TreeSpec {
    TreeLimb limbs[12];
    int nLimbs = 0;
    TreeCloud clouds[8];
    int nClouds = 0;
};

void treeVariantLayout(int type, int variant, TreeSpec& out);

// Shared dining prop seat offsets (matched by prop_prefabs.cpp geometry and world_*.cpp Seat emitters).
static constexpr float BISTRO_CHAIR_X = 0.56f;
static constexpr float BISTRO_CHAIR_Y = 0.47f;
static constexpr float PARKLET_SEAT_X[4] = {-1.66f, -0.50f, 0.50f, 1.66f};
static constexpr float PARKLET_SEAT_Y = 0.59f;
static constexpr float PARKLET_SEAT_Z = 0.12f;

// Build unit prefabs once, pack all static prop + canopy blob instances by 400 m cell into a single
// shared GPU buffer, and release CPU-side World::staticProps.
void uploadStatic(World& w);
void freeStatic();
// Draw static instanced props and LAYER_FAR canopy blobs inside [nearD, farD] with frustum culling.
// Call while staticNormals(true) is active (right after World::drawPass).
void drawStaticPass(const World& w, const Camera3D& cam, float nearD, float farD, const Shader& sh);
// Draw static instanced shadow casters in lightView space (right after World::drawCasters).
// far: skip !castFar props (Cascade 1/2); coarseFoliage: use palm shadow proxy & canopy blobs.
int drawStaticCasters(const World& w, Matrix lightView, float half, float zFar, const Shader& sh, bool far = false, bool coarseFoliage = false);
}
