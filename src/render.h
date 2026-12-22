// Rendering: the sky, the city shader (lighting, sun shadows, street lamps, contact shadow, fog, aerial haze, surface
// detail, wet streets, water), sun shadow maps, the off-screen scene target and the post pass (ambient occlusion,
// bloom, motion blur, color grading, tone mapping).
#pragma once
#include "common.h"
#include "gfx_util.h"

struct World;
struct Traffic;

inline float goldenFactor(float sunY, float nightK) {
    return (1.f - smooth01(0.32f, 0.6f, sunY)) * (1.f - smooth01(0.6f, 0.9f, nightK));
}

// Everything the city shader needs that changes from frame to frame.
struct Look {
    Vector3 camPos, sunDir, sunCol, amb, fog, sky;
    float fogDen, night, time;
    float wet = 0;            // 0 dry .. 1 soaked streets (rain)
    float fogH = 300;         // background atmospheric scale height
    float marine = 0;         // strength of the low marine layer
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
    float marine = 0;         // still visible at the horizon above the layer
};

// The post pass: color grading per time of day, bloom, speed blur.
struct Grade {
    Vector3 gain{1, 1, 1}, lift{0, 0, 0};
    float sat = 1, contrast = 1, bloom = 0.5f, vignette = 0.25f, blur = 0;
    float roll = 0;           // 0 .. 1: bright colors start burning toward white earlier (golden hour)
    Vector4 sunScreen{0, 0, 0, 0}; // uv.x, uv.y, shaftStrength, 0
    Vector3 shaftCol{1.f, 0.72f, 0.40f};
};

enum class FxMode : int {
    Lit = 0,       // diffuse lit translucent (dust/steam/rain/spray/skids)
    Emissive = 1,  // unlit HDR emissive additive (grind sparks)
    Decal = 2,     // dark contact shadow decal
};

struct Renderer {
    // Split depth-range & clip-plane constants shared with DEPTH_LIN_FS and POST_FS.
    static constexpr float NEAR_SPLIT = 0.85f;
    static constexpr float NEAR_CLIP = 0.3f;
    static constexpr float FAR_OVERLAP = 250.f;
    static constexpr float NEAR_FAR_BOUND = 270.f;
    static constexpr float FAR_CLIP = 40000.f;

    Shader sea{}, seaFar{};
    Shader city{}, cityDay{}, cityNight{}, cityFar{}, cityFarDay{}, cityFarNight{}, citySign{}, citySignFar{}, depth{}, fx{}, rainSh{}, post{}, upscale{}, extract{}, bloomDown{}, bloomUp{}, sunShaftsSh{}, sky{}, skyFast{}, cloud{}, depthLin{}, ssao{}, aoBlur{};
    // Selects the slimmest near/far city shader variant for the current lighting/weather state to minimize GPU register pressure.
    const Shader& activeCity() const {
        if (lastNight < 0.38f && lastWet < 0.005f) return cityDay;
        if (nCasc == 0) return cityNight;
        return city;
    }
    const Shader& activeCityFar() const {
        if (lastNight < 0.38f && lastWet < 0.005f) return cityFarDay;
        if (!farCasc) return cityFarNight;
        return cityFar;
    }
    // 2 high (two shadow cascades + a wide far one, ambient occlusion, HDR), 1 medium (one cascade + the far one), 0 low
    // (no shadows or bloom). 4x MSAA and bloom on all but low.
    int quality = 2;
    int scalePercent = 100;  // 3D scene only, relative to native framebuffer dimensions
    bool motionBlur = true;
    int sharpen = 1;
    static constexpr const char* SHARP_NAMES[] = {"Off", "Normal", "Strong"};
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
    bool casc1Dirty = true;    // cascade 1 (1024^2, 30 Hz amortized) needs redrawing this frame
    bool shadowsActive = false; // deferred until first non-title shadow pass (saves 18 MB on title)

    // street lamps the near pass lights with (sized into the city shader's uniform array). 64 covers every street
    // view: at most ~54 lamps light a view within 160 m, the median ~25. 64 vec4s are 256 of the 1024 fragment
    // uniform components GL 3.3 guarantees (desktop drivers, macOS included, give 4096 or more), next to ~30 vec4s
    // of other uniforms.
    static constexpr int MAXLAMPS = 64;
    static constexpr float LAMP_REACH = 20.f;   // how far a street lamp lights, in m (the shader gets it too)
    static constexpr int MAXCARLIGHTS = 10;     // nearest moving vehicles casting headlights / brake lights at night

    // off-screen scene: multisampled color + depth, resolved into `scene`. R11F_G11F_B10F on High
    // (HDR: lights and the sun don't clip, EXTRACT_FS uses a soft luminance knee, post pass tone maps).
    // 4-level bloom pyramid: A (w/2), B (w/4), D (w/8), E (w/16) in R11G11B10F.
    unsigned msFbo = 0, msColor = 0, msDepthTex = 0, msDepthRbo = 0, cloudFbo = 0, depthLinFbo = 0;
    int msSamples = 0;
    bool hdr = false;
    bool cloudsPrecomputed = false;
    int allocQuality = -1;
    RenderTexture2D scene{}, postOut{}, bloomA{}, bloomB{}, bloomD{}, bloomE{};
    bool postOutValid = false;
    int w = 0, h = 0;
    // ambient occlusion + short-range contact shadows (High): linearizes msDepthTex into L2-resident R16F aoDepth,
    // half size RGBA8 aoA/aoB (.r = AO, .g = contact shadow, .a = shaft mask/255).
    RenderTexture2D aoA{}, aoB{}, aoDepth{};
    float viewFovy = 60, viewNear = NEAR_CLIP, viewFar = NEAR_FAR_BOUND;
    Vector3 viewSunDir{0, 1, 0}; // sun direction in camera view space (for SSCS)
    float viewSscs = 0.f;        // 0..1 contact shadow strength (off at night/fog/rain)
    float outScale = 1;        // the scene is drawn at this and scaled back in post (headroom in 8 bits, see setLook)

    void init(const World& world);
    void shutdown();
    void setQuality(int q);
    void setLook(const Look& L);
    // static meshes carry real normals; immediate-mode models fall back to flat face normals
    void staticNormals(bool on);

    // shadow pass: plan the cascades around the camera, then for each one begin / draw casters / end
    int planShadows(Vector3 camPos, Vector3 camFwd, Vector3 sunDir, float strength);
    void beginCascade(int k);
    void endCascade();

    void prepareClouds(const SkyLook& s); // half-res cloud prepass into bloomA+aoA before beginScene (0 B extra VRAM)
    void beginScene(Color clear);   // binds the off-screen target (call inside BeginDrawing)
    // Depth-range + clip-plane pass helpers (keep raw GL state out of main.cpp).
    void beginNearPass(const Camera3D& cam) const;
    void beginFarOpaquePass(const Camera3D& cam) const;
    void beginFarTranslucentPass(const Camera3D& cam) const;
    void endDepthPass() const;
    void flushAndSubmit() const;
    void drawSky(const SkyLook& s); // drawn after far pass at NDC z = 1.0 (early-Z rejects far geometry)
    void drawRainGpu(const Camera3D& cam, float now, float rain); // 0-VBO gl_VertexID rain streaks
    // street lamps in view: xyz and strength (0 = off); applied by the near pass
    void setLamps(const Vector4* l, int n);
    // night vehicle headlights & brake lights (up to MAXCARLIGHTS nearest moving vehicles)
    void setCarLights(const Vector4* headPos, const Vector4* headDir, const Vector4* tailPos, int n);
    // frustum-cull street lamps and vehicle lights and upload both uniform arrays
    void uploadNightLights(const Camera3D& cam, Vector3 camFwd, float night, bool title,
                           const World& w, const Traffic& t);
    void setView(float fovyDeg, float nearZ, float farZ, Vector3 sunDirView = {0, 1, 0}, float sscsStrength = 0.f) {
        viewFovy = fovyDeg; viewNear = nearZ; viewFar = farZ;
        viewSunDir = sunDirView; viewSscs = sscsStrength;
    }
    // opaque city passes write a bloom mask into alpha; translucent bits must leave it alone
    void opaque(bool on);
    // lightweight 0 MB translucent FX shader (blend state is owned by setFxMode)
    void beginFx(FxMode mode);
    void setFxMode(FxMode mode);
    void endFx();
    // shader-decoded multi-style SDF facade text signs (1 instanced quad per sign; releases World::signs/signChars)
    void uploadSigns(World& w);
    void drawSigns(const Camera3D& cam, float nearD, float farD, bool farPass);
    void endScene(const Grade* shaftGrade = nullptr);  // resolve, AO, bloom (+ quarter-res sun shafts)
    void present(const Grade& g, bool captureCache = false); // direct FBO 0 during gameplay; caches to postOut on freeze frames
    bool hasCachedFrame() const { return postOutValid && postOut.id != 0; }
    void invalidateCachedFrame() { postOutValid = false; }
    void presentCached();           // draw last tonemapped frame to screen (zero 3D/shader cost on pause/map/unfocused)

private:
    struct LookLocs {
        int camPos = -1, sunDir = -1, sunCol = -1, ambCol = -1, fogCol = -1;
        int fogDen = -1, night = -1, time = -1, wet = -1, clearK = -1, outScale = -1, shadowMisc = -1;
    };
    struct CityLocs : LookLocs {
        int skyCol = -1, skyTop = -1;
        int useVN = -1, qual = -1, shadowInfo = -1, farInfo = -1, lamps = -1, lampN = -1;
        int lampBMin = -1, lampBMax = -1, lampBins = -1;
        int carHeadPos = -1, carHeadDir = -1, carTailPos = -1, carLightN = -1, carLightMin = -1, carLightMax = -1, carBins = -1;
        int shadowMap[MAXC]{-1, -1, -1}, lightVP[MAXC]{-1, -1, -1};
    };
    struct SkyLocs {
        int res = -1, camF = -1, camR = -1, camU = -1, lens = -1;
        int sunDir = -1, sunCol = -1, top = -1, horizon = -1, fogCol = -1;
        int misc = -1, cloudK = -1, outScale = -1, qual = -1, skyK = -1;
        int useCloudTex = -1, cloudUVScale = -1, cloudRgbTex = -1, cloudAlphaTex = -1;
    };
    struct PostLocs {
        int gain = -1, lift = -1, params = -1, blur = -1, sharpness = -1, bloomTex = -1;
        int aoInfo = -1, aoTexel = -1, hdrOn = -1, roll = -1, inScale = -1, aoTex = -1, aoDepthTex = -1, depthTex = -1;
        int sceneTexel = -1;
    };
    struct ShaftLocs {
        int sunScreen = -1, shaftCol = -1, hdrOn = -1, inScale = -1, aoOn = -1, aoTex = -1, depthTex = -1;
    };

    Matrix savedP{}, savedMV{};
    CityLocs locCity{}, locCityDay{}, locCityNight{}, locFar{}, locFarDay{}, locFarNight{}, locSign{}, locSignFar{};
    CityLocs locSea{}, locSeaFar{};
    SkyLocs locSky{}, locSkyFast{}, locCloud{};
    LookLocs locFx{}, locRain{};
    int locFxMode = -1, locRainMvp = -1, locRainFwd = -1, locRainParams = -1, locRainFxMode = -1;
    PostLocs locPost{};
    ShaftLocs locShaft{};
    unsigned skyVao = 0;
    unsigned skyLattice = 0;
    int locDepthLinDepth = -1, locDepthLinProj = -1, locDepthLinMask = -1;
    int locSsaoProj = -1, locSsaoTexel = -1, locSsaoDepth = -1, locSsaoSun = -1, locAoBlurDir = -1, locAoBlurDepth = -1;
    int locSignChars = -1, locSignCharsFar = -1;
    int locSignAtlas = -1, locSignAtlasFar = -1;
    std::vector<SignCell> signCells;
    unsigned signVao = 0, signQuadVbo = 0, signInstVbo = 0, signCharBuf = 0, signCharTex = 0, signAtlasTex = 0;
    float lastNight = 0.f, lastWet = 0.f;
    float lastSunPeak = 1.f;
    int lastLampN = -1, lastCarLightN = -1;
    int locExtTexel = -1, locExtHdr = -1, locExtScale = -1;
    int locDownTexel = -1, locDownFirst = -1;
    int locUpTexel = -1, locUpGain = -1;
    int locUpscaleTex = -1;
    float shStrength = 1;
    Matrix shProj[MAXC]{};
    Vector3 farAt{1e9f, 0, 0}, farSun{};   // where the far cascade was last drawn, and for which sun
    int farWait = 0;                       // frames since it was last drawn
    Vector3 casc1At{1e9f, 0, 0}, casc1Fwd{0, 0, 1}, casc1Sun{};
    int casc1Wait = 0;
    std::vector<std::pair<float, int>> nightLightScratch;
    // Static 160 m CSR spatial grid over World::lamps for O(1) night lamp lookup
    float lampGridX0 = 0.f, lampGridZ0 = 0.f;
    int lampGridW = 0, lampGridH = 0;
    std::vector<int> lampGridOff, lampGridIdx;
    void buildLampGrid(const World& world);
    void uploadSkyUniforms(const Shader& s, const SkyLocs& loc, const SkyLook& k, int targetW, int targetH) const;
    void drawUpscaleQuad(int rw, int rh) const;
    void ambientOcclusion(bool sunShafts);
    void ensureShadows();
    void freeShadows();
    void ensureTargets();
    void freeTargets();
};

// Procedural 512x512 multi-style SDF font atlas built in signs.cpp.
unsigned buildSignAtlas();
