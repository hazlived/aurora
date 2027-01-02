#include "credential_store.h"
#include "../utilities/string_utils.h"

#ifdef _WIN32
#include <windows.h>
#include <wincred.h>
#else
#include <libsecret/secret.h>
#endif
#include <algorithm>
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

#ifndef _WIN32
const SecretSchema* auroraCredentialSchema() {
    static const SecretSchema schema = {
        "org.aurora.Player.NetworkCredentials",
        SECRET_SCHEMA_NONE,
        {
            {"target", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {"username", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, static_cast<SecretSchemaAttributeType>(0)}
        }
    };
    return &schema;
}
#endif

}  // namespace

std::wstring CredentialStore::targetKeyForUrl(const std::wstring& url) {
    return TargetPrefix + extractHostForTarget(url);
}

VoidResult CredentialStore::save(const std::wstring& targetKey, const NetworkCredentials& creds) {
    if (targetKey.empty() || creds.username.empty()) {
        return VoidResult::failure(makeError(MediaErrorCode::InvalidSource, L"Credential target or username is empty."));
    }
    std::string utf8Pass = toUtf8(creds.password);
#ifdef _WIN32
    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(targetKey.c_str());
    cred.CredentialBlobSize = static_cast<DWORD>(utf8Pass.size());
    cred.CredentialBlob = reinterpret_cast<LPBYTE>(utf8Pass.data());
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    cred.UserName = const_cast<LPWSTR>(creds.username.c_str());

    if (!CredWriteW(&cred, 0)) {
        return VoidResult::failure(makeError(
            MediaErrorCode::AccessDenied,
            L"Could not store credentials in Windows Credential Manager.",
            L"CredWriteW failed",
            {},
            static_cast<PlatformStatus>(HRESULT_FROM_WIN32(GetLastError()))));
    }
    return VoidResult::success();
#else
    const std::string targetUtf8 = toUtf8(targetKey);
    const std::string userUtf8 = toUtf8(creds.username);
    const std::string label = "Aurora Player (" + targetUtf8 + ")";
    GError* gerr = nullptr;
    const gboolean ok = secret_password_store_sync(
        auroraCredentialSchema(),
        SECRET_COLLECTION_DEFAULT,
        label.c_str(),
        utf8Pass.c_str(),
        nullptr,
        &gerr,
        "target", targetUtf8.c_str(),
        "username", userUtf8.c_str(),
        nullptr);
    std::fill(utf8Pass.begin(), utf8Pass.end(), '\0');
    if (!ok) {
        const std::wstring msg = gerr && gerr->message ? fromUtf8(gerr->message) : L"Secret Service write failed.";
        if (gerr) g_error_free(gerr);
        return VoidResult::failure(makeError(
            MediaErrorCode::AccessDenied,
            L"Could not store credentials in desktop keyring (libsecret).",
            msg));
    }
    return VoidResult::success();
#endif
}

Result<NetworkCredentials> CredentialStore::load(const std::wstring& targetKey) {
#ifdef _WIN32
    PCREDENTIALW raw = nullptr;
    if (!CredReadW(targetKey.c_str(), CRED_TYPE_GENERIC, 0, &raw) || !raw) {
        return Result<NetworkCredentials>::failure(makeError(
            MediaErrorCode::FileNotFound,
            L"No stored credentials found.",
            L"CredReadW returned not found",
            {},
            static_cast<PlatformStatus>(HRESULT_FROM_WIN32(GetLastError()))));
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
#else
    const std::string targetUtf8 = toUtf8(targetKey);
    GError* gerr = nullptr;
    GHashTable* attrs = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(attrs, const_cast<char*>("target"), const_cast<char*>(targetUtf8.c_str()));
    GList* items = secret_service_search_sync(
        nullptr, auroraCredentialSchema(), attrs,
        static_cast<SecretSearchFlags>(SECRET_SEARCH_UNLOCK | SECRET_SEARCH_LOAD_SECRETS),
        nullptr, &gerr);
    g_hash_table_unref(attrs);

    if (gerr) {
        const std::wstring msg = gerr->message ? fromUtf8(gerr->message) : L"Secret Service search failed.";
        g_error_free(gerr);
        return Result<NetworkCredentials>::failure(makeError(MediaErrorCode::AccessDenied, L"Keyring access failed.", msg));
    }
    if (!items) {
        return Result<NetworkCredentials>::failure(makeError(MediaErrorCode::FileNotFound, L"No stored credentials found."));
    }

    NetworkCredentials out;
    auto* item = static_cast<SecretItem*>(items->data);
    GHashTable* itemAttrs = secret_item_get_attributes(item);
    if (itemAttrs) {
        if (const auto* u = static_cast<const char*>(g_hash_table_lookup(itemAttrs, "username"))) {
            out.username = fromUtf8(u);
        }
        g_hash_table_unref(itemAttrs);
    }
    if (SecretValue* sv = secret_item_get_secret(item)) {
        gsize len = 0;
        const gchar* sec = secret_value_get(sv, &len);
        if (sec && len > 0) out.password = fromUtf8(std::string_view(sec, len));
        secret_value_unref(sv);
    }
    g_list_free_full(items, g_object_unref);
    return Result<NetworkCredentials>::success(std::move(out));
#endif
}

VoidResult CredentialStore::remove(const std::wstring& targetKey) {
#ifdef _WIN32
    if (!CredDeleteW(targetKey.c_str(), CRED_TYPE_GENERIC, 0)) {
        const DWORD err = GetLastError();
        if (err != ERROR_NOT_FOUND) {
            return VoidResult::failure(makeError(
                MediaErrorCode::AccessDenied, L"Could not remove credentials.", {}, {},
                static_cast<PlatformStatus>(HRESULT_FROM_WIN32(err))));
        }
    }
    return VoidResult::success();
#else
    const std::string targetUtf8 = toUtf8(targetKey);
    GError* gerr = nullptr;
    secret_password_clear_sync(
        auroraCredentialSchema(),
        nullptr,
        &gerr,
        "target", targetUtf8.c_str(),
        nullptr);
    if (gerr) {
        const std::wstring msg = gerr->message ? fromUtf8(gerr->message) : L"Keyring clear failed.";
        g_error_free(gerr);
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Could not remove credentials.", msg));
    }
    return VoidResult::success();
#endif
}

}  // namespace aurora
