#include "shell/IconCache.h"
#include "shell/ShellHelper.h"
#include "utils/Logger.h"
#include "utils/RaiiWrappers.h"

#include <commctrl.h>
#include <commoncontrols.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>

namespace flextile {

namespace {

class ScopedDc {
public:
    explicit ScopedDc(HDC hdc) noexcept : hdc_(hdc) {}
    ~ScopedDc() noexcept {
        if (hdc_ != nullptr) {
            ::DeleteDC(hdc_);
        }
    }
    ScopedDc(const ScopedDc&) = delete;
    ScopedDc& operator=(const ScopedDc&) = delete;
    HDC get() const noexcept { return hdc_; }

private:
    HDC hdc_ = nullptr;
};

class ScopedGdiObj {
public:
    explicit ScopedGdiObj(HGDIOBJ obj) noexcept : obj_(obj) {}
    ~ScopedGdiObj() noexcept {
        if (obj_ != nullptr) {
            ::DeleteObject(obj_);
        }
    }
    ScopedGdiObj(const ScopedGdiObj&) = delete;
    ScopedGdiObj& operator=(const ScopedGdiObj&) = delete;
    HGDIOBJ get() const noexcept { return obj_; }

private:
    HGDIOBJ obj_ = nullptr;
};

} // namespace

IconCache& IconCache::Instance() {
    static IconCache inst;
    return inst;
}

IconCache::~IconCache() {
    Shutdown();
}

int IconCache::BucketSizePx(int desiredPx) {
    if (desiredPx <= 32) return 32;
    if (desiredPx <= 48) return 48;
    return 96;
}

void IconCache::Start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_) return;
    stopRequested_ = false;
    running_ = true;
    worker_ = std::thread(&IconCache::WorkerLoop, this);
    Logger::Info(L"IconCache background worker started");
}

void IconCache::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return;
        stopRequested_ = true;
    }
    cv_.notify_all();
    // Never use TerminateThread; wait cleanly for worker loop to exit
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
    queue_.clear();
    entries_.clear();
    Logger::Info(L"IconCache background worker stopped cleanly");
}

void IconCache::RequestIcon(const std::wstring& targetPath, int desiredPx, HWND notifyHwnd, UINT notifyMsg) {
    if (targetPath.empty()) return;

    CacheKey key{targetPath, BucketSizePx(desiredPx)};
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) return;

    auto it = entries_.find(key);
    if (it != entries_.end()) {
        if (it->second.status == IconStatus::Ready ||
            it->second.status == IconStatus::Pending) {
            return;
        }
        // Allow re-request if previously TimedOut or InvalidPath? Keep cached unless explicit refresh.
        return;
    }

    uint64_t tid = ++nextTaskId_;
    CacheEntry entry;
    entry.taskId = tid;
    entry.status = IconStatus::Pending;
    entry.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kTimeoutMs);
    entries_[key] = std::move(entry);

    queue_.push_back(WorkerRequest{tid, std::move(key), notifyHwnd, notifyMsg});
    cv_.notify_one();
}

IconStatus IconCache::QueryIcon(const std::wstring& targetPath, int desiredPx, IconPixelData& outData) {
    if (targetPath.empty()) return IconStatus::InvalidPath;

    CacheKey key{targetPath, BucketSizePx(desiredPx)};
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return IconStatus::Pending;
    }

    if (it->second.status == IconStatus::Pending &&
        std::chrono::steady_clock::now() > it->second.deadline) {
        it->second.status = IconStatus::TimedOut;
        Logger::Warning(L"IconCache extraction timed out (>1500ms) for: " + targetPath);
    }

    if (it->second.status == IconStatus::Ready) {
        outData = it->second.data;
    }
    return it->second.status;
}

void IconCache::WorkerLoop() {
    HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    while (true) {
        WorkerRequest req;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() { return stopRequested_ || !queue_.empty(); });
            if (stopRequested_) {
                break;
            }
            req = std::move(queue_.front());
            queue_.pop_front();

            auto it = entries_.find(req.key);
            if (it == entries_.end() || it->second.taskId != req.taskId ||
                it->second.status != IconStatus::Pending) {
                continue;
            }
        }

        std::wstring resolved;
        bool validPath = ShellHelper::ResolveTargetPath(req.key.path, resolved);

        IconPixelData extracted;
        bool ok = false;
        if (validPath) {
            ok = ExtractIconToBgra(resolved, req.key.bucketPx, extracted);
        }

        HWND notifyHwnd = nullptr;
        UINT notifyMsg = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopRequested_) break;

            auto it = entries_.find(req.key);
            if (it == entries_.end() || it->second.taskId != req.taskId) {
                // Stale taskId -> discard immediately
                continue;
            }
            if (it->second.status != IconStatus::Pending ||
                std::chrono::steady_clock::now() > it->second.deadline) {
                // Timed out -> discard slow result
                if (it->second.status == IconStatus::Pending) {
                    it->second.status = IconStatus::TimedOut;
                }
                Logger::Warning(L"IconCache discarded late result for taskId=" + std::to_wstring(req.taskId));
                continue;
            }

            if (!validPath) {
                it->second.status = IconStatus::InvalidPath;
            } else if (ok) {
                extracted.version = req.taskId;
                it->second.data = std::move(extracted);
                it->second.status = IconStatus::Ready;
            } else {
                it->second.status = IconStatus::InvalidPath;
            }
            notifyHwnd = req.notifyHwnd;
            notifyMsg = req.notifyMsg;
        }

        if (notifyHwnd != nullptr && notifyMsg != 0 && ::IsWindow(notifyHwnd)) {
            ::PostMessageW(notifyHwnd, notifyMsg, 0, 0);
        }
    }

    if (SUCCEEDED(comHr)) {
        ::CoUninitialize();
    }
}

bool IconCache::ExtractIconToBgra(const std::wstring& resolvedPath, int bucketPx, IconPixelData& outData) {
    SHFILEINFOW sfi{};
    DWORD_PTR res = ::SHGetFileInfoW(
        resolvedPath.c_str(),
        0,
        &sfi,
        sizeof(sfi),
        SHGFI_SYSICONINDEX);

    UniqueIcon icon;
    if (res != 0) {
        int shil = (bucketPx <= 32) ? SHIL_LARGE : (bucketPx <= 48 ? SHIL_EXTRALARGE : SHIL_JUMBO);
        ComPtr<IImageList> imgList;
        HRESULT hr = ::SHGetImageList(shil, IID_PPV_ARGS(&imgList));
        if (FAILED(hr) && shil == SHIL_JUMBO) {
            hr = ::SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&imgList));
        }
        if (SUCCEEDED(hr) && imgList) {
            HICON hExtracted = nullptr;
            if (SUCCEEDED(imgList->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hExtracted)) && hExtracted != nullptr) {
                icon.reset(hExtracted);
            }
        }
    }

    if (!icon) {
        SHFILEINFOW fallbackSfi{};
        if (::SHGetFileInfoW(resolvedPath.c_str(), 0, &fallbackSfi, sizeof(fallbackSfi),
                             SHGFI_ICON | SHGFI_LARGEICON) != 0 && fallbackSfi.hIcon != nullptr) {
            icon.reset(fallbackSfi.hIcon);
        }
    }

    if (!icon) {
        return false;
    }

    ICONINFO ii{};
    if (!::GetIconInfo(icon.get(), &ii)) {
        return false;
    }
    ScopedGdiObj colorBmp(ii.hbmColor);
    ScopedGdiObj maskBmp(ii.hbmMask);

    BITMAP bm{};
    if (ii.hbmColor != nullptr) {
        ::GetObjectW(ii.hbmColor, sizeof(bm), &bm);
    } else if (ii.hbmMask != nullptr) {
        ::GetObjectW(ii.hbmMask, sizeof(bm), &bm);
        bm.bmHeight /= 2;
    }

    if (bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return false;
    }

    int w = bm.bmWidth;
    int h = bm.bmHeight;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // Top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4, 0);
    ScopedDc memDc(::CreateCompatibleDC(nullptr));
    if (!memDc.get()) {
        return false;
    }

    if (ii.hbmColor != nullptr) {
        if (::GetDIBits(memDc.get(), ii.hbmColor, 0, static_cast<UINT>(h), pixels.data(), &bmi, DIB_RGB_COLORS) == 0) {
            return false;
        }
        bool hasAlpha = false;
        for (size_t i = 3; i < pixels.size(); i += 4) {
            if (pixels[i] != 0) {
                hasAlpha = true;
                break;
            }
        }
        if (!hasAlpha && ii.hbmMask != nullptr) {
            std::vector<uint8_t> maskPixels(static_cast<size_t>(w) * h * 4, 0);
            if (::GetDIBits(memDc.get(), ii.hbmMask, 0, static_cast<UINT>(h), maskPixels.data(), &bmi, DIB_RGB_COLORS) != 0) {
                for (size_t i = 0; i < pixels.size(); i += 4) {
                    uint8_t alpha = (maskPixels[i] == 0) ? 255 : 0;
                    pixels[i + 3] = alpha;
                }
            }
        }
        // Premultiply alpha for D2D1_ALPHA_MODE_PREMULTIPLIED
        for (size_t i = 0; i < pixels.size(); i += 4) {
            uint8_t a = pixels[i + 3];
            if (a == 0) {
                pixels[i] = 0;
                pixels[i + 1] = 0;
                pixels[i + 2] = 0;
            } else if (a < 255) {
                pixels[i] = static_cast<uint8_t>((pixels[i] * a + 127) / 255);
                pixels[i + 1] = static_cast<uint8_t>((pixels[i + 1] * a + 127) / 255);
                pixels[i + 2] = static_cast<uint8_t>((pixels[i + 2] * a + 127) / 255);
            }
        }
    } else {
        return false;
    }

    outData.width = w;
    outData.height = h;
    outData.bgraPremultiplied = std::move(pixels);
    return true;
}

} // namespace flextile
