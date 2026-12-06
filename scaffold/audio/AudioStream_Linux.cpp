#include "AudioStream_Linux.h"
#include "Audio_Linux.h"

#include <algorithm>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

namespace
{
    constexpr int kOutputRate = 44100;

    bool DecodeAudioFile(const char* path, AVIOContext* input, std::vector<uint8_t>& output)
    {
        AVFormatContext* format = nullptr;
        output.clear();
        if (input)
        {
            format = avformat_alloc_context();
            if (!format)
                return false;
            format->pb = input;
            format->flags |= AVFMT_FLAG_CUSTOM_IO;
        }
        else if (!path)
            return false;
        if (avformat_open_input(&format, path, nullptr, nullptr) < 0)
            return false;
        if (avformat_find_stream_info(format, nullptr) < 0)
        {
            avformat_close_input(&format);
            return false;
        }

        const AVCodec* codec = nullptr;
        const int streamIndex = av_find_best_stream(
            format, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
        if (streamIndex < 0 || !codec)
        {
            avformat_close_input(&format);
            return false;
        }

        AVCodecContext* context = avcodec_alloc_context3(codec);
        if (!context || avcodec_parameters_to_context(
                            context, format->streams[streamIndex]->codecpar) < 0 ||
            avcodec_open2(context, codec, nullptr) < 0)
        {
            avcodec_free_context(&context);
            avformat_close_input(&format);
            return false;
        }

        AVChannelLayout inputLayout = {};
        AVChannelLayout outputLayout = {};
        av_channel_layout_default(&outputLayout, 2);
        if (context->ch_layout.nb_channels > 0)
            av_channel_layout_copy(&inputLayout, &context->ch_layout);
        else
            av_channel_layout_default(&inputLayout, 1);

        SwrContext* resampler = nullptr;
        const int swrResult = swr_alloc_set_opts2(
            &resampler, &outputLayout, AV_SAMPLE_FMT_S16, kOutputRate,
            &inputLayout, context->sample_fmt, context->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&inputLayout);
        av_channel_layout_uninit(&outputLayout);
        if (swrResult < 0 || !resampler || swr_init(resampler) < 0)
        {
            if (resampler) swr_free(&resampler);
            avcodec_free_context(&context);
            avformat_close_input(&format);
            return false;
        }

        AVFrame* frame = av_frame_alloc();
        AVPacket* packet = av_packet_alloc();
        const bool ok = frame && packet;

        auto appendConverted = [&](AVFrame* source) {
            const int maximum = swr_get_out_samples(resampler, source ? source->nb_samples : 4096);
            if (maximum <= 0)
                return;
            std::vector<std::uint8_t> buffer(static_cast<std::size_t>(maximum) * 4);
            std::uint8_t* destinations[2] = { buffer.data(), nullptr };
            const std::uint8_t** sources = source
                                               ? const_cast<const std::uint8_t**>(source->data)
                                               : nullptr;
            const int converted = swr_convert(resampler, destinations, maximum,
                                              sources, source ? source->nb_samples : 0);
            if (converted > 0)
                output.insert(output.end(), buffer.begin(),
                              buffer.begin() + static_cast<std::size_t>(converted) * 4);
        };

        while (ok && av_read_frame(format, packet) >= 0)
        {
            if (packet->stream_index == streamIndex)
            {
                if (avcodec_send_packet(context, packet) >= 0)
                {
                    while (avcodec_receive_frame(context, frame) == 0)
                        appendConverted(frame);
                }
            }
            av_packet_unref(packet);
        }

        if (ok)
        {
            avcodec_send_packet(context, nullptr);
            while (avcodec_receive_frame(context, frame) == 0)
                appendConverted(frame);
            appendConverted(nullptr); // flush the resampler
        }

        av_frame_free(&frame);
        av_packet_free(&packet);
        swr_free(&resampler);
        avcodec_free_context(&context);
        avformat_close_input(&format);
        return ok && !output.empty();
    }
}

AudioStream_Linux::AudioStream_Linux(Audio_Linux& device)
    : m_Device(device), m_Voice(-1), m_Volume(1.0f), m_Pan(0.0f) {}

AudioStream_Linux::~AudioStream_Linux()
{
    Stop();
}

bool AudioStream_Linux::Open(const char* path)
{
    Stop();
    auto pcm = std::make_shared<std::vector<uint8_t>>();
    const bool ok = DecodeAudioFile(path, nullptr, *pcm);
    if (!ok) pcm->clear();
    m_PCM = std::move(pcm);
    return ok;
}

bool AudioStream_Linux::Open(AVIOContext& input)
{
    Stop();
    auto pcm = std::make_shared<std::vector<uint8_t>>();
    const bool ok = DecodeAudioFile(nullptr, &input, *pcm);
    if (!ok) pcm->clear();
    m_PCM = std::move(pcm);
    return ok;
}

void AudioStream_Linux::Open(Samples pcm)
{
    Stop();
    m_PCM = std::move(pcm);
}

bool AudioStream_Linux::Play(bool loop)
{
    if (!m_PCM || m_PCM->empty())
        return false;
    if (m_Voice >= 0)
        m_Device.RemoveVoice(m_Voice);
    m_Voice = m_Device.AddVoice(m_PCM, m_Volume, m_Pan, loop);
    if (m_Voice >= 0)
    {
        m_Device.SetVoiceRate(m_Voice, m_Rate);
        m_Device.SetVoiceOcclusion(m_Voice, m_Occlusion);
    }
    return m_Voice >= 0;
}

void AudioStream_Linux::Stop()
{
    if (m_Voice >= 0)
    {
        m_Device.RemoveVoice(m_Voice);
        m_Voice = -1;
    }
}

void AudioStream_Linux::SetVolume(float volume)
{
    m_Volume = volume;
    if (m_Voice >= 0)
        m_Device.SetVoiceVolume(m_Voice, volume);
}

void AudioStream_Linux::SetPan(float pan)
{
    m_Pan = pan;
    if (m_Voice >= 0)
        m_Device.SetVoicePan(m_Voice, pan);
}

bool AudioStream_Linux::IsPlaying() const
{
    return m_Device.VoicePlaying(m_Voice);
}

void AudioStream_Linux::Pause(bool paused)
{
    m_Device.PauseVoice(m_Voice, paused);
}

void AudioStream_Linux::SetFrequency(float rate)
{
    m_Rate = rate;
    if (m_Voice >= 0) m_Device.SetVoiceRate(m_Voice, rate);
}

void AudioStream_Linux::SetOcclusion(float occlusion)
{
    m_Occlusion = std::clamp(occlusion, 0.0f, 1.0f);
    if (m_Voice >= 0) m_Device.SetVoiceOcclusion(m_Voice, m_Occlusion);
}
