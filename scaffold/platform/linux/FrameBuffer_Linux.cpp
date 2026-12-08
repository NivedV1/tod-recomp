// Linux implementation of the FrameBuffer members that do not depend on the
// Direct3D executor. FrameBuffer::CmdCall and ExecuteRenderCommand live in
// GfxInternal_Engine_Linux.cpp because the Dx9 executor is not compiled.
#include "FrameBuffer.h"
#include "GfxInternal.h"

int FrameBuffer::_A08704[57] =
{
    0, 1, 0, 2, 1, 3, 1, 4, 1, 5, 0, 6, 2, 7, 0, 8, 1, 9,
    1, 10, 1, 11, 1, 12, 1, 13, 2, 14, 1, 15, 1, 16,
    1, 17, 1, 18, 1, 19, 2, 20, 2, 21, 1, 22, 1, 23,
    2, 24, 2, 25, 1, 26, 1, 27, 1, 2
};

FrameBuffer::FrameBuffer(unsigned int a1, unsigned char a2, unsigned int a3)
{
    MESSAGE_CLASS_CREATED(FrameBuffer);

    m_Flags.m_FlagBits._6 = a2;

    m_RenderBuffer[0] = { a1,   m_Flags.m_FlagBits._6 ? RENDERLIST : DEFAULT };
    m_RenderBuffer[1] = { 0,    m_Flags.m_FlagBits._6 ? RENDERLIST : DEFAULT };
    m_RenderBuffer[2] = { 0,    m_Flags.m_FlagBits._6 ? RENDERLIST : DEFAULT };

    m_Flags.m_FlagBits._0 = 0;
    m_Flags.m_FlagBits._3 = 0;
    m_Flags.m_Flags = m_Flags.m_Flags | a2 & 8 | ((a2 & 1) == 0);

    m_Flags.m_Flags = m_Flags.m_Flags ^ ((unsigned char)m_Flags.m_Flags ^ (unsigned char)(4 * (((a2 & 4) != 0) || ((m_Flags.m_Flags & 8) != 0)))) & 4;
    m_Flags.m_Flags = m_Flags.m_Flags & 0xFFFFFFCD | (2 * (((a2 & 2) != 0) || ((m_Flags.m_Flags & 4) == 0)));

    memset(&m_CommandsBits, NULL, sizeof(m_CommandsBits));
    field_54 = 0;
    field_58 = NULL;
}

FrameBuffer::~FrameBuffer()
{
    MESSAGE_CLASS_DESTROYED(FrameBuffer);

    if (m_RenderBuffer[2].m_ParamsArray != RenderList::Buffer)
        delete m_RenderBuffer[2].m_ParamsArray;

    if (m_RenderBuffer[1].m_ParamsArray != RenderList::Buffer)
        delete m_RenderBuffer[1].m_ParamsArray;

    if (m_RenderBuffer[0].m_ParamsArray != RenderList::Buffer)
        delete m_RenderBuffer[0].m_ParamsArray;
}

void FrameBuffer::_436040(const int a1, const float a2)
{
    field_54 = a2;
    field_58 = g_GfxInternal->_41F8F0(this, a1);
    m_Flags.m_FlagBits._5 = 1;
}

void FrameBuffer::_436BF0()
{
    // Source-derived from FrameBuffer::_436BF0 @0x436BF0: mark the buffer as
    // prepared for the current render pass. The original also reserves the
    // push/pop lists and propagates them, but those commands are not executed
    // by the Linux render list yet; push_back grows the lists on demand.
    m_Flags.m_FlagBits._4 = 1;
}

// Additional FrameBuffer members used by ported render code (SkyBox::Render).
// Same semantics as the D3D9 FrameBuffer.cpp implementations.
bool FrameBuffer::_436030()
{
    m_Flags.m_FlagBits._4 = 0;
    return true;
}

void FrameBuffer::_431510()
{
    m_Flags.m_FlagBits._4 = 1;
}

void FrameBuffer::UpdateMatrixAtIndex(const DirectX::XMMATRIX& mat, const unsigned int index)
{
    m_RenderBuffer[0].PushMatrix(mat, index);
}

void FrameBuffer::SubmitRenderFullscreenTextureCommand(Texture* tex)
{
    // Native @0x4320E0 queues one pointer argument. The Linux executor
    // (GfxInternal::ExecuteRenderBuffer) reads it back with cursor.Int().
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERFULLSCREENTEXTURE);
    m_RenderBuffer[0].push_back(reinterpret_cast<intptr_t>(tex));
}

void FrameBuffer::SubmitBeginTextCommand(const int textlen, const void* textprop, const Vector4f& textdimens)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_BEGINTEXT);
    m_RenderBuffer[0].push_back(textlen);
    m_RenderBuffer[0].push_back(reinterpret_cast<intptr_t>(textprop));
    m_RenderBuffer[0].push_back(textdimens.x);
    m_RenderBuffer[0].push_back(textdimens.y);
    m_RenderBuffer[0].push_back(textdimens.z);
    m_RenderBuffer[0].push_back(textdimens.a);
}

void FrameBuffer::SubmitRenderTextCommand(const Vector2f& topleft, const Vector2f& bottomleft,
                                          const Vector2f& topright, const Vector2f& bottomright,
                                          const bool a5)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERTEXT);
    m_RenderBuffer[0].push_back(topleft.x);
    m_RenderBuffer[0].push_back(topleft.y);
    m_RenderBuffer[0].push_back(bottomleft.x);
    m_RenderBuffer[0].push_back(bottomleft.y);
    m_RenderBuffer[0].push_back(topright.x);
    m_RenderBuffer[0].push_back(topright.y);
    m_RenderBuffer[0].push_back(bottomright.x);
    m_RenderBuffer[0].push_back(bottomright.y);
    m_RenderBuffer[0].push_back(a5 != false);
}

void FrameBuffer::SubmitRenderText2Command(const Vector2f& p1, const Vector2f& p2,
                                           const Vector2f& p3, const Vector2f& p4,
                                           const Vector2f& p5, const Vector2f& p6,
                                           const Vector2f& p7, const Vector2f& p8,
                                           const bool a9)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERTEXT2);
    const Vector2f* pts[8] = { &p1, &p2, &p3, &p4, &p5, &p6, &p7, &p8 };
    for (const Vector2f* point : pts)
    {
        m_RenderBuffer[0].push_back(point->x);
        m_RenderBuffer[0].push_back(point->y);
    }
    m_RenderBuffer[0].push_back(a9 != false);
}

void FrameBuffer::SubmitEndTextCommand()
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENDTEXT);
}

void FrameBuffer::SubmitBeginShadowCommand(Texture* tex)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_BEGINSHADOW);
    m_RenderBuffer[0].push_back(reinterpret_cast<intptr_t>(tex));
}

void FrameBuffer::SubmitRenderShadowCommand(const Vector4f& pos1, const Vector4f& pos2,
                                            const Vector4f& pos3, const Vector2f& uv1,
                                            const Vector2f& uv2, const Vector2f& uv3,
                                            const float rot1, const float rot2, const float rot3)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERSHADOW);
    const Vector4f* positions[3] = { &pos1, &pos2, &pos3 };
    for (const Vector4f* position : positions)
    {
        m_RenderBuffer[0].push_back(position->x);
        m_RenderBuffer[0].push_back(position->y);
        m_RenderBuffer[0].push_back(position->z);
    }
    const Vector2f* coords[3] = { &uv1, &uv2, &uv3 };
    for (const Vector2f* coord : coords)
    {
        m_RenderBuffer[0].push_back(coord->x);
        m_RenderBuffer[0].push_back(coord->y);
    }
    m_RenderBuffer[0].push_back(rot1);
    m_RenderBuffer[0].push_back(rot2);
    m_RenderBuffer[0].push_back(rot3);
}

void FrameBuffer::SubmitEndShadowCommand()
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENDSHADOW);
}

unsigned int FrameBuffer::SubmitSetModelMatrixCommand(const DirectX::XMMATRIX& mat)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETMODELMATRIX);
    const unsigned int ret = m_RenderBuffer[0].m_CurrentParamIndex;
    m_RenderBuffer[0].PushModelMatrix(mat);

    m_CommandsBits.ModelMatrix = _A08704[0] == 1;

    return ret;
}

void FrameBuffer::SubmitSetCurrentTextureCommand(const Texture* tex, const int stage)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETCURRENTTEXTURE);
    m_RenderBuffer[0].push_back(tex);
    m_RenderBuffer[0].push_back(stage);

    *(unsigned char*)&m_CommandsBits ^= (*(unsigned char*)&m_CommandsBits ^ (unsigned char)(2 * (_A08704[1] == 1))) & 2;
}

void FrameBuffer::SubmitRenderMeshBufferCommand(void* meshbuffer, const float opacity)
{
    SubmitSetOpacityCommand(opacity, nullptr);

    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERMESHBUFFER);
    m_RenderBuffer[0].push_back((int)meshbuffer);
}

// Emitters used by ported render code (Shadow::Render). Same command encoding
// as the D3D9 FrameBuffer.cpp; the executor is the Linux render list.
void FrameBuffer::SubmitEnableZWriteCommand(const bool zwrite)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLEZWRITE);
    m_RenderBuffer[0].push_back(zwrite);

    m_CommandsBits.ZWrite = _A08704[18] == 1;
}

void FrameBuffer::SubmitRenderMeshBufferCommand_1(const MeshBuffer_Dx9* mesh)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERMESHBUFFER);
    m_RenderBuffer[0].push_back(mesh);
}

void FrameBuffer::Reset()
{
    m_Flags.m_FlagBits._4 = 0;

    m_RenderBuffer[1].m_CurrentParamIndex = 0;
    m_RenderBuffer[1].m_PrevParamIndex = 0;

    m_RenderBuffer[0].m_CurrentParamIndex = 0;
    m_RenderBuffer[0].m_PrevParamIndex = 0;

    m_RenderBuffer[2].m_CurrentParamIndex = 0;
    m_RenderBuffer[2].m_PrevParamIndex = 0;

    memset(&m_CommandsBits, NULL, sizeof(m_CommandsBits));
    m_LightsList.clear();
}

void FrameBuffer::SubmitSetOpacityCommand(const float opacity, short* a2)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETOPACITY);

    if (a2)
        *a2 = m_RenderBuffer[0].m_CurrentParamIndex;

    m_RenderBuffer[0].push_back(opacity);

    m_CommandsBits.Opacity = _A08704[36] == 1;
}

void FrameBuffer::SubmitEnableAlphaTestCommand(const bool alphatest)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLEALPHATEST);
    m_RenderBuffer[0].push_back(alphatest != false);

    m_CommandsBits.EnableAlphaTest = _A08704[54] == 1;
}

void FrameBuffer::SubmitEnableLightingCommand(const bool lighting)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLELIGHTING);
    m_RenderBuffer[0].push_back(lighting != false);

    m_CommandsBits.EnableLighting = _A08704[12] == 1;
}

void FrameBuffer::SubmitEnableLightCommand(int* light, const bool enabled)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLELIGHT);
    m_RenderBuffer[0].push_back(reinterpret_cast<intptr_t>(light));
    m_RenderBuffer[0].push_back(enabled != false);
    m_LightsList.push_back(light);
}

void FrameBuffer::SubmitEnableEnvironmentMapCommand(const bool enabled)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLEENVIRONMENTMAP);
    m_RenderBuffer[0].push_back(enabled != false);
}

void FrameBuffer::SubmitSetEnvironmentMapCoefCommand(const float coeff)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETENVIRONMENTMAPCOEF);
    m_RenderBuffer[0].push_back(coeff);
}

void FrameBuffer::SubmitDrawNoiseCommand(Texture* tex, const float intensity, const int blendmode)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_DRAWNOISE);
    // Native ExecuteRenderCommand @0x434290 reads a texture pointer first;
    // the decompiled SubmitDrawNoiseCommand omitted it.
    m_RenderBuffer[0].push_back(reinterpret_cast<intptr_t>(tex));
    m_RenderBuffer[0].push_back(intensity);
    m_RenderBuffer[0].push_back(blendmode);
}

void FrameBuffer::SubmitDrawSaturationCommand(const float saturation)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_DRAWSATURATION);
    m_RenderBuffer[0].push_back(saturation);
}

void FrameBuffer::SubmitDrawBrightnessCommand(const float brightness)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_DRAWBRIGHTNESS);
    m_RenderBuffer[0].push_back(brightness);
}

void FrameBuffer::SubmitEnableAlphaChannelCommand(const bool alphachannel)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLEALPHACHANNEL);
    m_RenderBuffer[0].push_back(alphachannel != false);

    m_CommandsBits.AlphaChannel = _A08704[50] == 1;
}

void FrameBuffer::SubmitSetBlendModeCommand(const int blendmode)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETBLENDMODE);
    m_RenderBuffer[0].push_back(blendmode);

    m_CommandsBits.BlendMode = _A08704[34] == 1;
}

void FrameBuffer::SubmitSetCullModeCommand(const int cullmode)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETCULLMODE);
    m_RenderBuffer[0].push_back(cullmode);

    m_CommandsBits.CullMode = _A08704[32] == 1;
}

void FrameBuffer::SubmitSetZBiasCommand(const int zbias)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETZBIAS);
    m_RenderBuffer[0].push_back(zbias);

    m_CommandsBits.ZBias = _A08704[30] == 1;
}

void FrameBuffer::SubmitEnableZTestCommand(const bool ztest)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLEZTEST);
    m_RenderBuffer[0].push_back(ztest != false);

    m_CommandsBits.ZTest = _A08704[20] == 1;
}

void FrameBuffer::SubmitSetTextureAddressModeCommand(const int a1, const int a2)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETTEXTUREADDRESSMODE);
    m_RenderBuffer[0].push_back(a2);
    m_RenderBuffer[0].push_back(a1);

    m_CommandsBits.TextureAddressMode = _A08704[46] == 1;
}

void FrameBuffer::SubmitEnableMipMappingCommand(const bool mipmapping)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLEMIPMAPPING);
    m_RenderBuffer[0].push_back(mipmapping != false);

    m_CommandsBits.MipMapping = _A08704[44] == 1;
}

void FrameBuffer::SubmitRenderVertexBufferCommand(const void* vb, const int a2, const int a3)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERVERTEXBUFFER);
    m_RenderBuffer[0].push_back(vb);
    m_RenderBuffer[0].push_back(a2);
    m_RenderBuffer[0].push_back(a3);
}

void FrameBuffer::SubmitRenderTexturedQuad2D_1Command(const Texture* tex, const Vector2f& top, const Vector2f& bottom, const ColorRGB& clr)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERTEXTUREDQUAD2D_1);

    m_RenderBuffer[0].push_back(tex);

    m_RenderBuffer[0].push_back(top.x);
    m_RenderBuffer[0].push_back(top.y);

    m_RenderBuffer[0].push_back(bottom.x);
    m_RenderBuffer[0].push_back(bottom.y);

    m_RenderBuffer[0].push_back(clr.r);
    m_RenderBuffer[0].push_back(clr.g);
    m_RenderBuffer[0].push_back(clr.b);
    m_RenderBuffer[0].push_back(clr.a);
}

void FrameBuffer::SubmitRenderQuad2D_Command(const Vector2f& topleft, const Vector2f& bottomleft, const Vector2f& topright, const Vector2f& bottomright, const ColorRGB& clr)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERQUAD2D);

    m_RenderBuffer[0].push_back(topleft.x);
    m_RenderBuffer[0].push_back(topleft.y);

    m_RenderBuffer[0].push_back(bottomleft.x);
    m_RenderBuffer[0].push_back(bottomleft.y);

    m_RenderBuffer[0].push_back(topright.x);
    m_RenderBuffer[0].push_back(topright.y);

    m_RenderBuffer[0].push_back(bottomright.x);
    m_RenderBuffer[0].push_back(bottomright.y);

    m_RenderBuffer[0].push_back(clr.r);
    m_RenderBuffer[0].push_back(clr.g);
    m_RenderBuffer[0].push_back(clr.b);
    m_RenderBuffer[0].push_back(clr.a);
}

void FrameBuffer::SubmitRenderTexturedQuad2D_3Command(const Texture* tex, const Vector2f& topleft, const Vector2f& bottomleft, const Vector2f& topright, const Vector2f& bottomright, const Vector2f& a6, const Vector2f& a7, const Vector2f& a8, const Vector2f& a9, const ColorRGB& clr)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_RENDERTEXTUREDQUAD2D_3);

    m_RenderBuffer[0].push_back(tex);

    m_RenderBuffer[0].push_back(topleft.x);
    m_RenderBuffer[0].push_back(topleft.y);

    m_RenderBuffer[0].push_back(bottomleft.x);
    m_RenderBuffer[0].push_back(bottomleft.y);

    m_RenderBuffer[0].push_back(topright.x);
    m_RenderBuffer[0].push_back(topright.y);

    m_RenderBuffer[0].push_back(bottomright.x);
    m_RenderBuffer[0].push_back(bottomright.y);

    m_RenderBuffer[0].push_back(a6.x);
    m_RenderBuffer[0].push_back(a6.y);

    m_RenderBuffer[0].push_back(a7.x);
    m_RenderBuffer[0].push_back(a7.y);

    m_RenderBuffer[0].push_back(a8.x);
    m_RenderBuffer[0].push_back(a8.y);

    m_RenderBuffer[0].push_back(a9.x);
    m_RenderBuffer[0].push_back(a9.y);

    m_RenderBuffer[0].push_back(clr.r);
    m_RenderBuffer[0].push_back(clr.g);
    m_RenderBuffer[0].push_back(clr.b);
    m_RenderBuffer[0].push_back(clr.a);
}

void FrameBuffer::SubmitSetFogPropertiesCommand(const int fogtype, const ColorRGB& fogcolor, const float fogstart, const float fogend, const float fogdensity)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_SETFOGPROPERTIES);
    m_RenderBuffer[0].push_back(fogtype);
    m_RenderBuffer[0].push_back(fogcolor.r);
    m_RenderBuffer[0].push_back(fogcolor.g);
    m_RenderBuffer[0].push_back(fogcolor.b);
    m_RenderBuffer[0].push_back(fogcolor.a);
    m_RenderBuffer[0].push_back(fogstart);
    m_RenderBuffer[0].push_back(fogend);

    m_CommandsBits.FogProperties = _A08704[24] == 1;
}

void FrameBuffer::SubmitEnableFogCommand(const bool enabled)
{
    m_RenderBuffer[0].push_back(RenderList::RenderCommand::CMD_ENABLEFOG);
    m_RenderBuffer[0].push_back(enabled != false);

    m_CommandsBits.Fog = _A08704[22] == 1;
}
