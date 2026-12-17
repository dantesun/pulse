// Per-user privacy mode read by shell processes that cannot access AppState.
// Pulse's file-dialog hosts (pulse.exe and the auto-takeover server) load the
// same %LOCALAPPDATA%\Pulse\app.json value; an absent or malformed file leaves
// Windows Recent / recommended-item behavior unchanged.
#pragma once

#include "../common/json_utils.h"
#include "../common/portable_data_root.h"
#include "../common/utf8_file.h"
#include <string>

namespace pulse::shell_bridge {

inline std::wstring RecentItemsPolicyDirectory() {
    return pulse::data::Root();
}

inline bool PrivacyModeEnabled() noexcept {
    try {
        const std::wstring directory = RecentItemsPolicyDirectory();
        if (directory.empty()) return false;
        std::wstring json;
        if (!ReadUtf8File(directory + L"\\app.json", json)) return false;
        return json::ExtractBool(json, L"privacy_mode", false);
    } catch (...) {
        return false;
    }
}

} // namespace pulse::shell_bridge
