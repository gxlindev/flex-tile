#pragma once

#include "core/ConfigSchema.h"

#include <windows.h>

#include <mutex>
#include <string>
#include <vector>

namespace flextile {

struct HistorySnapshotInfo {
    std::wstring filename;
    std::wstring fullPath;
    std::wstring displayLabel;
};

enum class ConfigLoadStatus {
    LoadedExisting,
    CreatedDefault,
    RestoredFromBackup,
    RecoveredWithDefault
};

class ConfigManager {
public:
    static constexpr UINT kDebounceSaveMs = 500;

    ConfigManager() = default;
    ~ConfigManager() = default;

    ConfigManager(const ConfigManager&) = delete;
    ConfigManager& operator=(const ConfigManager&) = delete;

    bool Initialize(ConfigLoadStatus& outStatus);

    const std::wstring& GetDataDir() const { return dataDir_; }
    bool UsedFallbackDataDir() const { return usedFallbackDir_; }

    AppConfig GetConfigCopy() const;
    void UpdateGlobalConfig(const GlobalConfig& global);
    void UpdateBoxConfig(const TileBoxConfig& box);
    void AddBox(const TileBoxConfig& box);
    void RemoveBox(const std::string& boxId);
    void ApplyStyleToAllBoxes(const TileBoxConfig& sourceStyle);
    void UpdateBoxPosition(const std::string& boxId, int x, int y);
    void UpdateBoxPlacement(const std::string& boxId, const std::string& monitorId, int x, int y);
    void UpdateBoxSize(const std::string& boxId, int width, int height);
    int AddTileItems(const std::string& boxId, const std::vector<TileItemConfig>& newItems);
    void ReorderTileItem(const std::string& boxId, int fromIndex, int toIndex);
    void RenameTileItem(const std::string& boxId, const std::string& itemId, const std::string& newTitle);
    void RemoveTileItem(const std::string& boxId, const std::string& itemId);
    void SetEnableGlobalHotkey(bool enabled);

    void SetDebounceHostWindow(HWND hwnd, UINT_PTR timerId);
    void RequestSave();
    void OnDebounceTimer();
    bool FlushPendingSave();
    bool SaveNow();
    bool SyncLiveBoxesAndSave(const std::vector<TileBoxConfig>& liveBoxes, bool createSnapshot);

    bool ExportConfigToFile(const std::wstring& destPath, std::wstring& outError) const;
    bool ImportConfigFromFile(const std::wstring& srcPath, std::wstring& outError);
    std::vector<HistorySnapshotInfo> ListHistorySnapshots() const;

private:
    bool ProbeWriteAccess(const std::wstring& dir);
    bool ReadFileUtf8(const std::wstring& path, std::string& outContent) const;
    bool ValidateJsonFile(const std::wstring& path, AppConfig& outConfig, std::string& outError) const;
    void SaveHistorySnapshotLocked(const wchar_t* prefix = L"config");
    void PruneOldSnapshotsLocked(const std::wstring& historyDir);
    bool TryMigrateLegacyConfigLocked(const std::wstring& destConfigPath);
    bool WriteConfigAtomicLocked(const AppConfig& cfg);

    mutable std::mutex mutex_;
    std::wstring dataDir_;
    bool usedFallbackDir_ = false;
    AppConfig config_;
    bool dirty_ = false;
    HWND debounceHwnd_ = nullptr;
    UINT_PTR debounceTimerId_ = 0;
};

} // namespace flextile
