#include "Video_Linux.h"

Video_Linux::Video_Linux()
    : m_Format(nullptr), m_Codec(nullptr), m_Frame(nullptr), m_Packet(nullptr),
      m_Sws(nullptr), m_StreamIndex(-1), m_Width(0), m_Height(0) {}

Video_Linux::~Video_Linux()
{
    Close();
}

bool Video_Linux::Open(const char* path)
{
    Close();
    if (!path)
        return false;

    if (avformat_open_input(&m_Format, path, nullptr, nullptr) < 0)
        return false;
    if (avformat_find_stream_info(m_Format, nullptr) < 0)
        return false;

    const AVCodec* codec = nullptr;
    m_StreamIndex = av_find_best_stream(m_Format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (m_StreamIndex < 0 || !codec)
        return false;

    m_Codec = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(m_Codec, m_Format->streams[m_StreamIndex]->codecpar);
    if (avcodec_open2(m_Codec, codec, nullptr) < 0)
        return false;

    m_Frame = av_frame_alloc();
    m_Packet = av_packet_alloc();
    m_Width = m_Codec->width;
    m_Height = m_Codec->height;
    return m_Width > 0 && m_Height > 0;
}

bool Video_Linux::NextFrame()
{
    if (!m_Format || !m_Codec || !m_Frame || !m_Packet)
        return false;

    while (av_read_frame(m_Format, m_Packet) >= 0)
    {
        if (m_Packet->stream_index != m_StreamIndex)
        {
            av_packet_unref(m_Packet);
            continue;
        }

        int result = avcodec_send_packet(m_Codec, m_Packet);
        av_packet_unref(m_Packet);
        if (result < 0)
            continue;

        result = avcodec_receive_frame(m_Codec, m_Frame);
        if (result == 0)
            return true;
    }
    return false;
}

bool Video_Linux::ToRGBA(std::vector<uint8_t>& out)
{
    if (!m_Frame || !m_Frame->data[0] || !m_Width || !m_Height)
        return false;

    m_Sws = sws_getCachedContext(m_Sws, m_Width, m_Height,
                                 static_cast<AVPixelFormat>(m_Frame->format),
                                 m_Width, m_Height, AV_PIX_FMT_RGBA,
                                 SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!m_Sws)
        return false;

    out.resize(static_cast<std::size_t>(m_Width) * m_Height * 4);
    uint8_t* destination[] = { out.data() };
    int destinationStride[] = { m_Width * 4 };
    sws_scale(m_Sws, m_Frame->data, m_Frame->linesize, 0, m_Height,
              destination, destinationStride);
    return true;
}

void Video_Linux::Close()
{
    if (m_Sws) { sws_freeContext(m_Sws); m_Sws = nullptr; }
    if (m_Packet) { av_packet_free(&m_Packet); m_Packet = nullptr; }
    if (m_Frame) { av_frame_free(&m_Frame); m_Frame = nullptr; }
    if (m_Codec) { avcodec_free_context(&m_Codec); m_Codec = nullptr; }
    if (m_Format) { avformat_close_input(&m_Format); m_Format = nullptr; }
    m_StreamIndex = -1;
    m_Width = m_Height = 0;
}
