#include "ui/FontLoader.h"
#include "graphics/GraphicsContext.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <shlobj.h>

#include <cwctype>
#include <vector>

namespace flextile {

namespace {

bool HasValidFontExtension(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = path.substr(dot);
    for (wchar_t& ch : ext) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return ext == L".ttf" || ext == L".otf";
}

bool IsSafeSingleFontFilename(const std::wstring& filename) {
    if (filename.empty() || filename == L"." || filename == L"..") return false;
    for (wchar_t ch : filename) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'\0') return false;
    }
    return HasValidFontExtension(filename);
}

} // namespace

FontLoader& FontLoader::Instance() {
    static FontLoader inst;
    return inst;
}

void FontLoader::SetDataDir(const std::wstring& dataDir) {
    std::lock_guard<std::mutex> lock(mutex_);
    dataDir_ = dataDir;
    cache_.clear();
}

void FontLoader::ClearCache() {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_.clear();
}

bool FontLoader::ValidateWithDirectWrite(const std::wstring& filePath,
                                         std::wstring& outFamilyName,
                                         ComPtr<IDWriteFontCollection1>& outCollection,
                                         std::wstring& outError) {
    outFamilyName.clear();
    outCollection.Reset();

    auto dwrite = GraphicsContext::Instance().GetDWriteFactory();
    if (!dwrite) {
        outError = L"DirectWrite 工厂未初始化。";
        return false;
    }

    if (PathUtils::IsReparsePoint(filePath)) {
        outError = L"拒绝加载符号链接或重解析点字体文件。";
        return false;
    }

    ComPtr<IDWriteFontFile> fontFile;
    HRESULT hr = dwrite->CreateFontFileReference(filePath.c_str(), nullptr, &fontFile);
    if (FAILED(hr) || !fontFile) {
        outError = L"无法创建 DirectWrite 字体文件引用。";
        return false;
    }

    BOOL isSupported = FALSE;
    DWRITE_FONT_FILE_TYPE fileType = DWRITE_FONT_FILE_TYPE_UNKNOWN;
    DWRITE_FONT_FACE_TYPE faceType = DWRITE_FONT_FACE_TYPE_UNKNOWN;
    UINT32 numFaces = 0;
    hr = fontFile->Analyze(&isSupported, &fileType, &faceType, &numFaces);
    if (FAILED(hr) || !isSupported || numFaces == 0) {
        outError = L"文件不是有效的 TrueType / OpenType 字体，或已损坏。";
        return false;
    }

    ComPtr<IDWriteFontSetBuilder1> builder;
    hr = dwrite->CreateFontSetBuilder(&builder);
    if (FAILED(hr) || !builder) {
        outError = L"无法创建 DirectWrite FontSetBuilder1。";
        return false;
    }

    hr = builder->AddFontFile(fontFile.Get());
    if (FAILED(hr)) {
        outError = L"字体文件无法添加到 DirectWrite 字体集。";
        return false;
    }

    ComPtr<IDWriteFontSet> fontSet;
    hr = builder->CreateFontSet(&fontSet);
    if (FAILED(hr) || !fontSet || fontSet->GetFontCount() == 0) {
        outError = L"字体集中未包含可用字形或字体已损坏。";
        return false;
    }

    hr = dwrite->CreateFontCollectionFromFontSet(fontSet.Get(), &outCollection);
    if (FAILED(hr) || !outCollection || outCollection->GetFontFamilyCount() == 0) {
        outError = L"无法从字体集构建 DirectWrite 字体集合。";
        return false;
    }

    ComPtr<IDWriteFontFamily> family;
    hr = outCollection->GetFontFamily(0, &family);
    if (FAILED(hr) || !family) {
        outError = L"无法解析字体家族名称。";
        return false;
    }

    ComPtr<IDWriteLocalizedStrings> names;
    hr = family->GetFamilyNames(&names);
    if (FAILED(hr) || !names || names->GetCount() == 0) {
        outError = L"字体缺少有效的家族名称表。";
        return false;
    }

    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(names->FindLocaleName(L"en-us", &index, &exists)) || !exists) {
        index = 0;
    }
    UINT32 len = 0;
    if (FAILED(names->GetStringLength(index, &len)) || len == 0) {
        outError = L"字体家族名称为空。";
        return false;
    }

    std::wstring familyName(len + 1, L'\0');
    if (FAILED(names->GetString(index, familyName.data(), len + 1))) {
        outError = L"读取字体家族名称失败。";
        return false;
    }
    familyName.resize(len);
    outFamilyName = std::move(familyName);
    return !outFamilyName.empty();
}

bool FontLoader::ImportFontFile(const std::wstring& sourcePath,
                                std::string& outStoredFilename,
                                std::wstring& outFamilyName,
                                std::wstring& outError) {
    outStoredFilename.clear();
    outFamilyName.clear();
    outError.clear();

    if (!HasValidFontExtension(sourcePath)) {
        outError = L"仅支持导入 .ttf 或 .otf 字体文件。";
        Logger::Warning(L"FontLoader rejected non-ttf/otf file: " + sourcePath);
        return false;
    }

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!::GetFileAttributesExW(sourcePath.c_str(), GetFileExInfoStandard, &fad) ||
        (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        outError = L"无法读取所选字体文件。";
        return false;
    }

    ULONGLONG fileSize = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    if (fileSize == 0 || fileSize > kMaxFontFileBytes) {
        outError = L"字体文件大小必须大于 0 且不超过 50MB。";
        Logger::Warning(L"FontLoader rejected oversized/empty font file: " + sourcePath);
        return false;
    }

    // Validate with DirectWrite BEFORE copying to data/fonts/
    ComPtr<IDWriteFontCollection1> collection;
    if (!ValidateWithDirectWrite(sourcePath, outFamilyName, collection, outError)) {
        Logger::Warning(L"FontLoader DirectWrite validation failed for " + sourcePath + L": " + outError);
        return false;
    }

    std::wstring dataDirCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        dataDirCopy = dataDir_;
    }
    if (dataDirCopy.empty()) {
        outError = L"应用数据目录未初始化。";
        return false;
    }

    std::wstring fontsDir = PathUtils::JoinPath(dataDirCopy, L"fonts");
    int dirRes = ::SHCreateDirectoryExW(nullptr, fontsDir.c_str(), nullptr);
    if (dirRes != ERROR_SUCCESS && dirRes != ERROR_ALREADY_EXISTS && dirRes != ERROR_FILE_EXISTS) {
        outError = L"无法创建 data/fonts 目录。";
        return false;
    }

    size_t sep = sourcePath.find_last_of(L"\\/");
    std::wstring fileName = (sep == std::wstring::npos) ? sourcePath : sourcePath.substr(sep + 1);
    if (!IsSafeSingleFontFilename(fileName)) {
        outError = L"字体文件名不合法。";
        return false;
    }

    std::wstring destPath = PathUtils::JoinPath(fontsDir, fileName);
    if (!::CopyFileW(sourcePath.c_str(), destPath.c_str(), FALSE)) {
        outError = L"复制字体文件到 data/fonts 失败，错误码：" + std::to_wstring(::GetLastError());
        Logger::Error(L"FontLoader CopyFileW failed: " + outError);
        return false;
    }

    outStoredFilename = PathUtils::WideToUtf8(fileName);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        LoadedFontEntry entry;
        entry.familyName = outFamilyName;
        entry.collection = collection;
        entry.valid = true;
        cache_[outStoredFilename] = std::move(entry);
    }

    Logger::Info(L"Imported custom font: " + fileName + L" (family=" + outFamilyName + L")");
    return true;
}

bool FontLoader::ResolveCustomFont(const std::string& customFontFile,
                                     std::wstring& outFamilyName,
                                     ComPtr<IDWriteFontCollection1>& outCollection) {
    outFamilyName.clear();
    outCollection.Reset();
    if (customFontFile.empty()) {
        return false;
    }

    std::wstring wFile = PathUtils::Utf8ToWide(customFontFile);
    if (!IsSafeSingleFontFilename(wFile)) {
        Logger::Warning(L"Invalid customFontFile name rejected: " + wFile);
        return false;
    }

    std::wstring dataDirCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = cache_.find(customFontFile);
        if (it != cache_.end()) {
            if (it->second.valid && it->second.collection) {
                outFamilyName = it->second.familyName;
                outCollection = it->second.collection;
                return true;
            }
            return false;
        }
        dataDirCopy = dataDir_;
    }

    if (dataDirCopy.empty()) {
        return false;
    }

    std::wstring fullPath = PathUtils::JoinPath(PathUtils::JoinPath(dataDirCopy, L"fonts"), wFile);
    DWORD attrs = ::GetFileAttributesW(fullPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        Logger::Warning(L"Custom font file missing in data/fonts (falling back to system font): " + wFile);
        std::lock_guard<std::mutex> lock(mutex_);
        cache_[customFontFile] = LoadedFontEntry{{}, nullptr, false};
        return false;
    }

    std::wstring familyName;
    ComPtr<IDWriteFontCollection1> collection;
    std::wstring err;
    bool ok = ValidateWithDirectWrite(fullPath, familyName, collection, err);
    if (!ok) {
        Logger::Warning(L"Custom font file failed to load (falling back to system font): " + wFile + L" - " + err);
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        cache_[customFontFile] = LoadedFontEntry{familyName, collection, ok};
    }

    if (ok) {
        outFamilyName = std::move(familyName);
        outCollection = std::move(collection);
    }
    return ok;
}

} // namespace flextile
