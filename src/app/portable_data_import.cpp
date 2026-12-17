#include "portable_data_import.h"

#include "../common/localization.h"
#include "../common/portable_data_root.h"

#include <windows.h>

#include <cwctype>
#include <string>
#include <string_view>

namespace pulse::app {
namespace {

std::wstring Join(const std::wstring& left, std::wstring_view right) {
    if (left.empty()) return std::wstring(right);
    std::wstring out = left;
    if (out.back() != L'\\' && out.back() != L'/') out.push_back(L'\\');
    out.append(right);
    return out;
}

// Adds the extended-length prefix for long absolute paths. Reparse points are
// rejected before opening content, so this does not change link semantics.
std::wstring LongPath(const std::wstring& path) {
    if (path.size() < MAX_PATH || path.starts_with(L"\\\\?\\") || path.starts_with(L"\\\\.\\"))
        return path;
    if (path.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

bool IsDirectory(const WIN32_FIND_DATAW& data) {
    return (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsReparse(const WIN32_FIND_DATAW& data) {
    return (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool IsUnderRuntimeLogs(std::wstring_view relative) {
    // relative uses backslashes and has no leading separator.
    return relative.starts_with(L"Diagnostics\\Runtime\\") ||
           relative == L"Diagnostics\\Runtime";
}

// The running process initializes Diagnostics\Crashes and Diagnostics\Runtime
// before any UI action can import. Allow only those directories and logs in
// Diagnostics\Runtime; any other existing content makes the target non-empty.
bool ValidateTarget(const std::wstring& target, std::wstring* error) {
    std::wstring root = target;
    while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) {
        if (root.size() == 3 && root[1] == L':') break;
        root.pop_back();
    }
    auto fail = [&](const wchar_t* message) {
        if (error) *error = message;
        return false;
    };
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (!GetFileAttributesExW(LongPath(root).c_str(), GetFileExInfoStandard, &attrs)) {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return true;
        return fail(l10n::Get(l10n::StringId::LegacyImportFailed).c_str());
    }
    if (!(attrs.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return fail(l10n::Get(l10n::StringId::LegacyImportFailed).c_str());

    // Recursive lambda keeps the validation readable and bounded by folder depth.
    bool ok = true;
    auto scan = [&](auto&& self, const std::wstring& directory, const std::wstring& relative) -> void {
        if (!ok) return;
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW(LongPath(Join(directory, L"*")).c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) {
            const DWORD code = GetLastError();
            if (code != ERROR_FILE_NOT_FOUND && code != ERROR_NO_MORE_FILES) {
                if (error) *error = l10n::Get(l10n::StringId::LegacyImportFailed);
                ok = false;
            }
            return;
        }
        do {
            if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
            if (IsReparse(data)) {
                if (error) *error = l10n::Get(l10n::StringId::LegacyImportFailed);
                ok = false;
                break;
            }
            const std::wstring rel = relative.empty() ? std::wstring(data.cFileName)
                                                       : relative + L"\\" + data.cFileName;
            if (IsDirectory(data)) {
                if (rel == L"Diagnostics" || rel == L"Diagnostics\\Runtime" ||
                    rel == L"Diagnostics\\Crashes") {
                    self(self, Join(directory, data.cFileName), rel);
                } else if (IsUnderRuntimeLogs(rel)) {
                    self(self, Join(directory, data.cFileName), rel);
                } else {
                    if (error) *error = l10n::Get(l10n::StringId::LegacyImportNotAvailable);
                    ok = false;
                    break;
                }
            } else if (!IsUnderRuntimeLogs(rel)) {
                if (error) *error = l10n::Get(l10n::StringId::LegacyImportNotAvailable);
                ok = false;
                break;
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    };
    scan(scan, root, L"");
    return ok;
}

bool ValidateSource(const std::wstring& source, std::wstring* error) {
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (!GetFileAttributesExW(LongPath(source).c_str(), GetFileExInfoStandard, &attrs) ||
        !(attrs.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        if (error) *error = l10n::Get(l10n::StringId::LegacyImportNotAvailable);
        return false;
    }
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW(LongPath(source + L"\\*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        if (error) *error = l10n::Get(l10n::StringId::LegacyImportNotAvailable);
        return false;
    }
    bool any = false;
    do {
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
        any = true;
        if (IsReparse(data)) {
            FindClose(find);
            if (error) *error = l10n::Get(l10n::StringId::LegacyImportFailed);
            return false;
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    if (!any) {
        if (error) *error = l10n::Get(l10n::StringId::LegacyImportNotAvailable);
        return false;
    }
    return true;
}

bool Fail(std::wstring* error) {
    if (error) *error = l10n::Get(l10n::StringId::LegacyImportFailed);
    return false;
}

bool CopyOneFile(const std::wstring& from, const std::wstring& to, PortableImportResult& result) {
    const std::wstring long_from = LongPath(from);
    const std::wstring long_to = LongPath(to);
    HANDLE input = CreateFileW(long_from.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (input == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(input, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(input);
        return false;
    }
    HANDLE output = CreateFileW(long_to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) {
        CloseHandle(input);
        return false;
    }
    bool ok = true;
    uint64_t bytes = 0;
    char buffer[64 * 1024];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(input, buffer, sizeof(buffer), &got, nullptr)) {
            ok = false;
            break;
        }
        if (!got) break;
        DWORD written = 0;
        if (!WriteFile(output, buffer, got, &written, nullptr) || written != got) {
            ok = false;
            break;
        }
        bytes += written;
    }
    if (!ok) {
        // Remove only our partial copy; never touch pre-existing target files.
        CloseHandle(output);
        output = INVALID_HANDLE_VALUE;
        DeleteFileW(long_to.c_str());
    }
    if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
    CloseHandle(input);
    if (!ok) return false;
    result.files++;
    result.bytes += bytes;
    return true;
}

} // namespace

std::wstring LegacyPulseDataDirectory() {
    const std::wstring profile = pulse::data::EnvironmentValue(L"USERPROFILE");
    if (!profile.empty()) return Join(profile, L"AppData\\Local\\Pulse");
    const std::wstring local = pulse::data::EnvironmentValue(L"LOCALAPPDATA");
    return local.empty() ? std::wstring{} : Join(local, L"Pulse");
}

bool CanImportLegacyPulseData(const std::wstring& target, const std::wstring& source,
                              std::wstring* error) {
    if (error) error->clear();
    if (target.empty() || source.empty() || _wcsicmp(target.c_str(), source.c_str()) == 0) {
        if (error) *error = l10n::Get(l10n::StringId::LegacyImportNotAvailable);
        return false;
    }
    return ValidateTarget(target, error) && ValidateSource(source, error);
}

bool ImportLegacyPulseData(const std::wstring& target, const std::wstring& source,
                           PortableImportResult& result, std::wstring* error) {
    result = {};
    if (error) error->clear();
    if (!CanImportLegacyPulseData(target, source, error)) return false;
    if (!pulse::data::EnsureDirectory(target)) return Fail(error);

    bool ok = true;
    auto copy_tree = [&](auto&& self, const std::wstring& from_dir,
                         const std::wstring& to_dir, const std::wstring& relative) -> void {
        if (!ok) return;
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW(LongPath(Join(from_dir, L"*")).c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_NO_MORE_FILES) {
                ok = Fail(error);
            }
            return;
        }
        do {
            if (!ok) break;
            if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
            if (IsReparse(data)) {
                ok = Fail(error);
                break;
            }
            const std::wstring rel = relative.empty() ? std::wstring(data.cFileName)
                                                       : relative + L"\\" + data.cFileName;
            const std::wstring from = Join(from_dir, data.cFileName);
            const std::wstring to = Join(to_dir, data.cFileName);
            if (IsDirectory(data)) {
                if (!pulse::data::EnsureDirectory(to)) {
                    ok = Fail(error);
                    break;
                }
                self(self, from, to, rel);
                continue;
            }
            const DWORD attrs = GetFileAttributesW(LongPath(to).c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES) {
                // Never overwrite anything. Current-run Runtime logs are the
                // only files allowed to pre-exist, and they stay untouched.
                if (IsUnderRuntimeLogs(rel) &&
                    !(attrs & FILE_ATTRIBUTE_DIRECTORY) &&
                    !(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    ++result.skipped_existing_runtime_logs;
                    continue;
                }
                ok = Fail(error);
                break;
            }
            if (!CopyOneFile(from, to, result)) {
                ok = Fail(error);
                break;
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    };
    copy_tree(copy_tree, source, target, L"");
    if (!ok) return false;
    // Verify that the legacy folder still exists afterwards; import never deletes it.
    const DWORD attrs = GetFileAttributesW(LongPath(source).c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

} // namespace pulse::app
