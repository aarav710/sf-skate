#include "render.h"
#include "world.h"
#include "traffic_internal.h"
#include "models.h"
#include "skybasis.h"
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <string>

const char* Renderer::QUALITY_NAMES[3] = {"Low", "Medium", "High"};

// Static chunks (chunkOrg.w > 0) bring their position packed as u16x3 steps of chunkOrg.w (1/128 m = 7.8 mm) from
// chunkOrg.xyz (see bakeChunk). Instanced movers (instOn = 1) and static props (instOn = 2, see instance.cpp) bring a
// unit/prefab mesh plus the rows of a per-instance world matrix and a color. Compact far canopy blobs (instOn = 3) bring
// a 16-byte offset/radii/color record decoded against chunkOrg. Everything else: vertexPosition.
#include "shader_prefix.h"
#include "shaders_city.h"
#include "shaders_post.h"

// ---------------------------------------------------------------- setup
static Shader cityShader(bool far, bool sign = false, const char* body = CITY_FS_MAIN) {
    const auto head = cityShaderPrefix(far, sign);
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

void Renderer::init(const World& world) {
    city = cityShader(false, false);
    // Use the same street centres and lane spacing as the generated city.
    auto gridInfo = [](const Grid& g) { return Vector4{g.x0, g.z0, g.sp, g.roadHalf}; };
    Vector4 grids[] = {gridInfo(world.sf), gridInfo(world.oak), gridInfo(world.mp)};
    SetShaderValueV(city, GetShaderLocation(city, "streetGrid[0]"), grids, SHADER_UNIFORM_VEC4, 3);
    cityFar = cityShader(true, false);
    sea = cityShader(false, false, SEA_FS_MAIN);
    seaFar = cityShader(true, false, SEA_FS_MAIN);
    citySign = cityShader(false, true);
    citySignFar = cityShader(true, true);
    depth = LoadShaderFromMemory(DEPTH_VS, DEPTH_FS);
    fx = LoadShaderFromMemory(FX_VS, FX_FS);
    rainSh = LoadShaderFromMemory(RAIN_VS, RAIN_FS);
    extract = LoadShaderFromMemory(nullptr, EXTRACT_FS);
    bloomDown = LoadShaderFromMemory(nullptr, BLOOM_DOWN_FS);
    bloomUp = LoadShaderFromMemory(nullptr, BLOOM_UP_FS);
    post = LoadShaderFromMemory(nullptr, POST_FS);
    upscale = LoadShaderFromMemory(UPSCALE_VS, UPSCALE_FS);
    locUpscaleTex = GetShaderLocation(upscale, "tex");
    sky = LoadShaderFromMemory(SKY_VS, SKY_FS);
    cloud = LoadShaderFromMemory(SKY_VS, CLOUD_FS);
    depthLin = LoadShaderFromMemory(SKY_VS, DEPTH_LIN_FS);
    ssao = LoadShaderFromMemory(nullptr, SSAO_FS);
    aoBlur = LoadShaderFromMemory(nullptr, AOBLUR_FS);
    glGenVertexArrays(1, &skyVao);
    skyLattice = buildSkyLattice();
    int skyUnit = 7;
    SetShaderValue(sky, GetShaderLocation(sky, "skyLattice"), &skyUnit, SHADER_UNIFORM_INT);
    SetShaderValue(cloud, GetShaderLocation(cloud, "skyLattice"), &skyUnit, SHADER_UNIFORM_INT);
    int zeroTex = 0;
    SetShaderValue(upscale, locUpscaleTex, &zeroTex, SHADER_UNIFORM_INT);

    // Cache ALL shader uniform locations once at startup (zero per-frame GetShaderLocation calls)
    auto cacheCity = [](const Shader& s, CityLocs& L) {
        L.camPos = GetShaderLocation(s, "camPos");
        L.sunDir = GetShaderLocation(s, "sunDir");
        L.sunCol = GetShaderLocation(s, "sunCol");
        L.ambCol = GetShaderLocation(s, "ambCol");
        L.fogCol = GetShaderLocation(s, "fogCol");
        L.skyCol = GetShaderLocation(s, "skyCol");
        L.skyTop = GetShaderLocation(s, "skyTop");
        L.fogDen = GetShaderLocation(s, "fogDen");
        L.night = GetShaderLocation(s, "night");
        L.time = GetShaderLocation(s, "time");
        L.wet = GetShaderLocation(s, "wet");
        L.clearK = GetShaderLocation(s, "clearK");
        L.outScale = GetShaderLocation(s, "outScale");
        L.shadowMisc = GetShaderLocation(s, "shadowMisc");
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
    cacheCity(cityFar, locFar);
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
        L.cloudRgbTex = GetShaderLocation(s, "cloudRgbTex");
        L.cloudAlphaTex = GetShaderLocation(s, "cloudAlphaTex");
    };
    cacheSky(sky, locSky);
    cacheSky(cloud, locCloud);
    int uCloudRgb = 3, uCloudAlpha = 4;
    if (locSky.cloudRgbTex >= 0) SetShaderValue(sky, locSky.cloudRgbTex, &uCloudRgb, SHADER_UNIFORM_INT);
    if (locSky.cloudAlphaTex >= 0) SetShaderValue(sky, locSky.cloudAlphaTex, &uCloudAlpha, SHADER_UNIFORM_INT);

    locFx.camPos = GetShaderLocation(fx, "camPos");
    locFx.sunDir = GetShaderLocation(fx, "sunDir");
    locFx.sunCol = GetShaderLocation(fx, "sunCol");
    locFx.ambCol = GetShaderLocation(fx, "ambCol");
    locFx.fogCol = GetShaderLocation(fx, "fogCol");
    locFx.fogDen = GetShaderLocation(fx, "fogDen");
    locFx.night = GetShaderLocation(fx, "night");
    locFx.time = GetShaderLocation(fx, "time");
    locFx.wet = GetShaderLocation(fx, "wet");
    locFx.clearK = GetShaderLocation(fx, "clearK");
    locFx.outScale = GetShaderLocation(fx, "outScale");
    locFx.shadowMisc = GetShaderLocation(fx, "shadowMisc");
    locFx.fxMode = GetShaderLocation(fx, "fxMode");

    locRain.mvp = GetShaderLocation(rainSh, "mvp");
    locRain.camPos = GetShaderLocation(rainSh, "camPos");
    locRain.camFwd = GetShaderLocation(rainSh, "camFwd");
    locRain.rainParams = GetShaderLocation(rainSh, "rainParams");
    locRain.sunDir = GetShaderLocation(rainSh, "sunDir");
    locRain.sunCol = GetShaderLocation(rainSh, "sunCol");
    locRain.ambCol = GetShaderLocation(rainSh, "ambCol");
    locRain.fogCol = GetShaderLocation(rainSh, "fogCol");
    locRain.fogDen = GetShaderLocation(rainSh, "fogDen");
    locRain.night = GetShaderLocation(rainSh, "night");
    locRain.time = GetShaderLocation(rainSh, "time");
    locRain.wet = GetShaderLocation(rainSh, "wet");
    locRain.clearK = GetShaderLocation(rainSh, "clearK");
    locRain.outScale = GetShaderLocation(rainSh, "outScale");
    locRain.shadowMisc = GetShaderLocation(rainSh, "shadowMisc");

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
    locPost.sunScreen = GetShaderLocation(post, "sunScreen");
    locPost.shaftCol = GetShaderLocation(post, "shaftCol");
    locPost.hdrOn = GetShaderLocation(post, "hdrOn");
    locPost.roll = GetShaderLocation(post, "roll");
    locPost.inScale = GetShaderLocation(post, "inScale");
    locPost.aoTex = GetShaderLocation(post, "aoTex");
    locPost.aoDepthTex = GetShaderLocation(post, "aoDepthTex");
    locPost.depthTex = GetShaderLocation(post, "depthTex");

    // 1 B packed height TBO on unit 5; half-res R16F AO linear depth on unit 6; sign SDF atlas on unit 7; multisampled near-pass depth on unit 8; facade sign char TBO on unit 9
    int uHBuf = 5, uAoDepth = 6, uAtlas = 7, uDepth = 8, uSign = 9, zero = 0;
    for (const Shader* s : {&city, &cityFar, &sea, &seaFar}) {
        int loc = GetShaderLocation(*s, "hBuf");
        if (loc >= 0) SetShaderValue(*s, loc, &uHBuf, SHADER_UNIFORM_INT);
    }
    SetShaderValue(depthLin, locDepthLinDepth, &uDepth, SHADER_UNIFORM_INT);
    SetShaderValue(ssao, locSsaoDepth, &uAoDepth, SHADER_UNIFORM_INT);
    SetShaderValue(aoBlur, locAoBlurDepth, &uAoDepth, SHADER_UNIFORM_INT);
    SetShaderValue(post, locPost.aoDepthTex, &uAoDepth, SHADER_UNIFORM_INT);
    SetShaderValue(post, locPost.depthTex, &uDepth, SHADER_UNIFORM_INT);
    SetShaderValue(citySign, locSignChars, &uSign, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignCharsFar, &uSign, SHADER_UNIFORM_INT);
    SetShaderValue(citySign, locSignAtlas, &uAtlas, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignAtlasFar, &uAtlas, SHADER_UNIFORM_INT);
    SetShaderValue(citySign, locSign.useVN, &zero, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignFar.useVN, &zero, SHADER_UNIFORM_INT);

    // the shadow maps live on texture units 10 to 12, out of the way of raylib's own (the far pass only reads 12)
    for (int k = 0; k < MAXC; k++) {
        int u = 10 + k;
        SetShaderValue(city, locCity.shadowMap[k], &u, SHADER_UNIFORM_INT);
        SetShaderValue(citySign, locSign.shadowMap[k], &u, SHADER_UNIFORM_INT);
        SetShaderValue(sea, locSea.shadowMap[k], &u, SHADER_UNIFORM_INT);
    }
    int u2 = 12;
    SetShaderValue(cityFar, locFar.shadowMap[2], &u2, SHADER_UNIFORM_INT);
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
    for (Shader* s : {&city, &cityFar, &sea, &seaFar, &citySign, &citySignFar, &depth, &fx, &rainSh, &extract, &bloomDown, &bloomUp, &post, &upscale, &sky, &cloud, &depthLin, &ssao, &aoBlur}) {
        if (s->id) UnloadShader(*s);
        *s = {};
    }
}

void Renderer::freeShadows() {
    for (int k = 0; k < MAXC; k++) {
        if (shFbo[k]) { glDeleteFramebuffers(1, &shFbo[k]); shFbo[k] = 0; }
        if (shTex[k]) {
            glActiveTexture(GL_TEXTURE10 + k);
            glBindTexture(GL_TEXTURE_2D, 0);
            glDeleteTextures(1, &shTex[k]);
            shTex[k] = 0;
        }
    }
    glActiveTexture(GL_TEXTURE0);
    farDirty = true;
    casc1Dirty = true;
    shadowsActive = false;
}

void Renderer::ensureShadows() {
    // Low: 0 cascades; Medium: cascades 0 & 2; High: cascades 0, 1 & 2.
    // Cascade 0 uses 16-bit 2048^2 depth (500 m range -> ~1.5 cm/step); cascade 1 uses 16-bit 1024^2; cascade 2 uses 16-bit 2048^2.
    bool want[MAXC] = {quality >= 1, quality >= 2, quality >= 1};
    for (int k = 0; k < MAXC; k++) {
        if (!want[k] && shTex[k]) {
            glDeleteFramebuffers(1, &shFbo[k]); shFbo[k] = 0;
            glActiveTexture(GL_TEXTURE10 + k);
            glBindTexture(GL_TEXTURE_2D, 0);
            glDeleteTextures(1, &shTex[k]); shTex[k] = 0;
        } else if (want[k] && !shTex[k]) {
            int sz = (k == 1) ? (shSize / 2) : shSize;
            glActiveTexture(GL_TEXTURE10 + k);
            glGenTextures(1, &shTex[k]);
            glBindTexture(GL_TEXTURE_2D, shTex[k]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, sz, sz, 0,
                         GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
            glGenFramebuffers(1, &shFbo[k]);
            glBindFramebuffer(GL_FRAMEBUFFER, shFbo[k]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shTex[k], 0);
            glDrawBuffer(GL_NONE);
            glReadBuffer(GL_NONE);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: shadow map %d incomplete", k);
            if (k == 1) casc1Dirty = true;
            if (k == 2) farDirty = true;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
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
    SetShaderValue(cityFar, locFar.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(sea, locSea.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(seaFar, locSeaFar.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(citySign, locSign.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(citySignFar, locSignFar.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(sky, locSky.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(cloud, locCloud.qual, &quality, SHADER_UNIFORM_INT);
    if (quality == 0) freeShadows();
    else if (shadowsActive) ensureShadows();
    ensureTargets();
}

void Renderer::freeTargets() {
    if (!msFbo) return;
    glActiveTexture(GL_TEXTURE8);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    glActiveTexture(GL_TEXTURE0);
    glDeleteFramebuffers(1, &msFbo);
    if (cloudFbo) { glDeleteFramebuffers(1, &cloudFbo); cloudFbo = 0; }
    if (depthLinFbo) { glDeleteFramebuffers(1, &depthLinFbo); depthLinFbo = 0; }
    if (msColor) glDeleteRenderbuffers(1, &msColor);
    if (msDepthTex) glDeleteTextures(1, &msDepthTex);
    if (msDepthRbo) glDeleteRenderbuffers(1, &msDepthRbo);
    msFbo = msColor = msDepthTex = msDepthRbo = 0;
    for (auto* t : {&scene, &postOut, &bloomA, &bloomB, &bloomD, &bloomE, &aoA, &aoB, &aoDepth}) {
        if (t->id) UnloadRenderTexture(*t);
        *t = {};
    }
    cloudsPrecomputed = false;
    postOutValid = false;
    w = h = 0;
    allocQuality = -1;
}

// A color-only target: RGBA8, RGBA16F, RG16F, R16F, or R11F_G11F_B10F
static RenderTexture2D makeTarget(int w, int h, unsigned internalFmt, bool linear) {
    RenderTexture2D t{};
    unsigned fmt = GL_RGBA, type = GL_UNSIGNED_BYTE;
    int rlFmt = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    if (internalFmt == GL_RGBA16F) { fmt = GL_RGBA; type = GL_HALF_FLOAT; rlFmt = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16; }
    else if (internalFmt == GL_RG16F) { fmt = GL_RG; type = GL_HALF_FLOAT; rlFmt = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16; }
    else if (internalFmt == GL_R16F) { fmt = GL_RED; type = GL_HALF_FLOAT; rlFmt = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16; }
    else if (internalFmt == GL_R11F_G11F_B10F) { fmt = GL_RGB; type = GL_UNSIGNED_INT_10F_11F_11F_REV; rlFmt = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8; }
    glGenTextures(1, &t.texture.id);
    glBindTexture(GL_TEXTURE_2D, t.texture.id);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, w, h, 0, fmt, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    t.texture.width = w;
    t.texture.height = h;
    t.texture.mipmaps = 1;
    t.texture.format = rlFmt;
    glGenFramebuffers(1, &t.id);
    glBindFramebuffer(GL_FRAMEBUFFER, t.id);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture.id, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: render target incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return t;
}

void Renderer::ensureTargets() {
    int W = std::max(1, (GetRenderWidth() * scalePercent + 50) / 100);
    int H = std::max(1, (GetRenderHeight() * scalePercent + 50) / 100);
    if (W == w && H == h && msFbo && allocQuality == quality) return;
    freeTargets();
    w = W; h = H;
    allocQuality = quality;
    unsigned sceneFmt = hdr ? GL_R11F_G11F_B10F : GL_RGBA8;
    scene = makeTarget(w, h, sceneFmt, true);
    // Scene-resolution graded output: runs POST_FS at scene res (saving 44-75% fragments on Retina)
    // and caches the tonemapped image for zero-cost pause/map/menu/unfocused redraws.
    postOut = makeTarget(w, h, GL_RGBA8, true);
    glGenFramebuffers(1, &msFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
    if (msSamples > 1) {
        glGenRenderbuffers(1, &msColor);
        glBindRenderbuffer(GL_RENDERBUFFER, msColor);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, msSamples, sceneFmt, w, h);
        // Multisampled depth texture (sample 0 read directly by depthLin and post bilateral upsample, avoiding dsTex + depth blit)
        glGenTextures(1, &msDepthTex);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, msDepthTex);
        glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, msSamples, GL_DEPTH_COMPONENT24, w, h, GL_TRUE);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColor);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D_MULTISAMPLE, msDepthTex, 0);
    } else {
        glGenRenderbuffers(1, &msDepthRbo);
        glBindRenderbuffer(GL_RENDERBUFFER, msDepthRbo);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scene.texture.id, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepthRbo);
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: scene target incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (quality >= 1) {
        // 4-level linear HDR bloom pyramid in R11F_G11F_B10F (non-negative RGB, no alpha needed)
        bloomA = makeTarget(std::max(1, w / 2), std::max(1, h / 2), GL_R11F_G11F_B10F, true);
        bloomB = makeTarget(std::max(1, w / 4), std::max(1, h / 4), GL_R11F_G11F_B10F, true);
        bloomD = makeTarget(std::max(1, w / 8), std::max(1, h / 8), GL_R11F_G11F_B10F, true);
        bloomE = makeTarget(std::max(1, w / 16), std::max(1, h / 16), GL_R11F_G11F_B10F, true);
    }
    if (quality == 2) {
        // half-res AO (.r) + SSCS contact shadow (.g) + shaft mask (.a) in RGBA8, plus R16F linear depth
        int aw = std::max(1, w / 2), ah = std::max(1, h / 2);
        aoA = makeTarget(aw, ah, GL_RGBA8, false);
        aoB = makeTarget(aw, ah, GL_RGBA8, false);
        aoDepth = makeTarget(aw, ah, GL_R16F, false);
        const GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        // 0-byte MRT FBO for half-res cloud prepass (reuses bloomA + aoA before beginScene)
        glGenFramebuffers(1, &cloudFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, cloudFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, bloomA.texture.id, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, aoA.texture.id, 0);
        glDrawBuffers(2, both);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: cloud MRT target incomplete");
        // 0-byte MRT FBO for sequential msDepthTex linearization (aoB.a = shaft mask, aoDepth.r = linear depth)
        glGenFramebuffers(1, &depthLinFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, depthLinFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, aoB.texture.id, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, aoDepth.texture.id, 0);
        glDrawBuffers(2, both);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: depthLin MRT target incomplete");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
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
static float goldenCpu(float sunY, float nightK) {
    return (1.f - smooth01(0.32f, 0.6f, sunY)) * (1.f - smooth01(0.6f, 0.9f, nightK));
}

void Renderer::setLook(const Look& L) {
    lastNight = L.night;
    float golden = goldenCpu(L.sunDir.y, L.night);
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
    auto upload = [&](const Shader& s, const CityLocs& C) {
        SetShaderValue(s, C.camPos, &L.camPos, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.sunDir, &L.sunDir, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.sunCol, &sunL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.ambCol, &ambL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.fogCol, &fogL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.skyCol, &skyL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.skyTop, &skyTopL, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.fogDen, &L.fogDen, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.night, &L.night, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.time, &L.time, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.wet, &L.wet, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.clearK, &L.clear, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.outScale, &outScale, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.shadowMisc, misc, SHADER_UNIFORM_VEC4);
    };
    upload(city, locCity);
    upload(cityFar, locFar);
    upload(sea, locSea);
    upload(seaFar, locSeaFar);
    upload(citySign, locSign);
    upload(citySignFar, locSignFar);

    SetShaderValue(fx, locFx.camPos, &L.camPos, SHADER_UNIFORM_VEC3);
    SetShaderValue(fx, locFx.sunDir, &L.sunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(fx, locFx.sunCol, &sunL, SHADER_UNIFORM_VEC3);
    SetShaderValue(fx, locFx.ambCol, &ambL, SHADER_UNIFORM_VEC3);
    SetShaderValue(fx, locFx.fogCol, &fogL, SHADER_UNIFORM_VEC3);
    SetShaderValue(fx, locFx.fogDen, &L.fogDen, SHADER_UNIFORM_FLOAT);
    SetShaderValue(fx, locFx.night, &L.night, SHADER_UNIFORM_FLOAT);
    SetShaderValue(fx, locFx.time, &L.time, SHADER_UNIFORM_FLOAT);
    SetShaderValue(fx, locFx.wet, &L.wet, SHADER_UNIFORM_FLOAT);
    SetShaderValue(fx, locFx.clearK, &L.clear, SHADER_UNIFORM_FLOAT);
    SetShaderValue(fx, locFx.outScale, &outScale, SHADER_UNIFORM_FLOAT);
    SetShaderValue(fx, locFx.shadowMisc, misc, SHADER_UNIFORM_VEC4);

    SetShaderValue(rainSh, locRain.camPos, &L.camPos, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRain.sunDir, &L.sunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRain.sunCol, &sunL, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRain.ambCol, &ambL, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRain.fogCol, &fogL, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRain.fogDen, &L.fogDen, SHADER_UNIFORM_FLOAT);
    SetShaderValue(rainSh, locRain.night, &L.night, SHADER_UNIFORM_FLOAT);
    SetShaderValue(rainSh, locRain.time, &L.time, SHADER_UNIFORM_FLOAT);
    SetShaderValue(rainSh, locRain.wet, &L.wet, SHADER_UNIFORM_FLOAT);
    SetShaderValue(rainSh, locRain.clearK, &L.clear, SHADER_UNIFORM_FLOAT);
    SetShaderValue(rainSh, locRain.outScale, &outScale, SHADER_UNIFORM_FLOAT);
    SetShaderValue(rainSh, locRain.shadowMisc, misc, SHADER_UNIFORM_VEC4);
}

void Renderer::setLamps(const Vector4* l, int n) {
    n = std::min(n, MAXLAMPS);
    if (n == 0 && lastLampN == 0) return;
    lastLampN = n;
    // Two 32-bit masks per axis. Intersect them in the fragment shader
    // to visit just the lamps overlapping a 16 m square, in original order.
    static_assert(MAXLAMPS <= 64);
    unsigned bins[24][4]{};
    Vector3 bMin{1e9f, 1e9f, 1e9f}, bMax{-1e9f, -1e9f, -1e9f};
    if (n > 0) {
        for (int i = 0; i < n; i++) {
            bMin.x = std::min(bMin.x, l[i].x); bMax.x = std::max(bMax.x, l[i].x);
            bMin.y = std::min(bMin.y, l[i].y); bMax.y = std::max(bMax.y, l[i].y);
            bMin.z = std::min(bMin.z, l[i].z); bMax.z = std::max(bMax.z, l[i].z);
        }
        bMin.x -= LAMP_REACH; bMax.x += LAMP_REACH;
        bMin.y -= LAMP_REACH; bMax.y += 7.5f;   // downward cone cuts off at Ldir.y = -0.35 -> +7.0 m max
        bMin.z -= LAMP_REACH; bMax.z += LAMP_REACH;
        auto mark = [&](int axis, float offset, int index) {
            // Expand slightly to include points on a floating-point boundary.
            int lo = std::clamp(int((offset - LAMP_REACH - .01f) / 16.f), 0, 23);
            int hi = std::clamp(int((offset + LAMP_REACH + .01f) / 16.f), 0, 23);
            for (int k = lo; k <= hi; ++k)
                bins[k][axis + index / 32] |= 1u << (index % 32);
        };
        for (int i = 0; i < n; ++i) {
            mark(0, l[i].x - bMin.x, i);
            mark(2, l[i].z - bMin.z, i);
        }
    }
    const std::pair<const Shader*, const CityLocs*> nearPasses[2] = {{&city, &locCity}, {&citySign, &locSign}};
    for (const auto& [s, C] : nearPasses) {
        if (n > 0) SetShaderValueV(*s, C->lamps, l, SHADER_UNIFORM_VEC4, n);
        if (n > 0 && C->lampBins >= 0) {
            glUseProgram(s->id);
            glUniform4uiv(C->lampBins, 24, &bins[0][0]);
            glUseProgram(0);
        }
        SetShaderValue(*s, C->lampN, &n, SHADER_UNIFORM_INT);
        SetShaderValue(*s, C->lampBMin, &bMin, SHADER_UNIFORM_VEC3);
        SetShaderValue(*s, C->lampBMax, &bMax, SHADER_UNIFORM_VEC3);
    }
}

void Renderer::setCarLights(const Vector4* headPos, const Vector4* headDir, const Vector4* tailPos, int n) {
    n = std::min(n, MAXCARLIGHTS);
    if (n == 0 && lastCarLightN == 0) return;
    lastCarLightN = n;
    unsigned cbins[16][2]{};
    float cMinX[MAXCARLIGHTS], cMaxX[MAXCARLIGHTS], cMinZ[MAXCARLIGHTS], cMaxZ[MAXCARLIGHTS];
    Vector3 bMin{1e9f, 1e9f, 1e9f}, bMax{-1e9f, -1e9f, -1e9f};
    if (n > 0) {
        for (int i = 0; i < n; i++) {
            // Headlight cone extends up to 26 m ahead and ~14 m sideways; taillight pool extends 10 m around rear
            Vector3 h = {headPos[i].x, headPos[i].y, headPos[i].z};
            Vector3 d = {headDir[i].x, headDir[i].y, headDir[i].z};
            Vector3 tip = {h.x + d.x * 26.f, h.y + d.y * 26.f, h.z + d.z * 26.f};
            Vector3 t = {tailPos[i].x, tailPos[i].y, tailPos[i].z};
            cMinX[i] = cMinZ[i] = 1e9f;
            cMaxX[i] = cMaxZ[i] = -1e9f;
            auto expand = [&](Vector3 p, float rx, float ry) {
                bMin.x = std::min(bMin.x, p.x - rx); bMax.x = std::max(bMax.x, p.x + rx);
                bMin.y = std::min(bMin.y, p.y - ry); bMax.y = std::max(bMax.y, p.y + ry);
                bMin.z = std::min(bMin.z, p.z - rx); bMax.z = std::max(bMax.z, p.z + rx);
                cMinX[i] = std::min(cMinX[i], p.x - rx); cMaxX[i] = std::max(cMaxX[i], p.x + rx);
                cMinZ[i] = std::min(cMinZ[i], p.z - rx); cMaxZ[i] = std::max(cMaxZ[i], p.z + rx);
            };
            expand(h, 11.f, 5.f);
            expand(tip, 21.f, 7.f);
            expand(t, 10.f, 5.f);
        }
        float invSpanX = 16.f / std::max(bMax.x - bMin.x, 1e-3f);
        float invSpanZ = 16.f / std::max(bMax.z - bMin.z, 1e-3f);
        for (int i = 0; i < n; i++) {
            int x0 = std::clamp((int)floorf((cMinX[i] - bMin.x - 0.1f) * invSpanX), 0, 15);
            int x1 = std::clamp((int)floorf((cMaxX[i] - bMin.x + 0.1f) * invSpanX), 0, 15);
            int z0 = std::clamp((int)floorf((cMinZ[i] - bMin.z - 0.1f) * invSpanZ), 0, 15);
            int z1 = std::clamp((int)floorf((cMaxZ[i] - bMin.z + 0.1f) * invSpanZ), 0, 15);
            for (int k = x0; k <= x1; k++) cbins[k][0] |= (1u << i);
            for (int k = z0; k <= z1; k++) cbins[k][1] |= (1u << i);
        }
    }
    const std::pair<const Shader*, const CityLocs*> nearPasses[2] = {{&city, &locCity}, {&citySign, &locSign}};
    for (const auto& [s, C] : nearPasses) {
        if (n > 0) {
            SetShaderValueV(*s, C->carHeadPos, headPos, SHADER_UNIFORM_VEC4, n);
            SetShaderValueV(*s, C->carHeadDir, headDir, SHADER_UNIFORM_VEC4, n);
            SetShaderValueV(*s, C->carTailPos, tailPos, SHADER_UNIFORM_VEC4, n);
        }
        if (n > 0 && C->carBins >= 0) {
            glUseProgram(s->id);
            glUniform2uiv(C->carBins, 16, &cbins[0][0]);
            glUseProgram(0);
        }
        SetShaderValue(*s, C->carLightN, &n, SHADER_UNIFORM_INT);
        SetShaderValue(*s, C->carLightMin, &bMin, SHADER_UNIFORM_VEC3);
        SetShaderValue(*s, C->carLightMax, &bMax, SHADER_UNIFORM_VEC3);
    }
}

void Renderer::staticNormals(bool on) {
    rlDrawRenderBatchActive();
    int v = on ? 1 : 0;
    SetShaderValue(cityFar, locFar.useVN, &v, SHADER_UNIFORM_INT);
    SetShaderValue(city, locCity.useVN, &v, SHADER_UNIFORM_INT);
}

// ---------------------------------------------------------------- shadows
// Cascade 0 is a sharp 100 m square just ahead of the camera, cascade 1 a wide one out to the end of the near
// pass. Each is a bounding square (so turning the camera doesn't change it) snapped to whole texels (so moving
// doesn't make the edges crawl).
int Renderer::planShadows(Vector3 camPos, Vector3 camFwd, Vector3 sunDir, float strength) {
    nCasc = quality == 2 ? 2 : (quality == 1 ? 1 : 0);
    shStrength = strength;
    // Skip all shadow cascades & PCF when direct light * shadow strength is sub-LSB (e.g. Night Rain).
    if (strength <= 0.01f || sunDir.y < 0.03f || lastSunPeak * strength < 0.015f) nCasc = 0;
    if (nCasc > 0 && !shadowsActive) {
        shadowsActive = true;
        ensureShadows();
    }
    Vector3 up = fabsf(sunDir.y) > 0.98f ? V3(1, 0, 0) : V3(0, 1, 0);
    // light basis (matches MatrixLookAt)
    Vector3 zA = Vector3Normalize(sunDir), xA = Vector3Normalize(Vector3CrossProduct(up, zA)), yA = Vector3CrossProduct(zA, xA);
    Vector3 flat = Vector3Normalize({camFwd.x, 0.f, camFwd.z});
    // Plan far cascade first so Cascade 1 and Cascade 2 never stack on the same frame.
    farCasc = nCasc > 0;
    bool farRefreshed = false;
    if (farCasc) {
        const float FH = 1450.f, FD = 2200.f;
        float tex = 2 * FH / shSize;
        bool moved = sq(camPos.x - farAt.x) + sq(camPos.z - farAt.z) > 550.f * 550.f;
        bool turned = Vector3DotProduct(farSun, sunDir) < 0.999999f;
        farWait++;
        if (moved || (turned && farWait >= 15) || farAt.x > 1e8f) {
            farDirty = true;
            farRefreshed = true;
            farWait = 0;
            farAt = {camPos.x + flat.x * 250.f, 0.f, camPos.z + flat.z * 250.f};
            farSun = sunDir;
            Vector3 c = farAt;
            float a = Vector3DotProduct(c, xA), b = Vector3DotProduct(c, yA);
            c = Vector3Add(c, Vector3Add(Vector3Scale(xA, floorf(a / tex) * tex - a), Vector3Scale(yA, floorf(b / tex) * tex - b)));
            half[2] = FH;
            lightView[2] = MatrixLookAt(Vector3Add(c, Vector3Scale(zA, FD)), c, up);
            shProj[2] = MatrixOrtho(-FH, FH, -FH, FH, 1.0, 2 * FD);
            lightVP[2] = MatrixMultiply(lightView[2], shProj[2]);
        }
    }
    for (int k = 0; k < nCasc; k++) {
        float hf = k == 0 ? (nCasc == 1 ? 90.f : 50.f) : 185.f;
        float ahead = k == 0 ? (nCasc == 1 ? 70.f : 38.f) : 150.f;
        int sz = (k == 1) ? (shSize / 2) : shSize;
        half[k] = hf;
        if (k == 1) {
            float d2 = sq(camPos.x - casc1At.x) + sq(camPos.z - casc1At.z);
            bool bigJump = d2 > 24.f * 24.f;
            // Defer Cascade 1 by 1 frame when Cascade 2 refreshes (unless teleported / big jump).
            if (farRefreshed && !bigJump && casc1At.x < 1e8f) {
                casc1Dirty = false;
                casc1Wait = std::max(casc1Wait, 1);
                continue;
            }
            bool jump = d2 > 6.f * 6.f;
            bool turned = Vector3DotProduct(flat, casc1Fwd) < 0.94f;
            bool sunMoved = Vector3DotProduct(sunDir, casc1Sun) < 0.99999f;
            casc1Wait++;
            if (!casc1Dirty && !jump && !turned && !sunMoved && casc1Wait < 2) continue;
            casc1Dirty = true;
            casc1Wait = 0;
            casc1At = camPos;
            casc1Fwd = flat;
            casc1Sun = sunDir;
        }
        float dist = (k == 0) ? 500.f : 1300.f;
        Vector3 c = Vector3Add(camPos, Vector3Scale(flat, ahead));
        c.y = camPos.y - 2.f;
        float tex = 2 * hf / sz;
        float a = Vector3DotProduct(c, xA), b = Vector3DotProduct(c, yA);
        c = Vector3Add(c, Vector3Add(Vector3Scale(xA, floorf(a / tex) * tex - a), Vector3Scale(yA, floorf(b / tex) * tex - b)));
        lightView[k] = MatrixLookAt(Vector3Add(c, Vector3Scale(zA, dist)), c, up);
        shProj[k] = MatrixOrtho(-hf, hf, -hf, hf, 1.0, 2 * dist);
        lightVP[k] = MatrixMultiply(lightView[k], shProj[k]);
    }
    float info[4] = {(float)nCasc, 2 * half[0] / shSize, 2 * half[1] / (shSize / 2), shStrength};
    float far[4] = {farCasc ? 1.f : 0.f, 2 * half[2] / shSize, 0, 0};
    struct ShPass { const Shader* s; const CityLocs* loc; bool farOnly; };
    const ShPass passes[] = {
        {&sea, &locSea, false}, {&seaFar, &locSeaFar, true},
        {&city, &locCity, false}, {&cityFar, &locFar, true},
        {&citySign, &locSign, false}, {&citySignFar, &locSignFar, true}
    };
    for (const auto& p : passes) {
        SetShaderValue(*p.s, p.loc->shadowInfo, info, SHADER_UNIFORM_VEC4);
        SetShaderValue(*p.s, p.loc->farInfo, far, SHADER_UNIFORM_VEC4);
        if (p.farOnly) SetShaderValueMatrix(*p.s, p.loc->lightVP[2], lightVP[2]);
        else for (int k = 0; k < MAXC; k++) SetShaderValueMatrix(*p.s, p.loc->lightVP[k], lightVP[k]);
    }
    return nCasc;
}

void Renderer::beginCascade(int k) {
    rlDrawRenderBatchActive();
    savedP = rlGetMatrixProjection();
    savedMV = rlGetMatrixModelview();
    int sz = (k == 1) ? (shSize / 2) : shSize;
    glBindFramebuffer(GL_FRAMEBUFFER, shFbo[k]);
    glViewport(0, 0, sz, sz);
    rlEnableDepthTest();   // off outside BeginMode3D, and without it nothing is written
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.0f, k == 0 ? 3.5f : 1.0f);
    rlSetMatrixProjection(shProj[k]);
    rlSetMatrixModelview(lightView[k]);
}

void Renderer::endCascade() {
    rlDrawRenderBatchActive();
    glDisable(GL_POLYGON_OFFSET_FILL);
    rlDisableDepthTest();
    rlSetMatrixProjection(savedP);
    rlSetMatrixModelview(savedMV);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, GetRenderWidth(), GetRenderHeight());
}

// ---------------------------------------------------------------- scene and post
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

// the cloud field's threshold: scattered cumulus when it's dry, overcast in the rain
static float cloudCover(float rain) { return lerpf(0.51f, 0.255f, rain); }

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
    int cw = bloomA.texture.width, ch = bloomA.texture.height;
    float res[2] = {(float)cw, (float)ch}, lens[2] = {k.tanHalf * k.aspect, k.tanHalf};
    float misc[4] = {k.night, k.time, k.rain, k.fogK};
    float cov = cloudCover(k.rain);
    float ck[3] = {cov, (1.f - 0.85f * k.fogK) * lerpf(0.95f, 0.85f, k.night), k.time};
    float skyK[3] = {goldenCpu(k.sunDir.y, k.night), (1.f - k.fogK) * (1.f - k.rain), k.marine};
    Vector3 sunL = sunLin3(k.sunCol);
    Vector3 topL = toLin3(k.top);
    Vector3 horL = toLin3(k.horizon);
    Vector3 fogL = toLin3(k.fog);
    SetShaderValue(cloud, locCloud.res, res, SHADER_UNIFORM_VEC2);
    SetShaderValue(cloud, locCloud.camF, &k.fwd, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.camR, &k.right, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.camU, &k.up, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.lens, lens, SHADER_UNIFORM_VEC2);
    SetShaderValue(cloud, locCloud.sunDir, &k.sunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.sunCol, &sunL, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.top, &topL, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.horizon, &horL, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.fogCol, &fogL, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.misc, misc, SHADER_UNIFORM_VEC4);
    SetShaderValue(cloud, locCloud.cloudK, ck, SHADER_UNIFORM_VEC3);
    SetShaderValue(cloud, locCloud.skyK, skyK, SHADER_UNIFORM_VEC3);
    glBindFramebuffer(GL_FRAMEBUFFER, cloudFbo);
    glViewport(0, 0, cw, ch);
    glUseProgram(cloud.id);
    glActiveTexture(GL_TEXTURE7);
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
    float res[2] = {(float)w, (float)h}, lens[2] = {k.tanHalf * k.aspect, k.tanHalf};
    float misc[4] = {k.night, k.time, k.rain, k.fogK};
    float cov = cloudCover(k.rain);   // overcast in the rain
    float ck[3] = {cov, (1.f - 0.85f * k.fogK) * lerpf(0.95f, 0.85f, k.night), k.time};
    float skyK[3] = {goldenCpu(k.sunDir.y, k.night), (1.f - k.fogK) * (1.f - k.rain), k.marine};
    Vector3 sunL = sunLin3(k.sunCol);
    Vector3 topL = toLin3(k.top);
    Vector3 horL = toLin3(k.horizon);
    Vector3 fogL = toLin3(k.fog);
    int useC = (cloudsPrecomputed && quality == 2 && bloomA.texture.id && aoA.texture.id) ? 1 : 0;
    SetShaderValue(sky, locSky.res, res, SHADER_UNIFORM_VEC2);
    SetShaderValue(sky, locSky.camF, &k.fwd, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.camR, &k.right, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.camU, &k.up, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.lens, lens, SHADER_UNIFORM_VEC2);
    SetShaderValue(sky, locSky.sunDir, &k.sunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.sunCol, &sunL, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.top, &topL, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.horizon, &horL, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.fogCol, &fogL, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.misc, misc, SHADER_UNIFORM_VEC4);
    SetShaderValue(sky, locSky.cloudK, ck, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.skyK, skyK, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.outScale, &outScale, SHADER_UNIFORM_FLOAT);
    SetShaderValue(sky, locSky.useCloudTex, &useC, SHADER_UNIFORM_INT);
    glUseProgram(sky.id);
    if (useC) {
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, bloomA.texture.id);
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, aoA.texture.id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, skyLattice);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (useC) {
        glActiveTexture(GL_TEXTURE4);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE3);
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
    SetShaderValueMatrix(rainSh, locRain.mvp, mvp);
    SetShaderValue(rainSh, locRain.camPos, &cam.position, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRain.camFwd, &fwd, SHADER_UNIFORM_VEC3);
    SetShaderValue(rainSh, locRain.rainParams, rp, SHADER_UNIFORM_VEC4);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glUseProgram(rainSh.id);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_LINES, 0, n * 2);
    glBindVertexArray(0);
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
    SetShaderValue(fx, locFx.fxMode, &m, SHADER_UNIFORM_INT);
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

static void blit(RenderTexture2D& dst, Texture2D src, Shader& sh) {
    BeginTextureMode(dst);
    BeginShaderMode(sh);
    DrawTexturePro(src, {0, 0, (float)src.width, -(float)src.height}, {0, 0, (float)dst.texture.width, (float)dst.texture.height}, {0, 0}, 0, WHITE);
    EndShaderMode();
    EndTextureMode();
}

void Renderer::endScene(bool sunShafts) {
    cloudsPrecomputed = false;
    rlDrawRenderBatchActive();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (msSamples > 1) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, scene.id);
        glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (quality == 2) ambientOcclusion(sunShafts);
    if (quality == 0) return;

    // 4-level Karis/Tent bloom pyramid: extract (w/2) -> downsample (w/4, w/8, w/16) -> additive tent upsample
    glDisable(GL_BLEND);
    float tx[2] = {1.f / w, 1.f / h};
    float hdrF = hdr ? 1.f : 0.f;
    float inSc = 1.f / outScale;
    SetShaderValue(extract, locExtTexel, tx, SHADER_UNIFORM_VEC2);
    SetShaderValue(extract, locExtHdr, &hdrF, SHADER_UNIFORM_FLOAT);
    SetShaderValue(extract, locExtScale, &inSc, SHADER_UNIFORM_FLOAT);
    blit(bloomA, scene.texture, extract);

    auto down = [&](RenderTexture2D& dst, const RenderTexture2D& src, int first) {
        float st[2] = {1.f / src.texture.width, 1.f / src.texture.height};
        SetShaderValue(bloomDown, locDownTexel, st, SHADER_UNIFORM_VEC2);
        SetShaderValue(bloomDown, locDownFirst, &first, SHADER_UNIFORM_INT);
        blit(dst, src.texture, bloomDown);
    };
    down(bloomB, bloomA, 1);   // Karis average on first mip prevents firefly flicker
    down(bloomD, bloomB, 0);
    down(bloomE, bloomD, 0);

    // Additive 4-tap bilinear tent upsample chain: E -> D -> B -> A
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    auto up = [&](RenderTexture2D& dst, const RenderTexture2D& src, float g) {
        float st[2] = {1.f / src.texture.width, 1.f / src.texture.height};
        SetShaderValue(bloomUp, locUpTexel, st, SHADER_UNIFORM_VEC2);
        SetShaderValue(bloomUp, locUpGain, &g, SHADER_UNIFORM_FLOAT);
        blit(dst, src.texture, bloomUp);
    };
    up(bloomD, bloomE, 0.72f);
    up(bloomB, bloomD, 0.72f);
    // Fold the former bloomB contribution (0.28 / 0.52 = 0.54) into bloomA so POST_FS needs only 1 bloom fetch.
    up(bloomA, bloomB, 1.19f);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::ambientOcclusion(bool sunShafts) {
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    int aw = aoA.texture.width, ah = aoA.texture.height;
    float th = tanf(viewFovy * 0.5f * DEG2RAD);
    float proj[4] = {th * w / (float)h, th, viewNear, viewFar};
    float aoTx[2] = {1.f / aw, 1.f / ah};
    float sunV[4] = {viewSunDir.x, viewSunDir.y, viewSunDir.z, viewSscs};
    int mask = sunShafts ? 1 : 0;

    // Step 1: Linearize half-res depth sequentially from msDepthTex into L2-resident R16F aoDepth + aoB.a shaft mask
    SetShaderValue(depthLin, locDepthLinProj, proj, SHADER_UNIFORM_VEC4);
    SetShaderValue(depthLin, locDepthLinMask, &mask, SHADER_UNIFORM_INT);
    glBindFramebuffer(GL_FRAMEBUFFER, depthLinFbo);
    glViewport(0, 0, aw, ah);
    glUseProgram(depthLin.id);
    glActiveTexture(GL_TEXTURE8);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, msDepthTex);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // Step 2: Dual-radius SSAO + SSCS reading L2-resident R16F aoDepth (zero random reads into 4x MSAA depth)
    SetShaderValue(ssao, locSsaoProj, proj, SHADER_UNIFORM_VEC4);
    SetShaderValue(ssao, locSsaoTexel, aoTx, SHADER_UNIFORM_VEC2);
    SetShaderValue(ssao, locSsaoSun, sunV, SHADER_UNIFORM_VEC4);
    glActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_2D, aoDepth.texture.id);
    glActiveTexture(GL_TEXTURE0);
    blit(aoA, aoB.texture, ssao);

    // Step 3/4: Separable bilateral blur (aoA -> aoB -> aoA)
    float dx[2] = {1.f / aw, 0}, dy[2] = {0, 1.f / ah};
    SetShaderValue(aoBlur, locAoBlurDir, dx, SHADER_UNIFORM_VEC2);
    blit(aoB, aoA.texture, aoBlur);
    SetShaderValue(aoBlur, locAoBlurDir, dy, SHADER_UNIFORM_VEC2);
    blit(aoA, aoB.texture, aoBlur);
    glActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_BLEND);
}

void Renderer::present(const Grade& g, bool captureCache) {
    rlDrawRenderBatchActive();
    glDisable(GL_BLEND);
    int rw = GetRenderWidth(), rh = GetRenderHeight();
    bool directFbo0 = (w == rw && h == rh && !captureCache);
    if (directFbo0) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, rw, rh);
        rlSetMatrixProjection(savedP);
        rlSetMatrixModelview(savedMV);
    } else {
        BeginTextureMode(postOut);
    }
    BeginShaderMode(post);
    // Grade is uniform across the frame, including during weather transitions.
    auto gainChannel = [](float v) { return powf(std::max(v, .01f), 1.15f); };
    Vector3 gain{gainChannel(g.gain.x), gainChannel(g.gain.y), gainChannel(g.gain.z)};
    SetShaderValue(post, locPost.gain, &gain, SHADER_UNIFORM_VEC3);
    SetShaderValue(post, locPost.lift, &g.lift, SHADER_UNIFORM_VEC3);
    float params[4] = {g.sat, g.contrast, quality == 0 ? 0.f : g.bloom, g.vignette};
    SetShaderValue(post, locPost.params, params, SHADER_UNIFORM_VEC4);
    float blur = motionBlur ? g.blur * 0.35f : 0.f;
    float strength = sharpen == 0 ? 0.f : sharpen == 1 ? 0.50f : 0.75f;
    SetShaderValue(post, locPost.blur, &blur, SHADER_UNIFORM_FLOAT);
    SetShaderValue(post, locPost.sharpness, &strength, SHADER_UNIFORM_FLOAT);
    if (quality >= 1 && bloomA.texture.id) {
        SetShaderValueTexture(post, locPost.bloomTex, bloomA.texture);
    }
    float aoInfo[4] = {quality == 2 ? 1.f : 0.f, viewNear, viewFar, 0};
    float aoTx[2] = {1.f / std::max(1, aoA.texture.width), 1.f / std::max(1, aoA.texture.height)};
    float sceneTx[2] = {1.f / std::max(1, w), 1.f / std::max(1, h)};
    float hdrOn = hdr ? 1.f : 0.f;
    Vector4 sunScr = g.sunScreen;
    if (quality == 0) sunScr.z = 0.f;   // shafts need depthTex (Medium/High)
    SetShaderValue(post, locPost.aoInfo, aoInfo, SHADER_UNIFORM_VEC4);
    SetShaderValue(post, locPost.aoTexel, aoTx, SHADER_UNIFORM_VEC2);
    SetShaderValue(post, locPost.sceneTexel, sceneTx, SHADER_UNIFORM_VEC2);
    SetShaderValue(post, locPost.sunScreen, &sunScr, SHADER_UNIFORM_VEC4);
    SetShaderValue(post, locPost.shaftCol, &g.shaftCol, SHADER_UNIFORM_VEC3);
    SetShaderValue(post, locPost.hdrOn, &hdrOn, SHADER_UNIFORM_FLOAT);
    SetShaderValue(post, locPost.roll, &g.roll, SHADER_UNIFORM_FLOAT);
    float inScale = 1.f / outScale;
    SetShaderValue(post, locPost.inScale, &inScale, SHADER_UNIFORM_FLOAT);
    if (quality == 2 && aoA.texture.id) {
        SetShaderValueTexture(post, locPost.aoTex, aoA.texture);
        glActiveTexture(GL_TEXTURE6);
        glBindTexture(GL_TEXTURE_2D, aoDepth.texture.id);
        glActiveTexture(GL_TEXTURE0);
    }
    if (quality >= 1 && msDepthTex) {
        glActiveTexture(GL_TEXTURE8);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, msDepthTex);
        glActiveTexture(GL_TEXTURE0);
    }
    if (directFbo0) {
        DrawTexturePro(scene.texture, {0, 0, (float)w, -(float)h}, {0, 0, (float)GetScreenWidth(), (float)GetScreenHeight()}, {0, 0}, 0, WHITE);
        EndShaderMode();
        postOutValid = false;
    } else {
        DrawTexturePro(scene.texture, {0, 0, (float)w, -(float)h}, {0, 0, (float)w, (float)h}, {0, 0}, 0, WHITE);
        EndShaderMode();
        EndTextureMode();
        postOutValid = true;
    }
    if (quality == 2 && aoDepth.texture.id) {
        glActiveTexture(GL_TEXTURE6);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    if (quality >= 1 && msDepthTex) {
        glActiveTexture(GL_TEXTURE8);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    if (!directFbo0) {
        // Fuse linear upscale into the same FBO 0 render pass as HUD.draw (eliminates glBlitFramebuffer encoder split).
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, rw, rh);
        glDisable(GL_DEPTH_TEST);
        glUseProgram(upscale.id);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, postOut.texture.id);
        glBindVertexArray(skyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glUseProgram(0);
        rlSetMatrixProjection(savedP);
        rlSetMatrixModelview(savedMV);
    }
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}

void Renderer::presentCached() {
    if (!hasCachedFrame()) return;
    rlDrawRenderBatchActive();
    int rw = GetRenderWidth(), rh = GetRenderHeight();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, rw, rh);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glUseProgram(upscale.id);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, postOut.texture.id);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}

static constexpr float LAMP_GRID_CELL = 160.f;

void Renderer::buildLampGrid(const World& world) {
    lampGridOff.clear();
    lampGridIdx.clear();
    lampGridW = lampGridH = 0;
    if (world.lamps.empty()) return;
    float minX = 1e9f, maxX = -1e9f, minZ = 1e9f, maxZ = -1e9f;
    for (const Vector3& p : world.lamps) {
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
        minZ = std::min(minZ, p.z); maxZ = std::max(maxZ, p.z);
    }
    lampGridX0 = floorf(minX / LAMP_GRID_CELL) * LAMP_GRID_CELL;
    lampGridZ0 = floorf(minZ / LAMP_GRID_CELL) * LAMP_GRID_CELL;
    lampGridW = std::max(1, (int)floorf((maxX - lampGridX0) / LAMP_GRID_CELL) + 1);
    lampGridH = std::max(1, (int)floorf((maxZ - lampGridZ0) / LAMP_GRID_CELL) + 1);
    int nCells = lampGridW * lampGridH;
    lampGridOff.assign(nCells + 1, 0);
    for (const Vector3& p : world.lamps) {
        int cx = std::clamp((int)floorf((p.x - lampGridX0) / LAMP_GRID_CELL), 0, lampGridW - 1);
        int cz = std::clamp((int)floorf((p.z - lampGridZ0) / LAMP_GRID_CELL), 0, lampGridH - 1);
        lampGridOff[cz * lampGridW + cx + 1]++;
    }
    for (int i = 0; i < nCells; i++) lampGridOff[i + 1] += lampGridOff[i];
    std::vector<int> cur(lampGridOff.begin(), lampGridOff.end() - 1);
    lampGridIdx.resize(world.lamps.size());
    for (int i = 0; i < (int)world.lamps.size(); i++) {
        const Vector3& p = world.lamps[i];
        int cx = std::clamp((int)floorf((p.x - lampGridX0) / LAMP_GRID_CELL), 0, lampGridW - 1);
        int cz = std::clamp((int)floorf((p.z - lampGridZ0) / LAMP_GRID_CELL), 0, lampGridH - 1);
        lampGridIdx[cur[cz * lampGridW + cx]++] = i;
    }
}

namespace {
struct LightFrustum {
    Vector3 origin, fwd, rt, up;
    float cx, sx, cy, sy;
};

LightFrustum makeLightFrustum(const Camera3D& cam, Vector3 camFwd) {
    LightFrustum f{};
    f.origin = cam.position;
    f.fwd = camFwd;
    skyBasis(camFwd, cam.up, f.rt, f.up);
    float th = tanf(cam.fovy * 0.5f * DEG2RAD);
    float tw = th * (float)GetScreenWidth() / std::max(GetScreenHeight(), 1);
    f.cy = 1.f / sqrtf(1.f + th * th);
    f.sy = th * f.cy;
    f.cx = 1.f / sqrtf(1.f + tw * tw);
    f.sx = tw * f.cx;
    return f;
}

inline bool testLightFrustum(const LightFrustum& f, Vector3 p, float reach, float end2, float& d2Out) {
    Vector3 d = Vector3Subtract(p, f.origin);
    float d2 = Vector3DotProduct(d, d);
    if (d2 >= end2) return false;
    float z = Vector3DotProduct(d, f.fwd);
    if (z < -reach) return false;
    if (fabsf(Vector3DotProduct(d, f.rt)) * f.cx - z * f.sx > reach) return false;
    if (fabsf(Vector3DotProduct(d, f.up)) * f.cy - z * f.sy > reach) return false;
    d2Out = d2;
    return true;
}

int trimNearest(std::vector<std::pair<float, int>>& scratch, int maxKeep,
                float fullIn, float endIn, float& outFull, float& outEnd) {
    outFull = fullIn;
    outEnd = endIn;
    int m = (int)scratch.size();
    if (m > maxKeep) {
        std::nth_element(scratch.begin(), scratch.begin() + maxKeep, scratch.end());
        outEnd = sqrtf(scratch[maxKeep].first);
        outFull = outEnd * (fullIn / endIn);
        m = maxKeep;
    }
    return m;
}
} // namespace

void Renderer::uploadNightLights(const Camera3D& cam, Vector3 camFwd, float night, bool title,
                                 const World& world, const Traffic& traffic) {
    float k = smooth01(0.4f, 0.9f, night);
    if (k <= 0.01f || title) {
        setLamps(nullptr, 0);
        setCarLights(nullptr, nullptr, nullptr, 0);
        return;
    }
    LightFrustum fr = makeLightFrustum(cam, camFwd);
    auto& scratch = nightLightScratch;
    {
        scratch.clear();
        const float endIn = 160.f, end2 = endIn * endIn;
        if (lampGridW > 0 && lampGridH > 0) {
            int cx0 = (int)floorf((cam.position.x - lampGridX0) / LAMP_GRID_CELL);
            int cz0 = (int)floorf((cam.position.z - lampGridZ0) / LAMP_GRID_CELL);
            int x0 = std::max(0, cx0 - 1), x1 = std::min(lampGridW - 1, cx0 + 1);
            int z0 = std::max(0, cz0 - 1), z1 = std::min(lampGridH - 1, cz0 + 1);
            for (int cz = z0; cz <= z1; cz++) {
                for (int cx = x0; cx <= x1; cx++) {
                    int cell = cz * lampGridW + cx;
                    for (int t = lampGridOff[cell], te = lampGridOff[cell + 1]; t < te; t++) {
                        int i = lampGridIdx[t];
                        float d2;
                        if (testLightFrustum(fr, world.lamps[i], LAMP_REACH, end2, d2))
                            scratch.push_back({d2, i});
                    }
                }
            }
        }
        float full, end;
        int m = trimNearest(scratch, MAXLAMPS, 120.f, endIn, full, end);
        Vector4 lamps[MAXLAMPS];
        for (int i = 0; i < m; i++) {
            const Vector3& l = world.lamps[scratch[i].second];
            lamps[i] = {l.x, l.y, l.z, 2.f * k * (1.f - smooth01(full, end, sqrtf(scratch[i].first)))};
        }
        setLamps(lamps, m);
    }
    {
        scratch.clear();
        const float endIn = 105.f, end2 = endIn * endIn;
        if (traffic.carHashReady && !traffic.carHead.empty()) {
            int cx0 = (int)floorf(cam.position.x / CAR_HASH_CELL);
            int cz0 = (int)floorf(cam.position.z / CAR_HASH_CELL);
            for (int dz = -3; dz <= 3; dz++) {
                for (int dx = -3; dx <= 3; dx++) {
                    uint32_t key = trafficCellKey(cx0 + dx, cz0 + dz);
                    for (int i = traffic.carHead[carHashBucket(cx0 + dx, cz0 + dz)]; i >= 0; i = traffic.carNext[i]) {
                        if (traffic.carCellKey[i] != key) continue;
                        const Car& c = traffic.cars[i];
                        if (!c.placed || c.type == CT_PEDALBUS) continue;
                        float d2;
                        if (testLightFrustum(fr, c.pos, 28.f, end2, d2))
                            scratch.push_back({d2, i});
                    }
                }
            }
        } else {
            for (int i = 0; i < (int)traffic.cars.size(); i++) {
                const Car& c = traffic.cars[i];
                if (!c.placed || c.type == CT_PEDALBUS) continue;
                float d2;
                if (testLightFrustum(fr, c.pos, 28.f, end2, d2))
                    scratch.push_back({d2, i});
            }
        }
        float full, end;
        int nc = trimNearest(scratch, MAXCARLIGHTS, 70.f, endIn, full, end);
        Vector4 hPos[MAXCARLIGHTS], hDir[MAXCARLIGHTS], tPos[MAXCARLIGHTS];
        for (int i = 0; i < nc; i++) {
            const Car& c = traffic.cars[scratch[i].second];
            float fade = k * (1.f - smooth01(full, end, sqrtf(scratch[i].first)));
            float cy = cosf(c.yaw), sy = sinf(c.yaw), cp = cosf(c.pitch), sp = sinf(c.pitch);
            float cr = cosf(c.roll), sr = sinf(c.roll);
            Vector3 fwd = {cy * cp, sp, sy * cp};
            Vector3 up = {-cy * sp * cr - sy * sr, cp * cr, -sy * sp * cr + cy * sr};
            float hl = carModel(c.type).halfLen;
            float ly = (c.type == CT_BUS || c.type == CT_CABLECAR || c.type == CT_STREETCAR || c.type == CT_LRV) ? 1.05f : 0.76f;
            hPos[i] = {c.pos.x + fwd.x * hl + up.x * ly, c.pos.y + fwd.y * hl + up.y * ly, c.pos.z + fwd.z * hl + up.z * ly, fade * 1.55f};
            hDir[i] = {fwd.x, fwd.y, fwd.z, 0.f};
            tPos[i] = {c.pos.x - fwd.x * hl + up.x * ly, c.pos.y - fwd.y * hl + up.y * ly, c.pos.z - fwd.z * hl + up.z * ly, fade * (.35f + c.brakeLight)};
        }
        setCarLights(hPos, hDir, tPos, nc);
    }
}
