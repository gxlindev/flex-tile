#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace flextile {

struct TileItemConfig {
    std::string id;
    std::string title;
    std::string targetPath;
    std::string args;
    std::string workingDir;
};

struct TileBoxConfig {
    std::string id;
    std::string name;
    std::string shape = "line";      // M1: "line" or "1x1"
    std::string material = "glass";  // M1: "glass", "solid", "ghost"
    std::string monitorId = "DISPLAY1";
    int x = 60;
    int y = 100;
    std::string bgColor = "#1C2028";
    double bgAlpha = 0.78;
    std::string textColor = "#F8FAFC";
    std::string accentColor = "#60A5FA";
    std::string borderColor = "#FFFFFF";
    double borderWidth = 1.0;
    int borderRadius = 99;
    int dotSize = 8;
    std::string fontFamily = "Segoe UI";
    int fontSize = 13;
    int fontWeight = 600;
    std::vector<TileItemConfig> items;
};

struct GlobalConfig {
    bool enableGlobalHotkey = true;
    std::string hotkey = "Ctrl+Alt+T";
    std::string triggerMode = "click";
    bool lockPosition = false;
};

struct AppConfig {
    int schemaVersion = 1;
    GlobalConfig global;
    std::vector<TileBoxConfig> boxes;
};

struct ParsedHotkey {
    uint32_t modifiers = 0; // MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN
    uint32_t vk = 0;
    bool valid = false;
};

class ConfigSchema {
public:
    static constexpr int kCurrentSchemaVersion = 1;

    static AppConfig CreateDefault();
    static bool FromJson(const nlohmann::json& j, AppConfig& outConfig, std::string& outError);
    static nlohmann::json ToJson(const AppConfig& config);
    static ParsedHotkey ParseHotkeyString(const std::string& hotkeyStr);
};

} // namespace flextile
