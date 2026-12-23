#pragma once
#include <cstdint>

// Pure CPU implementation of the Direct3D 9 fixed-function texture-stage
// cascade shared by the software rasterizer and the combiner tests. The GLSL
// shader in compat/src/render_backend.cpp and compat/shaders/draw.frag mirror
// these operations.

inline void TextureCombinerGetArg(const uint32_t arg, const float* diffuse,
                                   const float* specular, const float* texture,
                                   const float* tfactor, const float* current,
                                   float* out)
{
    const float* src = current;
    switch (arg & 0x0Fu)
    {
    case 0: src = diffuse; break;   // D3DTA_DIFFUSE
    case 1: src = current; break;   // D3DTA_CURRENT
    case 2: src = texture; break;   // D3DTA_TEXTURE
    case 3: src = tfactor; break;   // D3DTA_TFACTOR
    case 4: src = specular; break;  // D3DTA_SPECULAR
    default: src = current; break;
    }
    for (int i = 0; i < 4; ++i)
        out[i] = src[i];
    if (arg & 0x10u) // D3DTA_COMPLEMENT
    {
        for (int i = 0; i < 4; ++i)
            out[i] = 1.0f - out[i];
    }
    if (arg & 0x20u) // D3DTA_ALPHAREPLICATE
    {
        out[0] = out[1] = out[2] = out[3];
    }
}

inline void TextureCombinerCombineColor(
    const uint32_t op, const float* a0, const float* a1, const float* a2,
    const float* diffuse, const float* texture, const float* current,
    const float* tfactor, float* out)
{
    for (int i = 0; i < 3; ++i)
    {
        const float z = a0[i];
        const float x = a1[i];
        const float y = a2[i];
        float value = x * y;
        switch (op)
        {
        case 2: value = x; break;                    // SELECTARG1
        case 3: value = y; break;                    // SELECTARG2
        case 4: value = x * y; break;                // MODULATE
        case 5: value = 2.0f * x * y; break;         // MODULATE2X
        case 6: value = 4.0f * x * y; break;         // MODULATE4X
        case 7: value = x + y; break;                // ADD
        case 8: value = x + y - 0.5f; break;         // ADDSIGNED
        case 9: value = 2.0f * (x + y - 0.5f); break; // ADDSIGNED2X
        case 10: value = x - y; break;               // SUBTRACT
        case 11: value = x + y - x * y; break;       // ADDSMOOTH
        case 12: value = x + (y - x) * diffuse[3]; break; // BLENDDIFFUSEALPHA
        case 13: value = x + (y - x) * texture[3]; break; // BLENDTEXTUREALPHA
        case 14: value = x + (y - x) * tfactor[3]; break; // BLENDFACTORALPHA
        case 15: value = x + y * (1.0f - texture[3]); break; // BLENDTEXTUREALPHAPM
        case 16: value = x + (y - x) * current[3]; break; // BLENDCURRENTALPHA
        case 17: value = x * texture[3]; break;      // PREMODULATE
        case 18: value = x + a1[3] * y; break;       // MODULATEALPHA_ADDCOLOR
        case 19: value = x * y + a1[3]; break;       // MODULATECOLOR_ADDALPHA
        case 20: value = x + (1.0f - a1[3]) * y; break; // MODULATEINVALPHA_ADDCOLOR
        case 21: value = (1.0f - x) * y + a1[3]; break; // MODULATEINVCOLOR_ADDALPHA
        case 25: value = z + x * y; break;           // MULTIPLYADD
        case 26: value = z * x + (1.0f - z) * y; break; // LERP
        default: value = x * y; break;
        }
        out[i] = value;
    }
    if (op == 24) // DOTPRODUCT3 replicates the scalar result.
    {
        float dot = 0.0f;
        for (int i = 0; i < 3; ++i)
            dot += (a1[i] - 0.5f) * (a2[i] - 0.5f);
        dot *= 4.0f;
        out[0] = out[1] = out[2] = dot;
    }
}

inline float TextureCombinerCombineAlpha(
    const uint32_t op, const float a0, const float a1, const float a2,
    const float diffuseAlpha, const float textureAlpha,
    const float currentAlpha, const float tfactorAlpha)
{
    switch (op)
    {
    case 2: return a1;                                  // SELECTARG1
    case 3: return a2;                                  // SELECTARG2
    case 4: return a1 * a2;                             // MODULATE
    case 5: return 2.0f * a1 * a2;                      // MODULATE2X
    case 6: return 4.0f * a1 * a2;                      // MODULATE4X
    case 7: return a1 + a2;                             // ADD
    case 8: return a1 + a2 - 0.5f;                      // ADDSIGNED
    case 9: return 2.0f * (a1 + a2 - 0.5f);             // ADDSIGNED2X
    case 10: return a1 - a2;                            // SUBTRACT
    case 11: return a1 + a2 - a1 * a2;                  // ADDSMOOTH
    case 12: return a1 + (a2 - a1) * diffuseAlpha;      // BLENDDIFFUSEALPHA
    case 13: return a1 + (a2 - a1) * textureAlpha;      // BLENDTEXTUREALPHA
    case 14: return a1 + (a2 - a1) * tfactorAlpha;      // BLENDFACTORALPHA
    case 15: return a1 + a2 * (1.0f - textureAlpha);    // BLENDTEXTUREALPHAPM
    case 16: return a1 + (a2 - a1) * currentAlpha;      // BLENDCURRENTALPHA
    case 17: return a1 * textureAlpha;                  // PREMODULATE
    case 25: return a0 + a1 * a2;                       // MULTIPLYADD
    case 26: return a0 * a1 + (1.0f - a0) * a2;         // LERP
    default: return a1 * a2;
    }
}
