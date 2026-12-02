#include "core/ConfigSchema.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <sstream>

namespace flextile {

namespace {

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string TrimAscii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

} // namespace

void ConfigSchema::GetDefaultSizeForShape(const std::string& shape, int& outWidth, int& outHeight) {
    if (shape == "1x1") {
        outWidth = 84;
        outHeight = 84;
    } else if (shape == "2x1") {
        outWidth = 186;
        outHeight = 78;
    } else if (shape == "2x2") {
        outWidth = 164;
        outHeight = 164;
    } else {
        outWidth = 230;
        outHeight = 42;
    }
}

AppConfig ConfigSchema::CreateDefault() {
    AppConfig cfg;
    cfg.schemaVersion = kCurrentSchemaVersion;
    cfg.global.enableGlobalHotkey = true;
    cfg.global.hotkey = "Ctrl+Alt+T";
    cfg.global.triggerMode = "click";
    cfg.global.animDurationMs = 260;
    cfg.global.animEasing = "easeOut";
    cfg.global.hoverDelayMs = 220;
    cfg.global.lockPosition = false;

    TileBoxConfig lineBox;
    lineBox.id = "box_line";
    lineBox.name = "开发与工程工具";
    lineBox.shape = "line";
    lineBox.material = "glass";
    lineBox.monitorId = "DISPLAY1";
    lineBox.x = 60;
    lineBox.y = 80;
    lineBox.borderRadius = 99;
    lineBox.dotSize = 8;
    lineBox.items = {
        {"item_1", "记事本", "notepad.exe", "", ""},
        {"item_2", "终端", "cmd.exe", "", ""},
        {"item_3", "计算器", "calc.exe", "", ""},
        {"item_4", "资源管理器", "explorer.exe", "", ""},
        {"item_5", "无效路径测试", "C:\\NonExistent\\missing_app.exe", "", ""}
    };

    TileBoxConfig oneByOneBox;
    oneByOneBox.id = "box_1x1";
    oneByOneBox.name = "常用工具";
    oneByOneBox.shape = "1x1";
    oneByOneBox.material = "glass";
    oneByOneBox.monitorId = "DISPLAY1";
    oneByOneBox.x = 60;
    oneByOneBox.y = 145;
    oneByOneBox.width = 84;
    oneByOneBox.height = 84;
    oneByOneBox.borderRadius = 18;
    oneByOneBox.accentColor = "#34D399";
    oneByOneBox.items = {
        {"item_6", "记事本", "notepad.exe", "", ""},
        {"item_7", "计算器", "calc.exe", "", ""},
        {"item_8", "画图", "mspaint.exe", "", ""},
        {"item_9", "写字板", "write.exe", "", ""}
    };

    TileBoxConfig twoByOneBox;
    twoByOneBox.id = "box_2x1";
    twoByOneBox.name = "快捷启动";
    twoByOneBox.shape = "2x1";
    twoByOneBox.material = "solid";
    twoByOneBox.monitorId = "DISPLAY1";
    twoByOneBox.x = 60;
    twoByOneBox.y = 250;
    twoByOneBox.width = 186;
    twoByOneBox.height = 78;
    twoByOneBox.borderRadius = 16;
    twoByOneBox.accentColor = "#A78BFA";
    twoByOneBox.items = {
        {"item_10", "记事本", "notepad.exe", "", ""},
        {"item_11", "计算器", "calc.exe", "", ""},
        {"item_12", "命令提示符", "cmd.exe", "", ""}
    };

    TileBoxConfig twoByTwoBox;
    twoByTwoBox.id = "box_2x2";
    twoByTwoBox.name = "系统面板";
    twoByTwoBox.shape = "2x2";
    twoByTwoBox.material = "ghost";
    twoByTwoBox.monitorId = "DISPLAY1";
    twoByTwoBox.x = 60;
    twoByTwoBox.y = 350;
    twoByTwoBox.width = 164;
    twoByTwoBox.height = 164;
    twoByTwoBox.borderRadius = 20;
    twoByTwoBox.accentColor = "#F59E0B";
    twoByTwoBox.items = {
        {"item_13", "记事本", "notepad.exe", "", ""},
        {"item_14", "计算器", "calc.exe", "", ""},
        {"item_15", "资源管理器", "explorer.exe", "", ""},
        {"item_16", "画图", "mspaint.exe", "", ""}
    };

    cfg.boxes.push_back(std::move(lineBox));
    cfg.boxes.push_back(std::move(oneByOneBox));
    cfg.boxes.push_back(std::move(twoByOneBox));
    cfg.boxes.push_back(std::move(twoByTwoBox));
    return cfg;
}

bool ConfigSchema::FromJson(const nlohmann::json& j, AppConfig& outConfig, std::string& outError) {
    if (!j.is_object()) {
        outError = "Root JSON must be an object";
        return false;
    }

    int version = j.value("schemaVersion", 0);
    if (version != kCurrentSchemaVersion) {
        outError = "Unsupported or missing schemaVersion";
        return false;
    }

    AppConfig cfg;
    cfg.schemaVersion = version;

    if (j.contains("global")) {
        const auto& g = j["global"];
        if (!g.is_object()) {
            outError = "'global' must be an object";
            return false;
        }
        cfg.global.enableGlobalHotkey = g.value("enableGlobalHotkey", true);
        cfg.global.hotkey = g.value("hotkey", "Ctrl+Alt+T");
        cfg.global.triggerMode = g.value("triggerMode", "click");
        cfg.global.animDurationMs = std::clamp(g.value("animDurationMs", 260), 0, 2000);
        cfg.global.animEasing = g.value("animEasing", "easeOut");
        cfg.global.hoverDelayMs = std::clamp(g.value("hoverDelayMs", 220), 0, 2000);
        cfg.global.lockPosition = g.value("lockPosition", false);
    }

    if (j.contains("boxes")) {
        const auto& boxes = j["boxes"];
        if (!boxes.is_array()) {
            outError = "'boxes' must be an array";
            return false;
        }
        for (const auto& b : boxes.items_array()) {
            if (!b.is_object()) {
                outError = "Each box entry must be an object";
                return false;
            }
            TileBoxConfig box;
            box.id = b.value("id", "");
            if (box.id.empty()) {
                outError = "Box 'id' cannot be empty";
                return false;
            }
            box.name = b.value("name", "Untitled");
            box.shape = b.value("shape", "line");
            box.material = b.value("material", "glass");
            box.monitorId = b.value("monitorId", "DISPLAY1");
            box.x = b.value("x", 60);
            box.y = b.value("y", 100);
            int defW = 230, defH = 42;
            GetDefaultSizeForShape(box.shape, defW, defH);
            box.width = std::clamp(b.value("width", defW), 60, 600);
            box.height = std::clamp(b.value("height", defH), 32, 450);
            box.bgColor = b.value("bgColor", "#1C2028");
            box.bgAlpha = std::clamp(b.value("bgAlpha", 0.78), 0.05, 1.0);
            box.textColor = b.value("textColor", "#F8FAFC");
            box.accentColor = b.value("accentColor", "#60A5FA");
            box.borderColor = b.value("borderColor", "#FFFFFF");
            box.borderWidth = std::clamp(b.value("borderWidth", 1.0), 0.0, 4.0);
            box.gridBorderAlpha = std::clamp(b.value("gridBorderAlpha", 0.08), 0.0, 1.0);
            box.borderRadius = std::clamp(b.value("borderRadius", (box.shape == "line" ? 99 : 18)), 0, 99);
            box.iconRadius = std::clamp(b.value("iconRadius", 10), 0, 24);
            box.dotSize = std::clamp(b.value("dotSize", 8), 4, 20);
            box.fontFamily = b.value("fontFamily", "Segoe UI");
            box.customFontFile = b.value("customFontFile", "");
            box.fontSize = std::clamp(b.value("fontSize", 13), 8, 32);
            box.fontWeight = std::clamp(b.value("fontWeight", 600), 100, 900);

            if (b.contains("items") && b["items"].is_array()) {
                for (const auto& it : b["items"].items_array()) {
                    if (!it.is_object()) continue;
                    TileItemConfig item;
                    item.id = it.value("id", "");
                    item.title = it.value("title", "");
                    item.targetPath = it.value("targetPath", "");
                    item.args = it.value("args", "");
                    item.workingDir = it.value("workingDir", "");
                    box.items.push_back(std::move(item));
                }
            }

            cfg.boxes.push_back(std::move(box));
        }
    }

    outConfig = std::move(cfg);
    return true;
}

nlohmann::json ConfigSchema::ToJson(const AppConfig& config) {
    nlohmann::json root = nlohmann::json::object();
    root["schemaVersion"] = config.schemaVersion;

    nlohmann::json g = nlohmann::json::object();
    g["enableGlobalHotkey"] = config.global.enableGlobalHotkey;
    g["hotkey"] = config.global.hotkey;
    g["triggerMode"] = config.global.triggerMode;
    g["animDurationMs"] = config.global.animDurationMs;
    g["animEasing"] = config.global.animEasing;
    g["hoverDelayMs"] = config.global.hoverDelayMs;
    g["lockPosition"] = config.global.lockPosition;
    root["global"] = std::move(g);

    nlohmann::json boxes = nlohmann::json::array();
    for (const auto& b : config.boxes) {
        nlohmann::json jb = nlohmann::json::object();
        jb["id"] = b.id;
        jb["name"] = b.name;
        jb["shape"] = b.shape;
        jb["material"] = b.material;
        jb["monitorId"] = b.monitorId;
        jb["x"] = b.x;
        jb["y"] = b.y;
        jb["width"] = b.width;
        jb["height"] = b.height;
        jb["bgColor"] = b.bgColor;
        jb["bgAlpha"] = b.bgAlpha;
        jb["textColor"] = b.textColor;
        jb["accentColor"] = b.accentColor;
        jb["borderColor"] = b.borderColor;
        jb["borderWidth"] = b.borderWidth;
        jb["gridBorderAlpha"] = b.gridBorderAlpha;
        jb["borderRadius"] = b.borderRadius;
        jb["iconRadius"] = b.iconRadius;
        jb["dotSize"] = b.dotSize;
        jb["fontFamily"] = b.fontFamily;
        jb["customFontFile"] = b.customFontFile;
        jb["fontSize"] = b.fontSize;
        jb["fontWeight"] = b.fontWeight;

        nlohmann::json items = nlohmann::json::array();
        for (const auto& it : b.items) {
            nlohmann::json ji = nlohmann::json::object();
            ji["id"] = it.id;
            ji["title"] = it.title;
            ji["targetPath"] = it.targetPath;
            ji["args"] = it.args;
            ji["workingDir"] = it.workingDir;
            items.push_back(std::move(ji));
        }
        jb["items"] = std::move(items);
        boxes.push_back(std::move(jb));
    }
    root["boxes"] = std::move(boxes);
    return root;
}

ParsedHotkey ConfigSchema::ParseHotkeyString(const std::string& hotkeyStr) {
    ParsedHotkey result;
    std::stringstream ss(hotkeyStr);
    std::string token;

    while (std::getline(ss, token, '+')) {
        std::string t = ToLowerAscii(TrimAscii(token));
        if (t.empty()) continue;

        if (t == "ctrl" || t == "control") {
            result.modifiers |= MOD_CONTROL;
        } else if (t == "alt") {
            result.modifiers |= MOD_ALT;
        } else if (t == "shift") {
            result.modifiers |= MOD_SHIFT;
        } else if (t == "win" || t == "super") {
            result.modifiers |= MOD_WIN;
        } else if (t == "space") {
            result.vk = VK_SPACE;
        } else if (t == "tab") {
            result.vk = VK_TAB;
        } else if (t.size() == 1 && ((t[0] >= 'a' && t[0] <= 'z') || (t[0] >= '0' && t[0] <= '9'))) {
            result.vk = static_cast<uint32_t>(std::toupper(static_cast<unsigned char>(t[0])));
        } else if (t.size() >= 2 && t[0] == 'f') {
            int fNum = std::atoi(t.c_str() + 1);
            if (fNum >= 1 && fNum <= 24) {
                result.vk = static_cast<uint32_t>(VK_F1 + fNum - 1);
            }
        }
    }

    result.valid = (result.vk != 0 && result.modifiers != 0);
    return result;
}

} // namespace flextile
