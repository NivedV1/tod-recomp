#version 450
// Fixed-function D3D9 draw vertex shader for the Vulkan backend.
// Mirrors kGlDrawVertexSource in compat/src/render_backend.cpp.
//
// Inputs match CompatGpuVertex (stride 60 bytes):
//   location 0: position   (offset  0)
//   location 1: diffuse    (offset 12)
//   location 2: specular   (offset 28)
//   location 3: texcoord 0 (offset 44)
//   location 4: texcoord 1 (offset 52)
// Outputs match the fragment shader inputs:
//   location 0: diffuse, 1: specular, 2: texcoord 0, 3: texcoord 1
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aDiffuse;
layout(location = 2) in vec4 aSpecular;
layout(location = 3) in vec2 aTex0;
layout(location = 4) in vec2 aTex1;

// std140 layout must match VkDrawUniforms in render_backend.cpp.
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
    int uColorArg00;        // offset 180
    int uAlphaArg00;        // offset 184
    int uColorArg01;        // offset 188
    int uAlphaArg01;        // offset 192
};

layout(location = 0) out vec4 vDiffuse;
layout(location = 1) out vec4 vSpecular;
layout(location = 2) out vec2 vTex0;
layout(location = 3) out vec2 vTex1;

void main()
{
    vDiffuse = aDiffuse;
    vSpecular = aSpecular;
    vTex0 = aTex0;
    vTex1 = aTex1;
    if (uPretransformed != 0)
    {
        // Vulkan NDC has y pointing down like D3D screen coordinates and
        // depth already in [0, 1], so only the position needs scaling.
        vec2 ndc = vec2(aPos.x / uTargetSize.x * 2.0 - 1.0,
                         aPos.y / uTargetSize.y * 2.0 - 1.0);
        const float z = aPos.z * (uMaxZ - uMinZ) + uMinZ;
        gl_Position = vec4(ndc, z, 1.0);
    }
    else
    {
        // D3D clip-space y points up while Vulkan NDC y points down; flip Y.
        // D3D depth is already in Vulkan's [0, 1] range (no remap needed).
        vec4 clip = uWVP * vec4(aPos, 1.0);
        const float z = clip.z * (uMaxZ - uMinZ) + clip.w * uMinZ;
        gl_Position = vec4(clip.x, -clip.y, z, clip.w);
    }
}
