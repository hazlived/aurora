#include "error.h"
#include "string_utils.h"

#include <mpv/client.h>
#include <sstream>

namespace aurora {

const wchar_t* errorCategoryName(MediaErrorCode code) {
    switch (code) {
    case MediaErrorCode::None: return L"None";
    case MediaErrorCode::InvalidSource: return L"InvalidSource";
    case MediaErrorCode::UnsupportedProtocol: return L"UnsupportedProtocol";
    case MediaErrorCode::UnsupportedFormat: return L"UnsupportedFormat";
    case MediaErrorCode::UnsupportedCodec: return L"UnsupportedCodec";
    case MediaErrorCode::AccessDenied: return L"AccessDenied";
    case MediaErrorCode::FileNotFound: return L"FileNotFound";
    case MediaErrorCode::NetworkUnavailable: return L"NetworkUnavailable";
    case MediaErrorCode::AuthenticationFailed: return L"AuthenticationFailed";
    case MediaErrorCode::Timeout: return L"Timeout";
    case MediaErrorCode::DecoderFailure: return L"DecoderFailure";
    case MediaErrorCode::RendererFailure: return L"RendererFailure";
    case MediaErrorCode::AudioOutputFailure: return L"AudioOutputFailure";
    case MediaErrorCode::DependencyMissing: return L"DependencyMissing";
    case MediaErrorCode::DatabaseError: return L"DatabaseError";
    case MediaErrorCode::Cancelled: return L"Cancelled";
    case MediaErrorCode::Unknown: default: return L"Unknown";
    }
}

std::wstring MediaError::formatFull() const {
    std::wostringstream ss;
    ss << (userMessage.empty() ? L"An unexpected error occurred." : userMessage);
    if (!suggestedAction.empty()) ss << L"\n\nSuggested action: " << suggestedAction;
    if (!technicalDetails.empty()) ss << L"\n\nTechnical details: " << technicalDetails;
    if (!category.empty()) ss << L"\nCategory: " << category;
    if (!correlationId.empty()) ss << L" (" << correlationId << L")";
    return ss.str();
}

MediaError makeError(MediaErrorCode code,
                     std::wstring userMessage,
                     std::wstring technicalDetails,
                     std::wstring suggestedAction,
                     PlatformStatus nativeCode) {
    MediaError err;
    err.code = code;
    err.nativeCode = nativeCode;
    err.category = errorCategoryName(code);
    err.userMessage = std::move(userMessage);
    err.technicalDetails = redactSensitiveText(technicalDetails);
    err.suggestedAction = std::move(suggestedAction);
    err.correlationId = generateCorrelationId();
    return err;
}

MediaError mapMpvError(int mpvError, std::wstring context, std::wstring logSnippet) {
    const std::wstring mpvText = fromUtf8(mpv_error_string(mpvError));
    std::wstring details = context;
    if (!mpvText.empty()) {
        if (!details.empty()) details += L" — ";
        details += L"mpv: " + mpvText + L" (" + std::to_wstring(mpvError) + L")";
    }
    if (!logSnippet.empty()) {
        details += L"\n" + logSnippet;
    }
    const PlatformStatus statusCode = mpvError < 0 ? static_cast<PlatformStatus>(mpvError) : StatusFail;
    const PlatformStatus nomemCode = static_cast<PlatformStatus>(0x8007000E);
    const PlatformStatus invArgCode = static_cast<PlatformStatus>(0x80070057);

    switch (mpvError) {
    case MPV_ERROR_LOADING_FAILED:
        return makeError(MediaErrorCode::InvalidSource,
                         L"The media source could not be loaded.",
                         details,
                         L"Verify the file exists, is not corrupted, or check network connectivity and URL validity.",
                         statusCode);
    case MPV_ERROR_UNKNOWN_FORMAT:
        return makeError(MediaErrorCode::UnsupportedFormat,
                         L"The container or stream format is unrecognized or unsupported.",
                         details,
                         L"Check the file with Media Information or try remuxing it with Tools -> Convert / Remux.",
                         statusCode);
    case MPV_ERROR_UNSUPPORTED:
        return makeError(MediaErrorCode::UnsupportedCodec,
                         L"This media uses an unsupported codec or feature.",
                         details,
                         L"Try software decoding in Video Adjustments or inspect the stream codecs in Media Information.",
                         statusCode);
    case MPV_ERROR_AO_INIT_FAILED:
        return makeError(MediaErrorCode::AudioOutputFailure,
                         L"Audio output device initialization failed.",
                         details,
                         L"Check your audio output device in Audio -> Audio Tracks & Output.",
                         statusCode);
    case MPV_ERROR_VO_INIT_FAILED:
        return makeError(MediaErrorCode::RendererFailure,
                         L"Video renderer initialization failed.",
                         details,
                         L"Try switching hardware decoding to Software (No) in Video Adjustments.",
                         statusCode);
    case MPV_ERROR_NOMEM:
        return makeError(MediaErrorCode::DecoderFailure,
                         L"Insufficient memory to decode or render this media.",
                         details,
                         L"Close other applications or lower the network cache size in Preferences.",
                         nomemCode);
    case MPV_ERROR_INVALID_PARAMETER:
    case MPV_ERROR_OPTION_ERROR:
    case MPV_ERROR_OPTION_FORMAT:
    case MPV_ERROR_OPTION_NOT_FOUND:
        return makeError(MediaErrorCode::InvalidSource,
                         L"Invalid playback parameter or option.",
                         details,
                         L"Reset modified video/audio filters or shader settings to defaults.",
                         invArgCode);
    default:
        return makeError(MediaErrorCode::Unknown,
                         L"Playback encountered an unexpected error.",
                         details,
                         L"Open Tools -> Diagnostics / Logs for detailed troubleshooting information.",
                         statusCode);
    }
}

}  // namespace aurora
