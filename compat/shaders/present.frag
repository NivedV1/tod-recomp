#version 450
// Fullscreen/overlay quad fragment shader for the Vulkan present path.
layout(set = 0, binding = 0) uniform sampler2D uTex;
layout(location = 0) in vec2 vTex;
layout(location = 0) out vec4 outColor;

void main()
{
    outColor = texture(uTex, vTex);
}
