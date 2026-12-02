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
    cfg.global.animEasing = "ease-out";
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
    try {
        if (!j.is_object()) {
            outError = "Root JSON must be an object";
            return false;
        }

        auto getStr = [](const nlohmann::json& obj, const char* key, const std::string& def) -> std::string {
            if (obj.contains(key) && obj[key].is_string()) {
                return obj[key].get<std::string>();
            }
            return def;
        };
        auto getBool = [](const nlohmann::json& obj, const char* key, bool def) -> bool {
            if (obj.contains(key) && obj[key].is_boolean()) {
                return obj[key].get<bool>();
            }
            return def;
        };
        auto getInt = [](const nlohmann::json& obj, const char* key, int def) -> int {
            if (obj.contains(key) && obj[key].is_number()) {
                return obj[key].get<int>();
            }
            return def;
        };
        auto getDouble = [](const nlohmann::json& obj, const char* key, double def) -> double {
            if (obj.contains(key) && obj[key].is_number()) {
                return obj[key].get<double>();
            }
            return def;
        };

        int version = getInt(j, "schemaVersion", kCurrentSchemaVersion);
        if (version <= 0) {
            version = kCurrentSchemaVersion;
        }

        AppConfig cfg;
        cfg.schemaVersion = kCurrentSchemaVersion;
        cfg.buildTag = getStr(j, "buildTag", "");

        if (j.contains("global") && j["global"].is_object()) {
            try {
                const auto& g = j["global"];
                cfg.global.enableGlobalHotkey = getBool(g, "enableGlobalHotkey", true);
                cfg.global.hotkey = getStr(g, "hotkey", "Ctrl+Alt+T");
                cfg.global.triggerMode = getStr(g, "triggerMode", "click");
                cfg.global.animDurationMs = std::clamp(getInt(g, "animDurationMs", 260), 0, 2000);
                std::string rawEase = getStr(g, "animEasing", "ease-out");
                if (rawEase == "easeOut") rawEase = "ease-out";
                else if (rawEase == "spring") rawEase = "out-back";
                if (rawEase != "ease-out" && rawEase != "ease-in-out" && rawEase != "out-back" &&
                    rawEase != "linear" && rawEase != "none") {
                    rawEase = "ease-out";
                }
                cfg.global.animEasing = rawEase;
                cfg.global.hoverDelayMs = std::clamp(getInt(g, "hoverDelayMs", 220), 0, 2000);
                cfg.global.lockPosition = getBool(g, "lockPosition", false);
                cfg.global.advancedSettingsMode = getBool(g, "advancedSettingsMode", false);
                std::string lang = getStr(g, "language", "zh-CN");
                if (lang != "zh-CN" && lang != "en-US" && lang != "es-ES") {
                    lang = "zh-CN";
                }
                cfg.global.language = lang;

                std::vector<int> leftOrd;
                std::vector<int> rightOrd;
                bool seen[7]{};
                if (g.contains("panelLeftOrder") && g["panelLeftOrder"].is_array()) {
                    for (const auto& v : g["panelLeftOrder"].items_array()) {
                        if (v.is_number_integer()) {
                            int id = v.get<int>();
                            if (id >= 1 && id <= 6 && !seen[id]) {
                                seen[id] = true;
                                leftOrd.push_back(id);
                            }
                        }
                    }
                }
                if (g.contains("panelRightOrder") && g["panelRightOrder"].is_array()) {
                    for (const auto& v : g["panelRightOrder"].items_array()) {
                        if (v.is_number_integer()) {
                            int id = v.get<int>();
                            if (id >= 1 && id <= 6 && !seen[id]) {
                                seen[id] = true;
                                rightOrd.push_back(id);
                            }
                        }
                    }
                }
                if (leftOrd.size() + rightOrd.size() == 5 && !seen[6]) {
                    leftOrd.push_back(6);
                    seen[6] = true;
                }
                if (leftOrd.size() + rightOrd.size() == 6) {
                    cfg.global.panelLeftOrder = std::move(leftOrd);
                    cfg.global.panelRightOrder = std::move(rightOrd);
                }

                if (g.contains("panelCollapsedIds") && g["panelCollapsedIds"].is_array()) {
                    for (const auto& v : g["panelCollapsedIds"].items_array()) {
                        if (v.is_number_integer()) {
                            int id = v.get<int>();
                            if (id >= 1 && id <= 6 &&
                                std::find(cfg.global.panelCollapsedIds.begin(), cfg.global.panelCollapsedIds.end(), id) == cfg.global.panelCollapsedIds.end()) {
                                cfg.global.panelCollapsedIds.push_back(id);
                            }
                        }
                    }
                }
            } catch (const std::exception&) {
                // Keep default global config on malformed global object
            }
        }

        if (j.contains("boxes") && j["boxes"].is_array()) {
            const auto& boxes = j["boxes"];
            for (const auto& b : boxes.items_array()) {
                if (!b.is_object()) {
                    continue;
                }
                try {
                    TileBoxConfig box;
                    box.id = getStr(b, "id", "");
                    if (box.id.empty()) {
                        box.id = "box_" + std::to_string(cfg.boxes.size() + 1);
                    }
                    box.name = getStr(b, "name", "Untitled");
                    box.shape = getStr(b, "shape", "line");
                    box.expandLayout = getStr(b, "expandLayout", "grid");
                    box.expandDirection = getStr(b, "expandDirection", "auto");
                    box.contentAlign = getStr(b, "contentAlign", "start");
                    if (box.contentAlign != "start" && box.contentAlign != "end" && box.contentAlign != "auto") {
                        box.contentAlign = "start";
                    }
                    box.material = getStr(b, "material", "glass");
                    box.monitorId = getStr(b, "monitorId", "DISPLAY1");
                    box.x = getInt(b, "x", 60);
                    box.y = getInt(b, "y", 100);
                    int defW = 230, defH = 42;
                    GetDefaultSizeForShape(box.shape, defW, defH);
                    box.width = std::clamp(getInt(b, "width", defW), 60, 600);
                    box.height = std::clamp(getInt(b, "height", defH), 32, 450);
                    box.bgColor = getStr(b, "bgColor", "#1C2028");
                    box.bgAlpha = std::clamp(getDouble(b, "bgAlpha", 0.78), 0.05, 1.0);
                    box.textColor = getStr(b, "textColor", "#F8FAFC");
                    box.accentColor = getStr(b, "accentColor", "#60A5FA");
                    box.borderColor = getStr(b, "borderColor", "#FFFFFF");
                    box.borderWidth = std::clamp(getDouble(b, "borderWidth", 1.0), 0.0, 4.0);
                    box.gridBorderAlpha = std::clamp(getDouble(b, "gridBorderAlpha", 0.08), 0.0, 1.0);
                    box.borderRadius = std::clamp(getInt(b, "borderRadius", (box.shape == "line" ? 99 : 18)), 0, 99);
                    box.iconRadius = std::clamp(getInt(b, "iconRadius", 10), 0, 24);
                    box.dotSize = std::clamp(getInt(b, "dotSize", 8), 4, 20);
                    box.fontFamily = getStr(b, "fontFamily", "Segoe UI");
                    box.customFontFile = getStr(b, "customFontFile", "");
                    box.fontSize = std::clamp(getInt(b, "fontSize", 13), 8, 32);
                    box.fontWeight = std::clamp(getInt(b, "fontWeight", 700), 100, 900);
                    box.itemFontFamily = getStr(b, "itemFontFamily", "Segoe UI");
                    box.itemCustomFontFile = getStr(b, "itemCustomFontFile", "");
                    box.itemFontSize = std::clamp(getInt(b, "itemFontSize", 12), 9, 20);
                    box.itemFontWeight = std::clamp(getInt(b, "itemFontWeight", 400), 100, 900);
                    box.paddingTop = std::clamp(getInt(b, "paddingTop", 12), 0, 48);
                    box.paddingRight = std::clamp(getInt(b, "paddingRight", 12), 0, 48);
                    box.paddingBottom = std::clamp(getInt(b, "paddingBottom", 12), 0, 48);
                    box.paddingLeft = std::clamp(getInt(b, "paddingLeft", 12), 0, 48);
                    box.headerGap = std::clamp(getInt(b, "headerGap", 10), 0, 40);
                    box.headerOffsetX = std::clamp(getInt(b, "headerOffsetX", 0), -80, 80);
                    box.itemGap = std::clamp(getInt(b, "itemGap", 8), 0, 32);

                    if (b.contains("items") && b["items"].is_array()) {
                        for (const auto& it : b["items"].items_array()) {
                            if (!it.is_object()) continue;
                            try {
                                TileItemConfig item;
                                item.id = getStr(it, "id", "");
                                item.title = getStr(it, "title", "");
                                item.targetPath = getStr(it, "targetPath", "");
                                item.args = getStr(it, "args", "");
                                item.workingDir = getStr(it, "workingDir", "");
                                if (it.contains("hexQ") && it.contains("hexR") &&
                                    it["hexQ"].is_number_integer() && it["hexR"].is_number_integer()) {
                                    item.hasHexPos = true;
                                    item.hexQ = std::clamp(it["hexQ"].get<int>(), -32, 32);
                                    item.hexR = std::clamp(it["hexR"].get<int>(), -32, 32);
                                }
                                box.items.push_back(std::move(item));
                            } catch (const std::exception&) {
                                // Skip only malformed item entry
                            }
                        }
                    }

                    if (b.contains("decorativeHexes") && b["decorativeHexes"].is_array()) {
                        for (const auto& hx : b["decorativeHexes"].items_array()) {
                            if (!hx.is_object()) continue;
                            try {
                                if (hx.contains("q") && hx.contains("r") &&
                                    hx["q"].is_number_integer() && hx["r"].is_number_integer()) {
                                    HexCoord coord;
                                    coord.q = std::clamp(hx["q"].get<int>(), -32, 32);
                                    coord.r = std::clamp(hx["r"].get<int>(), -32, 32);
                                    box.decorativeHexes.push_back(coord);
                                }
                            } catch (const std::exception&) {
                                // Skip malformed hex coord
                            }
                        }
                    }

                    cfg.boxes.push_back(std::move(box));
                } catch (const std::exception&) {
                    // Skip only malformed box entry; preserve remaining boxes
                }
            }
        }

        outConfig = std::move(cfg);
        return true;
    } catch (const std::exception& ex) {
        outError = ex.what();
        return false;
    } catch (...) {
        outError = "Unknown exception in ConfigSchema::FromJson";
        return false;
    }
}

nlohmann::json ConfigSchema::ToJson(const AppConfig& config) {
    nlohmann::json root = nlohmann::json::object();
    root["schemaVersion"] = config.schemaVersion;
    if (!config.buildTag.empty()) {
        root["buildTag"] = config.buildTag;
    }

    nlohmann::json g = nlohmann::json::object();
    g["enableGlobalHotkey"] = config.global.enableGlobalHotkey;
    g["hotkey"] = config.global.hotkey;
    g["triggerMode"] = config.global.triggerMode;
    g["animDurationMs"] = config.global.animDurationMs;
    g["animEasing"] = config.global.animEasing;
    g["hoverDelayMs"] = config.global.hoverDelayMs;
    g["lockPosition"] = config.global.lockPosition;
    g["advancedSettingsMode"] = config.global.advancedSettingsMode;
    g["language"] = config.global.language;

    nlohmann::json leftArr = nlohmann::json::array();
    for (int id : config.global.panelLeftOrder) leftArr.push_back(id);
    g["panelLeftOrder"] = std::move(leftArr);

    nlohmann::json rightArr = nlohmann::json::array();
    for (int id : config.global.panelRightOrder) rightArr.push_back(id);
    g["panelRightOrder"] = std::move(rightArr);

    nlohmann::json colArr = nlohmann::json::array();
    for (int id : config.global.panelCollapsedIds) colArr.push_back(id);
    g["panelCollapsedIds"] = std::move(colArr);

    root["global"] = std::move(g);

    nlohmann::json boxes = nlohmann::json::array();
    for (const auto& b : config.boxes) {
        nlohmann::json jb = nlohmann::json::object();
        jb["id"] = b.id;
        jb["name"] = b.name;
        jb["shape"] = b.shape;
        jb["expandLayout"] = b.expandLayout;
        jb["expandDirection"] = b.expandDirection;
        jb["contentAlign"] = b.contentAlign;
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
        jb["itemFontFamily"] = b.itemFontFamily;
        jb["itemCustomFontFile"] = b.itemCustomFontFile;
        jb["itemFontSize"] = b.itemFontSize;
        jb["itemFontWeight"] = b.itemFontWeight;
        jb["paddingTop"] = b.paddingTop;
        jb["paddingRight"] = b.paddingRight;
        jb["paddingBottom"] = b.paddingBottom;
        jb["paddingLeft"] = b.paddingLeft;
        jb["headerGap"] = b.headerGap;
        jb["headerOffsetX"] = b.headerOffsetX;
        jb["itemGap"] = b.itemGap;

        nlohmann::json items = nlohmann::json::array();
        for (const auto& it : b.items) {
            nlohmann::json ji = nlohmann::json::object();
            ji["id"] = it.id;
            ji["title"] = it.title;
            ji["targetPath"] = it.targetPath;
            ji["args"] = it.args;
            ji["workingDir"] = it.workingDir;
            if (it.hasHexPos) {
                ji["hexQ"] = it.hexQ;
                ji["hexR"] = it.hexR;
            }
            items.push_back(std::move(ji));
        }
        jb["items"] = std::move(items);
        if (!b.decorativeHexes.empty()) {
            nlohmann::json decos = nlohmann::json::array();
            for (const auto& hx : b.decorativeHexes) {
                nlohmann::json jh = nlohmann::json::object();
                jh["q"] = hx.q;
                jh["r"] = hx.r;
                decos.push_back(std::move(jh));
            }
            jb["decorativeHexes"] = std::move(decos);
        }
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
