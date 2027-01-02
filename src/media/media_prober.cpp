#include "media_prober.h"
#include "../platform/platform.h"
#include "../utilities/string_utils.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#ifdef _WIN32
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>

#ifndef AV_PROFILE_UNKNOWN
#define AV_PROFILE_UNKNOWN FF_PROFILE_UNKNOWN
#endif

namespace aurora {
namespace {

struct FormatContextGuard {
    AVFormatContext* ctx = nullptr;
    ~FormatContextGuard() {
        if (ctx) avformat_close_input(&ctx);
    }
};

struct CodecContextGuard {
    AVCodecContext* ctx = nullptr;
    ~CodecContextGuard() {
        if (ctx) avcodec_free_context(&ctx);
    }
};

struct FrameGuard {
    AVFrame* frame = av_frame_alloc();
    ~FrameGuard() {
        if (frame) av_frame_free(&frame);
    }
};

struct PacketGuard {
    AVPacket* pkt = av_packet_alloc();
    ~PacketGuard() {
        if (pkt) av_packet_free(&pkt);
    }
};

std::wstring ffmpegErrorText(int errnum) {
    char buf[256]{};
    av_strerror(errnum, buf, sizeof(buf));
    return fromUtf8(buf);
}

std::wstring dictValue(const AVDictionary* dict, const char* key) {
    if (!dict) return {};
    const AVDictionaryEntry* entry = av_dict_get(dict, key, nullptr, AV_DICT_IGNORE_SUFFIX);
    return entry && entry->value ? fromUtf8(entry->value) : std::wstring{};
}

}  // namespace

Result<MediaInfo> MediaProber::probe(const std::wstring& pathOrUrl) {
    if (pathOrUrl.empty()) {
        return Result<MediaInfo>::failure(makeError(
            MediaErrorCode::InvalidSource, L"No media path was provided for probing."));
    }

    const std::string utf8 = toUtf8(pathOrUrl);
    if (utf8.empty()) {
        return Result<MediaInfo>::failure(makeError(
            MediaErrorCode::InvalidSource, L"Media path could not be encoded as UTF-8."));
    }

    FormatContextGuard fmt;
    AVDictionary* opts = nullptr;
    // Limit probe network timeout to 5s if probing a URL
    av_dict_set(&opts, "rw_timeout", "5000000", 0);
    const int openRc = avformat_open_input(&fmt.ctx, utf8.c_str(), nullptr, &opts);
    av_dict_free(&opts);
    if (openRc < 0 || !fmt.ctx) {
        const std::wstring errStr = ffmpegErrorText(openRc);
        const MediaErrorCode code =
            (openRc == AVERROR(ENOENT)) ? MediaErrorCode::FileNotFound :
            (openRc == AVERROR(EACCES)) ? MediaErrorCode::AccessDenied :
            (openRc == AVERROR_INVALIDDATA) ? MediaErrorCode::UnsupportedFormat :
            MediaErrorCode::InvalidSource;
        return Result<MediaInfo>::failure(makeError(
            code,
            L"Could not open media for inspection.",
            L"avformat_open_input failed: " + errStr,
            L"Verify the file is readable and not truncated or corrupt."));
    }

    const int infoRc = avformat_find_stream_info(fmt.ctx, nullptr);
    if (infoRc < 0) {
        return Result<MediaInfo>::failure(makeError(
            MediaErrorCode::UnsupportedFormat,
            L"Could not read stream information from the media container.",
            L"avformat_find_stream_info failed: " + ffmpegErrorText(infoRc),
            L"The file may be truncated or use an unrecognized stream layout."));
    }

    MediaInfo info;
    if (fmt.ctx->iformat) {
        info.container = fromUtf8(fmt.ctx->iformat->name);
        info.containerLongName = fromUtf8(fmt.ctx->iformat->long_name);
    }
    if (fmt.ctx->duration != AV_NOPTS_VALUE && fmt.ctx->duration > 0) {
        info.duration100ns = static_cast<std::uint64_t>(fmt.ctx->duration) * 10ULL;
    }
    info.overallBitrate = fmt.ctx->bit_rate;

    std::error_code ec;
    const std::filesystem::path fsPath = pathFromWide(pathOrUrl);
    if (std::filesystem::exists(fsPath, ec) && std::filesystem::is_regular_file(fsPath, ec)) {
        info.fileSizeBytes = std::filesystem::file_size(fsPath, ec);
    }

    info.title = dictValue(fmt.ctx->metadata, "title");
    info.artist = dictValue(fmt.ctx->metadata, "artist");
    info.album = dictValue(fmt.ctx->metadata, "album");
    const AVDictionaryEntry* tag = nullptr;
#if LIBAVUTIL_VERSION_MAJOR >= 58
    while ((tag = av_dict_iterate(fmt.ctx->metadata, tag))) {
#else
    while ((tag = av_dict_get(fmt.ctx->metadata, "", tag, AV_DICT_IGNORE_SUFFIX))) {
#endif
        if (tag->key && tag->value) {
            info.metadata.emplace_back(fromUtf8(tag->key), fromUtf8(tag->value));
        }
    }

    for (unsigned int i = 0; i < fmt.ctx->nb_chapters; ++i) {
        const AVChapter* ch = fmt.ctx->chapters[i];
        if (!ch) continue;
        ChapterInfo chapter;
        chapter.index = static_cast<int>(i);
        chapter.title = dictValue(ch->metadata, "title");
        if (chapter.title.empty()) {
            chapter.title = L"Chapter " + std::to_wstring(i + 1);
        }
        chapter.startSeconds = static_cast<double>(ch->start) * av_q2d(ch->time_base);
        info.chapters.push_back(std::move(chapter));
    }

    for (unsigned int i = 0; i < fmt.ctx->nb_streams; ++i) {
        const AVStream* stream = fmt.ctx->streams[i];
        if (!stream || !stream->codecpar) continue;
        const AVCodecParameters* par = stream->codecpar;
        const AVCodecDescriptor* desc = avcodec_descriptor_get(par->codec_id);

        StreamInfo s;
        s.index = static_cast<int>(i);
        s.codec = desc && desc->name ? fromUtf8(desc->name) : fromUtf8(avcodec_get_name(par->codec_id));
        s.codecLongName = desc && desc->long_name ? fromUtf8(desc->long_name) : s.codec;
        if (par->profile != AV_PROFILE_UNKNOWN) {
            const char* prof = avcodec_profile_name(par->codec_id, par->profile);
            if (prof) s.profile = fromUtf8(prof);
        }
        s.bitrate = par->bit_rate;
        s.language = dictValue(stream->metadata, "language");
        s.title = dictValue(stream->metadata, "title");
        s.isDefault = (stream->disposition & AV_DISPOSITION_DEFAULT) != 0;
        s.isForced = (stream->disposition & AV_DISPOSITION_FORCED) != 0;

        if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
            if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0) {
                continue;
            }
            s.type = TrackType::Video;
            s.width = par->width;
            s.height = par->height;
            AVRational fr = stream->avg_frame_rate.num > 0 ? stream->avg_frame_rate : stream->r_frame_rate;
            if (fr.num > 0 && fr.den > 0) {
                s.frameRate = av_q2d(fr);
            }
            if (par->format != AV_PIX_FMT_NONE) {
                const char* pixName = av_get_pix_fmt_name(static_cast<AVPixelFormat>(par->format));
                if (pixName) s.pixelFormat = fromUtf8(pixName);
            }
            s.colorSpace = fromUtf8(av_color_space_name(par->color_space));
            s.colorTransfer = fromUtf8(av_color_transfer_name(par->color_trc));
            s.colorPrimaries = fromUtf8(av_color_primaries_name(par->color_primaries));
            s.isHdr = (par->color_trc == AVCOL_TRC_SMPTE2084 || par->color_trc == AVCOL_TRC_ARIB_STD_B67);
            if (s.isHdr) info.isHdr = true;

            if (!info.hasVideo) {
                info.hasVideo = true;
                info.videoCodec = s.codec;
                info.videoWidth = s.width;
                info.videoHeight = s.height;
                info.frameRate = s.frameRate;
            }
            ++info.videoTrackCount;
            info.streams.push_back(std::move(s));
        } else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
            s.type = TrackType::Audio;
            s.sampleRate = par->sample_rate;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
            s.channels = par->ch_layout.nb_channels;
            char layoutBuf[128]{};
            if (av_channel_layout_describe(&par->ch_layout, layoutBuf, sizeof(layoutBuf)) >= 0) {
                s.channelLayout = fromUtf8(layoutBuf);
            }
#else
            s.channels = par->channels;
            char layoutBuf[128]{};
            av_get_channel_layout_string(layoutBuf, sizeof(layoutBuf), par->channels, par->channel_layout);
            if (layoutBuf[0] != '\0') {
                s.channelLayout = fromUtf8(layoutBuf);
            }
#endif
            if (!info.hasAudio) {
                info.hasAudio = true;
                info.audioCodec = s.codec;
                info.audioSampleRate = s.sampleRate;
                info.audioChannels = s.channels;
            }
            ++info.audioTrackCount;
            info.streams.push_back(std::move(s));
        } else if (par->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            s.type = TrackType::Subtitle;
            ++info.subtitleTrackCount;
            info.streams.push_back(std::move(s));
        }
    }

    if (info.streams.empty()) {
        return Result<MediaInfo>::failure(makeError(
            MediaErrorCode::UnsupportedFormat,
            L"The file contains no recognizable audio, video, or subtitle streams.",
            L"Container: " + info.container));
    }

    return Result<MediaInfo>::success(std::move(info));
}

Result<VideoFrameBgra> MediaProber::extractFrame(const std::wstring& filePath, double seekFractionOrSeconds, bool isFraction, int maxWidth) {
    const std::string utf8 = toUtf8(filePath);
    if (utf8.empty()) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::InvalidSource, L"Invalid file path."));
    }

    FormatContextGuard fmt;
    AVDictionary* openOpts = nullptr;
    if (utf8.rfind("http://", 0) == 0 || utf8.rfind("https://", 0) == 0) {
        av_dict_set(&openOpts, "rw_timeout", "4000000", 0);
        av_dict_set(&openOpts, "user_agent", "Mozilla/5.0", 0);
    }
    const int openRc = avformat_open_input(&fmt.ctx, utf8.c_str(), nullptr, &openOpts);
    av_dict_free(&openOpts);
    if (openRc < 0 || !fmt.ctx) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::InvalidSource, L"Could not open video for thumbnail extraction."));
    }
    if (avformat_find_stream_info(fmt.ctx, nullptr) < 0) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::UnsupportedFormat, L"Could not inspect video streams."));
    }

    int videoIdx = -1;
#if LIBAVFORMAT_VERSION_MAJOR >= 59
    const AVCodec* decoder = nullptr;
#else
    AVCodec* decoder = nullptr;
#endif
    videoIdx = av_find_best_stream(fmt.ctx, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    if (videoIdx < 0 || !decoder) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::UnsupportedCodec, L"No decodable video stream found."));
    }

    CodecContextGuard dec;
    dec.ctx = avcodec_alloc_context3(decoder);
    if (!dec.ctx || avcodec_parameters_to_context(dec.ctx, fmt.ctx->streams[videoIdx]->codecpar) < 0) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::DecoderFailure, L"Could not configure video decoder."));
    }
    if (avcodec_open2(dec.ctx, decoder, nullptr) < 0) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::DecoderFailure, L"Could not open video decoder."));
    }

    double targetSeconds = seekFractionOrSeconds;
    if (isFraction && fmt.ctx->duration > 0) {
        targetSeconds = (static_cast<double>(fmt.ctx->duration) / AV_TIME_BASE) * std::clamp(seekFractionOrSeconds, 0.0, 0.95);
    }
    if (targetSeconds > 0.1) {
        const auto ts = static_cast<int64_t>(targetSeconds * AV_TIME_BASE);
        av_seek_frame(fmt.ctx, -1, ts, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(dec.ctx);
    }

    PacketGuard pkt;
    FrameGuard frame;
    bool gotFrame = false;
    int packetsChecked = 0;
    while (!gotFrame && packetsChecked < 200 && av_read_frame(fmt.ctx, pkt.pkt) >= 0) {
        if (pkt.pkt->stream_index == videoIdx) {
            ++packetsChecked;
            if (avcodec_send_packet(dec.ctx, pkt.pkt) >= 0) {
                if (avcodec_receive_frame(dec.ctx, frame.frame) >= 0) {
                    gotFrame = true;
                }
            }
        }
        av_packet_unref(pkt.pkt);
    }
    if (!gotFrame) {
        avcodec_send_packet(dec.ctx, nullptr);
        if (avcodec_receive_frame(dec.ctx, frame.frame) >= 0) gotFrame = true;
    }
    if (!gotFrame || frame.frame->width <= 0 || frame.frame->height <= 0) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::DecoderFailure, L"Could not decode a video frame."));
    }

    int outW = frame.frame->width;
    int outH = frame.frame->height;
    if (maxWidth > 0 && outW > maxWidth) {
        outH = std::max(1, (outH * maxWidth) / outW);
        outW = maxWidth;
    }

    SwsContext* sws = sws_getContext(
        frame.frame->width, frame.frame->height, static_cast<AVPixelFormat>(frame.frame->format),
        outW, outH, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::RendererFailure, L"Could not initialize frame scaler."));
    }

    VideoFrameBgra out;
    out.width = outW;
    out.height = outH;
    out.pixels.resize(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4ULL);
    uint8_t* dstData[4] = {out.pixels.data(), nullptr, nullptr, nullptr};
    int dstLinesize[4] = {outW * 4, 0, 0, 0};
    sws_scale(sws, frame.frame->data, frame.frame->linesize, 0, frame.frame->height, dstData, dstLinesize);
    sws_freeContext(sws);
    return Result<VideoFrameBgra>::success(std::move(out));
}

Result<VideoFrameBgra> MediaProber::decodeImageFromUrl(const std::wstring& imageUrl, int maxWidth, int timeoutMs) {
    if (imageUrl.empty() || (imageUrl.rfind(L"http://", 0) != 0 && imageUrl.rfind(L"https://", 0) != 0)) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::InvalidSource, L"Invalid HTTP image URL."));
    }

    const platform::HttpResponse httpRes = platform::httpGet(imageUrl, timeoutMs, 16ULL * 1024ULL * 1024ULL);
    if (!httpRes.ok() || httpRes.body.empty()) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::NetworkUnavailable, L"Failed to download thumbnail image."));
    }
    const std::vector<std::uint8_t>& rawBytes = httpRes.body;

    Result<VideoFrameBgra> decoded = Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::DecoderFailure, L"Image decoding failed."));

#ifdef _WIN32
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInitCom = (coHr == S_OK || coHr == S_FALSE);
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        Microsoft::WRL::ComPtr<IStream> memStream;
        if (SUCCEEDED(hr)) {
            memStream.Attach(SHCreateMemStream(rawBytes.data(), static_cast<UINT>(rawBytes.size())));
            if (!memStream) hr = E_OUTOFMEMORY;
        }
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        if (SUCCEEDED(hr)) {
            hr = factory->CreateDecoderFromStream(memStream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
        }
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> wicFrame;
        if (SUCCEEDED(hr)) {
            hr = decoder->GetFrame(0, &wicFrame);
        }
        UINT imgW = 0, imgH = 0;
        if (SUCCEEDED(hr)) {
            hr = wicFrame->GetSize(&imgW, &imgH);
        }
        if (SUCCEEDED(hr) && imgW > 0 && imgH > 0) {
            UINT dstW = imgW;
            UINT dstH = imgH;
            if (maxWidth > 0 && static_cast<int>(dstW) > maxWidth) {
                dstH = (std::max)(1U, (imgH * static_cast<UINT>(maxWidth)) / imgW);
                dstW = static_cast<UINT>(maxWidth);
            }
            Microsoft::WRL::ComPtr<IWICBitmapSource> srcBmp = wicFrame;
            if (dstW != imgW || dstH != imgH) {
                Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
                if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
                    SUCCEEDED(scaler->Initialize(wicFrame.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
                    srcBmp = scaler;
                } else {
                    dstW = imgW;
                    dstH = imgH;
                }
            }
            Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
            if (SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
                SUCCEEDED(converter->Initialize(srcBmp.Get(), GUID_WICPixelFormat32bppBGRA,
                                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                VideoFrameBgra out;
                out.width = static_cast<int>(dstW);
                out.height = static_cast<int>(dstH);
                out.pixels.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4ULL);
                if (SUCCEEDED(converter->CopyPixels(nullptr, dstW * 4, static_cast<UINT>(out.pixels.size()), out.pixels.data()))) {
                    decoded = Result<VideoFrameBgra>::success(std::move(out));
                }
            }
        }
    }
    if (didInitCom) CoUninitialize();
    if (decoded.succeeded()) return decoded;
#endif

    // Fallback: decode in-memory bytes via FFmpeg AVIOContext (handles WebP/AVIF when WIC WebP codec is missing)
    struct MemBio {
        const uint8_t* data;
        size_t size;
        size_t pos;
    };
    auto readCb = [](void* opaque, uint8_t* buf, int bufSize) -> int {
        auto* m = static_cast<MemBio*>(opaque);
        if (!m || m->pos >= m->size) return AVERROR_EOF;
        const size_t avail = m->size - m->pos;
        const size_t take = (std::min)(avail, static_cast<size_t>(bufSize));
        memcpy(buf, m->data + m->pos, take);
        m->pos += take;
        return static_cast<int>(take);
    };
    auto seekCb = [](void* opaque, int64_t offset, int whence) -> int64_t {
        auto* m = static_cast<MemBio*>(opaque);
        if (!m) return -1;
        if (whence == AVSEEK_SIZE) return static_cast<int64_t>(m->size);
        int64_t next = 0;
        if (whence == SEEK_SET) next = offset;
        else if (whence == SEEK_CUR) next = static_cast<int64_t>(m->pos) + offset;
        else if (whence == SEEK_END) next = static_cast<int64_t>(m->size) + offset;
        else return -1;
        if (next < 0 || static_cast<size_t>(next) > m->size) return -1;
        m->pos = static_cast<size_t>(next);
        return next;
    };

    MemBio bio{rawBytes.data(), rawBytes.size(), 0};
    constexpr int kBioBuf = 8192;
    auto* bioBuf = static_cast<uint8_t*>(av_malloc(kBioBuf));
    if (!bioBuf) return decoded;
    AVIOContext* avio = avio_alloc_context(bioBuf, kBioBuf, 0, &bio, readCb, nullptr, seekCb);
    if (!avio) {
        av_free(bioBuf);
        return decoded;
    }

    {
        FormatContextGuard fmt;
        fmt.ctx = avformat_alloc_context();
        if (!fmt.ctx) {
            av_freep(&avio->buffer);
            avio_context_free(&avio);
            return decoded;
        }
        fmt.ctx->pb = avio;
        fmt.ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

        if (avformat_open_input(&fmt.ctx, "", nullptr, nullptr) >= 0 && fmt.ctx &&
            avformat_find_stream_info(fmt.ctx, nullptr) >= 0) {
#if LIBAVFORMAT_VERSION_MAJOR >= 59
            const AVCodec* decCodec = nullptr;
#else
            AVCodec* decCodec = nullptr;
#endif
            const int vIdx = av_find_best_stream(fmt.ctx, AVMEDIA_TYPE_VIDEO, -1, -1, &decCodec, 0);
            if (vIdx >= 0 && decCodec) {
                CodecContextGuard dec;
                dec.ctx = avcodec_alloc_context3(decCodec);
                if (dec.ctx && avcodec_parameters_to_context(dec.ctx, fmt.ctx->streams[vIdx]->codecpar) >= 0 &&
                    avcodec_open2(dec.ctx, decCodec, nullptr) >= 0) {
                    PacketGuard pkt;
                    FrameGuard frm;
                    bool got = false;
                    while (!got && av_read_frame(fmt.ctx, pkt.pkt) >= 0) {
                        if (pkt.pkt->stream_index == vIdx && avcodec_send_packet(dec.ctx, pkt.pkt) >= 0 &&
                            avcodec_receive_frame(dec.ctx, frm.frame) >= 0) {
                            got = true;
                        }
                        av_packet_unref(pkt.pkt);
                    }
                    if (!got) {
                        avcodec_send_packet(dec.ctx, nullptr);
                        if (avcodec_receive_frame(dec.ctx, frm.frame) >= 0) got = true;
                    }
                    if (got && frm.frame->width > 0 && frm.frame->height > 0) {
                        int outW = frm.frame->width;
                        int outH = frm.frame->height;
                        if (maxWidth > 0 && outW > maxWidth) {
                            outH = (std::max)(1, (outH * maxWidth) / outW);
                            outW = maxWidth;
                        }
                        SwsContext* sws = sws_getContext(
                            frm.frame->width, frm.frame->height, static_cast<AVPixelFormat>(frm.frame->format),
                            outW, outH, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
                        if (sws) {
                            VideoFrameBgra out;
                            out.width = outW;
                            out.height = outH;
                            out.pixels.resize(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4ULL);
                            uint8_t* dstData[4] = {out.pixels.data(), nullptr, nullptr, nullptr};
                            int dstLs[4] = {outW * 4, 0, 0, 0};
                            sws_scale(sws, frm.frame->data, frm.frame->linesize, 0, frm.frame->height, dstData, dstLs);
                            sws_freeContext(sws);
                            decoded = Result<VideoFrameBgra>::success(std::move(out));
                        }
                    }
                }
            }
        }
        if (fmt.ctx) fmt.ctx->pb = nullptr;
    }
    av_freep(&avio->buffer);
    avio_context_free(&avio);
    return decoded;
}

VideoFrameBgra MediaProber::cropAndScaleBgra(const VideoFrameBgra& src, int sx, int sy, int sw, int sh, int maxWidth) {
    if (src.width <= 0 || src.height <= 0 || src.pixels.empty() || sw <= 0 || sh <= 0) return {};
    const int cx = std::clamp(sx, 0, src.width - 1);
    const int cy = std::clamp(sy, 0, src.height - 1);
    const int cw = std::clamp(sw, 1, src.width - cx);
    const int ch = std::clamp(sh, 1, src.height - cy);

    int dw = cw;
    int dh = ch;
    if (maxWidth > 0 && dw > maxWidth) {
        dh = (std::max)(1, (dh * maxWidth) / dw);
        dw = maxWidth;
    }

    VideoFrameBgra out;
    out.width = dw;
    out.height = dh;
    out.pixels.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4ULL);

    for (int y = 0; y < dh; ++y) {
        const double fy = (dh > 1) ? (static_cast<double>(y) * (ch - 1)) / (dh - 1) : 0.0;
        const int y0 = cy + static_cast<int>(fy);
        const int y1 = (std::min)(cy + ch - 1, y0 + 1);
        const double wy = fy - static_cast<int>(fy);
        for (int x = 0; x < dw; ++x) {
            const double fx = (dw > 1) ? (static_cast<double>(x) * (cw - 1)) / (dw - 1) : 0.0;
            const int x0 = cx + static_cast<int>(fx);
            const int x1 = (std::min)(cx + cw - 1, x0 + 1);
            const double wx = fx - static_cast<int>(fx);

            const size_t i00 = (static_cast<size_t>(y0) * src.width + x0) * 4ULL;
            const size_t i10 = (static_cast<size_t>(y0) * src.width + x1) * 4ULL;
            const size_t i01 = (static_cast<size_t>(y1) * src.width + x0) * 4ULL;
            const size_t i11 = (static_cast<size_t>(y1) * src.width + x1) * 4ULL;
            const size_t di = (static_cast<size_t>(y) * dw + x) * 4ULL;

            for (int c = 0; c < 4; ++c) {
                const double top = src.pixels[i00 + c] * (1.0 - wx) + src.pixels[i10 + c] * wx;
                const double bot = src.pixels[i01 + c] * (1.0 - wx) + src.pixels[i11 + c] * wx;
                out.pixels[di + c] = static_cast<std::uint8_t>(std::clamp(std::lround(top * (1.0 - wy) + bot * wy), 0L, 255L));
            }
        }
    }
    return out;
}

Result<VideoFrameBgra> MediaProber::extractAlbumArt(const std::wstring& filePath, int targetSize) {
    targetSize = std::clamp(targetSize, 64, 512);
    const std::string utf8 = toUtf8(filePath);
    if (utf8.empty()) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::InvalidSource, L"Invalid audio file path."));
    }

    auto decodePacketToSquare = [&](const AVCodecParameters* par, const AVPacket* pkt) -> Result<VideoFrameBgra> {
        const AVCodec* decoder = avcodec_find_decoder(par->codec_id);
        if (!decoder) return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::UnsupportedCodec, L"No decoder for album art."));
        CodecContextGuard dec;
        dec.ctx = avcodec_alloc_context3(decoder);
        if (!dec.ctx || avcodec_parameters_to_context(dec.ctx, par) < 0 || avcodec_open2(dec.ctx, decoder, nullptr) < 0) {
            return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::DecoderFailure, L"Could not open album art decoder."));
        }
        FrameGuard frame;
        if (avcodec_send_packet(dec.ctx, pkt) < 0 || avcodec_receive_frame(dec.ctx, frame.frame) < 0 ||
            frame.frame->width <= 0 || frame.frame->height <= 0) {
            return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::DecoderFailure, L"Could not decode album art."));
        }
        SwsContext* sws = sws_getContext(
            frame.frame->width, frame.frame->height, static_cast<AVPixelFormat>(frame.frame->format),
            targetSize, targetSize, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws) return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::RendererFailure, L"Scaler unavailable."));
        VideoFrameBgra out;
        out.width = targetSize;
        out.height = targetSize;
        out.pixels.resize(static_cast<size_t>(targetSize) * static_cast<size_t>(targetSize) * 4ULL);
        uint8_t* dstData[4] = {out.pixels.data(), nullptr, nullptr, nullptr};
        int dstLinesize[4] = {targetSize * 4, 0, 0, 0};
        sws_scale(sws, frame.frame->data, frame.frame->linesize, 0, frame.frame->height, dstData, dstLinesize);
        sws_freeContext(sws);
        return Result<VideoFrameBgra>::success(std::move(out));
    };

    FormatContextGuard fmt;
    if (avformat_open_input(&fmt.ctx, utf8.c_str(), nullptr, nullptr) >= 0 && fmt.ctx) {
        if (avformat_find_stream_info(fmt.ctx, nullptr) >= 0) {
            for (unsigned int i = 0; i < fmt.ctx->nb_streams; ++i) {
                const AVStream* st = fmt.ctx->streams[i];
                if (st && (st->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0 && st->attached_pic.size > 0 && st->codecpar) {
                    auto res = decodePacketToSquare(st->codecpar, &st->attached_pic);
                    if (res.succeeded()) return res;
                }
            }
        }
    }

    // Fallback: cover.jpg / cover.png / folder.jpg / folder.png in same folder
    std::error_code ec;
    const std::filesystem::path dir = pathFromWide(filePath).parent_path();
    for (const wchar_t* name : {L"cover.jpg", L"cover.png", L"folder.jpg", L"folder.png", L"front.jpg", L"front.png"}) {
        const auto candidate = dir / pathFromWide(name);
        if (std::filesystem::exists(candidate, ec)) {
            auto frame = extractFrame(pathToWide(candidate), 0.0, false, targetSize);
            if (frame.succeeded()) return frame;
        }
    }

    return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::FileNotFound, L"No album art embedded or nearby."));
}

VoidResult MediaProber::savePngFromBgra(const VideoFrameBgra& frame, const std::filesystem::path& outputPath) {
    if (frame.width <= 0 || frame.height <= 0 || frame.pixels.empty()) {
        return VoidResult::failure(makeError(MediaErrorCode::InvalidSource, L"Empty image frame."));
    }
    std::error_code ec;
    if (!outputPath.parent_path().empty()) {
        std::filesystem::create_directories(outputPath.parent_path(), ec);
    }

#ifdef _WIN32
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        return VoidResult::failure(makeError(MediaErrorCode::RendererFailure, L"WIC imaging factory unavailable.", L"CoCreateInstance failed.", {}, hr));
    }

    Microsoft::WRL::ComPtr<IWICStream> stream;
    hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(outputPath.c_str(), GENERIC_WRITE);
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> wicFrame;
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&wicFrame, nullptr);
    if (SUCCEEDED(hr)) hr = wicFrame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = wicFrame->SetSize(static_cast<UINT>(frame.width), static_cast<UINT>(frame.height));
    WICPixelFormatGUID pixFmt = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = wicFrame->SetPixelFormat(&pixFmt);
    if (SUCCEEDED(hr)) {
        hr = wicFrame->WritePixels(
            static_cast<UINT>(frame.height),
            static_cast<UINT>(frame.width * 4),
            static_cast<UINT>(frame.pixels.size()),
            const_cast<BYTE*>(frame.pixels.data()));
    }
    if (SUCCEEDED(hr)) hr = wicFrame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) {
        return VoidResult::failure(makeError(MediaErrorCode::RendererFailure, L"Failed to save PNG thumbnail.", L"WIC PNG encoding failed.", {}, hr));
    }
    return VoidResult::success();
#else
    const AVCodec* pngCodec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    if (!pngCodec) {
        return VoidResult::failure(makeError(MediaErrorCode::RendererFailure, L"PNG encoder is unavailable in libavcodec."));
    }
    CodecContextGuard enc;
    enc.ctx = avcodec_alloc_context3(pngCodec);
    if (!enc.ctx) {
        return VoidResult::failure(makeError(MediaErrorCode::RendererFailure, L"Failed to allocate PNG encoder context."));
    }
    enc.ctx->width = frame.width;
    enc.ctx->height = frame.height;
    enc.ctx->pix_fmt = AV_PIX_FMT_RGBA;
    enc.ctx->time_base = {1, 25};
    if (avcodec_open2(enc.ctx, pngCodec, nullptr) < 0) {
        return VoidResult::failure(makeError(MediaErrorCode::RendererFailure, L"Could not initialize PNG encoder."));
    }

    FrameGuard avf;
    avf.frame->format = AV_PIX_FMT_RGBA;
    avf.frame->width = frame.width;
    avf.frame->height = frame.height;
    if (av_frame_get_buffer(avf.frame, 32) < 0) {
        return VoidResult::failure(makeError(MediaErrorCode::RendererFailure, L"Failed to allocate PNG pixel buffer."));
    }
    SwsContext* sws = sws_getContext(frame.width, frame.height, AV_PIX_FMT_BGRA,
                                     frame.width, frame.height, AV_PIX_FMT_RGBA,
                                     SWS_POINT, nullptr, nullptr, nullptr);
    if (!sws) {
        return VoidResult::failure(makeError(MediaErrorCode::RendererFailure, L"Failed to initialize PNG color converter."));
    }
    const uint8_t* srcSlice[4] = {frame.pixels.data(), nullptr, nullptr, nullptr};
    const int srcStride[4] = {frame.width * 4, 0, 0, 0};
    sws_scale(sws, srcSlice, srcStride, 0, frame.height, avf.frame->data, avf.frame->linesize);
    sws_freeContext(sws);

    PacketGuard pkt;
    if (avcodec_send_frame(enc.ctx, avf.frame) < 0 || avcodec_receive_packet(enc.ctx, pkt.pkt) < 0) {
        return VoidResult::failure(makeError(MediaErrorCode::RendererFailure, L"PNG encoding failed."));
    }
    std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Could not open output PNG file.", outputPath.wstring()));
    }
    out.write(reinterpret_cast<const char*>(pkt.pkt->data), pkt.pkt->size);
    if (!out.good()) {
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Failed while writing PNG file."));
    }
    return VoidResult::success();
#endif
}

}  // namespace aurora
