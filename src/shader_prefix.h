#pragma once
#include "render.h"
#include <string>

// Shared by the game and the offline shader link test.
inline std::string cityShaderPrefix(bool far, bool sign, bool sea = false, bool hasNightWet = true, bool hasShadows = true) {
    std::string head = std::string("#version 330\n#define FAR ") + (far ? "1" : "0") + "\n#define SIGN " + (sign ? "1" : "0") +
                       "\n#define SEA_SHADER " + (sea ? "1" : "0") +
                       "\n#define HAS_NIGHT_WET " + (hasNightWet ? "1" : "0") +
                       "\n#define HAS_SHADOWS " + (hasShadows ? "1" : "0") +
                       "\n#define MAXLAMPS " + std::to_string(Renderer::MAXLAMPS) + "\n#define LAMP_REACH " + std::to_string(Renderer::LAMP_REACH) +
                       "\n#define MAXCARLIGHTS " + std::to_string(Renderer::MAXCARLIGHTS) +
                       "\n#define MAT_STRIDE " + std::to_string(MAT_STRIDE) + ".0\n#define MAT_MAX_ID " + std::to_string(MAT_MAX_ID) + "\n";
#define MAT_GLSL_DEFINE(name, id) head += "#define MAT_" #name " " #id "\n";
    MAT_CODE_LIST(MAT_GLSL_DEFINE)
#undef MAT_GLSL_DEFINE
    return head;
}
