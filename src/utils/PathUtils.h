#pragma once

#include <string>

namespace flextile::PathUtils {

std::wstring Utf8ToWide(const std::string& utf8);
std::string WideToUtf8(const std::wstring& wide);

std::wstring GetExecutableDirectory();
std::wstring GetLocalAppDataDirectory();
std::wstring EnsureTrailingSlash(const std::wstring& path);
std::wstring JoinPath(const std::wstring& dir, const std::wstring& name);

bool IsReparsePoint(const std::wstring& path);
bool ResolveFinalPath(const std::wstring& path, std::wstring& outFinalPath);

bool IsPathInsideDataDir(const std::wstring& canonicalDataDirWithSlash,
                         const std::wstring& targetPath,
                         bool targetMustExist);

bool IsWhitelistedDeletableFilename(const std::wstring& filename);

bool SafeDeleteDataFile(const std::wstring& dataDir, const std::wstring& targetPath);

} // namespace flextile::PathUtils
