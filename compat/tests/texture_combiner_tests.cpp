#include "texture_combiner.h"

#include <cmath>
#include <cstdio>

namespace
{
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }

    bool near(const float a, const float b)
    {
        return std::fabs(a - b) < 0.0001f;
    }

    bool near3(const float* v, const float r, const float g, const float b)
    {
        return near(v[0], r) && near(v[1], g) && near(v[2], b);
    }
}

int main()
{
    const float diffuse[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    const float specular[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    const float tfactor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    const float texture[4] = { 0.25f, 0.5f, 0.125f, 1.0f };
    const float current[4] = { 0.8f, 0.4f, 0.2f, 1.0f };

    float arg0[4];
    float arg1[4];
    float arg2[4];
    float out[3];

    // The pickup/environment-map setup observed in the game: stage 0 maps the
    // base texture; stage 1 is MULTIPLYADD with ARG0=CURRENT, ARG1=TEXTURE,
    // ARG2=TFACTOR (white). Result must add the environment map on top of the
    // base instead of replacing it with the dark environment texture.
    TextureCombinerGetArg(1, diffuse, specular, texture, tfactor, current, arg0);
    TextureCombinerGetArg(2, diffuse, specular, texture, tfactor, current, arg1);
    TextureCombinerGetArg(3, diffuse, specular, texture, tfactor, current, arg2);
    check(near(arg0[0], 0.8f) && near(arg1[0], 0.25f) &&
              near(arg2[0], 1.0f),
          "MULTIPLYADD resolves CURRENT/TEXTURE/TFACTOR arguments");
    TextureCombinerCombineColor(25, arg0, arg1, arg2, diffuse, texture,
                                 current, tfactor, out);
    check(near3(out, 1.05f, 0.9f, 0.325f),
          "MULTIPLYADD = arg0 + arg1 * arg2");

    // With TFACTOR (0.5,0.5,0.5), the environment map is halved before being
    // added.
    const float half[4] = { 0.5f, 0.5f, 0.5f, 1.0f };
    TextureCombinerGetArg(3, diffuse, specular, texture, half, current, arg2);
    TextureCombinerCombineColor(25, arg0, arg1, arg2, diffuse, texture,
                                 current, half, out);
    check(near3(out, 0.925f, 0.65f, 0.2625f),
          "MULTIPLYADD uses TFACTOR argument");

    // LERP: arg0 * arg1 + (1 - arg0) * arg2.
    const float lerpArg0[4] = { 0.25f, 0.25f, 0.25f, 1.0f };
    const float lerpArg1[4] = { 0.8f, 0.8f, 0.8f, 1.0f };
    const float lerpArg2[4] = { 0.4f, 0.4f, 0.4f, 1.0f };
    TextureCombinerCombineColor(26, lerpArg0, lerpArg1, lerpArg2, diffuse,
                                 texture, current, tfactor, out);
    check(near3(out, 0.5f, 0.5f, 0.5f), "LERP interpolates arg1/arg2 by arg0");

    // ADDSMOOTH: x + y - x*y.
    TextureCombinerGetArg(2, diffuse, specular, lerpArg1, tfactor, current, arg1);
    TextureCombinerGetArg(2, diffuse, specular, lerpArg2, tfactor, current, arg2);
    TextureCombinerCombineColor(11, arg0, arg1, arg2, diffuse,
                                 lerpArg2, current, tfactor, out);
    check(near3(out, 0.88f, 0.88f, 0.88f), "ADDSMOOTH = arg1 + arg2 - arg1*arg2");

    // DOTPRODUCT3 replicates the signed dot product.
    TextureCombinerGetArg(2, diffuse, specular, lerpArg1, tfactor, current, arg1);
    TextureCombinerGetArg(2, diffuse, specular, lerpArg2, tfactor, current, arg2);
    TextureCombinerCombineColor(24, arg0, arg1, arg2, diffuse, texture,
                                 current, tfactor, out);
    check(near(out[0], -0.36f) && near3(out, out[0], out[0], out[0]),
          "DOTPRODUCT3 replicates the scalar result");

    // Alpha MULTIPLYADD.
    check(near(TextureCombinerCombineAlpha(25, 0.5f, 0.5f, 0.5f, 1.0f,
                                             1.0f, 1.0f, 1.0f),
                0.75f),
          "alpha MULTIPLYADD = a0 + a1 * a2");
    check(near(TextureCombinerCombineAlpha(26, 0.25f, 0.8f, 0.4f, 1.0f,
                                             1.0f, 1.0f, 1.0f),
                0.5f),
          "alpha LERP interpolates arg1/arg2 by arg0");

    // Complement and alpha-replicate modifiers.
    TextureCombinerGetArg(2 | 0x10, diffuse, specular, texture, tfactor,
                           current, arg1);
    check(near3(arg1, 0.75f, 0.5f, 0.875f), "COMPLEMENT inverts the argument");
    TextureCombinerGetArg(2 | 0x20, diffuse, specular, texture, tfactor,
                           current, arg1);
    check(near3(arg1, 1.0f, 1.0f, 1.0f), "ALPHAREPLICATE broadcasts alpha");

    if (failures)
        std::printf("%d texture combiner test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
