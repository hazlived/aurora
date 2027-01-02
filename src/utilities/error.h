#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace aurora {

using PlatformStatus = std::int32_t;
inline constexpr PlatformStatus StatusOk = 0;
inline constexpr PlatformStatus StatusFail = static_cast<std::int32_t>(0x80004005);

enum class MediaErrorCode {
    None = 0,
    InvalidSource,
    UnsupportedProtocol,
    UnsupportedFormat,
    UnsupportedCodec,
    AccessDenied,
    FileNotFound,
    NetworkUnavailable,
    AuthenticationFailed,
    Timeout,
    DecoderFailure,
    RendererFailure,
    AudioOutputFailure,
    DependencyMissing,
    DatabaseError,
    Cancelled,
    Unknown
};

struct MediaError {
    MediaErrorCode code = MediaErrorCode::None;
    PlatformStatus nativeCode = StatusOk;
    std::wstring category;
    std::wstring userMessage;
    std::wstring technicalDetails;
    std::wstring suggestedAction;
    std::wstring correlationId;

    bool ok() const { return code == MediaErrorCode::None && nativeCode >= 0; }
    std::wstring formatFull() const;
};

MediaError makeError(MediaErrorCode code,
                     std::wstring userMessage,
                     std::wstring technicalDetails = {},
                     std::wstring suggestedAction = {},
                     PlatformStatus nativeCode = StatusFail);

const wchar_t* errorCategoryName(MediaErrorCode code);
MediaError mapMpvError(int mpvError, std::wstring context = {}, std::wstring logSnippet = {});

template <typename T>
struct Result {
    T value{};
    MediaError error{};

    bool succeeded() const { return error.ok(); }
    static Result<T> success(T val) {
        Result<T> r;
        r.value = std::move(val);
        r.error.code = MediaErrorCode::None;
        r.error.nativeCode = StatusOk;
        return r;
    }
    static Result<T> failure(MediaError err) {
        Result<T> r;
        r.error = std::move(err);
        if (r.error.code == MediaErrorCode::None) r.error.code = MediaErrorCode::Unknown;
        if (r.error.nativeCode >= 0) r.error.nativeCode = StatusFail;
        return r;
    }
};

template <>
struct Result<void> {
    MediaError error{};

    bool succeeded() const { return error.ok(); }
    static Result<void> success() {
        Result<void> r;
        r.error.code = MediaErrorCode::None;
        r.error.nativeCode = StatusOk;
        return r;
    }
    static Result<void> failure(MediaError err) {
        Result<void> r;
        r.error = std::move(err);
        if (r.error.code == MediaErrorCode::None) r.error.code = MediaErrorCode::Unknown;
        if (r.error.nativeCode >= 0) r.error.nativeCode = StatusFail;
        return r;
    }
};

using VoidResult = Result<void>;

}  // namespace aurora
