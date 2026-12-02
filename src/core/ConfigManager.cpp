#include "core/ConfigManager.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"
#include "utils/RaiiWrappers.h"

#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace flextile {

namespace {

bool EnsureDirectoryExists(const std::wstring& dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dir), ec);
    return !ec && std::filesystem::is_directory(std::filesystem::path(dir), ec);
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

std::wstring GetDesktopDirectory() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &raw)) && raw != nullptr) {
        std::wstring res(raw);
        ::CoTaskMemFree(raw);
        return res;
    }
    return {};
}

bool SameDirectoryOrdinal(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return false;
    std::wstring na = PathUtils::EnsureTrailingSlash(a);
    std::wstring nb = PathUtils::EnsureTrailingSlash(b);
    return ::CompareStringOrdinal(na.c_str(), -1, nb.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::string CurrentBuildTag() {
    return std::string(__DATE__) + " " + std::string(__TIME__);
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
    std::wstring desktopDir = GetDesktopDirectory();
    bool onDesktop = SameDirectoryOrdinal(exeDir, desktopDir);

    if (!exeDir.empty() && !onDesktop && ProbeWriteAccess(PathUtils::JoinPath(exeDir, L"data"))) {
        dataDir_ = PathUtils::JoinPath(exeDir, L"data");
        usedFallbackDir_ = false;
        Logger::Initialize(dataDir_);
        Logger::Info(L"Using executable-sibling data directory: " + dataDir_);
    } else {
        std::wstring localAppData = PathUtils::GetLocalAppDataDirectory();
        std::wstring unifiedDir = PathUtils::JoinPath(
            PathUtils::JoinPath(localAppData, L"flex-tile"), L"data");
        if (!ProbeWriteAccess(unifiedDir)) {
            return false;
        }
        dataDir_ = unifiedDir;
        usedFallbackDir_ = true;
        Logger::Initialize(dataDir_);
        Logger::Info(onDesktop
                         ? (L"Executable is on Desktop; using LocalAppData directory: " + dataDir_)
                         : (L"Executable directory not writable; fallback to LocalAppData directory: " + dataDir_));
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

    try {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!FileExistsNoReparse(configPath)) {
            if (TryMigrateLegacyConfigLocked(configPath)) {
                outStatus = ConfigLoadStatus::LoadedExisting;
                return true;
            }
            config_ = ConfigSchema::CreateDefault();
            config_.buildTag = CurrentBuildTag();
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
            std::string curTag = CurrentBuildTag();
            if (config_.buildTag != curTag) {
                Logger::Info(L"Detected flex-tile binary update; saving pre-update protection snapshot");
                SaveHistorySnapshotLocked(L"config_before_update");
                config_.buildTag = curTag;
                WriteConfigAtomicLocked(config_);
            }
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
    } catch (const std::exception& ex) {
        Logger::Error(L"Exception during ConfigManager::Initialize: " + PathUtils::Utf8ToWide(ex.what()));
        config_ = ConfigSchema::CreateDefault();
        outStatus = ConfigLoadStatus::RecoveredWithDefault;
        return true;
    } catch (...) {
        Logger::Error(L"Unknown exception during ConfigManager::Initialize");
        config_ = ConfigSchema::CreateDefault();
        outStatus = ConfigLoadStatus::RecoveredWithDefault;
        return true;
    }
}

bool ConfigManager::ReadFileUtf8(const std::wstring& path, std::string& outContent) const {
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

bool ConfigManager::ValidateJsonFile(const std::wstring& path, AppConfig& outConfig, std::string& outError) const {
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

void ConfigManager::SaveHistorySnapshotLocked(const wchar_t* prefix) {
    std::wstring configPath = PathUtils::JoinPath(dataDir_, L"config.json");
    if (!FileExistsNoReparse(configPath) || PathUtils::IsReparsePoint(configPath)) {
        return;
    }

    std::wstring historyDir = PathUtils::JoinPath(dataDir_, L"history");
    if (!EnsureDirectoryExists(historyDir) || PathUtils::IsReparsePoint(historyDir)) {
        return;
    }

    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    wchar_t nameBuf[96]{};
    swprintf_s(nameBuf, L"%s_%04u%02u%02u_%02u%02u%02u.json",
               prefix ? prefix : L"config",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    std::wstring snapPath = PathUtils::JoinPath(historyDir, nameBuf);
    if (!::CopyFileW(configPath.c_str(), snapPath.c_str(), FALSE)) {
        Logger::Warning(L"Failed to write history snapshot, err=" + std::to_wstring(::GetLastError()));
        return;
    }

    PruneOldSnapshotsLocked(historyDir);
}

bool ConfigManager::TryMigrateLegacyConfigLocked(const std::wstring& /*destConfigPath*/) {
    std::vector<std::wstring> candidateDataDirs;
    std::wstring desktopDir = GetDesktopDirectory();
    if (!desktopDir.empty()) {
        candidateDataDirs.push_back(PathUtils::JoinPath(desktopDir, L"data"));
    }
    std::wstring exeDir = PathUtils::GetExecutableDirectory();
    if (!exeDir.empty()) {
        candidateDataDirs.push_back(PathUtils::JoinPath(exeDir, L"data"));
    }
    candidateDataDirs.push_back(L"D:\\Programa\\flex-tile\\data");

    struct CandidateFile {
        std::wstring jsonPath;
        std::wstring sourceDataDir;
        ULONGLONG writeTime = 0;
    };
    std::vector<CandidateFile> candidates;

    auto pushIfExists = [&](const std::wstring& path, const std::wstring& srcDataDir) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) &&
            (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
            (fad.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
            ULONGLONG wt = (static_cast<ULONGLONG>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                           fad.ftLastWriteTime.dwLowDateTime;
            candidates.push_back(CandidateFile{path, srcDataDir, wt});
        }
    };

    for (const auto& dir : candidateDataDirs) {
        if (SameDirectoryOrdinal(dir, dataDir_)) continue;
        pushIfExists(PathUtils::JoinPath(dir, L"config.json"), dir);
        std::wstring histDir = PathUtils::JoinPath(dir, L"history");
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = ::FindFirstFileW(PathUtils::JoinPath(histDir, L"config_*.json").c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    pushIfExists(PathUtils::JoinPath(histDir, fd.cFileName), dir);
                }
            } while (::FindNextFileW(hFind, &fd));
            ::FindClose(hFind);
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const CandidateFile& a, const CandidateFile& b) {
        return a.writeTime > b.writeTime;
    });

    for (const auto& cand : candidates) {
        AppConfig loaded;
        std::string err;
        if (ValidateJsonFile(cand.jsonPath, loaded, err) && !loaded.boxes.empty()) {
            config_ = std::move(loaded);
            config_.buildTag = CurrentBuildTag();
            if (WriteConfigAtomicLocked(config_)) {
                Logger::Info(L"Migrated legacy config from: " + cand.jsonPath);
                // Also migrate custom fonts from source dataDir/fonts/
                std::wstring srcFonts = PathUtils::JoinPath(cand.sourceDataDir, L"fonts");
                std::wstring dstFonts = PathUtils::JoinPath(dataDir_, L"fonts");
                WIN32_FIND_DATAW ffd{};
                HANDLE hf = ::FindFirstFileW(PathUtils::JoinPath(srcFonts, L"*.*").c_str(), &ffd);
                if (hf != INVALID_HANDLE_VALUE) {
                    EnsureDirectoryExists(dstFonts);
                    do {
                        if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                            ::CopyFileW(PathUtils::JoinPath(srcFonts, ffd.cFileName).c_str(),
                                        PathUtils::JoinPath(dstFonts, ffd.cFileName).c_str(), FALSE);
                        }
                    } while (::FindNextFileW(hf, &ffd));
                    ::FindClose(hf);
                }
                return true;
            }
        }
    }
    return false;
}

void ConfigManager::PruneOldSnapshotsLocked(const std::wstring& historyDir) {
    constexpr size_t kMaxSnapshots = 15;
    std::wstring canonicalHistory;
    if (!PathUtils::ResolveFinalPath(historyDir, canonicalHistory)) {
        return;
    }
    canonicalHistory = PathUtils::EnsureTrailingSlash(canonicalHistory);

    std::vector<std::wstring> names;
    std::wstring pattern = PathUtils::JoinPath(historyDir, L"config_*.json");
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = ::FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
            (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
            names.emplace_back(fd.cFileName);
        }
    } while (::FindNextFileW(hFind, &fd));
    ::FindClose(hFind);

    if (names.size() <= kMaxSnapshots) {
        return;
    }

    // Sort descending by timestamp filename so newest 15 are kept
    std::sort(names.begin(), names.end(), std::greater<std::wstring>());
    for (size_t i = kMaxSnapshots; i < names.size(); ++i) {
        std::wstring candidate = PathUtils::JoinPath(historyDir, names[i]);
        if (PathUtils::IsReparsePoint(candidate)) {
            continue;
        }
        std::wstring resolved;
        if (PathUtils::ResolveFinalPath(candidate, resolved) &&
            PathUtils::IsPathInsideDataDir(canonicalHistory, resolved, true)) {
            ::DeleteFileW(resolved.c_str());
        }
    }
}

bool ConfigManager::WriteConfigAtomicLocked(const AppConfig& cfg) {
    if (!EnsureDirectoryExists(dataDir_)) {
        Logger::Error(L"Atomic write: failed to ensure data directory exists: " + dataDir_);
        return false;
    }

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
        // Save rolling history snapshot of the previous config.json before replacing
        SaveHistorySnapshotLocked();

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
            box.itemFontFamily = sourceStyle.itemFontFamily;
            box.itemCustomFontFile = sourceStyle.itemCustomFontFile;
            box.itemFontSize = sourceStyle.itemFontSize;
            box.itemFontWeight = sourceStyle.itemFontWeight;
            box.paddingTop = sourceStyle.paddingTop;
            box.paddingRight = sourceStyle.paddingRight;
            box.paddingBottom = sourceStyle.paddingBottom;
            box.paddingLeft = sourceStyle.paddingLeft;
            box.headerGap = sourceStyle.headerGap;
            box.headerOffsetX = sourceStyle.headerOffsetX;
            box.itemGap = sourceStyle.itemGap;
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
    SaveNow();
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
    bool ok = WriteConfigAtomicLocked(config_);
    if (ok) {
        dirty_ = false;
    }
    return ok;
}

bool ConfigManager::SyncLiveBoxesAndSave(const std::vector<TileBoxConfig>& liveBoxes, bool createSnapshot) {
    if (debounceHwnd_ != nullptr && debounceTimerId_ != 0) {
        ::KillTimer(debounceHwnd_, debounceTimerId_);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& live : liveBoxes) {
        for (auto& box : config_.boxes) {
            if (box.id == live.id) {
                box = live;
                break;
            }
        }
    }
    bool ok = WriteConfigAtomicLocked(config_);
    if (ok) {
        dirty_ = false;
        if (createSnapshot) {
            SaveHistorySnapshotLocked(L"layout_manual");
        }
    }
    return ok;
}

bool ConfigManager::ExportConfigToFile(const std::wstring& destPath, std::wstring& outError) const {
    outError.clear();
    AppConfig cfg = GetConfigCopy();
    std::string payload = ConfigSchema::ToJson(cfg).dump(2) + "\n";

    UniqueHandle file(::CreateFileW(
        destPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!file.isValid()) {
        outError = L"无法创建导出文件，错误码：" + std::to_wstring(::GetLastError());
        return false;
    }

    size_t total = 0;
    while (total < payload.size()) {
        DWORD written = 0;
        DWORD req = static_cast<DWORD>(payload.size() - total);
        if (!::WriteFile(file.get(), payload.data() + total, req, &written, nullptr)) {
            outError = L"写入导出文件失败，错误码：" + std::to_wstring(::GetLastError());
            return false;
        }
        total += written;
    }
    ::FlushFileBuffers(file.get());
    Logger::Info(L"Exported config to: " + destPath);
    return true;
}

bool ConfigManager::ImportConfigFromFile(const std::wstring& srcPath, std::wstring& outError) {
    outError.clear();
    AppConfig imported;
    std::string parseErr;
    if (!ValidateJsonFile(srcPath, imported, parseErr)) {
        outError = L"配置文件格式无效或校验失败：\n" + PathUtils::Utf8ToWide(parseErr);
        Logger::Warning(L"ImportConfigFromFile rejected invalid file: " + srcPath);
        return false;
    }

    if (imported.boxes.empty()) {
        outError = L"导入的配置文件中没有包含任何磁贴盒子。";
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    config_ = std::move(imported);
    dirty_ = false;
    if (!WriteConfigAtomicLocked(config_)) {
        outError = L"写入新配置失败，请检查数据目录权限。";
        return false;
    }
    Logger::Info(L"Imported config successfully from: " + srcPath);
    return true;
}

std::vector<HistorySnapshotInfo> ConfigManager::ListHistorySnapshots() const {
    std::vector<HistorySnapshotInfo> result;
    std::wstring historyDir = PathUtils::JoinPath(dataDir_, L"history");
    std::wstring pattern = PathUtils::JoinPath(historyDir, L"config_*.json");

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = ::FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return result;
    }

    std::vector<std::wstring> names;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
            (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
            names.emplace_back(fd.cFileName);
        }
    } while (::FindNextFileW(hFind, &fd));
    ::FindClose(hFind);

    std::sort(names.begin(), names.end(), std::greater<std::wstring>());

    for (const auto& name : names) {
        HistorySnapshotInfo info;
        info.filename = name;
        info.fullPath = PathUtils::JoinPath(historyDir, name);

        std::wstring tsLabel = name;
        if (name.size() >= 27 && name.rfind(L"config_", 0) == 0) {
            // config_YYYYMMDD_HHMMSS.json -> YYYY-MM-DD HH:MM:SS
            tsLabel = name.substr(7, 4) + L"-" + name.substr(11, 2) + L"-" + name.substr(13, 2) +
                      L" " + name.substr(16, 2) + L":" + name.substr(18, 2) + L":" + name.substr(20, 2);
        }

        AppConfig parsed;
        std::string err;
        if (ValidateJsonFile(info.fullPath, parsed, err)) {
            info.displayLabel = tsLabel + L" (" + std::to_wstring(parsed.boxes.size()) + L" 个盒子)";
            result.push_back(std::move(info));
        }
    }
    return result;
}

} // namespace flextile
