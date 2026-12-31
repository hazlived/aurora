#include "credential_store.h"
#include "../utilities/string_utils.h"

#include <windows.h>
#include <wincred.h>
#include <cstring>

namespace aurora {
namespace {

constexpr wchar_t TargetPrefix[] = L"AuroraPlayer:net:";

std::wstring extractHostForTarget(const std::wstring& url) {
    const size_t schemePos = url.find(L"://");
    if (schemePos == std::wstring::npos) return url;
    const size_t start = schemePos + 3;
    const size_t end = url.find_first_of(L"/?#", start);
    std::wstring auth = url.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
    const size_t atPos = auth.rfind(L'@');
    if (atPos != std::wstring::npos) auth = auth.substr(atPos + 1);
    return toLower(url.substr(0, schemePos)) + L"://" + toLower(auth);
}

}  // namespace

std::wstring CredentialStore::targetKeyForUrl(const std::wstring& url) {
    return TargetPrefix + extractHostForTarget(url);
}

VoidResult CredentialStore::save(const std::wstring& targetKey, const NetworkCredentials& creds) {
    if (targetKey.empty() || creds.username.empty()) {
        return VoidResult::failure(makeError(MediaErrorCode::InvalidSource, L"Credential target or username is empty."));
    }
    const std::string utf8Pass = toUtf8(creds.password);
    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(targetKey.c_str());
    cred.CredentialBlobSize = static_cast<DWORD>(utf8Pass.size());
    cred.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(utf8Pass.data()));
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    cred.UserName = const_cast<LPWSTR>(creds.username.c_str());

    if (!CredWriteW(&cred, 0)) {
        return VoidResult::failure(makeError(
            MediaErrorCode::AccessDenied,
            L"Could not store credentials in Windows Credential Manager.",
            L"CredWriteW failed",
            {},
            HRESULT_FROM_WIN32(GetLastError())));
    }
    return VoidResult::success();
}

Result<NetworkCredentials> CredentialStore::load(const std::wstring& targetKey) {
    PCREDENTIALW raw = nullptr;
    if (!CredReadW(targetKey.c_str(), CRED_TYPE_GENERIC, 0, &raw) || !raw) {
        return Result<NetworkCredentials>::failure(makeError(
            MediaErrorCode::FileNotFound,
            L"No stored credentials found.",
            L"CredReadW returned not found",
            {},
            HRESULT_FROM_WIN32(GetLastError())));
    }
    NetworkCredentials out;
    if (raw->UserName) out.username = raw->UserName;
    if (raw->CredentialBlob && raw->CredentialBlobSize > 0) {
        std::string utf8Pass(reinterpret_cast<const char*>(raw->CredentialBlob), raw->CredentialBlobSize);
        out.password = fromUtf8(utf8Pass);
        SecureZeroMemory(utf8Pass.data(), utf8Pass.size());
    }
    CredFree(raw);
    return Result<NetworkCredentials>::success(std::move(out));
}

VoidResult CredentialStore::remove(const std::wstring& targetKey) {
    if (!CredDeleteW(targetKey.c_str(), CRED_TYPE_GENERIC, 0)) {
        const DWORD err = GetLastError();
        if (err != ERROR_NOT_FOUND) {
            return VoidResult::failure(makeError(
                MediaErrorCode::AccessDenied, L"Could not remove credentials.", {}, {}, HRESULT_FROM_WIN32(err)));
        }
    }
    return VoidResult::success();
}

}  // namespace aurora
