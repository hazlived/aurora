#include "media_prober.h"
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

#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <filesystem>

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
        info.duration100ns = static_cast<ULONGLONG>(fmt.ctx->duration) * 10ULL;
    }
    info.overallBitrate = fmt.ctx->bit_rate;

    std::error_code ec;
    const std::filesystem::path fsPath(pathOrUrl);
    if (std::filesystem::exists(fsPath, ec) && std::filesystem::is_regular_file(fsPath, ec)) {
        info.fileSizeBytes = std::filesystem::file_size(fsPath, ec);
    }

    info.title = dictValue(fmt.ctx->metadata, "title");
    info.artist = dictValue(fmt.ctx->metadata, "artist");
    info.album = dictValue(fmt.ctx->metadata, "album");
    const AVDictionaryEntry* tag = nullptr;
    while ((tag = av_dict_iterate(fmt.ctx->metadata, tag))) {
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
            s.channels = par->ch_layout.nb_channels;
            char layoutBuf[128]{};
            if (av_channel_layout_describe(&par->ch_layout, layoutBuf, sizeof(layoutBuf)) >= 0) {
                s.channelLayout = fromUtf8(layoutBuf);
            }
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
    if (avformat_open_input(&fmt.ctx, utf8.c_str(), nullptr, nullptr) < 0 || !fmt.ctx) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::InvalidSource, L"Could not open video for thumbnail extraction."));
    }
    if (avformat_find_stream_info(fmt.ctx, nullptr) < 0) {
        return Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::UnsupportedFormat, L"Could not inspect video streams."));
    }

    int videoIdx = -1;
    const AVCodec* decoder = nullptr;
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
    const std::filesystem::path dir = std::filesystem::path(filePath).parent_path();
    for (const wchar_t* name : {L"cover.jpg", L"cover.png", L"folder.jpg", L"folder.png", L"front.jpg", L"front.png"}) {
        const auto candidate = dir / name;
        if (std::filesystem::exists(candidate, ec)) {
            auto frame = extractFrame(candidate.wstring(), 0.0, false, targetSize);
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
    std::filesystem::create_directories(outputPath.parent_path(), ec);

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
}

}  // namespace aurora
