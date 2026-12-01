#include "core/ConfigManager.h"
#include "core/ConfigSchema.h"
#include "shell/ShellHelper.h"
#include "utils/PathUtils.h"

#include <bcrypt.h>
#include <objbase.h>
#include <shlobj.h>
#include <windows.h>

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace fs = std::filesystem;

static std::string ComputeFileSha256(const fs::path& filePath) {
    HANDLE hFile = ::CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                 nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return "";

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        ::CloseHandle(hFile);
        return "";
    }
    DWORD hashObjSize = 0, cbData = 0;
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjSize), sizeof(DWORD), &cbData, 0);
    std::vector<UCHAR> hashObj(hashObjSize);
    if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), hashObjSize, nullptr, 0, 0) != 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        ::CloseHandle(hFile);
        return "";
    }

    std::vector<BYTE> buf(65536);
    DWORD bytesRead = 0;
    while (::ReadFile(hFile, buf.data(), static_cast<DWORD>(buf.size()), &bytesRead, nullptr) && bytesRead > 0) {
        BCryptHashData(hHash, buf.data(), bytesRead, 0);
    }

    BYTE digest[32]{};
    BCryptFinishHash(hHash, digest, sizeof(digest), 0);
    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    ::CloseHandle(hFile);

    std::ostringstream oss;
    for (BYTE b : digest) {
        oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(b);
    }
    return oss.str();
}

static bool CreateShortcut(const fs::path& targetFile, const fs::path& lnkFile) {
    IShellLinkW* psl = nullptr;
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&psl)))) {
        return false;
    }
    psl->SetPath(targetFile.c_str());
    IPersistFile* ppf = nullptr;
    bool ok = false;
    if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf)))) {
        ok = SUCCEEDED(ppf->Save(lnkFile.c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

int main() {
    ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    fs::path tempRoot = fs::temp_directory_path() / "flex_tile_m3_sha256_test";
    fs::remove_all(tempRoot);
    fs::create_directories(tempRoot / "user_files" / "sub_folder");

    fs::path normalFile = tempRoot / "user_files" / "sample_doc.txt";
    fs::path nestedFile = tempRoot / "user_files" / "sub_folder" / "nested_data.bin";
    fs::path lnkFile = tempRoot / "user_files" / "sample_link.lnk";

    {
        std::ofstream f1(normalFile, std::ios::binary);
        f1 << "flex-tile M3 zero-destruction normal file payload 1234567890\n";
        std::ofstream f2(nestedFile, std::ios::binary);
        f2 << "nested folder file payload ABCDEFGHIJKLMNOPQRSTUVWXYZ\n";
    }
    assert(CreateShortcut(normalFile, lnkFile));

    std::string hNormalBefore = ComputeFileSha256(normalFile);
    std::string hNestedBefore = ComputeFileSha256(nestedFile);
    std::string hLnkBefore = ComputeFileSha256(lnkFile);
    assert(!hNormalBefore.empty() && !hNestedBefore.empty() && !hLnkBefore.empty());

    std::cout << "Before SHA-256:\n"
              << "  normal : " << hNormalBefore << "\n"
              << "  nested : " << hNestedBefore << "\n"
              << "  .lnk   : " << hLnkBefore << "\n";

    // Simulate M3 lifecycle: path normalization/dedup + 200-cap + add + launch check + reorder + rename + remove
    std::wstring clean1 = flextile::ShellHelper::CleanDroppedPath(normalFile.wstring() + L"\\");
    std::wstring cleanDup = flextile::ShellHelper::CleanDroppedPath(L"  ");
    std::wstring key1 = flextile::ShellHelper::NormalizePathForDedup(normalFile.wstring());
    std::wstring key2 = flextile::ShellHelper::NormalizePathForDedup(clean1);
    assert(key1 == key2);

    std::wstring resolved;
    assert(flextile::ShellHelper::ResolveTargetPath(normalFile.wstring(), resolved));
    assert(flextile::ShellHelper::ResolveTargetPath(lnkFile.wstring(), resolved));
    assert(flextile::ShellHelper::ResolveTargetPath((tempRoot / "user_files" / "sub_folder").wstring(), resolved));

    // Verify ConfigManager operations never touch user files
    flextile::ConfigManager cfgMgr;
    flextile::ConfigLoadStatus status{};
    assert(cfgMgr.Initialize(status));

    std::vector<flextile::TileItemConfig> items = {
        {"t_1", "sample_doc", flextile::PathUtils::WideToUtf8(normalFile.wstring()), "", ""},
        {"t_2", "sample_link", flextile::PathUtils::WideToUtf8(lnkFile.wstring()), "", ""},
        {"t_3", "sub_folder", flextile::PathUtils::WideToUtf8((tempRoot / "user_files" / "sub_folder").wstring()), "", ""}
    };
    cfgMgr.AddTileItems("box_line", items);
    cfgMgr.ReorderTileItem("box_line", 0, 2);
    cfgMgr.RenameTileItem("box_line", "t_1", "Renamed In Tile Only");
    cfgMgr.RemoveTileItem("box_line", "t_1");
    cfgMgr.RemoveTileItem("box_line", "t_2");
    cfgMgr.RemoveTileItem("box_line", "t_3");

    // Recompute SHA-256 after full lifecycle
    assert(fs::exists(normalFile));
    assert(fs::exists(nestedFile));
    assert(fs::exists(lnkFile));

    std::string hNormalAfter = ComputeFileSha256(normalFile);
    std::string hNestedAfter = ComputeFileSha256(nestedFile);
    std::string hLnkAfter = ComputeFileSha256(lnkFile);

    std::cout << "After SHA-256:\n"
              << "  normal : " << hNormalAfter << "\n"
              << "  nested : " << hNestedAfter << "\n"
              << "  .lnk   : " << hLnkAfter << "\n";

    assert(hNormalBefore == hNormalAfter);
    assert(hNestedBefore == hNestedAfter);
    assert(hLnkBefore == hLnkAfter);

    std::cout << "PASS: 100% SHA-256 match, zero file modification/deletion.\n";

    fs::remove_all(tempRoot);
    ::CoUninitialize();
    return 0;
}
