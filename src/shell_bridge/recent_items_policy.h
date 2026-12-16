// Per-user privacy mode read by shell processes that cannot access AppState.
// Pulse's file-dialog hosts (pulse.exe and the auto-takeover server) load the
// same %LOCALAPPDATA%\Pulse\app.json value; an absent or malformed file leaves
// Windows Recent / recommended-item behavior unchanged.
#pragma once

#include "../common/json_utils.h"
#include "../common/utf8_file.h"
#include <shlobj.h>
#include <string>

namespace pulse::shell_bridge {

inline std::wstring RecentItemsPolicyDirectory() {
#if defined(PULSE_RUNTIME_ENTRY_TEST)
    wchar_t test_dir[MAX_PATH]{};
    const DWORD test_len = GetEnvironmentVariableW(L"PULSE_TEST_DATA_DIR", test_dir, MAX_PATH);
    if (test_len > 0 && test_len < MAX_PATH) return std::wstring(test_dir, test_len);
#endif
    wchar_t local_app_data[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, local_app_data))) return {};
    return std::wstring(local_app_data) + L"\\Pulse";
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
