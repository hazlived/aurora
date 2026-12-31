#pragma once

#include <windows.h>
#include <optional>
#include <string>

namespace aurora {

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
    HRESULT nativeCode = S_OK;
    std::wstring category;
    std::wstring userMessage;
    std::wstring technicalDetails;
    std::wstring suggestedAction;
    std::wstring correlationId;

    bool ok() const { return code == MediaErrorCode::None && SUCCEEDED(nativeCode); }
    std::wstring formatFull() const;
};

MediaError makeError(MediaErrorCode code,
                     std::wstring userMessage,
                     std::wstring technicalDetails = {},
                     std::wstring suggestedAction = {},
                     HRESULT nativeCode = E_FAIL);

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
        r.error.nativeCode = S_OK;
        return r;
    }
    static Result<T> failure(MediaError err) {
        Result<T> r;
        r.error = std::move(err);
        if (r.error.code == MediaErrorCode::None) r.error.code = MediaErrorCode::Unknown;
        if (SUCCEEDED(r.error.nativeCode)) r.error.nativeCode = E_FAIL;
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
        r.error.nativeCode = S_OK;
        return r;
    }
    static Result<void> failure(MediaError err) {
        Result<void> r;
        r.error = std::move(err);
        if (r.error.code == MediaErrorCode::None) r.error.code = MediaErrorCode::Unknown;
        if (SUCCEEDED(r.error.nativeCode)) r.error.nativeCode = E_FAIL;
        return r;
    }
};

using VoidResult = Result<void>;

}  // namespace aurora
