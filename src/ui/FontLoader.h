#pragma once

#include "utils/RaiiWrappers.h"

#include <dwrite_3.h>

#include <mutex>
#include <string>
#include <unordered_map>

namespace flextile {

class FontLoader {
public:
    static constexpr ULONGLONG kMaxFontFileBytes = 50ULL * 1024ULL * 1024ULL; // 50 MB

    static FontLoader& Instance();

    void SetDataDir(const std::wstring& dataDir);
    const std::wstring& GetDataDir() const { return dataDir_; }

    bool ImportFontFile(const std::wstring& sourcePath,
                        std::string& outStoredFilename,
                        std::wstring& outFamilyName,
                        std::wstring& outError);

    bool ResolveCustomFont(const std::string& customFontFile,
                           std::wstring& outFamilyName,
                           ComPtr<IDWriteFontCollection1>& outCollection);

    void ClearCache();

private:
    FontLoader() = default;
    ~FontLoader() = default;

    FontLoader(const FontLoader&) = delete;
    FontLoader& operator=(const FontLoader&) = delete;

    static bool ValidateWithDirectWrite(const std::wstring& filePath,
                                        std::wstring& outFamilyName,
                                        ComPtr<IDWriteFontCollection1>& outCollection,
                                        std::wstring& outError);

    struct LoadedFontEntry {
        std::wstring familyName;
        ComPtr<IDWriteFontCollection1> collection;
        bool valid = false;
    };

    std::mutex mutex_;
    std::wstring dataDir_;
    std::unordered_map<std::string, LoadedFontEntry> cache_;
};

} // namespace flextile
