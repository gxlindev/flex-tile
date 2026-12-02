#pragma once

#include <string>
#include <unordered_map>

namespace flextile {

class I18n {
public:
    static I18n& Instance();

    void Initialize(const std::wstring& dataDir, const std::string& langCode);
    bool SetLanguage(const std::string& langCode);

    const std::string& GetCurrentLanguage() const { return currentLang_; }
    std::wstring Tr(const char* key) const;

private:
    I18n() = default;
    void InitFallback();
    bool LoadFromFile(const std::wstring& filePath);

    std::wstring dataDir_;
    std::string currentLang_ = "zh-CN";
    std::unordered_map<std::string, std::wstring> activeMap_;
    std::unordered_map<std::string, std::wstring> fallbackMap_;
};

inline std::wstring Tr(const char* key) {
    return I18n::Instance().Tr(key);
}

} // namespace flextile
