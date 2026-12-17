// network_diagnostics.h - Shared proxy configuration and sanitized network event log.
//
// Every production WinHTTP request runs through the same proxy/session entry
// points defined here and records one complete event in
// <pulse::data::Root()>\logs\network.jsonl through NetworkTransaction.
// The log is strictly structured: only host names (never URLs, queries,
// userinfo, headers, bodies, API keys or local paths) are written. A write
// failure never affects the network request and nothing is printed.
#pragma once

#include "portable_data_root.h"
#include "preview_packs.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace pulse::netdiag {
namespace detail {

inline std::wstring& HttpProxyStorage() {
    static std::wstring value;   // guarded by HttpProxyMutex()
    return value;
}

inline std::mutex& HttpProxyMutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::wstring TrimHttpProxy(std::wstring_view value) {
    size_t begin = 0, end = value.size();
    while (begin < end && (value[begin] == L' ' || value[begin] == L'\t' ||
                           value[begin] == L'\r' || value[begin] == L'\n')) {
        ++begin;
    }
    while (end > begin && (value[end - 1] == L' ' || value[end - 1] == L'\t' ||
                           value[end - 1] == L'\r' || value[end - 1] == L'\n')) {
        --end;
    }
    return std::wstring(value.substr(begin, end - begin));
}

inline bool HasHttpProxyPrefix(std::wstring_view value, std::wstring_view prefix) {
    if (value.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(value[i]) != std::towlower(prefix[i])) return false;
    }
    return true;
}

// Returns the canonical "host:port" form accepted by WinHTTP.
inline bool NormalizeHttpProxy(std::wstring_view raw, std::wstring& server) {
    server.clear();
    std::wstring text = TrimHttpProxy(raw);
    if (text.empty()) return false;
    if (HasHttpProxyPrefix(text, L"http://")) {
        text = TrimHttpProxy(std::wstring_view(text).substr(7));
    } else if (text.find(L"://") != std::wstring::npos) {
        return false;   // https/socks and other schemes are not HTTP proxies here
    }
    if (text.empty()) return false;
    for (const wchar_t c : text) {
        if (c <= 0x20 || c == 0x7f || c == L'/' || c == L'\\' || c == L'?' ||
            c == L'#' || c == L'@') {
            return false;
        }
    }
    std::wstring host;
    std::wstring_view port;
    if (text.front() == L'[') {
        const size_t close = text.find(L']');
        if (close == std::wstring::npos || close + 1 >= text.size() || text[close + 1] != L':') {
            return false;
        }
        host = text.substr(0, close + 1);
        port = std::wstring_view(text).substr(close + 2);
    } else {
        const size_t colon = text.rfind(L':');
        if (colon == std::wstring::npos || colon == 0 || text.find(L':') != colon) {
            return false;
        }
        host = text.substr(0, colon);
        port = std::wstring_view(text).substr(colon + 1);
    }
    if (host.empty() || host == L"[]" || port.empty() || port.size() > 5) return false;
    uint32_t number = 0;
    for (const wchar_t c : port) {
        if (c < L'0' || c > L'9') return false;
        number = number * 10 + static_cast<uint32_t>(c - L'0');
        if (number > 65535) return false;
    }
    if (number == 0) return false;
    server = host + L":" + std::to_wstring(number);
    return true;
}

} // namespace detail

// Proxy configuration state lives in one process-wide storage shared by every
// Pulse module. Empty clears the proxy (system proxy is used again). An
// invalid value returns false and leaves the current proxy unchanged.
inline bool CanonicalHttpProxy(std::wstring_view raw, std::wstring& server) {
    return detail::NormalizeHttpProxy(raw, server);
}

// Publishes the canonical proxy for helpers that launch non-WinHTTP tools.
// GitPack reads this value and adds http.proxy/https.proxy to its git.exe
// command; clearing the setting removes the variable.
inline void PublishChildHttpProxy(const std::wstring& server) noexcept {
    try {
        if (server.empty()) {
            SetEnvironmentVariableW(L"PULSE_GIT_HTTP_PROXY", nullptr);
            return;
        }
        const std::wstring value = L"http://" + server;
        SetEnvironmentVariableW(L"PULSE_GIT_HTTP_PROXY", value.c_str());
    } catch (...) {
    }
}

inline bool SetHttpProxy(std::wstring_view raw) {
    if (detail::TrimHttpProxy(raw).empty()) {
        {
            std::lock_guard<std::mutex> lock(detail::HttpProxyMutex());
            detail::HttpProxyStorage().clear();
        }
        PublishChildHttpProxy({});
        return true;
    }
    std::wstring server;
    if (!detail::NormalizeHttpProxy(raw, server)) return false;
    {
        std::lock_guard<std::mutex> lock(detail::HttpProxyMutex());
        detail::HttpProxyStorage() = server;
    }
    PublishChildHttpProxy(server);
    return true;
}

// Applies PULSE_HTTP_PROXY when present, else the packs.json value.
inline bool ApplyHttpProxySetting(std::wstring_view configured) {
    wchar_t env[2048]{};
    const DWORD length = GetEnvironmentVariableW(L"PULSE_HTTP_PROXY", env, ARRAYSIZE(env));
    if (length > 0 && length < ARRAYSIZE(env)) {
        return SetHttpProxy(std::wstring_view(env, length));
    }
    return SetHttpProxy(configured);
}

// Applies the same precedence as the main process: PULSE_HTTP_PROXY first,
// then packs.json ("http_proxy").
inline bool ApplyConfiguredHttpProxy() {
    return ApplyHttpProxySetting(pulse::packs::LoadPackSettings().http_proxy);
}

inline std::wstring CurrentHttpProxy() {
    std::lock_guard<std::mutex> lock(detail::HttpProxyMutex());
    return detail::HttpProxyStorage();
}

inline bool HttpProxyEnabled() {
    std::lock_guard<std::mutex> lock(detail::HttpProxyMutex());
    return !detail::HttpProxyStorage().empty();
}

// Creates a WinHTTP session. With an independent proxy configured, the session
// is opened in NAMED_PROXY mode and never falls back to the system proxy.
// Otherwise the existing automatic-proxy behaviour is kept.
inline HINTERNET OpenPulseWinHttpSession(const wchar_t* user_agent) {
    const std::wstring proxy = CurrentHttpProxy();
    if (!proxy.empty()) {
        return WinHttpOpen(user_agent, WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy.c_str(), nullptr, 0);
    }
    HINTERNET session = WinHttpOpen(user_agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        session = WinHttpOpen(user_agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    return session;
}

struct ProxyInfo {
    std::string mode;   // custom / system / direct / unknown
    std::string host;   // sanitized host:port when known, empty otherwise
};

namespace detail {

inline bool IsAsciiAlpha(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

inline bool IsAsciiDigit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

inline bool IsHostChar(wchar_t c) {
    return IsAsciiAlpha(c) || IsAsciiDigit(c) || c == L'.' || c == L'-' || c == L'_';
}

inline bool IsProxyEndpointChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        c == '.' || c == '-' || c == '_' || c == ':' || c == '[' || c == ']';
}

} // namespace detail

// Returns only a bare host name: no scheme, userinfo, port, path or query.
// Anything outside a conservative ASCII host name is dropped (empty result).
inline std::string SanitizeHost(std::wstring_view raw) {
    std::wstring_view text = raw;
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t' ||
                             text.front() == L'\r' || text.front() == L'\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t' ||
                             text.back() == L'\r' || text.back() == L'\n')) {
        text.remove_suffix(1);
    }
    // Keep the authority part only.
    const size_t current = text.find(L"://");
    if (current != std::wstring_view::npos) text.remove_prefix(current + 3);
    size_t cut = text.find_first_of(L"/\\?#");
    if (cut != std::wstring_view::npos) text = text.substr(0, cut);
    // Never keep userinfo.
    const size_t at = text.rfind(L'@');
    if (at != std::wstring_view::npos) text.remove_prefix(at + 1);
    if (text.empty()) return {};

    std::wstring_view host = text;
    if (host.front() == L'[') {
        const size_t close = host.find(L']');
        if (close == std::wstring_view::npos) return {};
        const std::wstring_view rest = host.substr(close + 1);
        if (!rest.empty() && (rest.front() != L':' || rest.size() < 2)) return {};
        if (host.size() < 3) return {};
        for (size_t i = 1; i < close; ++i) {
            const wchar_t c = host[i];
            if (!(detail::IsAsciiAlpha(c) || detail::IsAsciiDigit(c) ||
                  c == L':' || c == L'.' || c == L'-')) return {};
        }
        host = host.substr(0, close + 1);
    } else {
        const size_t colon = host.rfind(L':');
        if (colon != std::wstring_view::npos) {
            if (host.find(L':') != colon || colon + 1 >= host.size()) return {};
            for (size_t i = colon + 1; i < host.size(); ++i) {
                if (!detail::IsAsciiDigit(host[i])) return {};
            }
            host = host.substr(0, colon);
        }
        if (host.empty()) return {};
        for (const wchar_t c : host) {
            if (!detail::IsHostChar(c)) return {};
        }
    }
    if (host.empty() || host.size() > 255) return {};
    std::string result;
    result.reserve(host.size());
    for (const wchar_t c : host) result.push_back(static_cast<char>(c));
    return result;
}

inline bool IsValidProxyEndpointAscii(std::string_view value) {
    if (value.empty() || value.size() > 261 || value.find(':') == std::string_view::npos) return false;
    for (const char c : value) {
        if (!detail::IsProxyEndpointChar(c)) return false;
    }
    return true;
}

// Returns only a canonical host:port proxy endpoint (userinfo/path dropped).
inline std::string SanitizeProxyEndpoint(std::wstring_view raw) {
    std::wstring canonical;
    if (!detail::NormalizeHttpProxy(raw, canonical)) return {};
    if (canonical.size() > 261) return {};
    std::string result;
    result.reserve(canonical.size());
    for (const wchar_t c : canonical) {
        if (c > 0x7f) return {};
        const char narrow = static_cast<char>(c);
        if (!detail::IsProxyEndpointChar(narrow)) return {};
        result.push_back(narrow);
    }
    return IsValidProxyEndpointAscii(result) ? result : std::string{};
}

inline std::string SanitizeProxyEndpoint(std::string_view raw) {
    if (!IsValidProxyEndpointAscii(raw)) return {};
    return std::string(raw);
}

inline std::string SanitizeComponent(std::string_view raw) {
    if (raw.empty() || raw.size() > 48) return "unknown";
    for (const char c : raw) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok) return "unknown";
    }
    return std::string(raw);
}

inline std::string NormalizeOperation(std::string_view raw) {
    static constexpr std::string_view kOperations[] = {
        "update", "pack", "store", "ai_model", "ai_stream", "web_search",
        "voice", "mcp", "desktop_ai", "widget", "generic",
    };
    for (const auto operation : kOperations) {
        if (raw == operation) return std::string(operation);
    }
    return "generic";
}

inline std::string SanitizeMethod(std::wstring_view raw) {
    std::wstring trimmed;
    trimmed.reserve(raw.size());
    for (const wchar_t c : raw) {
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') continue;
        if (c > 0x7f) return "OTHER";
        trimmed.push_back(static_cast<wchar_t>(std::towupper(c)));
    }
    const std::string method = [&]() {
        std::string narrow;
        narrow.reserve(trimmed.size());
        for (const wchar_t c : trimmed) narrow.push_back(static_cast<char>(c));
        return narrow;
    }();
    static constexpr std::string_view kMethods[] = {
        "GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS", "OTHER",
    };
    for (const auto allowed : kMethods) {
        if (method == allowed) return method;
    }
    return "OTHER";
}

inline std::string NormalizeOutcome(std::string_view raw) {
    static constexpr std::string_view kOutcomes[] = {
        "ok", "http_error", "network_error", "cancelled", "limit_exceeded",
        "reset", "timeout", "local_io", "aborted", "unknown",
    };
    for (const auto outcome : kOutcomes) {
        if (raw == outcome) return std::string(outcome);
    }
    return "unknown";
}

inline std::wstring WidenBytes(std::string_view value) {
    std::wstring out;
    out.reserve(value.size());
    for (const char c : value) {
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    }
    return out;
}

inline std::string NormalizeProxyMode(std::string_view raw) {
    if (raw == "custom" || raw == "system" || raw == "direct" || raw == "unknown") {
        return std::string(raw);
    }
    return "unknown";
}

namespace detail {

inline std::string ParseSystemProxyValue(std::wstring_view raw) {
    const std::wstring text = TrimHttpProxy(raw);
    if (text.empty()) return {};
    std::string fallback;
    if (text.find(L'=') != std::wstring::npos) {
        size_t start = 0;
        while (start <= text.size()) {
            const size_t end = text.find(L';', start);
            const std::wstring_view part(text.data() + start,
                (end == std::wstring::npos ? text.size() : end) - start);
            const size_t equals = part.find(L'=');
            if (equals != std::wstring_view::npos) {
                const std::wstring scheme = TrimHttpProxy(part.substr(0, equals));
                const std::wstring value = TrimHttpProxy(part.substr(equals + 1));
                if (!value.empty()) {
                    const std::string endpoint = SanitizeProxyEndpoint(std::wstring_view(value));
                    if (!endpoint.empty()) {
                        if (HasHttpProxyPrefix(scheme, L"http")) return endpoint;
                        if (fallback.empty()) fallback = endpoint;
                    }
                }
            } else {
                const std::wstring value = TrimHttpProxy(part);
                if (!value.empty()) {
                    const std::string endpoint = SanitizeProxyEndpoint(std::wstring_view(value));
                    if (!endpoint.empty() && fallback.empty()) fallback = endpoint;
                }
            }
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
        return fallback;
    }
    return SanitizeProxyEndpoint(std::wstring_view(text));
}

} // namespace detail

// Reports the currently effective proxy configuration without visiting the
// network. System mode covers WinINet/IE settings and PAC/auto-detect; PAC
// resolution is not performed here, so its host is left empty.
inline ProxyInfo CurrentHttpProxyInfo() noexcept {
    try {
        const std::wstring custom = CurrentHttpProxy();
        if (!custom.empty()) {
            return ProxyInfo{"custom", SanitizeProxyEndpoint(std::wstring_view(custom))};
        }
        WINHTTP_CURRENT_USER_IE_PROXY_CONFIG config{};
        if (!WinHttpGetIEProxyConfigForCurrentUser(&config)) {
            return ProxyInfo{"unknown", {}};
        }
        const bool has_proxy = config.lpszProxy && config.lpszProxy[0] != L'\0';
        const bool auto_detect = config.fAutoDetect != FALSE;
        const bool auto_config = config.lpszAutoConfigUrl && config.lpszAutoConfigUrl[0] != L'\0';
        std::string host;
        if (has_proxy) host = detail::ParseSystemProxyValue(config.lpszProxy);
        if (config.lpszAutoConfigUrl) GlobalFree(config.lpszAutoConfigUrl);
        if (config.lpszProxy) GlobalFree(config.lpszProxy);
        if (config.lpszProxyBypass) GlobalFree(config.lpszProxyBypass);
        if (has_proxy || auto_detect || auto_config) {
            return ProxyInfo{"system", host};
        }
        return ProxyInfo{"direct", {}};
    } catch (...) {
        return ProxyInfo{"unknown", {}};
    }
}

struct NetworkEvent {
    std::string utc;
    std::string component;
    std::string operation;
    std::string host;   // bare host name only
    std::string method;
    uint32_t status = 0;
    uint64_t duration_ms = 0;
    std::string outcome = "unknown";
    uint32_t winhttp_error = 0;
    bool redirected = false;
    std::string proxy_mode = "unknown";
    std::string proxy_host;
};

namespace detail {

inline std::string PadNumber(uint64_t value, size_t width) {
    std::string text = std::to_string(value);
    if (text.size() < width) text.insert(0, width - text.size(), '0');
    return text;
}

inline std::string FormatUtcNow() {
    SYSTEMTIME now{};
    GetSystemTime(&now);
    std::string text;
    text.reserve(24);
    text += PadNumber(now.wYear, 4);
    text += '-';
    text += PadNumber(now.wMonth, 2);
    text += '-';
    text += PadNumber(now.wDay, 2);
    text += 'T';
    text += PadNumber(now.wHour, 2);
    text += ':';
    text += PadNumber(now.wMinute, 2);
    text += ':';
    text += PadNumber(now.wSecond, 2);
    text += '.';
    text += PadNumber(now.wMilliseconds, 3);
    text += 'Z';
    return text;
}

inline bool IsSafeUtc(std::string_view value) {
    if (value.size() != 24) return false;
    for (size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        if (i == 4 || i == 7) {
            if (c != '-') return false;
        } else if (i == 10) {
            if (c != 'T') return false;
        } else if (i == 13 || i == 16) {
            if (c != ':') return false;
        } else if (i == 19) {
            if (c != '.') return false;
        } else if (i == 23) {
            if (c != 'Z') return false;
        } else if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

inline void AppendJsonString(std::string& out, std::string_view value) {
    out += '"';
    out += value;
    out += '"';
}

} // namespace detail

// Formats one event as a compact JSONL line with every field sanitized.
inline std::string FormatNetworkEventLine(const NetworkEvent& event) {
    NetworkEvent safe;
    safe.utc = detail::IsSafeUtc(event.utc) ? event.utc : detail::FormatUtcNow();
    safe.component = SanitizeComponent(event.component);
    safe.operation = NormalizeOperation(event.operation);
    safe.host = SanitizeHost(WidenBytes(event.host));
    safe.method = SanitizeMethod(WidenBytes(event.method));
    safe.status = event.status;
    safe.duration_ms = event.duration_ms;
    safe.outcome = NormalizeOutcome(event.outcome);
    safe.winhttp_error = event.winhttp_error;
    safe.redirected = event.redirected;
    safe.proxy_mode = NormalizeProxyMode(event.proxy_mode);
    safe.proxy_host = SanitizeProxyEndpoint(std::string_view(event.proxy_host));

    std::string line;
    line.reserve(256);
    line += "{\"utc\":";
    detail::AppendJsonString(line, safe.utc);
    line += ",\"component\":";
    detail::AppendJsonString(line, safe.component);
    line += ",\"operation\":";
    detail::AppendJsonString(line, safe.operation);
    line += ",\"host\":";
    detail::AppendJsonString(line, safe.host);
    line += ",\"method\":";
    detail::AppendJsonString(line, safe.method);
    line += ",\"status\":";
    line += std::to_string(safe.status);
    line += ",\"duration_ms\":";
    line += std::to_string(safe.duration_ms);
    line += ",\"outcome\":";
    detail::AppendJsonString(line, safe.outcome);
    line += ",\"winhttp_error\":";
    line += std::to_string(safe.winhttp_error);
    line += ",\"redirected\":";
    line += safe.redirected ? "true" : "false";
    line += ",\"proxy_mode\":";
    detail::AppendJsonString(line, safe.proxy_mode);
    line += ",\"proxy_host\":";
    detail::AppendJsonString(line, safe.proxy_host);
    line += "}\n";
    return line;
}

inline std::wstring NetworkLogPath() noexcept {
    try {
        const std::wstring logs = pulse::data::Subpath(L"logs");
        return logs.empty() ? std::wstring{} : logs + L"\\network.jsonl";
    } catch (...) {
        return {};
    }
}

// The disabled marker lives beside the log so every Pulse process, including
// helpers started later, sees the same switch without sharing memory.
inline std::wstring NetworkLogDisabledMarker() noexcept {
    try {
        const std::wstring logs = pulse::data::Subpath(L"logs");
        return logs.empty() ? std::wstring{} : logs + L"\\network.disabled";
    } catch (...) {
        return {};
    }
}

inline bool NetworkLogEnabled() noexcept {
    const std::wstring marker = NetworkLogDisabledMarker();
    if (marker.empty()) return true;
    return GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES;
}

// Enabling removes the marker; disabling creates it without deleting existing
// logs. Returns false only when the marker could not be changed.
inline bool SetNetworkLogEnabled(bool enabled) noexcept {
    try {
        const std::wstring marker = NetworkLogDisabledMarker();
        if (marker.empty()) return false;
        if (enabled) {
            if (DeleteFileW(marker.c_str())) return true;
            return GetLastError() == ERROR_FILE_NOT_FOUND;
        }
        const std::wstring logs = pulse::data::Subpath(L"logs");
        if (logs.empty() || !pulse::data::EnsureDirectory(logs)) return false;
        HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        CloseHandle(file);
        return true;
    } catch (...) {
        return false;
    }
}

// Appends a pre-formatted line under a process-wide mutex. Creates the logs
// directory, rotates network.jsonl to network.jsonl.1 above 2 MiB, and drops
// all I/O failures silently. Cross-process appends use FILE_APPEND_DATA.
inline void AppendNetworkEventLine(std::string_view line) noexcept {
    try {
        if (!NetworkLogEnabled()) return;
        static std::mutex mutex;
        std::lock_guard<std::mutex> lock(mutex);
        const std::wstring logs = pulse::data::Subpath(L"logs");
        if (logs.empty() || !pulse::data::EnsureDirectory(logs)) return;
        const std::wstring path = logs + L"\\network.jsonl";
        constexpr uint64_t kMaxLogBytes = 2ull * 1024 * 1024;
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes)) {
            const uint64_t size = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) |
                attributes.nFileSizeLow;
            if (size >= kMaxLogBytes) {
                const std::wstring rotated = path + L".1";
                MoveFileExW(path.c_str(), rotated.c_str(), MOVEFILE_REPLACE_EXISTING);
            }
        }
        HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        size_t offset = 0;
        while (offset < line.size()) {
            const DWORD chunk = static_cast<DWORD>(
                std::min<size_t>(line.size() - offset, 1024 * 1024));
            DWORD written = 0;
            if (!WriteFile(file, line.data() + offset, chunk, &written, nullptr) ||
                written == 0) {
                break;
            }
            offset += written;
        }
        CloseHandle(file);
    } catch (...) {
    }
}

inline void RecordNetworkEvent(const NetworkEvent& event) noexcept {
    try {
        AppendNetworkEventLine(FormatNetworkEventLine(event));
    } catch (...) {
    }
}

// RAII request transaction: captures start time, sanitized request identity
// and the effective proxy mode on construction; Finish() writes exactly one
// completion event. An unfinished transaction writes an aborted event.
class NetworkTransaction {
public:
    NetworkTransaction(std::string_view component, std::string_view operation,
                       std::wstring_view host, std::wstring_view method) noexcept
        : start_tick_(GetTickCount64()) {
        try {
            event_.component = SanitizeComponent(component);
            event_.operation = NormalizeOperation(operation);
            event_.host = SanitizeHost(host);
            event_.method = SanitizeMethod(method);
            event_.outcome = "aborted";
            const ProxyInfo proxy = CurrentHttpProxyInfo();
            event_.proxy_mode = NormalizeProxyMode(proxy.mode);
            event_.proxy_host = SanitizeProxyEndpoint(std::string_view(proxy.host));
        } catch (...) {
            event_.component = "unknown";
            event_.operation = "generic";
            event_.method = "OTHER";
            event_.outcome = "aborted";
            event_.proxy_mode = "unknown";
            event_.proxy_host.clear();
        }
    }

    ~NetworkTransaction() noexcept {
        if (!finished_) Finish();
    }

    NetworkTransaction(const NetworkTransaction&) = delete;
    NetworkTransaction& operator=(const NetworkTransaction&) = delete;
    NetworkTransaction(NetworkTransaction&&) = delete;
    NetworkTransaction& operator=(NetworkTransaction&&) = delete;

    void SetHost(std::wstring_view host) noexcept {
        try { event_.host = SanitizeHost(host); } catch (...) {}
    }
    void SetMethod(std::wstring_view method) noexcept {
        try { event_.method = SanitizeMethod(method); } catch (...) {}
    }
    void SetStatus(uint32_t status) noexcept { event_.status = status; }
    void SetWinHttpError(uint32_t error) noexcept { event_.winhttp_error = error; }
    void SetRedirected(bool redirected) noexcept { event_.redirected = redirected; }
    void SetOutcome(std::string_view outcome) noexcept {
        try { event_.outcome = NormalizeOutcome(outcome); } catch (...) {}
    }

    void Finish(std::string_view outcome) noexcept {
        SetOutcome(outcome);
        Finish();
    }

    void Finish() noexcept {
        if (finished_) return;
        finished_ = true;
        try {
            event_.utc = detail::FormatUtcNow();
            event_.duration_ms = GetTickCount64() - start_tick_;
            RecordNetworkEvent(event_);
        } catch (...) {
        }
    }

    bool finished() const noexcept { return finished_; }

private:
    uint64_t start_tick_ = 0;
    bool finished_ = false;
    NetworkEvent event_;
};

// Applies the shared proxy setting and opens the shared WinHTTP session used
// by Pulse and its extensions.
inline HINTERNET OpenConfiguredPulseWinHttpSession(const wchar_t* user_agent) {
    ApplyConfiguredHttpProxy();
    return OpenPulseWinHttpSession(user_agent);
}

// Best-effort detection of an automatic redirect by comparing the final
// WinHTTP URL host with the original request host. Never affects the request.
inline bool RequestWasRedirected(HINTERNET request, std::wstring_view original_host) noexcept {
    try {
        const std::string original = SanitizeHost(original_host);
        if (original.empty()) return false;
        DWORD size = 0;
        WinHttpQueryOption(request, WINHTTP_OPTION_URL, nullptr, &size);
        if (size == 0 || size > 16 * 1024) return false;
        std::wstring url(size / sizeof(wchar_t) + 1, L'\0');
        size = static_cast<DWORD>(url.size() * sizeof(wchar_t));
        if (!WinHttpQueryOption(request, WINHTTP_OPTION_URL, url.data(), &size)) return false;
        url.resize(size / sizeof(wchar_t));
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        wchar_t host[256]{};
        parts.lpszHostName = host;
        parts.dwHostNameLength = ARRAYSIZE(host);
        if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts)) return false;
        const std::string final_host = SanitizeHost(
            std::wstring_view(host, parts.dwHostNameLength));
        if (final_host.empty()) return false;
        return _stricmp(final_host.c_str(), original.c_str()) != 0;
    } catch (...) {
        return false;
    }
}

} // namespace pulse::netdiag
