#pragma once

#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <cstddef>

// VBO/IBO wrapper for the future MeshBuffer_Dx9 mapping. Meshes are uploaded
// as interleaved position (3 floats) + UV (2 floats) vertices.
class MeshBuffer_OGL
{
public:
    MeshBuffer_OGL();
    ~MeshBuffer_OGL();

    bool Upload(const float* vertices, std::size_t vertexBytes,
                const unsigned short* indices, std::size_t indexCount);
    void Draw() const;
    void Destroy();

    std::size_t IndexCount() const { return m_IndexCount; }

private:
    GLuint      m_VertexBuffer;
    GLuint      m_IndexBuffer;
    std::size_t m_IndexCount;
};
