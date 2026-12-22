// Exercise the actual GLSL variants without a window or a running game.
#define GL_SILENCE_DEPRECATION
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include "../src/shader_prefix.h"
#include "../src/shaders_city.h"
#include "../src/shaders_post.h"
#include <cstdio>

static bool check(const char* name, const std::string& vs, const std::string& fs) {
    GLuint program = glCreateProgram();
    bool ok = true;
    for (GLenum stage : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        GLuint shader = glCreateShader(stage);
        const char* source = (stage == GL_VERTEX_SHADER ? vs : fs).c_str();
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        GLint compiled;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (!compiled) {
            char log[8192] = {};
            glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
            fprintf(stderr, "%s %s: %s\n", name, stage == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
            ok = false;
        }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    if (ok) {
        glLinkProgram(program);
        GLint linked;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            char log[8192] = {};
            glGetProgramInfoLog(program, sizeof(log), nullptr, log);
            fprintf(stderr, "%s link: %s\n", name, log);
            ok = false;
        }
    }
    glDeleteProgram(program);
    return ok;
}

int main() {
    CGLPixelFormatAttribute attrs[] = {kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
                                       kCGLPFAAllowOfflineRenderers, (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj pix;
    GLint count;
    CGLContextObj ctx;
    if (CGLChoosePixelFormat(attrs, &pix, &count) || !count) return 1;
    auto err = CGLCreateContext(pix, nullptr, &ctx);
    CGLReleasePixelFormat(pix);
    if (err || CGLSetCurrentContext(ctx)) return 1;
    printf("Testing on %s\n", glGetString(GL_RENDERER));
    bool ok = true;
    for (int variant = 0; variant < 4; ++variant) {
        auto head = cityShaderPrefix(variant & 1, variant & 2);
        const char* names[] = {"city", "far city", "sign", "far sign"};
        ok &= check(names[variant], head + CITY_VS, head + CITY_FS_COMMON + CITY_FS_MATERIALS + CITY_FS_MAIN);
        if (variant < 2) {
            auto seaHead = cityShaderPrefix(variant & 1, false, true);
            ok &= check("sea", seaHead + CITY_VS, seaHead + CITY_FS_COMMON + CITY_FS_MATERIALS + SEA_FS_MAIN);
        }
    }
    {
        auto dayHead = cityShaderPrefix(false, false, false, false, true);
        ok &= check("city day", dayHead + CITY_VS, dayHead + CITY_FS_COMMON + CITY_FS_MATERIALS + CITY_FS_MAIN);
        auto nightHead = cityShaderPrefix(false, false, false, true, false);
        ok &= check("city night", nightHead + CITY_VS, nightHead + CITY_FS_COMMON + CITY_FS_MATERIALS + CITY_FS_MAIN);
        auto farDayHead = cityShaderPrefix(true, false, false, false, true);
        ok &= check("far city day", farDayHead + CITY_VS, farDayHead + CITY_FS_COMMON + CITY_FS_MATERIALS + CITY_FS_MAIN);
        auto farNightHead = cityShaderPrefix(true, false, false, true, false);
        ok &= check("far city night", farNightHead + CITY_VS, farNightHead + CITY_FS_COMMON + CITY_FS_MATERIALS + CITY_FS_MAIN);
    }
    ok &= check("depth", DEPTH_VS, DEPTH_FS);
    ok &= check("effects", FX_VS, FX_FS);
    ok &= check("rain", RAIN_VS, FX_FS);
    ok &= check("sky", SKY_VS, std::string("#version 330\n#define USE_CLOUD_TEX 0\n") + SKY_FS);
    ok &= check("sky fast", SKY_VS, std::string("#version 330\n#define USE_CLOUD_TEX 1\n") + SKY_FS);
    ok &= check("cloud", SKY_VS, CLOUD_FS);
    ok &= check("depthLin", SKY_VS, DEPTH_LIN_FS);
    ok &= check("upscale", UPSCALE_VS, UPSCALE_FS);
    // Match the varying interface of raylib's default fullscreen vertex shader.
    const char* quad = R"(#version 330
        in vec3 vertexPosition;
        in vec2 vertexTexCoord;
        out vec2 fragTexCoord;
        void main() { fragTexCoord = vertexTexCoord; gl_Position = vec4(vertexPosition, 1.0); }
    )";
    ok &= check("extract", quad, EXTRACT_FS);
    ok &= check("downsample", quad, BLOOM_DOWN_FS);
    ok &= check("upsample", quad, BLOOM_UP_FS);
    ok &= check("sun shafts", quad, SUN_SHAFTS_FS);
    ok &= check("post", quad, POST_FS);
    ok &= check("SSAO", quad, SSAO_FS);
    ok &= check("AO blur", quad, AOBLUR_FS);
    CGLSetCurrentContext(nullptr);
    CGLReleaseContext(ctx);
    if (ok) puts("All 25 shader programs compiled and linked.");
    return ok ? 0 : 1;
}
