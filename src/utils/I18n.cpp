#include "utils/I18n.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"
#include "utils/RaiiWrappers.h"

#include <nlohmann/json.hpp>
#include <windows.h>

namespace flextile {

I18n& I18n::Instance() {
    static I18n inst;
    return inst;
}

void I18n::InitFallback() {
    if (!fallbackMap_.empty()) return;
    fallbackMap_ = {
        {"tray.open_settings", L"管理磁贴设置..."},
        {"tray.save_layout", L"保存当前布局"},
        {"tray.hide_tiles", L"隐藏所有磁贴"},
        {"tray.show_tiles", L"显示所有磁贴"},
        {"tray.reset_positions", L"重置所有盒子到屏幕中央"},
        {"tray.enable_hotkey", L"启用全局热键"},
        {"tray.open_data_dir", L"打开数据目录"},
        {"tray.exit", L"退出 flex-tile"},

        {"mode.simple", L"精简模式（常用配置）"},
        {"mode.advanced", L"进阶模式（CSS 盒模型与细节微调）"},
        {"lang.zh", L"简体中文"},
        {"lang.en", L"English"},
        {"lang.es", L"Español"},

        {"panel.1", L"1. 交互、快捷键与动画"},
        {"panel.2", L"2. 盒子管理、形态与材质"},
        {"panel.3", L"3. 字体排版"},
        {"panel.4", L"4. 独立色彩 (RGB / HEX)"},
        {"panel.5", L"5. 边框、圆角与几何参数"},
        {"panel.6", L"6. 盒模型与微调 (CSS Box Model)"},

        {"p1.enable_hotkey", L"启用全局显示/隐藏快捷键"},
        {"p1.hotkey_label", L"快捷键组合:"},
        {"p1.apply", L"应用"},
        {"p1.expand_mode", L"展开方式"},
        {"p1.click_expand", L"点击展开"},
        {"p1.hover_expand", L"悬停展开"},
        {"p1.easing", L"动画曲线"},
        {"p1.ease_out", L"渐慢刹车"},
        {"p1.ease_in_out", L"两头柔和"},
        {"p1.ease_back", L"微弹果冻"},
        {"p1.ease_linear", L"线性匀速"},
        {"p1.ease_none", L"关闭动画"},
        {"p1.ease_desc_out", L"弹出迅捷、收尾丝滑减速，最跟手（默认推荐）"},
        {"p1.ease_desc_in_out", L"起步与收尾均平缓柔和，过渡自然"},
        {"p1.ease_desc_back", L"展开到位时带轻微弹性回弹，手感灵动"},
        {"p1.ease_desc_linear", L"恒定速度展开与收起，节奏规整"},
        {"p1.ease_desc_none", L"零延迟瞬间响应，最省电"},
        {"p1.anim_dur", L"动画时长"},
        {"p1.dur_fast", L"120ms 极速"},
        {"p1.dur_std", L"180ms 标准"},
        {"p1.dur_smooth", L"260ms 舒缓"},
        {"p1.hover_delay", L"悬停触发延迟"},
        {"p1.lock_pos", L"全局锁定磁贴位置"},
        {"p1.autostart", L"开机自动启动"},

        {"p2.apply_all", L"样式应用到全部"},
        {"p2.save_layout", L"保存当前布局"},
        {"p2.new_box", L"+ 新建盒子"},
        {"p2.rename", L"重命名"},
        {"p2.center_box", L"居中到屏幕"},
        {"p2.delete_box", L"删除此盒子"},
        {"p2.shape", L"盒子形态"},
        {"p2.shape_line", L"细长横线"},
        {"p2.shape_1x1", L"1×1"},
        {"p2.shape_2x1", L"2×1"},
        {"p2.shape_2x2", L"2×2"},
        {"p2.material", L"盒子材质"},
        {"p2.mat_glass", L"毛玻璃"},
        {"p2.mat_ghost", L"极简线框"},
        {"p2.mat_solid", L"纯色卡片"},
        {"p2.expand_layout", L"展开形态"},
        {"p2.exp_grid", L"网格"},
        {"p2.exp_horiz", L"横条"},
        {"p2.exp_vert", L"列表"},
        {"p2.exp_radial", L"圆形"},
        {"p2.exp_honeycomb", L"蜂窝"},
        {"p2.expand_dir", L"展开方向"},
        {"p2.dir_auto", L"自动"},
        {"p2.dir_left", L"向左"},
        {"p2.dir_right", L"向右"},
        {"p2.dir_up", L"向上"},
        {"p2.dir_down", L"向下"},
        {"p2.content_align", L"内部排版"},
        {"p2.align_start", L"靠左 (start)"},
        {"p2.align_end", L"靠右 (end)"},
        {"p2.align_auto", L"自动"},
        {"p2.export", L"导出配置..."},
        {"p2.import", L"导入配置..."},
        {"p2.restore", L"恢复历史快照..."},
        {"p2.save_layout_full", L"保存当前布局（含屏幕位置）"},

        {"p3.import_font", L"导入 .ttf / .otf..."},
        {"p3.target_box", L"盒子标题"},
        {"p3.target_item", L"内部应用"},
        {"p3.sys_font", L"系统字体:"},
        {"p3.ext_font", L"当前外部字体:"},
        {"p3.using_sys_font", L"(使用系统字体)"},
        {"p3.font_size", L"字体大小:"},
        {"p3.weight_400", L"常规 400"},
        {"p3.weight_700", L"加粗 700"},

        {"p4.color_bg", L"盒子底色"},
        {"p4.color_text", L"字体颜色"},
        {"p4.color_acc", L"强调圆点"},
        {"p4.color_border", L"边框颜色"},
        {"p4.hex_label", L"HEX 色值:"},
        {"p4.picker", L"取色器..."},
        {"p4.bg_alpha", L"背景不透明度"},

        {"p5.width", L"盒子宽度"},
        {"p5.height", L"盒子高度"},
        {"p5.border_w", L"外边框粗细"},
        {"p5.grid_alpha", L"格框透明度"},
        {"p5.border_r", L"卡片圆角"},
        {"p5.dot_size", L"指示圆点直径"},
        {"p5.icon_r", L"内部图标圆角"},

        {"p6.pad_top", L"上边距 paddingTop"},
        {"p6.pad_bottom", L"下边距 paddingBottom"},
        {"p6.pad_left", L"左边距 paddingLeft"},
        {"p6.pad_right", L"右边距 paddingRight"},
        {"p6.hdr_gap", L"标题间距 headerGap"},
        {"p6.hdr_offx", L"标题偏移 headerOffsetX"},
        {"p6.item_gap", L"单元间距 itemGap"}
    };
}

void I18n::Initialize(const std::wstring& dataDir, const std::string& langCode) {
    dataDir_ = dataDir;
    InitFallback();
    SetLanguage(langCode);
}

bool I18n::LoadFromFile(const std::wstring& filePath) {
    if (filePath.empty() || PathUtils::IsReparsePoint(filePath)) return false;
    UniqueHandle file(::CreateFileW(
        filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.isValid()) return false;

    LARGE_INTEGER sz{};
    if (!::GetFileSizeEx(file.get(), &sz) || sz.QuadPart <= 0 || sz.QuadPart > 1024 * 1024) return false;
    std::string content(static_cast<size_t>(sz.QuadPart), '\0');
    DWORD read = 0;
    if (!::ReadFile(file.get(), content.data(), static_cast<DWORD>(content.size()), &read, nullptr) || read == 0) {
        return false;
    }

    try {
        nlohmann::json j = nlohmann::json::parse(content);
        if (!j.is_object()) return false;
        activeMap_.clear();
        for (const auto& kv : j.items_object()) {
            if (kv.second.is_string()) {
                activeMap_[kv.first] = PathUtils::Utf8ToWide(kv.second.get<std::string>());
            }
        }
        return !activeMap_.empty();
    } catch (...) {
        return false;
    }
}

bool I18n::SetLanguage(const std::string& langCode) {
    InitFallback();
    std::string norm = langCode;
    if (norm != "zh-CN" && norm != "en-US" && norm != "es-ES") {
        norm = "zh-CN";
    }
    currentLang_ = norm;
    activeMap_.clear();

    std::wstring fileName = PathUtils::Utf8ToWide(norm) + L".json";
    std::wstring langDir = PathUtils::JoinPath(dataDir_, L"lang");
    std::wstring candidate = PathUtils::JoinPath(langDir, fileName);
    if (LoadFromFile(candidate)) {
        return true;
    }

    // Fallback to executable-sibling data/lang/ if running with LocalAppData
    std::wstring exeLang = PathUtils::JoinPath(
        PathUtils::JoinPath(PathUtils::JoinPath(PathUtils::GetExecutableDirectory(), L"data"), L"lang"),
        fileName);
    if (LoadFromFile(exeLang)) {
        return true;
    }

    Logger::Warning(L"I18n dictionary not found for " + PathUtils::Utf8ToWide(norm) + L"; using built-in fallback");
    return false;
}

std::wstring I18n::Tr(const char* key) const {
    if (!key) return {};
    auto it = activeMap_.find(key);
    if (it != activeMap_.end()) {
        return it->second;
    }
    auto fb = fallbackMap_.find(key);
    if (fb != fallbackMap_.end()) {
        return fb->second;
    }
    return PathUtils::Utf8ToWide(key);
}

} // namespace flextile
