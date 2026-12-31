#pragma once

#include "../utilities/error.h"
#include <string>

namespace aurora {

struct NetworkCredentials {
    std::wstring username;
    std::wstring password;
};

class CredentialStore {
public:
    static std::wstring targetKeyForUrl(const std::wstring& url);
    static VoidResult save(const std::wstring& targetKey, const NetworkCredentials& creds);
    static Result<NetworkCredentials> load(const std::wstring& targetKey);
    static VoidResult remove(const std::wstring& targetKey);
};

}  // namespace aurora
