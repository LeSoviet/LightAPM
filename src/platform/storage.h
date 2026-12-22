#pragma once

#include <string>
#include <vector>

#include "settings.h"

struct StoragePaths {
    std::wstring data_dir;
    std::wstring config_path;
    std::wstring history_path;
};

// Resolves %APPDATA%\LightAPM and creates it. Returns false if unavailable.
bool storage_init(StoragePaths& paths);

void storage_load_settings(const StoragePaths& paths, AppSettings& settings);
bool storage_save_settings(const StoragePaths& paths, const AppSettings& settings);

std::vector<SessionRecord> storage_load_history(const StoragePaths& paths);
bool storage_save_history(const StoragePaths& paths, const std::vector<SessionRecord>& history);

// Per-user startup entry: HKCU\Software\Microsoft\Windows\CurrentVersion\Run\LightAPM.
bool startup_is_enabled();
bool startup_set(bool enabled);
