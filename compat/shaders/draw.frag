#version 450
// Fixed-function D3D9 draw fragment shader for the Vulkan backend.
// Mirrors kGlDrawFragmentSource in compat/src/render_backend.cpp: two texture
// stages with D3D argument sources, complement, alpha-replicate, colour/alpha
// combine ops, diffuse/specular modulation, texture factor, alpha test.
layout(set = 0, binding = 0) uniform sampler2D uTex0;
layout(set = 0, binding = 1) uniform sampler2D uTex1;
layout(set = 0, binding = 2, std140) uniform DrawUniforms
{
    mat4 uWVP;              // offset   0
    vec2 uTargetSize;      // offset  64
    int uPretransformed;   // offset  72
    int uHasTex0;          // offset  76
    int uHasTex1;          // offset  80
    int uStageCount;       // offset  84
    int uCoord0;           // offset  88
    int uColorOp0;         // offset  92
    int uColorArg10;       // offset  96
    int uColorArg20;       // offset 100
    int uAlphaOp0;         // offset 104
    int uAlphaArg10;       // offset 108
    int uAlphaArg20;       // offset 112
    int uCoord1;           // offset 116
    int uColorOp1;         // offset 120
    int uColorArg11;       // offset 124
    int uColorArg21;       // offset 128
    int uAlphaOp1;         // offset 132
    int uAlphaArg11;       // offset 136
    int uAlphaArg21;       // offset 140
    vec4 uTFactor;          // offset 144
    int uAlphaTest;         // offset 160
    float uAlphaRef;        // offset 164
    int uAlphaFunc;         // offset 168
    float uMinZ;            // offset 172
    float uMaxZ;            // offset 176
    int uColorArg00;       // offset 180
    int uAlphaArg00;       // offset 184
    int uColorArg01;       // offset 188
    int uAlphaArg01;       // offset 192
};

layout(location = 0) in vec4 vDiffuse;
layout(location = 1) in vec4 vSpecular;
layout(location = 2) in vec2 vTex0;
layout(location = 3) in vec2 vTex1;

layout(location = 0) out vec4 outColor;

vec4 getArg(int code, vec4 diffuse, vec4 specular, vec4 texel,
             vec4 tfactor, vec4 current) {
    int src = code - (code / 16) * 16;
    int complement = code / 16 - (code / 32) * 2;
    int alphaRep = code / 32 - (code / 64) * 2;
    vec4 v = current;
    if (src == 0) v = diffuse;
    else if (src == 1) v = current;
    else if (src == 2) v = texel;
    else if (src == 3) v = tfactor;
    else if (src == 4) v = specular;
    if (complement != 0) v = vec4(1.0) - v;
    if (alphaRep != 0) v = vec4(v.a);
    return v;
}
vec3 combineColor(int op, vec4 a0, vec4 a1, vec4 a2, vec4 diffuse,
                   vec4 texel, vec4 current, vec4 tfactor) {
    vec3 x = a1.rgb;
    vec3 y = a2.rgb;
    vec3 z = a0.rgb;
    vec3 v = x * y;
    if (op == 2) v = x;
    else if (op == 3) v = y;
    else if (op == 4) v = x * y;
    else if (op == 5) v = 2.0 * x * y;
    else if (op == 6) v = 4.0 * x * y;
    else if (op == 7) v = x + y;
    else if (op == 8) v = x + y - 0.5;
    else if (op == 9) v = 2.0 * (x + y - 0.5);
    else if (op == 10) v = x - y;
    else if (op == 11) v = x + y - x * y;
    else if (op == 12) v = x + (y - x) * diffuse.a;
    else if (op == 13) v = x + (y - x) * texel.a;
    else if (op == 14) v = x + (y - x) * tfactor.a;
    else if (op == 15) v = x + y * (1.0 - texel.a);
    else if (op == 16) v = x + (y - x) * current.a;
    else if (op == 17) v = x * texel.a;
    else if (op == 18) v = x + a1.a * y;
    else if (op == 19) v = x * y + a1.a;
    else if (op == 20) v = x + (1.0 - a1.a) * y;
    else if (op == 21) v = (1.0 - x) * y + a1.a;
    else if (op == 24) v = vec3(dot(a1.rgb - 0.5, a2.rgb - 0.5) * 4.0);
    else if (op == 25) v = z + x * y;
    else if (op == 26) v = z * x + (1.0 - z) * y;
    return v;
}
float combineAlpha(int op, float a0, float a1, float a2, float dA, float tA,
                    float cA, float fA) {
    float v = a1 * a2;
    if (op == 2) v = a1;
    else if (op == 3) v = a2;
    else if (op == 4) v = a1 * a2;
    else if (op == 5) v = 2.0 * a1 * a2;
    else if (op == 6) v = 4.0 * a1 * a2;
    else if (op == 7) v = a1 + a2;
    else if (op == 8) v = a1 + a2 - 0.5;
    else if (op == 9) v = 2.0 * (a1 + a2 - 0.5);
    else if (op == 10) v = a1 - a2;
    else if (op == 11) v = a1 + a2 - a1 * a2;
    else if (op == 12) v = a1 + (a2 - a1) * dA;
    else if (op == 13) v = a1 + (a2 - a1) * tA;
    else if (op == 14) v = a1 + (a2 - a1) * fA;
    else if (op == 15) v = a1 + a2 * (1.0 - tA);
    else if (op == 16) v = a1 + (a2 - a1) * cA;
    else if (op == 17) v = a1 * tA;
    else if (op == 25) v = a0 + a1 * a2;
    else if (op == 26) v = a0 * a1 + (1.0 - a0) * a2;
    return v;
}
bool compareFunc(int func, float value, float reference) {
    if (func == 1) return false;
    if (func == 2) return value < reference;
    if (func == 3) return value == reference;
    if (func == 4) return value <= reference;
    if (func == 5) return value > reference;
    if (func == 6) return value != reference;
    if (func == 7) return value >= reference;
    return true;
}
void main() {
    vec4 diffuse = vDiffuse;
    vec4 specular = vSpecular;
    vec4 current = diffuse;
    vec4 tex0 = vec4(1.0);
    vec4 tex1 = vec4(1.0);
    if (uHasTex0 != 0) {
        vec2 uv = (uCoord0 == 0) ? vTex0 : vTex1;
        tex0 = texture(uTex0, uv);
    }
    if (uHasTex1 != 0) {
        vec2 uv = (uCoord1 == 0) ? vTex0 : vTex1;
        tex1 = texture(uTex1, uv);
    }
    if (uStageCount > 0) {
        vec4 a0 = getArg(uColorArg00, diffuse, specular, tex0,
                         uTFactor, current);
        vec4 a1 = getArg(uColorArg10, diffuse, specular, tex0,
                         uTFactor, current);
        vec4 a2 = getArg(uColorArg20, diffuse, specular, tex0,
                         uTFactor, current);
        vec3 color = combineColor(uColorOp0, a0, a1, a2, diffuse, tex0,
                                   current, uTFactor);
        float alpha = current.a;
        if (uAlphaOp0 != 0 && uAlphaOp0 != 1) {
            vec4 aa0 = getArg(uAlphaArg00, diffuse, specular, tex0,
                              uTFactor, current);
            vec4 aa1 = getArg(uAlphaArg10, diffuse, specular, tex0,
                              uTFactor, current);
            vec4 aa2 = getArg(uAlphaArg20, diffuse, specular, tex0,
                              uTFactor, current);
            alpha = combineAlpha(uAlphaOp0, aa0.a, aa1.a, aa2.a, diffuse.a,
                                  tex0.a, current.a, uTFactor.a);
        }
        current = vec4(color, alpha);
    }
    if (uStageCount > 1) {
        vec4 b0 = getArg(uColorArg01, diffuse, specular, tex1,
                         uTFactor, current);
        vec4 b1 = getArg(uColorArg11, diffuse, specular, tex1,
                         uTFactor, current);
        vec4 b2 = getArg(uColorArg21, diffuse, specular, tex1,
                         uTFactor, current);
        vec3 color = combineColor(uColorOp1, b0, b1, b2, diffuse, tex1,
                                   current, uTFactor);
        float alpha = current.a;
        if (uAlphaOp1 != 0 && uAlphaOp1 != 1) {
            vec4 ba0 = getArg(uAlphaArg01, diffuse, specular, tex1,
                              uTFactor, current);
            vec4 ba1 = getArg(uAlphaArg11, diffuse, specular, tex1,
                              uTFactor, current);
            vec4 ba2 = getArg(uAlphaArg21, diffuse, specular, tex1,
                              uTFactor, current);
            alpha = combineAlpha(uAlphaOp1, ba0.a, ba1.a, ba2.a, diffuse.a,
                                  tex1.a, current.a, uTFactor.a);
        }
        current = vec4(color, alpha);
    }
    current = clamp(current, 0.0, 1.0);
    if (uAlphaTest != 0 &&
        !compareFunc(uAlphaFunc, current.a * 255.0, uAlphaRef))
        discard;
    outColor = current;
}
