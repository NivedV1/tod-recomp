#include "ghost_rider.h"
#include "mod_loader.h"
#include "sdl_input.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace
{
    struct TextureTarget
    {
        const char* name;
        uint32_t width;
        uint32_t height;
        uint64_t sourceHash;
        std::vector<uint8_t> replacement;
        bool logged;
    };

    struct Bounds
    {
        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;
        bool valid = false;
    };

    struct TrailPoint
    {
        float x = 0.0f;
        float y = 0.0f;
        float radius = 6.0f;
        uint64_t frame = 0;
    };

    struct ChainNode
    {
        float x = 0.0f;
        float y = 0.0f;
        float oldX = 0.0f;
        float oldY = 0.0f;
    };

    constexpr int kChainNodes = 16;

    bool g_Requested = false;
    bool g_Initialized = false;
    bool g_VehicleLogged = false;
    bool g_ChainInitialized = false;
    bool g_AttackHeld = false;
    bool g_StrikeActive = false;
    bool g_InjectingFire = false;
    uint64_t g_StrikeStartFrame = 0;
    uint64_t g_InjectFramesRemaining = 0;
    uint64_t g_Frame = 0;
    uint64_t g_ChainLastFrame = 0;
    Bounds g_Bounds;
    Bounds g_VehicleBounds;
    std::array<ChainNode, kChainNodes> g_Chain;
    std::vector<TrailPoint> g_Trail;
    std::vector<uint8_t> g_Overlay;

    // FNV-1a 64-bit, matching the precomputed texture hashes.
    uint64_t HashRgba(const uint8_t* const data, const size_t size)
    {
        uint64_t hash = 1469598103934665603ULL;
        for (size_t i = 0; i < size; ++i)
        {
            hash ^= data[i];
            hash *= 1099511628211ULL;
        }
        return hash;
    }

    uint32_t Noise(const uint32_t x, const uint32_t y, const uint32_t seed)
    {
        uint32_t n = x * 374761393u + y * 668265263u + seed * 362437u;
        n = (n ^ (n >> 13)) * 1274126177u;
        return (n ^ (n >> 16)) & 0xFFu;
    }

    void SetPixel(std::vector<uint8_t>& image, const uint32_t width,
                   const uint32_t height, const int x, const int y,
                   const uint8_t r, const uint8_t g, const uint8_t b,
                   const uint8_t a)
    {
        if (x < 0 || y < 0 || x >= static_cast<int>(width) ||
            y >= static_cast<int>(height))
            return;
        uint8_t* const p =
            image.data() + (static_cast<size_t>(y) * width +
                             static_cast<size_t>(x)) * 4u;
        p[0] = r;
        p[1] = g;
        p[2] = b;
        p[3] = a;
    }

    void BuildLeatherTexture(std::vector<uint8_t>& out, const uint32_t width,
                              const uint32_t height, const uint32_t seed,
                              const uint8_t baseR, const uint8_t baseG,
                              const uint8_t baseB)
    {
        out.resize(static_cast<size_t>(width) * height * 4u);
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const int n = static_cast<int>(Noise(x / 2, y / 2, seed));
                const int fine = static_cast<int>(Noise(x, y, seed + 17));
                const int wave = static_cast<int>(
                    12.0 * std::sin(static_cast<double>(x) * 0.16 +
                                     static_cast<double>(y) * 0.07));
                const int shade = n / 5 + fine / 9 + wave;
                int r = static_cast<int>(baseR) + shade / 2;
                int g = static_cast<int>(baseG) + shade / 2;
                int b = static_cast<int>(baseB) + shade / 2;
                // Leather panel seams and a few hot embers.
                if ((x % 32u) == 0u || (y % 48u) == 0u)
                {
                    r -= 8; g -= 8; b -= 8;
                }
                if (fine > 246)
                {
                    r = 220; g = 92; b = 20;
                }
                SetPixel(out, width, height, static_cast<int>(x),
                         static_cast<int>(y),
                         static_cast<uint8_t>(std::max(0, std::min(255, r))),
                         static_cast<uint8_t>(std::max(0, std::min(255, g))),
                         static_cast<uint8_t>(std::max(0, std::min(255, b))),
                         255);
            }
        }
    }

    void BuildSkullTexture(std::vector<uint8_t>& out, const uint32_t width,
                            const uint32_t height)
    {
        out.resize(static_cast<size_t>(width) * height * 4u);
        // Bone-white all over so the unusued UV islands can never show a dark
        // background: this texture covers the head, arms and hands.
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const int n = static_cast<int>(Noise(x, y, 91));
                int r = 178 + n / 4;
                int g = 170 + n / 5;
                int b = 148 + n / 6;
                // Dark cracks in the bone.
                const float diagonal = std::sin(
                    static_cast<double>(x) * 0.34 +
                    static_cast<double>(y) * 0.23);
                if (diagonal > 0.93 || (n % 43) == 0)
                {
                    r = 26; g = 16; b = 12;
                }
                else if (diagonal > 0.86 || n > 248)
                {
                    // Glowing hellfire cracks.
                    r = 244; g = 96; b = 22;
                }
                SetPixel(out, width, height, static_cast<int>(x),
                         static_cast<int>(y),
                         static_cast<uint8_t>(std::max(0, std::min(255, r))),
                         static_cast<uint8_t>(std::max(0, std::min(255, g))),
                         static_cast<uint8_t>(std::max(0, std::min(255, b))),
                         255);
            }
        }
    }

    void BuildVehicleTexture(std::vector<uint8_t>& out, const uint32_t width,
                              const uint32_t height, const uint32_t seed)
    {
        out.resize(static_cast<size_t>(width) * height * 4u);
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const int n = static_cast<int>(Noise(x, y, seed));
                const float diagonal = std::sin(
                    (static_cast<double>(x) + static_cast<double>(y)) * 0.42 +
                    seed);
                int r = 18 + n / 10;
                int g = 14 + n / 12;
                int b = 13 + n / 12;
                // Glowing lava cracks.
                if (diagonal > 0.86)
                {
                    r = 255; g = 150 + n / 3; b = 32;
                }
                else if (diagonal > 0.78)
                {
                    r = 190; g = 64; b = 12;
                }
                SetPixel(out, width, height, static_cast<int>(x),
                         static_cast<int>(y),
                         static_cast<uint8_t>(std::max(0, std::min(255, r))),
                         static_cast<uint8_t>(std::max(0, std::min(255, g))),
                         static_cast<uint8_t>(std::max(0, std::min(255, b))),
                         255);
            }
        }
    }

    bool FileExists(const std::string& path)
    {
        struct stat info = {};
        return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
    }

    bool LoadImageRgba(const std::string& path, const uint32_t targetWidth,
                        const uint32_t targetHeight,
                        std::vector<uint8_t>& out)
    {
        AVFormatContext* format = nullptr;
        if (avformat_open_input(&format, path.c_str(), nullptr, nullptr) != 0)
            return false;
        if (!format)
            return false;
        if (avformat_find_stream_info(format, nullptr) < 0)
        {
            avformat_close_input(&format);
            return false;
        }
        int videoIndex = -1;
        for (unsigned i = 0; i < format->nb_streams; ++i)
        {
            if (format->streams[i]->codecpar->codec_type ==
                AVMEDIA_TYPE_VIDEO)
            {
                videoIndex = static_cast<int>(i);
                break;
            }
        }
        if (videoIndex < 0)
        {
            avformat_close_input(&format);
            return false;
        }
        const AVCodecParameters* const parameters =
            format->streams[videoIndex]->codecpar;
        const AVCodec* const codec =
            avcodec_find_decoder(parameters->codec_id);
        AVCodecContext* context = codec ? avcodec_alloc_context3(codec)
                                          : nullptr;
        if (!codec || !context ||
            avcodec_parameters_to_context(context, parameters) < 0 ||
            avcodec_open2(context, codec, nullptr) < 0)
        {
            if (context)
                avcodec_free_context(&context);
            avformat_close_input(&format);
            return false;
        }

        AVPacket* packet = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        bool decoded = false;
        while (packet && frame && !decoded && av_read_frame(format, packet) >= 0)
        {
            if (packet->stream_index == videoIndex &&
                avcodec_send_packet(context, packet) == 0)
            {
                while (avcodec_receive_frame(context, frame) == 0)
                {
                    const int sourceWidth = frame->width;
                    const int sourceHeight = frame->height;
                    const int destinationWidth = targetWidth
                        ? static_cast<int>(targetWidth) : sourceWidth;
                    const int destinationHeight = targetHeight
                        ? static_cast<int>(targetHeight) : sourceHeight;
                    SwsContext* const sws = sws_getContext(
                        sourceWidth, sourceHeight,
                        static_cast<AVPixelFormat>(frame->format),
                        destinationWidth, destinationHeight, AV_PIX_FMT_RGBA,
                        SWS_BILINEAR, nullptr, nullptr, nullptr);
                    if (sws)
                    {
                        out.assign(static_cast<size_t>(destinationWidth) *
                                       destinationHeight * 4u, 0);
                        uint8_t* destination[4] = {
                            out.data(), nullptr, nullptr, nullptr
                        };
                        const int destinationStride[4] = {
                            destinationWidth * 4, 0, 0, 0
                        };
                        sws_scale(sws, frame->data, frame->linesize, 0,
                                   sourceHeight, destination,
                                   destinationStride);
                        sws_freeContext(sws);
                        decoded = true;
                    }
                    av_frame_unref(frame);
                    if (decoded)
                        break;
                }
            }
            av_packet_unref(packet);
        }
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&context);
        avformat_close_input(&format);
        return decoded;
    }

    std::string FindCustomTexture(const std::string& name)
    {
        static const char* const extensions[] = { ".png", ".bmp", ".jpg", ".jpeg", ".tga" };
        std::vector<std::string> roots;
        char cwd[4096] = {};
        if (getcwd(cwd, sizeof(cwd)))
        {
            roots.push_back(std::string(cwd) + "/mods/ghost_rider/textures");
            roots.push_back(std::string(cwd) + "/mods/ghost-rider/textures");
        }
        for (const std::string& mod : CompatModDirectories())
            roots.push_back(mod + "/textures");
        for (const std::string& root : roots)
        {
            for (const char* const extension : extensions)
            {
                const std::string path = root + "/" + name + extension;
                if (FileExists(path))
                    return path;
            }
        }
        return std::string();
    }

    std::vector<TextureTarget>& Targets()
    {
        static std::vector<TextureTarget> targets = {
            { "ram_face_arms_teeth", 128, 256, 0xde623e8228ab343fULL, {}, false },
            { "ram_pants_armband_shoes", 128, 256, 0x7f5c24d6d1018bacULL, {}, false },
            { "ram_shirt", 128, 256, 0x8963bc7349b03216ULL, {}, false },
            { "ram_shoes", 128, 64, 0xe210a49b790e45ebULL, {}, false },
            { "vehicle_body", 64, 64, 0xd1a7cd98affaedf3ULL, {}, false },
            { "vehicle_detail", 32, 32, 0x6b3d9de537abce2dULL, {}, false },
        };
        return targets;
    }

    void SetOverlayPixel(const uint32_t width, const uint32_t height,
                          const int x, const int y, const float r,
                          const float g, const float b, const float alpha)
    {
        if (x < 0 || y < 0 || x >= static_cast<int>(width) ||
            y >= static_cast<int>(height) || alpha <= 0.0f)
            return;
        uint8_t* const p =
            g_Overlay.data() + (static_cast<size_t>(y) * width +
                                 static_cast<size_t>(x)) * 4u;
        const float a = alpha > 1.0f ? 1.0f : alpha;
        if (static_cast<float>(p[3]) / 255.0f >= a)
            return;
        p[0] = static_cast<uint8_t>(std::max(0.0f, std::min(255.0f, r)));
        p[1] = static_cast<uint8_t>(std::max(0.0f, std::min(255.0f, g)));
        p[2] = static_cast<uint8_t>(std::max(0.0f, std::min(255.0f, b)));
        p[3] = static_cast<uint8_t>(a * 255.0f);
    }
}

void CompatGhostRiderRequest()
{
    g_Requested = true;
}

bool CompatGhostRiderRequested()
{
    return g_Requested;
}

void CompatGhostRiderInit()
{
    if (g_Initialized || !g_Requested)
        return;
    g_Initialized = true;

    BuildSkullTexture(Targets()[0].replacement, 128, 256);
    BuildLeatherTexture(Targets()[1].replacement, 128, 256, 11, 22, 20, 24);
    BuildLeatherTexture(Targets()[2].replacement, 128, 256, 23, 16, 14, 14);
    BuildLeatherTexture(Targets()[3].replacement, 128, 64, 37, 14, 12, 12);
    BuildVehicleTexture(Targets()[4].replacement, 64, 64, 5);
    BuildVehicleTexture(Targets()[5].replacement, 32, 32, 9);

    for (TextureTarget& target : Targets())
    {
        const std::string custom = FindCustomTexture(target.name);
        if (!custom.empty())
        {
            std::vector<uint8_t> loaded;
            if (LoadImageRgba(custom, target.width, target.height, loaded))
            {
                target.replacement.swap(loaded);
                std::fprintf(stderr,
                             "ghost-rider: custom texture %s <- %s\n",
                             target.name, custom.c_str());
                std::fflush(stderr);
                continue;
            }
            std::fprintf(stderr,
                         "ghost-rider: could not load custom texture %s\n",
                         custom.c_str());
            std::fflush(stderr);
        }
    }
    std::fprintf(stderr,
                 "ghost-rider: built-in mode ready (%u texture targets, "
                 "OpenGL/Vulkan GPU overlay)\n",
                 static_cast<unsigned>(Targets().size()));
    std::fflush(stderr);
}

bool CompatGhostRiderOverrideTexture(const uint32_t width,
                                      const uint32_t height,
                                      uint8_t* const rgba,
                                      const char** matchedName)
{
    if (!g_Requested || !g_Initialized || !rgba || width == 0 || height == 0)
        return false;
    const size_t size = static_cast<size_t>(width) * height * 4u;
    const uint64_t hash = HashRgba(rgba, size);
    for (TextureTarget& target : Targets())
    {
        if (target.width != width || target.height != height ||
            target.sourceHash != hash)
            continue;
        if (target.replacement.size() != size)
            return false;
        std::memcpy(rgba, target.replacement.data(), size);
        if (matchedName)
            *matchedName = target.name;
        if (!target.logged)
        {
            target.logged = true;
            std::fprintf(stderr,
                         "ghost-rider: texture override matched %s "
                         "(%ux%u)\n",
                         target.name, width, height);
            std::fflush(stderr);
        }
        return true;
    }
    return false;
}

void CompatGhostRiderRecordScreenRect(const float minX, const float minY,
                                       const float maxX, const float maxY)
{
    if (!g_Requested)
        return;
    if (!g_Bounds.valid)
    {
        g_Bounds = { minX, minY, maxX, maxY, true };
        return;
    }
    g_Bounds.minX = std::min(g_Bounds.minX, minX);
    g_Bounds.minY = std::min(g_Bounds.minY, minY);
    g_Bounds.maxX = std::max(g_Bounds.maxX, maxX);
    g_Bounds.maxY = std::max(g_Bounds.maxY, maxY);
}

void CompatGhostRiderRecordVehicleRect(const float minX, const float minY,
                                        const float maxX, const float maxY)
{
    if (!g_Requested)
        return;
    if (!g_VehicleBounds.valid)
    {
        g_VehicleBounds = { minX, minY, maxX, maxY, true };
        return;
    }
    g_VehicleBounds.minX = std::min(g_VehicleBounds.minX, minX);
    g_VehicleBounds.minY = std::min(g_VehicleBounds.minY, minY);
    g_VehicleBounds.maxX = std::max(g_VehicleBounds.maxX, maxX);
    g_VehicleBounds.maxY = std::max(g_VehicleBounds.maxY, maxY);
}

namespace
{
    void DrawFlameTongue(const uint32_t frameWidth,
                          const uint32_t frameHeight,
                          const float baseX, const float baseY,
                          const float radiusX, const float radiusY,
                          const float alphaScale)
    {
        const int y0 = static_cast<int>(baseY - radiusY * 2.0f);
        const int y1 = static_cast<int>(baseY + radiusY * 0.6f);
        const int x0 = static_cast<int>(baseX - radiusX);
        const int x1 = static_cast<int>(baseX + radiusX);
        for (int y = y0; y <= y1; ++y)
        {
            for (int x = x0; x <= x1; ++x)
            {
                const float dx = (static_cast<float>(x) - baseX) /
                                  (radiusX * (1.0f -
                                    0.45f * std::max(0.0f,
                                        (baseY - static_cast<float>(y)) /
                                        std::max(1.0f, radiusY * 2.0f))));
                const float dy = (static_cast<float>(y) - baseY) / radiusY;
                const float d = dx * dx + dy * dy;
                if (d >= 1.0f)
                    continue;
                const float core = 1.0f - d;
                const float alpha =
                    std::min(0.9f, (0.25f + core * 0.8f) * alphaScale);
                SetOverlayPixel(frameWidth, frameHeight, x, y, 255.0f,
                                 70.0f + core * 175.0f,
                                 10.0f + core * core * 120.0f, alpha);
            }
        }
    }
}

namespace
{
    void DrawChainSegment(const uint32_t frameWidth,
                           const uint32_t frameHeight,
                           const float x0, const float y0,
                           const float x1, const float y1,
                           const int radius, const float alphaScale)
    {
        const float dx = x1 - x0;
        const float dy = y1 - y0;
        const float length = std::sqrt(dx * dx + dy * dy);
        const int steps = std::max(1, static_cast<int>(length * 1.5f));
        for (int i = 0; i <= steps; ++i)
        {
            const float t = steps ? static_cast<float>(i) /
                                     static_cast<float>(steps)
                                   : 0.0f;
            const float px = x0 + dx * t;
            const float py = y0 + dy * t;
            for (int oy = -radius; oy <= radius; ++oy)
            {
                for (int ox = -radius; ox <= radius; ++ox)
                {
                    if (ox * ox + oy * oy > radius * radius)
                        continue;
                    const float distance =
                        std::sqrt(static_cast<float>(ox * ox + oy * oy)) /
                        static_cast<float>(std::max(1, radius));
                    const float core = 1.0f - distance;
                    const float alpha =
                        std::min(0.95f, (0.35f + core * 0.7f) * alphaScale);
                    const float g = 110.0f + core * 140.0f;
                    const float b = 15.0f + core * core * 80.0f;
                    SetOverlayPixel(frameWidth, frameHeight,
                                     static_cast<int>(px) + ox,
                                     static_cast<int>(py) + oy,
                                     255.0f, g, b, alpha);
                }
            }
        }
    }

    void UpdateAndDrawChain(const uint32_t frameWidth,
                             const uint32_t frameHeight,
                             const float handX, const float handY,
                             const float targetX, const float targetY)
    {
        if (!g_ChainInitialized ||
            g_Frame - g_ChainLastFrame > 10)
        {
            for (int i = 0; i < kChainNodes; ++i)
            {
                const float t = static_cast<float>(i) /
                                 static_cast<float>(kChainNodes - 1);
                const float x = handX + (targetX - handX) * t;
                const float y = handY + (targetY - handY) * t;
                g_Chain[i] = { x, y, x, y };
            }
            g_ChainInitialized = true;
        }
        g_ChainLastFrame = g_Frame;

        const float restLength =
            std::max(3.0f, std::sqrt((targetX - handX) *
                                       (targetX - handX) +
                                       (targetY - handY) *
                                       (targetY - handY)) /
                                  static_cast<float>(kChainNodes - 1));
        for (int i = 0; i < kChainNodes; ++i)
        {
            ChainNode& node = g_Chain[i];
            // Verlet step with light damping and a slight upward drift.
            const float vx = (node.x - node.oldX) * 0.86f;
            const float vy = (node.y - node.oldY) * 0.86f;
            node.oldX = node.x;
            node.oldY = node.y;
            node.x += vx;
            node.y += vy - 0.15f;
        }
        g_Chain[0].x = handX;
        g_Chain[0].y = handY;
        g_Chain[kChainNodes - 1].x = targetX;
        g_Chain[kChainNodes - 1].y = targetY;

        // Constrain the chain to its rest length.
        for (int iteration = 0; iteration < 6; ++iteration)
        {
            for (int i = 0; i < kChainNodes - 1; ++i)
            {
                ChainNode& a = g_Chain[i];
                ChainNode& b = g_Chain[i + 1];
                float dx = b.x - a.x;
                float dy = b.y - a.y;
                float distance = std::sqrt(dx * dx + dy * dy);
                if (distance < 0.001f)
                    continue;
                const float difference = (distance - restLength) / distance;
                const float moveX = dx * difference;
                const float moveY = dy * difference;
                if (i > 0)
                {
                    a.x += moveX * 0.5f;
                    a.y += moveY * 0.5f;
                }
                if (i + 1 < kChainNodes - 1)
                {
                    b.x -= moveX * 0.5f;
                    b.y -= moveY * 0.5f;
                }
                else
                {
                    b.x = targetX;
                    b.y = targetY;
                }
            }
            g_Chain[0].x = handX;
            g_Chain[0].y = handY;
            g_Chain[kChainNodes - 1].x = targetX;
            g_Chain[kChainNodes - 1].y = targetY;
        }

        // A slight perpendicular whip wave along the intermediate nodes.
        const float chainDx = targetX - handX;
        const float chainDy = targetY - handY;
        const float chainLen =
            std::max(1.0f, std::sqrt(chainDx * chainDx + chainDy * chainDy));
        const float perpX = -chainDy / chainLen;
        const float perpY = chainDx / chainLen;
        for (int i = 1; i < kChainNodes - 1; ++i)
        {
            const float t = static_cast<float>(i) /
                             static_cast<float>(kChainNodes - 1);
            const float wave = std::sin(
                static_cast<float>(g_Frame) * 0.55f +
                static_cast<float>(i) * 0.85f) *
                std::sin(t * 3.14159265f) * 8.0f;
            g_Chain[i].x += perpX * wave;
            g_Chain[i].y += perpY * wave;
        }

        for (int i = 0; i < kChainNodes - 1; ++i)
        {
            const ChainNode& a = g_Chain[i];
            const ChainNode& b = g_Chain[i + 1];
            DrawChainSegment(frameWidth, frameHeight, a.x, a.y, b.x, b.y,
                              4, 0.55f);
            DrawChainSegment(frameWidth, frameHeight, a.x, a.y, b.x, b.y,
                              2, 0.95f);
            DrawChainSegment(frameWidth, frameHeight, a.x, a.y, b.x, b.y,
                              1, 1.0f);
        }
        // Sparks at a few chain nodes.
        for (int i = 2; i < kChainNodes - 1; i += 3)
        {
            const ChainNode& node = g_Chain[i];
            SetOverlayPixel(frameWidth, frameHeight,
                             static_cast<int>(node.x),
                             static_cast<int>(node.y), 255.0f, 235.0f,
                             150.0f, 0.95f);
        }
    }
}

uint8_t* CompatGhostRiderBuildOverlay(const uint32_t frameWidth,
                                       const uint32_t frameHeight,
                                       uint32_t* width, uint32_t* height)
{
    if (width)
        *width = 0;
    if (height)
        *height = 0;
    if (!g_Requested || frameWidth == 0 || frameHeight == 0)
        return nullptr;
    const bool hasPlayer = g_Bounds.valid;
    if (!hasPlayer && !g_VehicleBounds.valid && g_Trail.empty())
        return nullptr;

    float left = 0.0f;
    float top = 0.0f;
    float right = -1.0f;
    float bottom = -1.0f;
    float boxWidth = 0.0f;
    float boxHeight = 0.0f;
    float scale = 1.0f;
    float cx = 0.0f;
    if (hasPlayer)
    {
        left = std::max(0.0f, g_Bounds.minX);
        top = std::max(0.0f, g_Bounds.minY);
        right = std::min(static_cast<float>(frameWidth - 1u),
                          g_Bounds.maxX);
        bottom = std::min(static_cast<float>(frameHeight - 1u),
                           g_Bounds.maxY);
        if (right < left || bottom < top)
            return nullptr;
        boxWidth = std::max(4.0f, right - left);
        boxHeight = std::max(4.0f, bottom - top);
        scale = std::max(boxWidth, boxHeight);
        cx = (left + right) * 0.5f;
    }

    g_Overlay.assign(static_cast<size_t>(frameWidth) * frameHeight * 4u, 0);

    if (hasPlayer)
    {
    // A soft orange aura around the whole player.
    const float auraRadiusX = boxWidth * 0.9f + 12.0f;
    const float auraRadiusY = boxHeight * 0.75f + 12.0f;
    const int auraX0 = static_cast<int>(cx - auraRadiusX);
    const int auraX1 = static_cast<int>(cx + auraRadiusX);
    const int auraY0 = static_cast<int>((top + bottom) * 0.5f - auraRadiusY);
    const int auraY1 = static_cast<int>((top + bottom) * 0.5f + auraRadiusY);
    for (int y = auraY0; y <= auraY1; ++y)
    {
        for (int x = auraX0; x <= auraX1; ++x)
        {
            const float dx = (static_cast<float>(x) - cx) / auraRadiusX;
            const float dy = (static_cast<float>(y) -
                               (top + bottom) * 0.5f) / auraRadiusY;
            const float d = dx * dx + dy * dy;
            if (d >= 1.0f)
                continue;
            const float alpha = (1.0f - d) * 0.12f;
            SetOverlayPixel(frameWidth, frameHeight, x, y, 255.0f, 105.0f,
                             20.0f, alpha);
        }
    }

    // Flaming tongues rising from the head/shoulders.
    const int tongueCount = 7;
    for (int i = 0; i < tongueCount; ++i)
    {
        const float u = (static_cast<float>(i) -
                          static_cast<float>(tongueCount - 1) * 0.5f) /
                         static_cast<float>(tongueCount);
        const float phase =
            static_cast<float>(g_Frame) * 0.23f +
            static_cast<float>(i) * 1.37f;
        const float sway = std::sin(phase) * scale * 0.06f;
        const float baseX = cx + u * boxWidth * 0.8f + sway;
        const float baseY = top - boxHeight * 0.10f;
        const float tongueHeight =
            scale * (0.42f + 0.12f * std::sin(phase * 1.7f + 0.5f));
        const float radiusX = std::max(3.0f, boxWidth * 0.12f);
        const float radiusY = std::max(8.0f, tongueHeight * 0.45f);
        const int y0 = static_cast<int>(baseY - radiusY * 2.0f);
        const int y1 = static_cast<int>(baseY + radiusY * 0.6f);
        const int x0 = static_cast<int>(baseX - radiusX);
        const int x1 = static_cast<int>(baseX + radiusX);
        for (int y = y0; y <= y1; ++y)
        {
            for (int x = x0; x <= x1; ++x)
            {
                const float dx = (static_cast<float>(x) - baseX) /
                                  (radiusX * (1.0f -
                                    0.45f * std::max(0.0f,
                                        (baseY - static_cast<float>(y)) /
                                        std::max(1.0f, radiusY * 2.0f))));
                const float dy = (static_cast<float>(y) - baseY) / radiusY;
                const float d = dx * dx + dy * dy;
                if (d >= 1.0f)
                    continue;
                const float core = 1.0f - d;
                const float alpha = std::min(0.9f, 0.25f + core * 0.8f);
                const float r = 255.0f;
                const float g = 70.0f + core * 175.0f;
                const float b = 10.0f + core * core * 120.0f;
                SetOverlayPixel(frameWidth, frameHeight, x, y, r, g, b, alpha);
            }
        }
    }

    // Floating embers above the player.
    for (int i = 0; i < 24; ++i)
    {
        const float phase =
            static_cast<float>(g_Frame) * 0.05f + static_cast<float>(i) * 2.1f;
        const float fx = cx + std::sin(phase * 1.3f + i) * boxWidth * 0.7f;
        const float fy = top - std::fmod(
            static_cast<float>(g_Frame) * 1.6f +
            static_cast<float>(i) * 17.0f, scale * 0.7f + 8.0f);
        const int px = static_cast<int>(fx);
        const int py = static_cast<int>(fy);
        SetOverlayPixel(frameWidth, frameHeight, px, py, 255.0f, 200.0f,
                         60.0f, 0.9f);
        SetOverlayPixel(frameWidth, frameHeight, px + 1, py, 255.0f, 140.0f,
                         30.0f, 0.7f);
        SetOverlayPixel(frameWidth, frameHeight, px, py + 1, 255.0f, 140.0f,
                         30.0f, 0.7f);
    }

    // Flame Chain: a 16-node Verlet rope from the player's right hand toward
    // a moving target (or latching onto the Hellcycle when one is on screen).
    const float handX = left + boxWidth * 0.72f;
    const float handY = top + boxHeight * 0.48f;
    float targetX = 0.0f;
    float targetY = 0.0f;
    const uint64_t strikeAge = g_StrikeActive
        ? g_Frame - g_StrikeStartFrame : 0u;
    if (g_StrikeActive)
    {
        // Lash toward the crosshair / centre of the view.
        targetX = static_cast<float>(frameWidth) * 0.50f;
        targetY = static_cast<float>(frameHeight) * 0.42f;
    }
    else if (g_VehicleBounds.valid)
    {
        targetX = (g_VehicleBounds.minX + g_VehicleBounds.maxX) * 0.5f;
        targetY = g_VehicleBounds.minY +
                  (g_VehicleBounds.maxY - g_VehicleBounds.minY) * 0.35f;
    }
    else
    {
        targetX = left + boxWidth * 1.55f +
                  std::sin(static_cast<float>(g_Frame) * 0.12f) *
                      boxWidth * 0.30f;
        targetY = top + boxHeight * 0.30f +
                  std::sin(static_cast<float>(g_Frame) * 0.19f) *
                      boxHeight * 0.10f;
    }
    targetX = std::max(0.0f,
                        std::min(static_cast<float>(frameWidth - 1u), targetX));
    targetY = std::max(0.0f,
                        std::min(static_cast<float>(frameHeight - 1u), targetY));
    UpdateAndDrawChain(frameWidth, frameHeight, handX, handY, targetX, targetY);

    if (g_StrikeActive && strikeAge < 20u)
    {
        // Bright impact burst at the chain tip, fading over the strike.
        const float fade = 1.0f - static_cast<float>(strikeAge) / 20.0f;
        const float radius = 8.0f + 22.0f * (1.0f - fade);
        const int ix = static_cast<int>(targetX);
        const int iy = static_cast<int>(targetY);
        const int r = static_cast<int>(radius);
        for (int oy = -r; oy <= r; ++oy)
        {
            for (int ox = -r; ox <= r; ++ox)
            {
                const float d = std::sqrt(
                    static_cast<float>(ox * ox + oy * oy)) / radius;
                if (d >= 1.0f)
                    continue;
                const float core = 1.0f - d;
                SetOverlayPixel(frameWidth, frameHeight, ix + ox, iy + oy,
                                 255.0f, 150.0f + core * 100.0f,
                                 40.0f + core * 160.0f,
                                 fade * (0.35f + core * 0.6f));
            }
        }
    }
    }

    // Hellfire on the existing vehicle used as the Hellcycle (draws that used
    // the overridden generic vehicle textures).
    if (g_VehicleBounds.valid)
    {
        const float vLeft = std::max(0.0f, g_VehicleBounds.minX);
        const float vTop = std::max(0.0f, g_VehicleBounds.minY);
        const float vRight =
            std::min(static_cast<float>(frameWidth - 1u),
                      g_VehicleBounds.maxX);
        const float vBottom =
            std::min(static_cast<float>(frameHeight - 1u),
                      g_VehicleBounds.maxY);
        if (vRight >= vLeft && vBottom >= vTop)
        {
            const float vWidth = std::max(4.0f, vRight - vLeft);
            const float vHeight = std::max(4.0f, vBottom - vTop);
            const float vcx = (vLeft + vRight) * 0.5f;
            // Soft orange aura around the vehicle.
            const float vAuraX = vWidth * 0.70f + 10.0f;
            const float vAuraY = vHeight * 0.65f + 10.0f;
            const int vx0 = static_cast<int>(vcx - vAuraX);
            const int vx1 = static_cast<int>(vcx + vAuraX);
            const int vy0 = static_cast<int>(vTop + vHeight * 0.5f - vAuraY);
            const int vy1 = static_cast<int>(vTop + vHeight * 0.5f + vAuraY);
            for (int y = vy0; y <= vy1; ++y)
            {
                for (int x = vx0; x <= vx1; ++x)
                {
                    const float dx = (static_cast<float>(x) - vcx) / vAuraX;
                    const float dy = (static_cast<float>(y) -
                                       (vTop + vHeight * 0.5f)) / vAuraY;
                    const float d = dx * dx + dy * dy;
                    if (d >= 1.0f)
                        continue;
                    SetOverlayPixel(frameWidth, frameHeight, x, y, 255.0f,
                                     90.0f, 14.0f, (1.0f - d) * 0.16f);
                }
            }
            // Wheel/exhaust flames along the bottom of the vehicle.
            const float tongueRadiusX = std::max(3.0f, vWidth * 0.07f);
            const float tongueRadiusY = std::max(5.0f, vHeight * 0.16f);
            for (int i = 0; i < 5; ++i)
            {
                const float u = (static_cast<float>(i) - 2.0f) * 0.21f;
                const float phase =
                    static_cast<float>(g_Frame) * 0.31f +
                    static_cast<float>(i) * 1.13f;
                const float fx =
                    vcx + u * vWidth +
                    std::sin(phase) * tongueRadiusX * 0.4f;
                const float fy = vBottom + std::cos(phase) * 2.0f;
                DrawFlameTongue(frameWidth, frameHeight, fx, fy,
                                 tongueRadiusX, tongueRadiusY, 0.85f);
            }
        }
    }

    // Fading Hellfire trail left by a moving Hellcycle.
    for (const TrailPoint& point : g_Trail)
    {
        if (g_Frame <= point.frame)
            continue;
        const uint64_t age = g_Frame - point.frame;
        if (age >= 45)
            continue;
        const float fade = 1.0f - static_cast<float>(age) / 45.0f;
        const float radius = point.radius * (0.4f + 0.6f * fade);
        const int r = static_cast<int>(radius);
        const int px = static_cast<int>(point.x);
        const int py = static_cast<int>(point.y);
        for (int y = py - r; y <= py + r; ++y)
        {
            for (int x = px - r; x <= px + r; ++x)
            {
                const float dx = static_cast<float>(x - px) / radius;
                const float dy = static_cast<float>(y - py) / radius;
                const float d = dx * dx + dy * dy;
                if (d >= 1.0f)
                    continue;
                const float core = 1.0f - d;
                SetOverlayPixel(frameWidth, frameHeight, x, y, 255.0f,
                                 80.0f + core * 130.0f,
                                 10.0f + core * 40.0f,
                                 fade * (0.25f + core * 0.5f));
            }
        }
    }

    if (width)
        *width = frameWidth;
    if (height)
        *height = frameHeight;
    return g_Overlay.data();
}

bool CompatGhostRiderPlayerDrawn()
{
    return g_Requested && g_Bounds.valid;
}

void CompatGhostRiderEndFrame()
{
    if (g_Requested)
    {
        // Middle mouse button or G triggers a Flame Chain strike while the
        // player is on screen.  The visual chain lashes to the aim point and
        // the game's own attack input is pulsed so the strike deals damage.
        const bool attackHeld =
            CompatIsKeyDown(0x22u /* DIK_G */) ||
            CompatIsMouseButtonDown(2u);
        if (attackHeld && !g_AttackHeld && g_Bounds.valid)
        {
            g_StrikeActive = true;
            g_StrikeStartFrame = g_Frame;
            g_InjectingFire = true;
            g_InjectFramesRemaining = 3;
            CompatInjectMouseButton(0u, true);
            std::fprintf(stderr, "ghost-rider: Flame Chain strike\n");
            std::fflush(stderr);
        }
        else if (g_InjectingFire)
        {
            if (g_InjectFramesRemaining > 0)
                --g_InjectFramesRemaining;
            if (g_InjectFramesRemaining == 0)
            {
                CompatInjectMouseButton(0u, false);
                g_InjectingFire = false;
            }
        }
        g_AttackHeld = attackHeld;
        if (g_StrikeActive && g_Frame - g_StrikeStartFrame > 20u)
            g_StrikeActive = false;
    }

    if (g_VehicleBounds.valid)
    {
        const float x = (g_VehicleBounds.minX + g_VehicleBounds.maxX) * 0.5f;
        const float y = g_VehicleBounds.maxY;
        const float vehicleWidth =
            std::max(4.0f, g_VehicleBounds.maxX - g_VehicleBounds.minX);
        const float radius =
            std::max(5.0f, std::min(48.0f, vehicleWidth * 0.12f));
        bool add = true;
        if (!g_Trail.empty())
        {
            const float dx = x - g_Trail.back().x;
            const float dy = y - g_Trail.back().y;
            if (dx * dx + dy * dy < 4.0f)
                add = false;
        }
        if (add)
            g_Trail.push_back(TrailPoint{ x, y, radius, g_Frame });
    }
    while (!g_Trail.empty() && g_Frame - g_Trail.front().frame >= 45)
        g_Trail.erase(g_Trail.begin());
    if (g_Trail.size() > 80)
        g_Trail.erase(g_Trail.begin());
    g_Bounds = Bounds{};
    g_VehicleBounds = Bounds{};
    ++g_Frame;
}
