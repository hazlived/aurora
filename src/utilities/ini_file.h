#pragma once

#include "../utilities/string_utils.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace aurora::ini {

using Document = std::map<std::wstring, std::map<std::wstring, std::wstring>>;

/** Parse a UTF-8 (or legacy Windows UTF-16LE BOM) INI file into section->key->value map. */
inline Document parseFile(const std::filesystem::path& filePath) {
    Document doc;
    std::ifstream in(filePath, std::ios::binary);
    if (!in) return doc;

    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return doc;

    std::wstring text;
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
            const wchar_t ch = static_cast<wchar_t>(
                static_cast<unsigned char>(bytes[i]) | (static_cast<unsigned char>(bytes[i + 1]) << 8));
            text.push_back(ch);
        }
    } else {
        if (bytes.size() >= 3 &&
            static_cast<unsigned char>(bytes[0]) == 0xEF &&
            static_cast<unsigned char>(bytes[1]) == 0xBB &&
            static_cast<unsigned char>(bytes[2]) == 0xBF) {
            bytes.erase(0, 3);
        }
        text = fromUtf8(bytes);
    }

    std::wstring curSection;
    std::wstringstream ss(text);
    std::wstring line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const std::wstring trimmed = trim(line);
        if (trimmed.empty() || trimmed[0] == L';' || trimmed[0] == L'#') continue;
        if (trimmed.front() == L'[' && trimmed.back() == L']' && trimmed.size() >= 2) {
            curSection = trim(trimmed.substr(1, trimmed.size() - 2));
            continue;
        }
        const size_t eq = trimmed.find(L'=');
        if (eq != std::wstring::npos && eq > 0) {
            const std::wstring key = trim(trimmed.substr(0, eq));
            const std::wstring val = trimmed.substr(eq + 1);
            doc[curSection][key] = val;
        }
    }
    return doc;
}

inline std::wstring getString(const Document& doc, const std::wstring& section, const std::wstring& key,
                              const std::wstring& defVal = {}) {
    const auto sit = doc.find(section);
    if (sit == doc.end()) return defVal;
    const auto kit = sit->second.find(key);
    return (kit == sit->second.end()) ? defVal : kit->second;
}

inline int getInt(const Document& doc, const std::wstring& section, const std::wstring& key, int defVal = 0) {
    const std::wstring val = getString(doc, section, key);
    if (val.empty()) return defVal;
    try {
        return std::stoi(val);
    } catch (...) {
        return defVal;
    }
}

inline double getDouble(const Document& doc, const std::wstring& section, const std::wstring& key, double defVal = 0.0) {
    const std::wstring val = getString(doc, section, key);
    if (val.empty()) return defVal;
    try {
        return std::stod(val);
    } catch (...) {
        return defVal;
    }
}

inline void setString(Document& doc, const std::wstring& section, const std::wstring& key, const std::wstring& value) {
    doc[section][key] = value;
}

inline void removeSection(Document& doc, const std::wstring& section) {
    doc.erase(section);
}

inline bool writeFile(const std::filesystem::path& filePath, const Document& doc) {
    std::error_code ec;
    if (!filePath.parent_path().empty()) {
        std::filesystem::create_directories(filePath.parent_path(), ec);
    }
    std::wstringstream ss;
    bool first = true;
    for (const auto& [sec, kv] : doc) {
        if (!first) ss << L"\n";
        first = false;
        ss << L"[" << sec << L"]\n";
        for (const auto& [k, v] : kv) {
            ss << k << L"=" << v << L"\n";
        }
    }
    const std::string utf8 = toUtf8(ss.str());
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    return out.good();
}

}  // namespace aurora::ini
