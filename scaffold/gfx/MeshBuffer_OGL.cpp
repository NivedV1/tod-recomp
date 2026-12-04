#include "MeshBuffer_OGL.h"

MeshBuffer_OGL::MeshBuffer_OGL()
    : m_VertexBuffer(0), m_IndexBuffer(0), m_IndexCount(0) {}

MeshBuffer_OGL::~MeshBuffer_OGL()
{
    Destroy();
}

bool MeshBuffer_OGL::Upload(const float* vertices, std::size_t vertexBytes,
                            const unsigned short* indices, std::size_t indexCount)
{
    if (!vertices || !vertexBytes || !indices || !indexCount)
        return false;

    Destroy();
    glGenBuffers(1, &m_VertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, m_VertexBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertexBytes), vertices, GL_STATIC_DRAW);

    glGenBuffers(1, &m_IndexBuffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_IndexBuffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(indexCount * sizeof(unsigned short)),
                 indices, GL_STATIC_DRAW);

    m_IndexCount = indexCount;
    return true;
}

void MeshBuffer_OGL::Draw() const
{
    if (!m_VertexBuffer || !m_IndexCount)
        return;

    glBindBuffer(GL_ARRAY_BUFFER, m_VertexBuffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_IndexBuffer);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(3, GL_FLOAT, 5 * sizeof(float), nullptr);
    glTexCoordPointer(2, GL_FLOAT, 5 * sizeof(float),
                      reinterpret_cast<void*>(3 * sizeof(float)));
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(m_IndexCount), GL_UNSIGNED_SHORT, nullptr);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
}

void MeshBuffer_OGL::Destroy()
{
    if (m_VertexBuffer)
        glDeleteBuffers(1, &m_VertexBuffer);
    if (m_IndexBuffer)
        glDeleteBuffers(1, &m_IndexBuffer);
    m_VertexBuffer = m_IndexBuffer = 0;
    m_IndexCount = 0;
}
