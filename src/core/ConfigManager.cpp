#include "core/ConfigManager.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"
#include "utils/RaiiWrappers.h"

#include <shlobj.h>

#include <string>
#include <vector>

namespace flextile {

namespace {

bool EnsureDirectoryExists(const std::wstring& dir) {
    if (dir.empty()) return false;
    int res = ::SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return res == ERROR_SUCCESS || res == ERROR_ALREADY_EXISTS || res == ERROR_FILE_EXISTS;
}

bool FileExistsNoReparse(const std::wstring& path) {
    DWORD attrs = ::GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }
    return true;
}

} // namespace

bool ConfigManager::ProbeWriteAccess(const std::wstring& dir) {
    if (!EnsureDirectoryExists(dir)) {
        return false;
    }
    if (PathUtils::IsReparsePoint(dir)) {
        return false;
    }

    std::wstring probeName = L".write_probe_" + std::to_wstring(::GetCurrentProcessId()) + L".tmp";
    std::wstring probePath = PathUtils::JoinPath(dir, probeName);

    UniqueHandle file(::CreateFileW(
        probePath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_TEMPORARY,
        nullptr));
    if (!file.isValid()) {
        return false;
    }
    file.reset();

    PathUtils::SafeDeleteDataFile(dir, probePath);
    return true;
}

bool ConfigManager::Initialize(ConfigLoadStatus& outStatus) {
    std::wstring exeDir = PathUtils::GetExecutableDirectory();
    std::wstring portableDataDir = PathUtils::JoinPath(exeDir, L"data");

    if (ProbeWriteAccess(portableDataDir)) {
        dataDir_ = portableDataDir;
        usedFallbackDir_ = false;
        Logger::Initialize(dataDir_);
        Logger::Info(L"Using portable data directory: " + dataDir_);
    } else {
        std::wstring localAppData = PathUtils::GetLocalAppDataDirectory();
        std::wstring fallbackDir = PathUtils::JoinPath(
            PathUtils::JoinPath(localAppData, L"flex-tile"), L"data");
        if (!ProbeWriteAccess(fallbackDir)) {
            return false;
        }
        dataDir_ = fallbackDir;
        usedFallbackDir_ = true;
        Logger::Initialize(dataDir_);
        Logger::Info(L"Portable data directory not writable; fell back to: " + dataDir_);
    }

    // Clean up any leftover .tmp file from a previous crash
    std::wstring tmpPath = PathUtils::JoinPath(dataDir_, L"config.json.tmp");
    if (FileExistsNoReparse(tmpPath)) {
        Logger::Warning(L"Cleaning leftover config.json.tmp on startup");
        PathUtils::SafeDeleteDataFile(dataDir_, tmpPath);
    }

    std::wstring configPath = PathUtils::JoinPath(dataDir_, L"config.json");
    std::wstring bakPath = PathUtils::JoinPath(dataDir_, L"config.json.bak");
    std::wstring corruptPath = PathUtils::JoinPath(dataDir_, L"config.json.corrupt");

    std::lock_guard<std::mutex> lock(mutex_);
    if (!FileExistsNoReparse(configPath)) {
        config_ = ConfigSchema::CreateDefault();
        if (!WriteConfigAtomicLocked(config_)) {
            Logger::Error(L"Failed to create initial default config.json");
        } else {
            Logger::Info(L"Created initial default config.json");
        }
        outStatus = ConfigLoadStatus::CreatedDefault;
        return true;
    }

    std::string parseError;
    if (ValidateJsonFile(configPath, config_, parseError)) {
        Logger::Info(L"Loaded existing config.json successfully");
        outStatus = ConfigLoadStatus::LoadedExisting;
        return true;
    }

    Logger::Error(L"config.json is corrupt or invalid: " + PathUtils::Utf8ToWide(parseError));
    if (!::MoveFileExW(configPath.c_str(), corruptPath.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        Logger::Error(L"Failed to rename corrupt config.json, err=" + std::to_wstring(::GetLastError()));
    } else {
        Logger::Info(L"Renamed corrupt config.json to config.json.corrupt");
    }

    if (FileExistsNoReparse(bakPath)) {
        std::string bakError;
        AppConfig bakConfig;
        if (ValidateJsonFile(bakPath, bakConfig, bakError)) {
            config_ = std::move(bakConfig);
            if (WriteConfigAtomicLocked(config_)) {
                Logger::Warning(L"Recovered config.json from config.json.bak");
            }
            outStatus = ConfigLoadStatus::RestoredFromBackup;
            return true;
        }
        Logger::Error(L"config.json.bak is also invalid: " + PathUtils::Utf8ToWide(bakError));
    }

    config_ = ConfigSchema::CreateDefault();
    WriteConfigAtomicLocked(config_);
    Logger::Info(L"Generated default config.json after recovery failure");
    outStatus = ConfigLoadStatus::RecoveredWithDefault;
    return true;
}

bool ConfigManager::ReadFileUtf8(const std::wstring& path, std::string& outContent) {
    outContent.clear();
    if (PathUtils::IsReparsePoint(path)) {
        return false;
    }

    UniqueHandle file(::CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!file.isValid()) {
        return false;
    }

    LARGE_INTEGER fileSize{};
    if (!::GetFileSizeEx(file.get(), &fileSize) || fileSize.QuadPart < 0 || fileSize.QuadPart > 16 * 1024 * 1024) {
        return false;
    }

    size_t bytesToRead = static_cast<size_t>(fileSize.QuadPart);
    outContent.resize(bytesToRead);
    size_t totalRead = 0;
    while (totalRead < bytesToRead) {
        DWORD chunk = 0;
        DWORD req = static_cast<DWORD>(bytesToRead - totalRead);
        if (!::ReadFile(file.get(), outContent.data() + totalRead, req, &chunk, nullptr) || chunk == 0) {
            return false;
        }
        totalRead += chunk;
    }
    return true;
}

bool ConfigManager::ValidateJsonFile(const std::wstring& path, AppConfig& outConfig, std::string& outError) {
    std::string content;
    if (!ReadFileUtf8(path, content)) {
        outError = "Failed to read file";
        return false;
    }
    try {
        nlohmann::json j = nlohmann::json::parse(content);
        return ConfigSchema::FromJson(j, outConfig, outError);
    } catch (const std::exception& ex) {
        outError = ex.what();
        return false;
    }
}

bool ConfigManager::WriteConfigAtomicLocked(const AppConfig& cfg) {
    std::wstring tmpPath = PathUtils::JoinPath(dataDir_, L"config.json.tmp");
    std::wstring configPath = PathUtils::JoinPath(dataDir_, L"config.json");
    std::wstring bakPath = PathUtils::JoinPath(dataDir_, L"config.json.bak");

    if (FileExistsNoReparse(tmpPath)) {
        PathUtils::SafeDeleteDataFile(dataDir_, tmpPath);
    }

    std::string payload = ConfigSchema::ToJson(cfg).dump(2) + "\n";

    {
        UniqueHandle tmpFile(::CreateFileW(
            tmpPath.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL,
            nullptr));
        if (!tmpFile.isValid()) {
            Logger::Error(L"Atomic write: failed to create config.json.tmp, err=" + std::to_wstring(::GetLastError()));
            return false;
        }

        size_t totalWritten = 0;
        while (totalWritten < payload.size()) {
            DWORD chunk = 0;
            DWORD toWrite = static_cast<DWORD>(payload.size() - totalWritten);
            if (!::WriteFile(tmpFile.get(), payload.data() + totalWritten, toWrite, &chunk, nullptr)) {
                Logger::Error(L"Atomic write: WriteFile failed, err=" + std::to_wstring(::GetLastError()));
                tmpFile.reset();
                PathUtils::SafeDeleteDataFile(dataDir_, tmpPath);
                return false;
            }
            totalWritten += chunk;
        }

        if (totalWritten != payload.size()) {
            Logger::Error(L"Atomic write: short write detected");
            tmpFile.reset();
            PathUtils::SafeDeleteDataFile(dataDir_, tmpPath);
            return false;
        }

        if (!::FlushFileBuffers(tmpFile.get())) {
            Logger::Error(L"Atomic write: FlushFileBuffers failed, err=" + std::to_wstring(::GetLastError()));
            tmpFile.reset();
            PathUtils::SafeDeleteDataFile(dataDir_, tmpPath);
            return false;
        }
    }

    AppConfig verified;
    std::string verifyErr;
    if (!ValidateJsonFile(tmpPath, verified, verifyErr)) {
        Logger::Error(L"Atomic write: re-parse verification failed: " + PathUtils::Utf8ToWide(verifyErr));
        PathUtils::SafeDeleteDataFile(dataDir_, tmpPath);
        return false;
    }

    if (FileExistsNoReparse(configPath)) {
        // Branch A: target config.json exists -> ReplaceFileW with .bak
        if (!::ReplaceFileW(
                configPath.c_str(),
                tmpPath.c_str(),
                bakPath.c_str(),
                REPLACEFILE_IGNORE_MERGE_ERRORS,
                nullptr,
                nullptr)) {
            Logger::Error(L"Atomic write Branch A (ReplaceFileW) failed, err=" + std::to_wstring(::GetLastError()));
            PathUtils::SafeDeleteDataFile(dataDir_, tmpPath);
            return false;
        }
    } else {
        // Branch B: first-time creation -> MoveFileExW with MOVEFILE_WRITE_THROUGH (no REPLACE_EXISTING)
        if (!::MoveFileExW(tmpPath.c_str(), configPath.c_str(), MOVEFILE_WRITE_THROUGH)) {
            Logger::Error(L"Atomic write Branch B (MoveFileExW) failed, err=" + std::to_wstring(::GetLastError()));
            PathUtils::SafeDeleteDataFile(dataDir_, tmpPath);
            return false;
        }
    }

    dirty_ = false;
    return true;
}

AppConfig ConfigManager::GetConfigCopy() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_;
}

void ConfigManager::UpdateGlobalConfig(const GlobalConfig& global) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_.global = global;
        dirty_ = true;
    }
    RequestSave();
}

void ConfigManager::UpdateBoxConfig(const TileBoxConfig& box) {
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& existing : config_.boxes) {
            if (existing.id == box.id) {
                existing = box;
                dirty_ = true;
                found = true;
                break;
            }
        }
    }
    if (found) {
        RequestSave();
    }
}

void ConfigManager::AddBox(const TileBoxConfig& box) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_.boxes.push_back(box);
        dirty_ = true;
    }
    RequestSave();
}

void ConfigManager::RemoveBox(const std::string& boxId) {
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = config_.boxes.begin(); it != config_.boxes.end(); ++it) {
            if (it->id == boxId) {
                config_.boxes.erase(it);
                dirty_ = true;
                removed = true;
                break;
            }
        }
    }
    if (removed) {
        Logger::Info(L"Removed tile box from config (disk files untouched): " + PathUtils::Utf8ToWide(boxId));
        RequestSave();
    }
}

void ConfigManager::ApplyStyleToAllBoxes(const TileBoxConfig& sourceStyle) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& box : config_.boxes) {
            box.material = sourceStyle.material;
            box.bgColor = sourceStyle.bgColor;
            box.bgAlpha = sourceStyle.bgAlpha;
            box.textColor = sourceStyle.textColor;
            box.accentColor = sourceStyle.accentColor;
            box.borderColor = sourceStyle.borderColor;
            box.borderWidth = sourceStyle.borderWidth;
            box.gridBorderAlpha = sourceStyle.gridBorderAlpha;
            box.borderRadius = sourceStyle.borderRadius;
            box.iconRadius = sourceStyle.iconRadius;
            box.dotSize = sourceStyle.dotSize;
            box.fontFamily = sourceStyle.fontFamily;
            box.customFontFile = sourceStyle.customFontFile;
            box.fontSize = sourceStyle.fontSize;
            box.fontWeight = sourceStyle.fontWeight;
        }
        dirty_ = true;
    }
    Logger::Info(L"Applied style to all tile boxes");
    RequestSave();
}

void ConfigManager::UpdateBoxPosition(const std::string& boxId, int x, int y) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& box : config_.boxes) {
            if (box.id == boxId) {
                box.x = x;
                box.y = y;
                dirty_ = true;
                break;
            }
        }
    }
    RequestSave();
}

void ConfigManager::UpdateBoxPlacement(const std::string& boxId, const std::string& monitorId, int x, int y) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& box : config_.boxes) {
            if (box.id == boxId) {
                box.monitorId = monitorId;
                box.x = x;
                box.y = y;
                dirty_ = true;
                break;
            }
        }
    }
    RequestSave();
}

void ConfigManager::UpdateBoxSize(const std::string& boxId, int width, int height) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& box : config_.boxes) {
            if (box.id == boxId) {
                box.width = width;
                box.height = height;
                dirty_ = true;
                break;
            }
        }
    }
    RequestSave();
}

int ConfigManager::AddTileItems(const std::string& boxId, const std::vector<TileItemConfig>& newItems) {
    int added = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& box : config_.boxes) {
            if (box.id == boxId) {
                for (const auto& item : newItems) {
                    box.items.push_back(item);
                    ++added;
                }
                if (added > 0) {
                    dirty_ = true;
                }
                break;
            }
        }
    }
    if (added > 0) {
        RequestSave();
    }
    return added;
}

void ConfigManager::ReorderTileItem(const std::string& boxId, int fromIndex, int toIndex) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& box : config_.boxes) {
            if (box.id == boxId) {
                int n = static_cast<int>(box.items.size());
                if (fromIndex >= 0 && fromIndex < n && toIndex >= 0 && toIndex < n && fromIndex != toIndex) {
                    TileItemConfig moved = std::move(box.items[fromIndex]);
                    box.items.erase(box.items.begin() + fromIndex);
                    box.items.insert(box.items.begin() + toIndex, std::move(moved));
                    dirty_ = true;
                    changed = true;
                }
                break;
            }
        }
    }
    if (changed) {
        RequestSave();
    }
}

void ConfigManager::RenameTileItem(const std::string& boxId, const std::string& itemId, const std::string& newTitle) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& box : config_.boxes) {
            if (box.id == boxId) {
                for (auto& it : box.items) {
                    if (it.id == itemId) {
                        it.title = newTitle;
                        dirty_ = true;
                        changed = true;
                        break;
                    }
                }
                break;
            }
        }
    }
    if (changed) {
        RequestSave();
    }
}

void ConfigManager::RemoveTileItem(const std::string& boxId, const std::string& itemId) {
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& box : config_.boxes) {
            if (box.id == boxId) {
                auto& items = box.items;
                for (auto it = items.begin(); it != items.end(); ++it) {
                    if (it->id == itemId) {
                        items.erase(it);
                        dirty_ = true;
                        removed = true;
                        break;
                    }
                }
                break;
            }
        }
    }
    if (removed) {
        Logger::Info(L"Removed tile item from config (disk file untouched): " +
                     PathUtils::Utf8ToWide(itemId));
        RequestSave();
    }
}

void ConfigManager::SetEnableGlobalHotkey(bool enabled) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_.global.enableGlobalHotkey = enabled;
        dirty_ = true;
    }
    RequestSave();
}

void ConfigManager::SetDebounceHostWindow(HWND hwnd, UINT_PTR timerId) {
    debounceHwnd_ = hwnd;
    debounceTimerId_ = timerId;
}

void ConfigManager::RequestSave() {
    if (debounceHwnd_ != nullptr && debounceTimerId_ != 0) {
        ::SetTimer(debounceHwnd_, debounceTimerId_, kDebounceSaveMs, nullptr);
    }
}

void ConfigManager::OnDebounceTimer() {
    if (debounceHwnd_ != nullptr && debounceTimerId_ != 0) {
        ::KillTimer(debounceHwnd_, debounceTimerId_);
    }
    SaveNow();
}

bool ConfigManager::FlushPendingSave() {
    if (debounceHwnd_ != nullptr && debounceTimerId_ != 0) {
        ::KillTimer(debounceHwnd_, debounceTimerId_);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!dirty_) {
        return true;
    }
    return WriteConfigAtomicLocked(config_);
}

bool ConfigManager::SaveNow() {
    std::lock_guard<std::mutex> lock(mutex_);
    return WriteConfigAtomicLocked(config_);
}

} // namespace flextile
