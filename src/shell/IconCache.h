#pragma once

#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace flextile {

enum class IconStatus {
    Pending,
    Ready,
    InvalidPath,
    TimedOut
};

struct IconPixelData {
    uint64_t version = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgraPremultiplied;
};

class IconCache {
public:
    static constexpr int kTimeoutMs = 1500;

    static IconCache& Instance();

    void Start();
    void Shutdown();

    void RequestIcon(const std::wstring& targetPath, int desiredPx, HWND notifyHwnd, UINT notifyMsg);
    IconStatus QueryIcon(const std::wstring& targetPath, int desiredPx, IconPixelData& outData);

private:
    IconCache() = default;
    ~IconCache();

    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    struct CacheKey {
        std::wstring path;
        int bucketPx = 48;
        bool operator==(const CacheKey& other) const {
            return bucketPx == other.bucketPx && path == other.path;
        }
    };

    struct CacheKeyHash {
        size_t operator()(const CacheKey& k) const {
            return std::hash<std::wstring>{}(k.path) ^ (std::hash<int>{}(k.bucketPx) << 1);
        }
    };

    struct CacheEntry {
        uint64_t taskId = 0;
        IconStatus status = IconStatus::Pending;
        std::chrono::steady_clock::time_point deadline;
        IconPixelData data;
    };

    struct WorkerRequest {
        uint64_t taskId = 0;
        CacheKey key;
        HWND notifyHwnd = nullptr;
        UINT notifyMsg = 0;
    };

    static int BucketSizePx(int desiredPx);
    void WorkerLoop();
    static bool ExtractIconToBgra(const std::wstring& resolvedPath, int bucketPx, IconPixelData& outData);

    std::mutex mutex_;
    std::condition_variable cv_;
    std::thread worker_;
    bool running_ = false;
    bool stopRequested_ = false;
    uint64_t nextTaskId_ = 0;

    std::unordered_map<CacheKey, CacheEntry, CacheKeyHash> entries_;
    std::deque<WorkerRequest> queue_;
};

} // namespace flextile
