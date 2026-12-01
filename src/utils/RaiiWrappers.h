#pragma once

#include <windows.h>
#include <wrl/client.h>

#include <utility>

namespace flextile {

using Microsoft::WRL::ComPtr;

class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(HANDLE handle) noexcept : handle_(handle) {}

    ~UniqueHandle() noexcept { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.release()) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    bool isValid() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }

    explicit operator bool() const noexcept { return isValid(); }

    HANDLE get() const noexcept { return handle_; }

    HANDLE release() noexcept {
        HANDLE tmp = handle_;
        handle_ = INVALID_HANDLE_VALUE;
        return tmp;
    }

    void reset(HANDLE newHandle = INVALID_HANDLE_VALUE) noexcept {
        if (isValid()) {
            ::CloseHandle(handle_);
        }
        handle_ = newHandle;
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

class UniqueIcon {
public:
    UniqueIcon() noexcept = default;
    explicit UniqueIcon(HICON icon) noexcept : icon_(icon) {}

    ~UniqueIcon() noexcept { reset(); }

    UniqueIcon(const UniqueIcon&) = delete;
    UniqueIcon& operator=(const UniqueIcon&) = delete;

    UniqueIcon(UniqueIcon&& other) noexcept : icon_(other.release()) {}
    UniqueIcon& operator=(UniqueIcon&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    explicit operator bool() const noexcept { return icon_ != nullptr; }
    HICON get() const noexcept { return icon_; }

    HICON release() noexcept {
        HICON tmp = icon_;
        icon_ = nullptr;
        return tmp;
    }

    void reset(HICON newIcon = nullptr) noexcept {
        if (icon_ != nullptr) {
            ::DestroyIcon(icon_);
        }
        icon_ = newIcon;
    }

private:
    HICON icon_ = nullptr;
};

class UniqueWinEventHook {
public:
    UniqueWinEventHook() noexcept = default;
    explicit UniqueWinEventHook(HWINEVENTHOOK hook) noexcept : hook_(hook) {}

    ~UniqueWinEventHook() noexcept { reset(); }

    UniqueWinEventHook(const UniqueWinEventHook&) = delete;
    UniqueWinEventHook& operator=(const UniqueWinEventHook&) = delete;

    UniqueWinEventHook(UniqueWinEventHook&& other) noexcept : hook_(other.release()) {}
    UniqueWinEventHook& operator=(UniqueWinEventHook&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    explicit operator bool() const noexcept { return hook_ != nullptr; }
    HWINEVENTHOOK get() const noexcept { return hook_; }

    HWINEVENTHOOK release() noexcept {
        HWINEVENTHOOK tmp = hook_;
        hook_ = nullptr;
        return tmp;
    }

    void reset(HWINEVENTHOOK newHook = nullptr) noexcept {
        if (hook_ != nullptr) {
            ::UnhookWinEvent(hook_);
        }
        hook_ = newHook;
    }

private:
    HWINEVENTHOOK hook_ = nullptr;
};

class UniqueMenu {
public:
    UniqueMenu() noexcept = default;
    explicit UniqueMenu(HMENU menu) noexcept : menu_(menu) {}

    ~UniqueMenu() noexcept { reset(); }

    UniqueMenu(const UniqueMenu&) = delete;
    UniqueMenu& operator=(const UniqueMenu&) = delete;

    UniqueMenu(UniqueMenu&& other) noexcept : menu_(other.release()) {}
    UniqueMenu& operator=(UniqueMenu&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    explicit operator bool() const noexcept { return menu_ != nullptr; }
    HMENU get() const noexcept { return menu_; }

    HMENU release() noexcept {
        HMENU tmp = menu_;
        menu_ = nullptr;
        return tmp;
    }

    void reset(HMENU newMenu = nullptr) noexcept {
        if (menu_ != nullptr) {
            ::DestroyMenu(menu_);
        }
        menu_ = newMenu;
    }

private:
    HMENU menu_ = nullptr;
};

} // namespace flextile
