#pragma once

#include "core/ConfigSchema.h"

#include <windows.h>

#include <string>

namespace flextile::ShellHelper {

bool ResolveTargetPath(const std::wstring& targetPath, std::wstring& outResolved);
bool IsTargetValid(const std::wstring& targetPath);

bool LaunchItem(const TileItemConfig& item, HWND ownerHwnd, std::wstring& outError);
bool OpenItemLocation(const std::wstring& targetPath, std::wstring& outError);

} // namespace flextile::ShellHelper
