// Rendering: the sky, the city shader (lighting, sun shadows, street lamps, contact shadow, fog, aerial haze, surface
// detail, wet streets, water), sun shadow maps, the off-screen scene target and the post pass (ambient occlusion,
// bloom, motion blur, color grading, tone mapping).
#pragma once
#include "common.h"

// Everything the city shader needs that changes from frame to frame.
struct Look {
    Vector3 camPos, sunDir, sunCol, amb, fog, sky;
    float fogDen, night, time;
    float wet = 0;            // 0 dry .. 1 soaked streets (rain)
    float fogH = 300;         // haze scale height: low for Karl the Fog, which pools in the valleys
    float clear = 1;          // 1 clear .. 0 in Karl the Fog or rain: turns the golden-hour haze tint off
    float roll = 0;           // the grade's roll (see Grade): buys an 8-bit scene headroom above white
    Vector3 skyTop{0.32f, 0.55f, 0.88f}; // zenith sky color for directional PBR environment reflections
};

// The sky behind everything: gradient, haze at the horizon, sun or moon, stars, and a drifting cloud layer.
struct SkyLook {
    Vector3 fwd, right, up;   // camera basis
    float tanHalf, aspect;    // tan(fovy / 2), width / height
    Vector3 sunDir, sunCol, top, horizon, fog;
    float night, time;
    float rain = 0, fogK = 0; // overcast 0..1, Karl the Fog 0..1
};

// The post pass: color grading per time of day, bloom, speed blur.
struct Grade {
    Vector3 gain{1, 1, 1}, lift{0, 0, 0};
    float sat = 1, contrast = 1, bloom = 0.5f, vignette = 0.25f, blur = 0;
    float roll = 0;           // 0 .. 1: bright colors start burning toward white earlier (golden hour)
};

struct Renderer {
    Shader city{}, cityFar{}, depth{}, post{}, extract{}, bloomDown{}, bloomUp{}, sky{}, ssao{}, aoBlur{};
    // 2 high (two shadow cascades + a wide far one, ambient occlusion, HDR), 1 medium (one cascade + the far one), 0 low
    // (no shadows or bloom). 4x MSAA and bloom on all but low.
    int quality = 2;
    static const char* QUALITY_NAMES[3];

    // sun shadows
    static constexpr int MAXC = 3;   // 0, 1 near the camera; 2 the wide far one, redrawn only when it moves
    unsigned shFbo[MAXC]{}, shTex[MAXC]{};
    int shSize = 2048;
    int nCasc = 0;             // cascades rendered this frame
    Matrix lightView[MAXC]{}, lightVP[MAXC]{};
    float half[MAXC]{};
    bool farCasc = false;      // the far cascade is in use this frame
    bool farDirty = true;      // ... and needs drawing again (moved, or the sun turned)

    // street lamps the near pass lights with (sized into the city shader's uniform array). 64 covers every street
    // view: at most ~54 lamps light a view within 160 m, the median ~25. 64 vec4s are 256 of the 1024 fragment
    // uniform components GL 3.3 guarantees (desktop drivers, macOS included, give 4096 or more), next to ~30 vec4s
    // of other uniforms.
    static constexpr int MAXLAMPS = 64;
    static constexpr float LAMP_REACH = 20.f;   // how far a street lamp lights, in m (the shader gets it too)

    // off-screen scene: multisampled color + depth, resolved into `scene`; alpha = 1 - bloom. Half-float on High
    // (HDR: lights and the sun don't clip, the post pass tone maps them).
    // 4-level bloom pyramid: A (w/2), B (w/4), D (w/8), E (w/16).
    unsigned msFbo = 0, msColor = 0, msDepth = 0;
    int msSamples = 0;
    bool hdr = false;
    RenderTexture2D scene{}, bloomA{}, bloomB{}, bloomC{}, bloomD{}, bloomE{};
    int w = 0, h = 0;
    // ambient occlusion (High): the near pass's depth resolved, AO at half size (r = AO, g = view depth) and blurred
    unsigned dsFbo = 0, dsTex = 0;
    RenderTexture2D aoA{}, aoB{};
    float viewFovy = 60, viewNear = 0.3f, viewFar = 270;
    float outScale = 1;        // the scene is drawn at this and scaled back in post (headroom in 8 bits, see setLook)

    void init();
    void setQuality(int q);
    void setLook(const Look& L);
    // static meshes carry real normals; immediate-mode models fall back to flat face normals
    void staticNormals(bool on);

    // shadow pass: plan the cascades around the camera, then for each one begin / draw casters / end
    int planShadows(Vector3 camPos, Vector3 camFwd, Vector3 sunDir, float strength);
    void beginCascade(int k);
    void endCascade();

    void beginScene(Color clear);   // binds the off-screen target (call inside BeginDrawing)
    void drawSky(const SkyLook& s); // right after beginScene: fills the background, bloom mask included
    float cloudAt(Vector3 dir) const;   // cloud cover (0..1) the last drawSky showed in this direction (for the stars)
    // street lamps in view: xyz and strength (0 = off); applied by the near pass
    void setLamps(const Vector4* l, int n);
    void setView(float fovyDeg, float nearZ, float farZ) { viewFovy = fovyDeg; viewNear = nearZ; viewFar = farZ; }
    // opaque city passes write a bloom mask into alpha; translucent bits must leave it alone
    void opaque(bool on);
    void endScene();                // resolve, bloom
    void present(const Grade& g);   // draw the graded scene to the screen

private:
    struct CityLocs {
        int camPos = -1, sunDir = -1, sunCol = -1, ambCol = -1, fogCol = -1, skyCol = -1, skyTop = -1;
        int fogDen = -1, night = -1, time = -1, wet = -1, clearK = -1, outScale = -1, shadowMisc = -1;
        int useVN = -1, qual = -1, shadowInfo = -1, farInfo = -1, lamps = -1, lampN = -1;
        int shadowMap[MAXC]{-1, -1, -1}, lightVP[MAXC]{-1, -1, -1};
    };
    struct SkyLocs {
        int res = -1, camF = -1, camR = -1, camU = -1, lens = -1;
        int sunDir = -1, sunCol = -1, top = -1, horizon = -1, fogCol = -1;
        int misc = -1, cloudK = -1, outScale = -1, qual = -1;
    };
    struct PostLocs {
        int gain = -1, lift = -1, params = -1, blur = -1, bloomTex = -1, bloomTex2 = -1;
        int aoInfo = -1, aoTexel = -1, hdrOn = -1, roll = -1, inScale = -1, aoTex = -1, depthTex = -1;
    };

    Matrix savedP{}, savedMV{};
    int vp[4]{};
    CityLocs locCity{}, locFar{};
    SkyLocs locSky{};
    PostLocs locPost{};
    int locSsaoProj = -1, locSsaoTexel = -1, locAoBlurDir = -1;
    int locExtTexel = -1, locExtHdr = -1, locExtScale = -1;
    int locDownTexel = -1, locDownFirst = -1;
    int locUpTexel = -1, locUpGain = -1;
    float shStrength = 1;
    Matrix shProj[MAXC]{};
    Vector3 farAt{1e9f, 0, 0}, farSun{};   // where the far cascade was last drawn, and for which sun
    int farWait = 0;                       // frames since it was last drawn
    SkyLook lastSky{};
    void ambientOcclusion();
    void ensureTargets();
    void freeTargets();
};
