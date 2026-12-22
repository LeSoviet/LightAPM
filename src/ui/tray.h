#pragma once

#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

constexpr UINT WM_TRAYICON = WM_APP + 1;

class Tray {
public:
    bool add(HWND owner, HICON icon, const std::wstring& tooltip);
    void remove();
    void update_tooltip(const std::wstring& tooltip);
    bool added() const { return added_; }

private:
    HWND owner_ = nullptr;
    NOTIFYICONDATAW data_{};
    bool added_ = false;
    std::wstring tooltip_;
};
