// portable_data_root.h - Single storage-root contract for every Pulse process.
//
// Production processes keep all configuration, user data, caches, logs and
// temporary files under <directory of the running executable>\PulseData.
// Tests and harnesses may point PULSE_TEST_DATA_DIR or an overridden
// LOCALAPPDATA at an isolated fixture; the main process publishes the chosen
// root through PULSE_DATA_ROOT so child processes use the exact same directory.
#pragma once

#include <windows.h>
#include <cstdint>
#include <cwctype>
#include <string>
#include <string_view>

namespace pulse::data {

inline std::wstring TrimTrailingSlashes(std::wstring value) {
    while (value.size() > 1 && (value.back() == L'\\' || value.back() == L'/')) {
        // Keep drive roots like C:\ intact.
        if (value.size() == 3 && value[1] == L':') break;
        value.pop_back();
    }
    return value;
}

inline bool IsAbsolutePath(std::wstring_view path) {
    if (path.size() >= 3 && std::iswalpha(path[0]) && path[1] == L':' &&
        (path[2] == L'\\' || path[2] == L'/')) return true;
    return path.size() >= 2 &&
        ((path[0] == L'\\' && path[1] == L'\\') || (path[0] == L'/' && path[1] == L'/'));
}

inline std::wstring EnvironmentValue(const wchar_t* name) {
    wchar_t buffer[32768]{};
    const DWORD length = GetEnvironmentVariableW(name, buffer, ARRAYSIZE(buffer));
    if (!length || length >= ARRAYSIZE(buffer)) return {};
    return std::wstring(buffer, length);
}

inline std::wstring ExecutablePath() {
    std::wstring path(512, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(),
            static_cast<DWORD>(path.size()));
        if (!length) return {};
        if (length < path.size() - 1) {
            path.resize(length);
            return path;
        }
        if (path.size() >= 32768) return {};
        path.resize(path.size() * 2);
    }
}

inline std::wstring ExecutableDirectory() {
    const std::wstring path = ExecutablePath();
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash);
}

inline std::wstring PortableRoot() {
    const std::wstring exe_dir = ExecutableDirectory();
    return exe_dir.empty() ? std::wstring{} : exe_dir + L"\\PulseData";
}

inline bool IsTestIsolationEnvironment() {
    if (!EnvironmentValue(L"PULSE_TEST_DATA_DIR").empty()) return true;
    const std::wstring local = EnvironmentValue(L"LOCALAPPDATA");
    const std::wstring profile = EnvironmentValue(L"USERPROFILE");
    if (local.empty() || profile.empty()) return false;
    std::wstring expected = profile;
    if (!expected.empty() && expected.back() != L'\\') expected.push_back(L'\\');
    expected += L"AppData\\Local";
    return _wcsicmp(TrimTrailingSlashes(local).c_str(),
                    TrimTrailingSlashes(expected).c_str()) != 0;
}

// Resolves the process data root. PULSE_DATA_ROOT is an internal launch
// contract from the main process; test harness overrides stay isolated.
inline std::wstring Root() {
    const std::wstring published = EnvironmentValue(L"PULSE_DATA_ROOT");
    if (IsAbsolutePath(published)) return TrimTrailingSlashes(published);
    if (IsTestIsolationEnvironment()) {
        const std::wstring test_dir = EnvironmentValue(L"PULSE_TEST_DATA_DIR");
        if (IsAbsolutePath(test_dir)) return TrimTrailingSlashes(test_dir);
        const std::wstring local = EnvironmentValue(L"LOCALAPPDATA");
        if (IsAbsolutePath(local)) return TrimTrailingSlashes(local) + L"\\Pulse";
    }
    return PortableRoot();
}

inline std::wstring Subpath(std::wstring_view relative) {
    std::wstring root = Root();
    if (root.empty()) return {};
    if (relative.empty()) return root;
    root.push_back(L'\\');
    for (const wchar_t c : relative) root.push_back(c == L'/' ? L'\\' : c);
    return root;
}

inline void PublishRootForChildren(const std::wstring& root) {
    if (!root.empty()) SetEnvironmentVariableW(L"PULSE_DATA_ROOT", root.c_str());
}

// Creates every component of an absolute directory path.
inline bool EnsureDirectory(const std::wstring& directory) {
    if (directory.empty() || !IsAbsolutePath(directory)) return false;
    for (size_t at = directory.find_first_of(L"\\/", 2); ; at = directory.find_first_of(L"\\/", at + 1)) {
        const std::wstring part = at == std::wstring::npos ? directory : directory.substr(0, at);
        if (!part.empty() && part != L"\\\\") {
            CreateDirectoryW(part.c_str(), nullptr);
            const DWORD attrs = GetFileAttributesW(part.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
                (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                return false;
        }
        if (at == std::wstring::npos) break;
    }
    return true;
}

inline bool CheckRootWritable(const std::wstring& root, DWORD& error) {
    error = ERROR_SUCCESS;
    if (root.empty() || !IsAbsolutePath(root)) {
        error = ERROR_BAD_PATHNAME;
        return false;
    }
    if (!EnsureDirectory(root)) {
        error = GetLastError();
        if (!error) error = ERROR_ACCESS_DENIED;
        return false;
    }
    static volatile LONG sequence = 0;
    const std::wstring probe = root + L"\\.pulse-write-probe-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64()) + L"-" +
        std::to_wstring(InterlockedIncrement(&sequence));
    HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        return false;
    }
    CloseHandle(file);
    return true;
}

} // namespace pulse::data
