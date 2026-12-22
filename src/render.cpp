// Renderer core: shader setup, uniform caching, frame look, sky/clouds, rain, FX, and depth-range pass helpers.
#include "render.h"
#include "world.h"
#include "skybasis.h"
#include "gl_headers.h"
#include <algorithm>
#include <cmath>
#include <string>

const char* Renderer::QUALITY_NAMES[3] = {"Low", "Medium", "High"};

// Static chunks (chunkOrg.w > 0) bring their position packed as u16x3 steps of chunkOrg.w (1/128 m = 7.8 mm) from
// chunkOrg.xyz (see bakeChunk). Instanced movers (instOn = 1) and static props (instOn = 2, see instance.cpp) bring a
// unit/prefab mesh plus the rows of a per-instance world matrix and a color. Compact far canopy blobs (instOn = 3) bring
// a 16-byte offset/radii/color record decoded against chunkOrg. Everything else: vertexPosition.
#include "shader_prefix.h"
#include "shaders_city.h"
#include "shaders_post.h"

static Shader cityShader(bool far, bool sign = false, const char* body = CITY_FS_MAIN, bool hasNightWet = true, bool hasShadows = true) {
    const auto head = cityShaderPrefix(far, sign, body == SEA_FS_MAIN, hasNightWet, hasShadows);
    std::string fs = head + CITY_FS_COMMON + CITY_FS_MATERIALS + body;
    return LoadShaderFromMemory((head + CITY_VS).c_str(), fs.c_str());
}

// Store all four corners per cell so cloud noise needs a single fetch.
// Match skyHash's unsigned wraparound and 24-bit values exactly.
static unsigned buildSkyLattice() {
    auto value = [](unsigned x, unsigned y) -> unsigned char {
        unsigned h = x * 374761393u + y * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return (unsigned char)(((h ^ (h >> 16)) >> 16) & 0xffu);
    };
    std::vector<unsigned char> cells(256 * 256 * 4);
    for (int y = -64; y < 192; ++y)
        for (int x = -64; x < 192; ++x) {
            size_t idx = ((size_t)(y + 64) * 256 + (size_t)(x + 64)) * 4;
            cells[idx + 0] = value(x, y);
            cells[idx + 1] = value(x + 1, y);
            cells[idx + 2] = value(x, y + 1);
            cells[idx + 3] = value(x + 1, y + 1);
        }
    unsigned tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, cells.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

static Vector3 toLin3(Vector3 c) {
    return {powf(std::max(c.x, 0.f), 2.2f), powf(std::max(c.y, 0.f), 2.2f), powf(std::max(c.z, 0.f), 2.2f)};
}
static Vector3 sunLin3(Vector3 c) {
    return {powf(std::max(c.x, 0.f), 1.85f) * 1.65f, powf(std::max(c.y, 0.f), 1.85f) * 1.65f, powf(std::max(c.z, 0.f), 1.85f) * 1.65f};
}
static Vector3 ambLin3(Vector3 c) {
    return {powf(std::max(c.x, 0.f), 1.90f) * 1.35f, powf(std::max(c.y, 0.f), 1.90f) * 1.35f, powf(std::max(c.z, 0.f), 1.90f) * 1.35f};
}
// the cloud field's threshold: scattered cumulus when it's dry, overcast in the rain
static float cloudCover(float rain) { return lerpf(0.51f, 0.255f, rain); }

void Renderer::init(const World& world) {
    city = cityShader(false, false);
    cityDay = cityShader(false, false, CITY_FS_MAIN, false, true);
    cityNight = cityShader(false, false, CITY_FS_MAIN, true, false);
    // Use the same street centres and lane spacing as the generated city.
    auto gridInfo = [](const Grid& g) { return Vector4{g.x0, g.z0, g.sp, g.roadHalf}; };
    Vector4 grids[] = {gridInfo(world.sf), gridInfo(world.oak), gridInfo(world.mp)};
    for (const Shader* s : {&city, &cityDay, &cityNight})
        SetShaderValueV(*s, GetShaderLocation(*s, "streetGrid[0]"), grids, SHADER_UNIFORM_VEC4, 3);
    cityFar = cityShader(true, false);
    cityFarDay = cityShader(true, false, CITY_FS_MAIN, false, true);
    cityFarNight = cityShader(true, false, CITY_FS_MAIN, true, false);
    sea = cityShader(false, false, SEA_FS_MAIN);
    seaFar = cityShader(true, false, SEA_FS_MAIN);
    citySign = cityShader(false, true);
    citySignFar = cityShader(true, true);
    depth = LoadShaderFromMemory(DEPTH_VS, DEPTH_FS);
    fx = LoadShaderFromMemory(FX_VS, FX_FS);
    rainSh = LoadShaderFromMemory(RAIN_VS, FX_FS);
    extract = LoadShaderFromMemory(nullptr, EXTRACT_FS);
    bloomDown = LoadShaderFromMemory(nullptr, BLOOM_DOWN_FS);
    bloomUp = LoadShaderFromMemory(nullptr, BLOOM_UP_FS);
    sunShaftsSh = LoadShaderFromMemory(nullptr, SUN_SHAFTS_FS);
    post = LoadShaderFromMemory(nullptr, POST_FS);
    upscale = LoadShaderFromMemory(UPSCALE_VS, UPSCALE_FS);
    locUpscaleTex = GetShaderLocation(upscale, "tex");
    sky = LoadShaderFromMemory(SKY_VS, (std::string("#version 330\n#define USE_CLOUD_TEX 0\n") + SKY_FS).c_str());
    skyFast = LoadShaderFromMemory(SKY_VS, (std::string("#version 330\n#define USE_CLOUD_TEX 1\n") + SKY_FS).c_str());
    cloud = LoadShaderFromMemory(SKY_VS, CLOUD_FS);
    depthLin = LoadShaderFromMemory(SKY_VS, DEPTH_LIN_FS);
    ssao = LoadShaderFromMemory(nullptr, SSAO_FS);
    aoBlur = LoadShaderFromMemory(nullptr, AOBLUR_FS);
    glGenVertexArrays(1, &skyVao);
    skyLattice = buildSkyLattice();
    int skyUnit = TEX_SKY_LATTICE;
    SetShaderValue(sky, GetShaderLocation(sky, "skyLattice"), &skyUnit, SHADER_UNIFORM_INT);
    SetShaderValue(skyFast, GetShaderLocation(skyFast, "skyLattice"), &skyUnit, SHADER_UNIFORM_INT);
    SetShaderValue(cloud, GetShaderLocation(cloud, "skyLattice"), &skyUnit, SHADER_UNIFORM_INT);
    int zeroTex = TEX_DIFFUSE;
    SetShaderValue(upscale, locUpscaleTex, &zeroTex, SHADER_UNIFORM_INT);

    // Cache ALL shader uniform locations once at startup (zero per-frame GetShaderLocation calls)
    auto cacheLook = [](const Shader& s, LookLocs& L) {
        L.camPos = GetShaderLocation(s, "camPos");
        L.sunDir = GetShaderLocation(s, "sunDir");
        L.sunCol = GetShaderLocation(s, "sunCol");
        L.ambCol = GetShaderLocation(s, "ambCol");
        L.fogCol = GetShaderLocation(s, "fogCol");
        L.fogDen = GetShaderLocation(s, "fogDen");
        L.night = GetShaderLocation(s, "night");
        L.time = GetShaderLocation(s, "time");
        L.wet = GetShaderLocation(s, "wet");
        L.clearK = GetShaderLocation(s, "clearK");
        L.outScale = GetShaderLocation(s, "outScale");
        L.shadowMisc = GetShaderLocation(s, "shadowMisc");
    };
    auto cacheCity = [&](const Shader& s, CityLocs& L) {
        cacheLook(s, L);
        L.skyCol = GetShaderLocation(s, "skyCol");
        L.skyTop = GetShaderLocation(s, "skyTop");
        L.useVN = GetShaderLocation(s, "useVN");
        L.qual = GetShaderLocation(s, "qual");
        L.shadowInfo = GetShaderLocation(s, "shadowInfo");
        L.farInfo = GetShaderLocation(s, "farInfo");
        L.lamps = GetShaderLocation(s, "lamps");
        L.lampN = GetShaderLocation(s, "lampN");
        L.lampBMin = GetShaderLocation(s, "lampBMin");
        L.lampBins = GetShaderLocation(s, "lampBins[0]");
        L.lampBMax = GetShaderLocation(s, "lampBMax");
        L.carHeadPos = GetShaderLocation(s, "carHeadPos");
        L.carHeadDir = GetShaderLocation(s, "carHeadDir");
        L.carTailPos = GetShaderLocation(s, "carTailPos");
        L.carLightN = GetShaderLocation(s, "carLightN");
        L.carLightMin = GetShaderLocation(s, "carLightMin");
        L.carLightMax = GetShaderLocation(s, "carLightMax");
        L.carBins = GetShaderLocation(s, "carBins[0]");
        L.shadowMap[0] = GetShaderLocation(s, "shadowMap0");
        L.shadowMap[1] = GetShaderLocation(s, "shadowMap1");
        L.shadowMap[2] = GetShaderLocation(s, "shadowMap2");
        L.lightVP[0] = GetShaderLocation(s, "lightVP0");
        L.lightVP[1] = GetShaderLocation(s, "lightVP1");
        L.lightVP[2] = GetShaderLocation(s, "lightVP2");
    };
    cacheCity(city, locCity);
    cacheCity(cityDay, locCityDay);
    cacheCity(cityNight, locCityNight);
    cacheCity(cityFar, locFar);
    cacheCity(cityFarDay, locFarDay);
    cacheCity(cityFarNight, locFarNight);
    cacheCity(sea, locSea);
    cacheCity(seaFar, locSeaFar);
    cacheCity(citySign, locSign);
    cacheCity(citySignFar, locSignFar);
    locSignChars = GetShaderLocation(citySign, "signChars");
    locSignCharsFar = GetShaderLocation(citySignFar, "signChars");
    locSignAtlas = GetShaderLocation(citySign, "signAtlas");
    locSignAtlasFar = GetShaderLocation(citySignFar, "signAtlas");
    signAtlasTex = buildSignAtlas();

    auto cacheSky = [](const Shader& s, SkyLocs& L) {
        L.res = GetShaderLocation(s, "res");
        L.camF = GetShaderLocation(s, "camF");
        L.camR = GetShaderLocation(s, "camR");
        L.camU = GetShaderLocation(s, "camU");
        L.lens = GetShaderLocation(s, "lens");
        L.sunDir = GetShaderLocation(s, "sunDir");
        L.sunCol = GetShaderLocation(s, "sunCol");
        L.top = GetShaderLocation(s, "top");
        L.horizon = GetShaderLocation(s, "horizon");
        L.fogCol = GetShaderLocation(s, "fogCol");
        L.misc = GetShaderLocation(s, "misc");
        L.cloudK = GetShaderLocation(s, "cloudK");
        L.skyK = GetShaderLocation(s, "skyK");
        L.outScale = GetShaderLocation(s, "outScale");
        L.qual = GetShaderLocation(s, "qual");
        L.useCloudTex = GetShaderLocation(s, "useCloudTex");
        L.cloudUVScale = GetShaderLocation(s, "cloudUVScale");
        L.cloudRgbTex = GetShaderLocation(s, "cloudRgbTex");
        L.cloudAlphaTex = GetShaderLocation(s, "cloudAlphaTex");
    };
    cacheSky(sky, locSky);
    cacheSky(skyFast, locSkyFast);
    cacheSky(cloud, locCloud);
    int uCloudRgb = TEX_CLOUD_RGB, uCloudAlpha = TEX_CLOUD_ALPHA;
    if (locSky.cloudRgbTex >= 0) SetShaderValue(sky, locSky.cloudRgbTex, &uCloudRgb, SHADER_UNIFORM_INT);
    if (locSky.cloudAlphaTex >= 0) SetShaderValue(sky, locSky.cloudAlphaTex, &uCloudAlpha, SHADER_UNIFORM_INT);
    if (locSkyFast.cloudRgbTex >= 0) SetShaderValue(skyFast, locSkyFast.cloudRgbTex, &uCloudRgb, SHADER_UNIFORM_INT);
    if (locSkyFast.cloudAlphaTex >= 0) SetShaderValue(skyFast, locSkyFast.cloudAlphaTex, &uCloudAlpha, SHADER_UNIFORM_INT);

    cacheLook(fx, locFx);
    locFxMode = GetShaderLocation(fx, "fxMode");

    cacheLook(rainSh, locRain);
    locRainMvp = GetShaderLocation(rainSh, "mvp");
    locRainFwd = GetShaderLocation(rainSh, "camFwd");
    locRainParams = GetShaderLocation(rainSh, "rainParams");
    locRainFxMode = GetShaderLocation(rainSh, "fxMode");
    int litMode = (int)FxMode::Lit;
    if (locRainFxMode >= 0) SetShaderValue(rainSh, locRainFxMode, &litMode, SHADER_UNIFORM_INT);
    int rainTexUnit = TEX_DIFFUSE;
    int locRainTex0 = GetShaderLocation(rainSh, "texture0");
    if (locRainTex0 >= 0) SetShaderValue(rainSh, locRainTex0, &rainTexUnit, SHADER_UNIFORM_INT);

    locDepthLinDepth = GetShaderLocation(depthLin, "depthMS");
    locDepthLinProj = GetShaderLocation(depthLin, "proj");
    locDepthLinMask = GetShaderLocation(depthLin, "makeShaftMask");
    locSsaoProj = GetShaderLocation(ssao, "proj");
    locSsaoTexel = GetShaderLocation(ssao, "texel");
    locSsaoDepth = GetShaderLocation(ssao, "aoDepthTex");
    locSsaoSun = GetShaderLocation(ssao, "sunV");
    locAoBlurDir = GetShaderLocation(aoBlur, "dir");
    locAoBlurDepth = GetShaderLocation(aoBlur, "aoDepthTex");

    locExtTexel = GetShaderLocation(extract, "texel");
    locExtHdr = GetShaderLocation(extract, "hdrOn");
    locExtScale = GetShaderLocation(extract, "inScale");
    locDownTexel = GetShaderLocation(bloomDown, "texel");
    locDownFirst = GetShaderLocation(bloomDown, "firstPass");
    locUpTexel = GetShaderLocation(bloomUp, "texel");
    locUpGain = GetShaderLocation(bloomUp, "gain");

    locPost.gain = GetShaderLocation(post, "gain");
    locPost.lift = GetShaderLocation(post, "lift");
    locPost.params = GetShaderLocation(post, "params");
    locPost.blur = GetShaderLocation(post, "blur");
    locPost.sharpness = GetShaderLocation(post, "sharpness");
    locPost.bloomTex = GetShaderLocation(post, "bloomTex");
    locPost.aoInfo = GetShaderLocation(post, "aoInfo");
    locPost.aoTexel = GetShaderLocation(post, "aoTexel");
    locPost.sceneTexel = GetShaderLocation(post, "sceneTexel");
    locPost.hdrOn = GetShaderLocation(post, "hdrOn");
    locPost.roll = GetShaderLocation(post, "roll");
    locPost.inScale = GetShaderLocation(post, "inScale");
    locPost.aoTex = GetShaderLocation(post, "aoTex");
    locPost.aoDepthTex = GetShaderLocation(post, "aoDepthTex");
    locPost.depthTex = GetShaderLocation(post, "depthTex");
    locShaft.sunScreen = GetShaderLocation(sunShaftsSh, "sunScreen");
    locShaft.shaftCol = GetShaderLocation(sunShaftsSh, "shaftCol");
    locShaft.hdrOn = GetShaderLocation(sunShaftsSh, "hdrOn");
    locShaft.inScale = GetShaderLocation(sunShaftsSh, "inScale");
    locShaft.aoOn = GetShaderLocation(sunShaftsSh, "aoOn");
    locShaft.aoTex = GetShaderLocation(sunShaftsSh, "aoTex");
    locShaft.depthTex = GetShaderLocation(sunShaftsSh, "depthTex");

    int uHBuf = TEX_HEIGHT_BUF, uAoDepth = TEX_AO_DEPTH, uAtlas = TEX_SIGN_ATLAS, uDepth = TEX_MS_DEPTH, uSign = TEX_SIGN_CHARS, zero = 0;
    for (const Shader* s : {&city, &cityDay, &cityNight, &cityFar, &cityFarDay, &cityFarNight, &sea, &seaFar}) {
        int loc = GetShaderLocation(*s, "hBuf");
        if (loc >= 0) SetShaderValue(*s, loc, &uHBuf, SHADER_UNIFORM_INT);
    }
    SetShaderValue(depthLin, locDepthLinDepth, &uDepth, SHADER_UNIFORM_INT);
    SetShaderValue(ssao, locSsaoDepth, &uAoDepth, SHADER_UNIFORM_INT);
    SetShaderValue(aoBlur, locAoBlurDepth, &uAoDepth, SHADER_UNIFORM_INT);
    SetShaderValue(post, locPost.aoDepthTex, &uAoDepth, SHADER_UNIFORM_INT);
    SetShaderValue(post, locPost.depthTex, &uDepth, SHADER_UNIFORM_INT);
    SetShaderValue(sunShaftsSh, locShaft.depthTex, &uDepth, SHADER_UNIFORM_INT);
    SetShaderValue(citySign, locSignChars, &uSign, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignCharsFar, &uSign, SHADER_UNIFORM_INT);
    SetShaderValue(citySign, locSignAtlas, &uAtlas, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignAtlasFar, &uAtlas, SHADER_UNIFORM_INT);
    SetShaderValue(citySign, locSign.useVN, &zero, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignFar.useVN, &zero, SHADER_UNIFORM_INT);

    for (int k = 0; k < MAXC; k++) {
        int u = TEX_SHADOW_0 + k;
        SetShaderValue(city, locCity.shadowMap[k], &u, SHADER_UNIFORM_INT);
        SetShaderValue(cityDay, locCityDay.shadowMap[k], &u, SHADER_UNIFORM_INT);
        SetShaderValue(citySign, locSign.shadowMap[k], &u, SHADER_UNIFORM_INT);
        SetShaderValue(sea, locSea.shadowMap[k], &u, SHADER_UNIFORM_INT);
    }
    int u2 = TEX_SHADOW_2;
    SetShaderValue(cityFar, locFar.shadowMap[2], &u2, SHADER_UNIFORM_INT);
    SetShaderValue(cityFarDay, locFarDay.shadowMap[2], &u2, SHADER_UNIFORM_INT);
    SetShaderValue(seaFar, locSeaFar.shadowMap[2], &u2, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignFar.shadowMap[2], &u2, SHADER_UNIFORM_INT);
    buildLampGrid(world);
    setQuality(quality);
}

void Renderer::shutdown() {
    freeTargets();
    freeShadows();
    if (skyVao) { glDeleteVertexArrays(1, &skyVao); skyVao = 0; }
    if (skyLattice) { glDeleteTextures(1, &skyLattice); skyLattice = 0; }
    if (signVao) { glDeleteVertexArrays(1, &signVao); signVao = 0; }
    if (signQuadVbo) { glDeleteBuffers(1, &signQuadVbo); signQuadVbo = 0; }
    if (signInstVbo) { glDeleteBuffers(1, &signInstVbo); signInstVbo = 0; }
    if (signCharTex) { glDeleteTextures(1, &signCharTex); signCharTex = 0; }
    if (signCharBuf) { glDeleteBuffers(1, &signCharBuf); signCharBuf = 0; }
    if (signAtlasTex) { glDeleteTextures(1, &signAtlasTex); signAtlasTex = 0; }
    signCells.clear();
    for (Shader* s : {&city, &cityDay, &cityNight, &cityFar, &cityFarDay, &cityFarNight, &sea, &seaFar, &citySign, &citySignFar, &depth, &fx, &rainSh, &extract, &bloomDown, &bloomUp, &sunShaftsSh, &post, &upscale, &sky, &skyFast, &cloud, &depthLin, &ssao, &aoBlur}) {
        if (s->id) UnloadShader(*s);
        *s = {};
    }
}

void Renderer::setQuality(int q) {
    quality = q;
    int samples = (q == 0) ? 1 : 4;   // Low skips 4x MSAA to cut fillrate & save ~99 MiB VRAM
    bool wantHdr = q == 2;
    if (samples != msSamples || wantHdr != hdr || allocQuality != quality) freeTargets();
    msSamples = samples;
    hdr = wantHdr;
    postOutValid = false;
    SetShaderValue(city, locCity.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(cityDay, locCityDay.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(cityNight, locCityNight.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(cityFar, locFar.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(cityFarDay, locFarDay.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(cityFarNight, locFarNight.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(sea, locSea.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(seaFar, locSeaFar.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(citySign, locSign.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignFar.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(sky, locSky.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(skyFast, locSkyFast.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(cloud, locCloud.qual, &quality, SHADER_UNIFORM_INT);
    if (quality == 0) freeShadows();
    else if (shadowsActive) ensureShadows();
    ensureTargets();
}

void Renderer::setLook(const Look& L) {
    lastNight = L.night;
    lastWet = L.wet;
    float golden = goldenFactor(L.sunDir.y, L.night);
    float misc[4] = {1.f / shSize, L.fogH, golden, L.marine};
    // High writes linear HDR directly into R11F_G11F_B10F (outScale = 1). Medium & Low write sqrt(col * outScale)
    // into RGBA8 so darks keep smooth precision and highlights keep 2.0-2.6x HDR headroom before tone mapping.
    outScale = hdr ? 1.f : (L.roll > 0.f ? 0.38f : 0.50f);
    Vector3 sunL = sunLin3(L.sunCol);
    lastSunPeak = std::max({sunL.x, sunL.y, sunL.z});
    Vector3 ambL = ambLin3(L.amb);
    Vector3 fogL = toLin3(L.fog);
    Vector3 skyL = toLin3(L.sky);
    Vector3 skyTopL = toLin3(L.skyTop);
    auto uploadLook = [&](const Shader& s, const LookLocs& C) {
        SetShaderValue(s, C.camPos, &L.camPos, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.sunDir, &L.sunDir, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.sunCol, &sunL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.ambCol, &ambL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.fogCol, &fogL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.fogDen, &L.fogDen, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.night, &L.night, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.time, &L.time, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.wet, &L.wet, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.clearK, &L.clear, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.outScale, &outScale, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.shadowMisc, misc, SHADER_UNIFORM_VEC4);
    };
    auto uploadCity = [&](const Shader& s, const CityLocs& C) {
        uploadLook(s, C);
        SetShaderValue(s, C.skyCol, &skyL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.skyTop, &skyTopL, SHADER_UNIFORM_VEC3);
    };
    uploadCity(city, locCity);
    uploadCity(cityDay, locCityDay);
    uploadCity(cityNight, locCityNight);
    uploadCity(cityFar, locFar);
    uploadCity(cityFarDay, locFarDay);
    uploadCity(cityFarNight, locFarNight);
    uploadCity(sea, locSea);
    uploadCity(seaFar, locSeaFar);
    uploadCity(citySign, locSign);
    uploadCity(citySignFar, locSignFar);
    uploadLook(fx, locFx);
    uploadLook(rainSh, locRain);
}

void Renderer::staticNormals(bool on) {
    rlDrawRenderBatchActive();
    int v = on ? 1 : 0;
    SetShaderValue(cityFar, locFar.useVN, &v, SHADER_UNIFORM_INT);
    SetShaderValue(cityFarDay, locFarDay.useVN, &v, SHADER_UNIFORM_INT);
    SetShaderValue(cityFarNight, locFarNight.useVN, &v, SHADER_UNIFORM_INT);
    SetShaderValue(city, locCity.useVN, &v, SHADER_UNIFORM_INT);
    SetShaderValue(cityDay, locCityDay.useVN, &v, SHADER_UNIFORM_INT);
    SetShaderValue(cityNight, locCityNight.useVN, &v, SHADER_UNIFORM_INT);
}

void Renderer::beginScene(Color clear) {
    ensureTargets();
    rlDrawRenderBatchActive();
    // Save raylib's logical-to-native mapping before offscreen post passes reset it.
    savedP = rlGetMatrixProjection();
    savedMV = rlGetMatrixModelview();
    glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
    glViewport(0, 0, w, h);
    ClearBackground(clear);
    // 2D sky drawing must not disturb the bloom mask in alpha
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}

void Renderer::beginNearPass(const Camera3D& cam) const {
    rlSetClipPlanes(NEAR_CLIP, NEAR_FAR_BOUND);
    glDepthRange(0.0, NEAR_SPLIT);
    BeginMode3D(cam);
}

void Renderer::beginFarOpaquePass(const Camera3D& cam) const {
    rlSetClipPlanes(FAR_OVERLAP, FAR_CLIP);
    glDepthRange(NEAR_SPLIT, 1.0);
    BeginMode3D(cam);
}

void Renderer::beginFarTranslucentPass(const Camera3D& cam) const {
    rlSetClipPlanes(NEAR_FAR_BOUND, FAR_CLIP);
    glDepthRange(NEAR_SPLIT, 1.0);
    BeginMode3D(cam);
}

void Renderer::endDepthPass() const {
    EndMode3D();
    glDepthRange(0.0, 1.0);
}

void Renderer::flushAndSubmit() const {
    rlDrawRenderBatchActive();
    glFlush();
}

void Renderer::uploadSkyUniforms(const Shader& s, const SkyLocs& loc, const SkyLook& k, int targetW, int targetH) const {
    float res[2] = {(float)targetW, (float)targetH}, lens[2] = {k.tanHalf * k.aspect, k.tanHalf};
    float misc[4] = {k.night, k.time, k.rain, k.fogK};
    float cov = cloudCover(k.rain);
    float ck[3] = {cov, (1.f - 0.85f * k.fogK) * lerpf(0.95f, 0.85f, k.night), k.time};
    float skyK[3] = {goldenFactor(k.sunDir.y, k.night), (1.f - k.fogK) * (1.f - k.rain), k.marine};
    Vector3 sunL = sunLin3(k.sunCol);
    Vector3 topL = toLin3(k.top);
    Vector3 horL = toLin3(k.horizon);
    Vector3 fogL = toLin3(k.fog);
    SetShaderValue(s, loc.res, res, SHADER_UNIFORM_VEC2);
    SetShaderValue(s, loc.camF, &k.fwd, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.camR, &k.right, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.camU, &k.up, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.lens, lens, SHADER_UNIFORM_VEC2);
    SetShaderValue(s, loc.sunDir, &k.sunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.sunCol, &sunL, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.top, &topL, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.horizon, &horL, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.fogCol, &fogL, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.misc, misc, SHADER_UNIFORM_VEC4);
    SetShaderValue(s, loc.cloudK, ck, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, loc.skyK, skyK, SHADER_UNIFORM_VEC3);
}

void Renderer::prepareClouds(const SkyLook& k) {
    ensureTargets();
    if (quality < 2 || !cloudFbo || !bloomA.texture.id || !aoA.texture.id) {
        cloudsPrecomputed = false;
        return;
    }
    rlDrawRenderBatchActive();
    GLboolean wasBlend = glIsEnabled(GL_BLEND);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    int cw = std::max(1, bloomA.texture.width / 2), ch = std::max(1, bloomA.texture.height / 2);
    uploadSkyUniforms(cloud, locCloud, k, cw, ch);
    glBindFramebuffer(GL_FRAMEBUFFER, cloudFbo);
    glViewport(0, 0, cw, ch);
    glUseProgram(cloud.id);
    glActiveTexture(GL_TEXTURE0 + TEX_SKY_LATTICE);
    glBindTexture(GL_TEXTURE_2D, skyLattice);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (wasBlend) glEnable(GL_BLEND);
    cloudsPrecomputed = true;
}

void Renderer::drawSky(const SkyLook& k) {
    rlDrawRenderBatchActive();
    GLboolean wasBlend = glIsEnabled(GL_BLEND);
    glDisable(GL_BLEND);   // writes the bloom mask in alpha too
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    int useC = (cloudsPrecomputed && quality == 2 && bloomA.texture.id && aoA.texture.id) ? 1 : 0;
    const Shader& sh = useC ? skyFast : sky;
    const SkyLocs& ls = useC ? locSkyFast : locSky;
    uploadSkyUniforms(sh, ls, k, w, h);
    SetShaderValue(sh, ls.outScale, &outScale, SHADER_UNIFORM_FLOAT);
    if (useC && ls.cloudUVScale >= 0) {
        int bw = std::max(1, bloomA.texture.width), bh = std::max(1, bloomA.texture.height);
        int cw = std::max(1, bw / 2), ch = std::max(1, bh / 2);
        float cScale[4] = {(float)cw / bw, (float)ch / bh, 0.5f / bw, 0.5f / bh};
        SetShaderValue(sh, ls.cloudUVScale, cScale, SHADER_UNIFORM_VEC4);
    }
    glUseProgram(sh.id);
    if (useC) {
        glActiveTexture(GL_TEXTURE0 + TEX_CLOUD_RGB);
        glBindTexture(GL_TEXTURE_2D, bloomA.texture.id);
        glActiveTexture(GL_TEXTURE0 + TEX_CLOUD_ALPHA);
        glBindTexture(GL_TEXTURE_2D, aoA.texture.id);
    }
    glActiveTexture(GL_TEXTURE0 + TEX_SKY_LATTICE);
    glBindTexture(GL_TEXTURE_2D, skyLattice);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (useC) {
        glActiveTexture(GL_TEXTURE0 + TEX_CLOUD_ALPHA);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0 + TEX_CLOUD_RGB);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
    if (wasBlend) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    }
}

void Renderer::drawRainGpu(const Camera3D& cam, float now, float rain) {
    if (rain < 0.02f) return;
    int n = (int)((quality == 2 ? 3200 : quality == 1 ? 2200 : 1300) * rain);
    if (n <= 0) return;
    rlDrawRenderBatchActive();
    Matrix mvp = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    Vector3 fwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    float rp[4] = {now, rain, (85.f * rain) / 255.f, 0.f};
    SetShaderValueMatrix(rainSh, locRainMvp, mvp);
    SetShaderValue(rainSh, locRain.camPos, &cam.position, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRainFwd, &fwd, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRainParams, rp, SHADER_UNIFORM_VEC4);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glUseProgram(rainSh.id);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, rlGetTextureIdDefault());
    glBindVertexArray(skyVao);
    glDrawArrays(GL_LINES, 0, n * 2);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
}

void Renderer::beginFx(FxMode mode) {
    rlDrawRenderBatchActive();
    BeginShaderMode(fx);
    setFxMode(mode);
}
void Renderer::setFxMode(FxMode mode) {
    rlDrawRenderBatchActive();
    int m = (int)mode;
    SetShaderValue(fx, locFxMode, &m, SHADER_UNIFORM_INT);
    glEnable(GL_BLEND);
    if (mode == FxMode::Emissive)
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
    else
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}
void Renderer::endFx() {
    rlDrawRenderBatchActive();
    EndShaderMode();
    opaque(false);
}

void Renderer::opaque(bool on) {
    rlDrawRenderBatchActive();
    if (on) glDisable(GL_BLEND);
    else {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    }
}
