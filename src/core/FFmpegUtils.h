#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <memory>

namespace media {

struct FormatContextDeleter {
    void operator()(AVFormatContext *p) const noexcept
    {
        if (p)
            avformat_close_input(&p);
    }
};
using FormatContextPtr = std::unique_ptr<AVFormatContext, FormatContextDeleter>;

struct CodecContextDeleter {
    void operator()(AVCodecContext *p) const noexcept
    {
        if (p)
            avcodec_free_context(&p);
    }
};
using CodecContextPtr = std::unique_ptr<AVCodecContext, CodecContextDeleter>;

struct FrameDeleter {
    void operator()(AVFrame *p) const noexcept
    {
        if (p)
            av_frame_free(&p);
    }
};
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;

struct PacketDeleter {
    void operator()(AVPacket *p) const noexcept
    {
        if (p)
            av_packet_free(&p);
    }
};
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;

struct SwrDeleter {
    void operator()(SwrContext *p) const noexcept
    {
        if (p)
            swr_free(&p);
    }
};
using SwrPtr = std::unique_ptr<SwrContext, SwrDeleter>;

using SharedFrame = std::shared_ptr<AVFrame>;

inline SharedFrame cloneFrame(const AVFrame *src)
{
    if (!src)
        return nullptr;
    AVFrame *dst = av_frame_clone(const_cast<AVFrame *>(src));
    return SharedFrame(dst, [](AVFrame *f) { av_frame_free(&f); });
}

inline double ptsToSeconds(int64_t pts, AVRational tb)
{
    if (pts == AV_NOPTS_VALUE)
        return NAN;
    return pts * av_q2d(tb);
}

} // namespace media
