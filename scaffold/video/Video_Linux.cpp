#include "Video_Linux.h"

Video_Linux::Video_Linux()
    : m_Format(nullptr), m_Codec(nullptr), m_Frame(nullptr), m_Packet(nullptr),
      m_Sws(nullptr), m_StreamIndex(-1), m_Width(0), m_Height(0),
      m_FrameRate(0.0), m_Draining(false), m_Failed(false) {}

Video_Linux::~Video_Linux()
{
    Close();
}

bool Video_Linux::Open(const char* path)
{
    return OpenInput(path, nullptr);
}

bool Video_Linux::Open(AVIOContext& input)
{
    return OpenInput(nullptr, &input);
}

bool Video_Linux::OpenInput(const char* path, AVIOContext* input)
{
    Close();
    if (!path && !input)
        return false;

    if (input)
    {
        m_Format = avformat_alloc_context();
        if (!m_Format)
            return false;
        m_Format->pb = input;
        m_Format->flags |= AVFMT_FLAG_CUSTOM_IO;
    }
    if (avformat_open_input(&m_Format, path, nullptr, nullptr) < 0)
        return false;
    if (avformat_find_stream_info(m_Format, nullptr) < 0)
        return false;

    const AVCodec* codec = nullptr;
    m_StreamIndex = av_find_best_stream(m_Format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (m_StreamIndex < 0 || !codec)
        return false;

    m_Codec = avcodec_alloc_context3(codec);
    AVStream* stream = m_Format->streams[m_StreamIndex];
    if (!m_Codec || avcodec_parameters_to_context(m_Codec, stream->codecpar) < 0 ||
        avcodec_open2(m_Codec, codec, nullptr) < 0)
        return false;

    m_Frame = av_frame_alloc();
    m_Packet = av_packet_alloc();
    m_Width = m_Codec->width;
    m_Height = m_Codec->height;
    const AVRational rate = av_guess_frame_rate(m_Format, stream, nullptr);
    m_FrameRate = rate.num > 0 && rate.den > 0 ? av_q2d(rate) : 0.0;
    return m_Frame && m_Packet && m_Width > 0 && m_Height > 0;
}

bool Video_Linux::NextFrame()
{
    if (!m_Format || !m_Codec || !m_Frame || !m_Packet)
        return false;

    while (true)
    {
        const int received = avcodec_receive_frame(m_Codec, m_Frame);
        if (received == 0)
            return true;
        if (received == AVERROR_EOF)
            return false;
        if (received != AVERROR(EAGAIN) || m_Draining)
            break;

        const int read = av_read_frame(m_Format, m_Packet);
        if (read == AVERROR_EOF)
        {
            if (avcodec_send_packet(m_Codec, nullptr) < 0)
                break;
            m_Draining = true;
            continue;
        }
        if (read < 0)
            break;
        if (m_Packet->stream_index != m_StreamIndex)
        {
            av_packet_unref(m_Packet);
            continue;
        }

        const int sent = avcodec_send_packet(m_Codec, m_Packet);
        av_packet_unref(m_Packet);
        if (sent < 0)
            break;
    }
    m_Failed = true;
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
    m_FrameRate = 0.0;
    m_Draining = m_Failed = false;
}
