// File-backed store for Pulse-owned state under <PulseData>\State.
// Values are keyed by a caller-supplied logical name; the on-disk file name is
// a stable hash of that key and the file records the original key for
// verification. Nothing here falls back to %LOCALAPPDATA% or the registry.
#pragma once

#include "portable_data_root.h"
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pulse::data::state {

enum class ValueType : uint32_t {
    Binary = 1,
    Dword = 2,
    Qword = 3,
    String = 4,
    MultiString = 5,
};

inline constexpr uint32_t kFormatMagic = 0x31545350; // "PST1"
inline constexpr uint32_t kFormatVersion = 1;
inline constexpr size_t kHeaderBytes = 28;
inline constexpr size_t kMaxKeyUnits = 32768;
inline constexpr size_t kMaxValueBytes = 1024 * 1024;
inline constexpr size_t kMaxFileBytes = kMaxValueBytes + kMaxKeyUnits * sizeof(wchar_t) + 64;

namespace detail {

inline uint64_t HashPrimary(std::wstring_view key) noexcept {
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t ch : key) {
        const uint16_t unit = static_cast<uint16_t>(ch);
        hash = (hash ^ (unit & 0xffu)) * 1099511628211ull;
        hash = (hash ^ (unit >> 8)) * 1099511628211ull;
    }
    return hash;
}

inline uint64_t HashSecondary(std::wstring_view key) noexcept {
    uint64_t hash = 0x9E3779B97F4A7C15ull;
    for (wchar_t ch : key) {
        const uint64_t unit = static_cast<uint16_t>(ch);
        hash ^= unit + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
    }
    return hash;
}

inline std::wstring FileNameForKey(std::wstring_view key) {
    wchar_t name[80]{};
    std::swprintf(name, ARRAYSIZE(name), L"%016llx%016llx.state",
        static_cast<unsigned long long>(HashPrimary(key)),
        static_cast<unsigned long long>(HashSecondary(key)));
    return name;
}

inline bool ValidKey(std::wstring_view key) noexcept {
    if (key.empty() || key.size() > kMaxKeyUnits) return false;
    for (const wchar_t ch : key) if (ch == L'\0') return false;
    return true;
}

inline bool NormalizeSubdirectory(std::wstring_view relative, std::wstring& normalized) {
    normalized.clear();
    if (relative.empty()) return true;
    if (IsAbsolutePath(relative)) return false;
    size_t start = 0;
    for (;;) {
        const size_t end = relative.find_first_of(L"\\/", start);
        const std::wstring_view part = end == std::wstring_view::npos
            ? relative.substr(start) : relative.substr(start, end - start);
        if (part.empty() || part == L"." || part == L"..") return false;
        for (const wchar_t ch : part) {
            if (ch < 32 || ch == L':' || ch == L'*' || ch == L'?' ||
                ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') return false;
        }
        if (!normalized.empty()) normalized.push_back(L'\\');
        normalized.append(part);
        if (end == std::wstring_view::npos) break;
        start = end + 1;
    }
    return !normalized.empty();
}

inline bool ResolveStateDirectory(std::wstring_view subdirectory, std::wstring& directory) {
    std::wstring normalized;
    if (!NormalizeSubdirectory(subdirectory, normalized)) return false;
    const std::wstring base = Subpath(L"State");
    if (base.empty()) return false;
    directory = normalized.empty() ? base : base + L"\\" + normalized;
    return true;
}

// Rejects any existing path component that is a reparse point.
inline bool HasReparseComponent(const std::wstring& path) noexcept {
    if (path.empty()) return true;
    size_t start = 0;
    if (path.size() >= 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) start = 3;
    else if (path.size() >= 2 && (path[0] == L'\\' || path[0] == L'/') &&
        (path[1] == L'\\' || path[1] == L'/')) start = 2;
    for (size_t i = start; i <= path.size(); ++i) {
        if (i != path.size() && path[i] != L'\\' && path[i] != L'/') continue;
        if (i == 0) continue;
        const std::wstring prefix = path.substr(0, i);
        const DWORD attrs = GetFileAttributesW(prefix.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return true;
    }
    return false;
}

inline bool IsReparsePoint(const std::wstring& path) noexcept {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

inline void PutU32(std::vector<uint8_t>& out, uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8)
        out.push_back(static_cast<uint8_t>((value >> shift) & 0xffu));
}

inline void PutU64(std::vector<uint8_t>& out, uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8)
        out.push_back(static_cast<uint8_t>((value >> shift) & 0xffu));
}

inline uint32_t GetU32(const uint8_t* data) noexcept {
    return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
        (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

inline uint64_t GetU64(const uint8_t* data) noexcept {
    uint64_t value = 0;
    for (int index = 7; index >= 0; --index) value = (value << 8) | data[index];
    return value;
}

inline uint32_t Checksum(const uint8_t* data, size_t size) noexcept {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

struct HandleCloser {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~HandleCloser() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};

inline bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>& bytes) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    HandleCloser close{handle};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)) return false;
    if (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) return false;
    LARGE_INTEGER file_size{};
    if (!GetFileSizeEx(handle, &file_size)) return false;
    if (file_size.QuadPart <= 0 || file_size.QuadPart > static_cast<long long>(kMaxFileBytes)) return false;
    const size_t size = static_cast<size_t>(file_size.QuadPart);
    bytes.resize(size);
    DWORD read = 0;
    if (!ReadFile(handle, bytes.data(), static_cast<DWORD>(size), &read, nullptr) ||
        read != static_cast<DWORD>(size)) {
        bytes.clear();
        return false;
    }
    return true;
}

inline bool ReadPayload(std::wstring_view subdirectory, std::wstring_view key, ValueType expected,
    std::vector<uint8_t>& payload) {
    if (!ValidKey(key)) return false;
    std::wstring directory;
    if (!ResolveStateDirectory(subdirectory, directory)) return false;
    if (HasReparseComponent(directory)) return false;
    const std::wstring file = directory + L"\\" + FileNameForKey(key);
    std::vector<uint8_t> raw;
    if (!ReadWholeFile(file, raw)) return false;
    if (raw.size() < kHeaderBytes) return false;
    const uint32_t magic = GetU32(raw.data());
    const uint32_t version = GetU32(raw.data() + 4);
    const uint32_t type = GetU32(raw.data() + 8);
    const uint32_t key_units = GetU32(raw.data() + 12);
    const uint64_t payload_size = GetU64(raw.data() + 16);
    const uint32_t checksum = GetU32(raw.data() + 24);
    if (magic != kFormatMagic || version != kFormatVersion || type != static_cast<uint32_t>(expected)) return false;
    if (static_cast<size_t>(key_units) != key.size() || payload_size > kMaxValueBytes) return false;
    const size_t key_bytes = static_cast<size_t>(key_units) * sizeof(wchar_t);
    const size_t expected_size = kHeaderBytes + key_bytes + static_cast<size_t>(payload_size);
    if (raw.size() != expected_size) return false;
    if (key_bytes && std::memcmp(raw.data() + kHeaderBytes, key.data(), key_bytes) != 0) return false;
    const uint8_t* body = raw.data() + kHeaderBytes + key_bytes;
    if (Checksum(body, static_cast<size_t>(payload_size)) != checksum) return false;
    payload.assign(body, body + static_cast<size_t>(payload_size));
    return true;
}

inline bool WritePayload(std::wstring_view subdirectory, std::wstring_view key, ValueType type,
    const uint8_t* payload, size_t size) {
    if (!ValidKey(key) || (!payload && size) || size > kMaxValueBytes) return false;
    std::wstring directory;
    if (!ResolveStateDirectory(subdirectory, directory)) return false;
    if (!EnsureDirectory(directory)) return false;
    if (HasReparseComponent(directory)) return false;
    const std::wstring file = directory + L"\\" + FileNameForKey(key);
    if (IsReparsePoint(file)) return false;
    std::vector<uint8_t> contents;
    contents.reserve(kHeaderBytes + key.size() * sizeof(wchar_t) + size);
    PutU32(contents, kFormatMagic);
    PutU32(contents, kFormatVersion);
    PutU32(contents, static_cast<uint32_t>(type));
    PutU32(contents, static_cast<uint32_t>(key.size()));
    PutU64(contents, static_cast<uint64_t>(size));
    PutU32(contents, Checksum(payload, size));
    if (!key.empty()) {
        const auto* key_bytes = reinterpret_cast<const uint8_t*>(key.data());
        contents.insert(contents.end(), key_bytes, key_bytes + key.size() * sizeof(wchar_t));
    }
    if (size) contents.insert(contents.end(), payload, payload + size);
    if (contents.size() > static_cast<size_t>(MAXDWORD)) return false;
    static volatile LONG sequence = 0;
    const LONG next = InterlockedIncrement(&sequence);
    const std::wstring temp = file + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(next);
    HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const DWORD total = static_cast<DWORD>(contents.size());
    const bool written_ok = WriteFile(handle, contents.data(), total, &written, nullptr) != FALSE &&
        written == total && FlushFileBuffers(handle) != FALSE;
    CloseHandle(handle);
    if (!written_ok) {
        DeleteFileW(temp.c_str());
        return false;
    }
    if (IsReparsePoint(file)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    if (!MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

} // namespace detail

inline bool WriteRaw(std::wstring_view subdirectory, std::wstring_view key, ValueType type,
    const void* payload, size_t size) noexcept {
    try {
        return detail::WritePayload(subdirectory, key, type,
            static_cast<const uint8_t*>(payload), size);
    } catch (...) { return false; }
}

inline bool ReadRaw(std::wstring_view subdirectory, std::wstring_view key, ValueType type,
    std::vector<uint8_t>& payload) noexcept {
    try {
        payload.clear();
        if (!detail::ReadPayload(subdirectory, key, type, payload)) {
            payload.clear();
            return false;
        }
        return true;
    } catch (...) {
        payload.clear();
        return false;
    }
}

inline bool RemoveValue(std::wstring_view subdirectory, std::wstring_view key) noexcept {
    try {
        if (!detail::ValidKey(key)) return false;
        std::wstring directory;
        if (!detail::ResolveStateDirectory(subdirectory, directory)) return false;
        const DWORD dir_attrs = GetFileAttributesW(directory.c_str());
        if (dir_attrs == INVALID_FILE_ATTRIBUTES) return true;
        if (!(dir_attrs & FILE_ATTRIBUTE_DIRECTORY) || (dir_attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        if (detail::HasReparseComponent(directory)) return false;
        const std::wstring file = directory + L"\\" + detail::FileNameForKey(key);
        const DWORD attrs = GetFileAttributesW(file.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) return true;
        if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) return false;
        if (DeleteFileW(file.c_str())) return true;
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    } catch (...) { return false; }
}

inline bool WriteBinary(std::wstring_view subdirectory, std::wstring_view key,
    const std::vector<uint8_t>& bytes) noexcept {
    return WriteRaw(subdirectory, key, ValueType::Binary, bytes.data(), bytes.size());
}

inline bool ReadBinary(std::wstring_view subdirectory, std::wstring_view key,
    std::vector<uint8_t>& bytes) noexcept {
    return ReadRaw(subdirectory, key, ValueType::Binary, bytes);
}

inline bool WriteDword(std::wstring_view subdirectory, std::wstring_view key, uint32_t value) noexcept {
    try {
        uint8_t bytes[4]{};
        bytes[0] = static_cast<uint8_t>(value & 0xffu);
        bytes[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
        bytes[2] = static_cast<uint8_t>((value >> 16) & 0xffu);
        bytes[3] = static_cast<uint8_t>((value >> 24) & 0xffu);
        return WriteRaw(subdirectory, key, ValueType::Dword, bytes, sizeof(bytes));
    } catch (...) { return false; }
}

inline uint32_t ReadDword(std::wstring_view subdirectory, std::wstring_view key,
    uint32_t fallback = 0) noexcept {
    try {
        std::vector<uint8_t> bytes;
        if (!ReadRaw(subdirectory, key, ValueType::Dword, bytes) || bytes.size() != sizeof(uint32_t))
            return fallback;
        return detail::GetU32(bytes.data());
    } catch (...) { return fallback; }
}

inline bool WriteQword(std::wstring_view subdirectory, std::wstring_view key, uint64_t value) noexcept {
    try {
        uint8_t bytes[8]{};
        for (int index = 0; index < 8; ++index)
            bytes[index] = static_cast<uint8_t>((value >> (index * 8)) & 0xffu);
        return WriteRaw(subdirectory, key, ValueType::Qword, bytes, sizeof(bytes));
    } catch (...) { return false; }
}

inline uint64_t ReadQword(std::wstring_view subdirectory, std::wstring_view key,
    uint64_t fallback = 0) noexcept {
    try {
        std::vector<uint8_t> bytes;
        if (!ReadRaw(subdirectory, key, ValueType::Qword, bytes) || bytes.size() != sizeof(uint64_t))
            return fallback;
        return detail::GetU64(bytes.data());
    } catch (...) { return fallback; }
}

inline bool WriteString(std::wstring_view subdirectory, std::wstring_view key,
    std::wstring_view value) noexcept {
    try {
        if (value.size() > kMaxValueBytes / sizeof(wchar_t)) return false;
        const size_t size = value.size() * sizeof(wchar_t);
        std::vector<uint8_t> bytes(size);
        if (size) std::memcpy(bytes.data(), value.data(), size);
        return WriteRaw(subdirectory, key, ValueType::String, bytes.data(), bytes.size());
    } catch (...) { return false; }
}

inline bool ReadString(std::wstring_view subdirectory, std::wstring_view key,
    std::wstring& value) noexcept {
    try {
        value.clear();
        std::vector<uint8_t> bytes;
        if (!ReadRaw(subdirectory, key, ValueType::String, bytes)) return false;
        if (bytes.size() % sizeof(wchar_t)) return false;
        std::wstring result(bytes.size() / sizeof(wchar_t), L'\0');
        if (!bytes.empty()) std::memcpy(result.data(), bytes.data(), bytes.size());
        value = std::move(result);
        return true;
    } catch (...) {
        value.clear();
        return false;
    }
}

// Multi-string payload matches REG_MULTI_SZ: each element followed by NUL, then
// a final NUL. Empty elements cannot be represented and are rejected on write.
inline bool WriteMultiStrings(std::wstring_view subdirectory, std::wstring_view key,
    const std::vector<std::wstring>& values) noexcept {
    try {
        std::wstring block;
        for (const auto& value : values) {
            if (value.empty() || value.find(L'\0') != std::wstring::npos) return false;
            block += value;
            block.push_back(L'\0');
        }
        block.push_back(L'\0');
        if (block.size() > kMaxValueBytes / sizeof(wchar_t)) return false;
        const size_t size = block.size() * sizeof(wchar_t);
        std::vector<uint8_t> bytes(size);
        std::memcpy(bytes.data(), block.data(), size);
        return WriteRaw(subdirectory, key, ValueType::MultiString, bytes.data(), bytes.size());
    } catch (...) { return false; }
}

inline bool ReadMultiStrings(std::wstring_view subdirectory, std::wstring_view key,
    std::vector<std::wstring>& values) noexcept {
    try {
        values.clear();
        std::vector<uint8_t> bytes;
        if (!ReadRaw(subdirectory, key, ValueType::MultiString, bytes)) return false;
        if (bytes.size() % sizeof(wchar_t)) return false;
        std::wstring text(bytes.size() / sizeof(wchar_t), L'\0');
        if (!bytes.empty()) std::memcpy(text.data(), bytes.data(), bytes.size());
        size_t start = 0;
        while (start < text.size()) {
            const size_t end = text.find(L'\0', start);
            if (end == std::wstring::npos || end == start) break;
            values.emplace_back(text.substr(start, end - start));
            start = end + 1;
        }
        return true;
    } catch (...) {
        values.clear();
        return false;
    }
}

} // namespace pulse::data::state
