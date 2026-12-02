#include "graphics/GraphicsContext.h"
#include "ui/FontLoader.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <windows.h>

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

int main() {
    fs::path tempRoot = fs::temp_directory_path() / "flex_tile_m5_font_test";
    fs::remove_all(tempRoot);
    fs::create_directories(tempRoot / "data");
    fs::create_directories(tempRoot / "src_fonts");

    flextile::Logger::Initialize((tempRoot / "data").wstring());
    assert(flextile::GraphicsContext::Instance().Initialize());

    auto& loader = flextile::FontLoader::Instance();
    loader.SetDataDir((tempRoot / "data").wstring());

    // 1. Test valid .ttf import (C:\Windows\Fonts\segoeui.ttf)
    fs::path validSrc = L"C:\\Windows\\Fonts\\segoeui.ttf";
    assert(fs::exists(validSrc));
    std::string storedName;
    std::wstring familyName;
    std::wstring err;
    bool okValid = loader.ImportFontFile(validSrc.wstring(), storedName, familyName, err);
    assert(okValid);
    assert(storedName == "segoeui.ttf");
    assert(!familyName.empty());
    assert(fs::exists(tempRoot / "data" / "fonts" / "segoeui.ttf"));
    std::cout << "PASS 1: Valid .ttf imported, family=" << flextile::PathUtils::WideToUtf8(familyName) << "\n";

    // 2. Test resolving imported font
    flextile::ComPtr<IDWriteFontCollection1> col;
    std::wstring resolvedFam;
    assert(loader.ResolveCustomFont(storedName, resolvedFam, col));
    assert(col != nullptr);
    std::cout << "PASS 2: ResolveCustomFont succeeded\n";

    // 3. Test corrupt .ttf rejection (must NOT be copied to data/fonts/)
    fs::path corruptSrc = tempRoot / "src_fonts" / "corrupt_fake.ttf";
    {
        std::ofstream f(corruptSrc, std::ios::binary);
        f << "NOT_A_REAL_TRUETYPE_FONT_PAYLOAD_1234567890";
    }
    std::string badStored;
    std::wstring badFam;
    std::wstring badErr;
    bool okCorrupt = loader.ImportFontFile(corruptSrc.wstring(), badStored, badFam, badErr);
    assert(!okCorrupt);
    assert(!fs::exists(tempRoot / "data" / "fonts" / "corrupt_fake.ttf"));
    std::cout << "PASS 3: Corrupt .ttf rejected and NOT copied to data/fonts/\n";

    // 4. Test non-font extension rejection
    fs::path txtSrc = tempRoot / "src_fonts" / "fake.txt";
    {
        std::ofstream f(txtSrc, std::ios::binary);
        f << "hello";
    }
    bool okTxt = loader.ImportFontFile(txtSrc.wstring(), badStored, badFam, badErr);
    assert(!okTxt);
    assert(!fs::exists(tempRoot / "data" / "fonts" / "fake.txt"));
    std::cout << "PASS 4: Non-.ttf/.otf extension rejected\n";

    // 5. Test smooth fallback after deleting data/fonts/segoeui.ttf
    loader.ClearCache();
    fs::remove(tempRoot / "data" / "fonts" / "segoeui.ttf");
    col.Reset();
    resolvedFam.clear();
    bool okMissing = loader.ResolveCustomFont("segoeui.ttf", resolvedFam, col);
    assert(!okMissing);
    assert(col == nullptr);
    std::cout << "PASS 5: Missing custom font smoothly falls back without crash\n";

    flextile::GraphicsContext::Instance().Shutdown();
    fs::remove_all(tempRoot);
    return 0;
}
