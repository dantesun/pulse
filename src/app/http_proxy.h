// http_proxy.h - Optional independent HTTP proxy for every WinHTTP request.
//
// Configured by packs.json ("http_proxy") or the PULSE_HTTP_PROXY environment
// variable (the environment variable wins when set). Accepted values are
// "http://host:port" or "host:port"; an empty value keeps the previous
// system-proxy behaviour. When a proxy is configured, sessions use
// WINHTTP_ACCESS_TYPE_NAMED_PROXY with no bypass list, so Windows system proxy
// settings (IE/WinINet, PAC, netsh winhttp) are never consulted for requests.
// SOCKS proxies are not supported by WinHTTP and are rejected here.
#pragma once

#include "../common/windows_compat.h"
#include <winhttp.h>
#include <cstdint>
#include <cwctype>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace pulse::app {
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

// Empty clears the proxy (system proxy is used again). An invalid value returns
// false and leaves the current proxy unchanged.
inline bool SetHttpProxy(std::wstring_view raw) {
    if (detail::TrimHttpProxy(raw).empty()) {
        std::lock_guard<std::mutex> lock(detail::HttpProxyMutex());
        detail::HttpProxyStorage().clear();
        return true;
    }
    std::wstring server;
    if (!detail::NormalizeHttpProxy(raw, server)) return false;
    std::lock_guard<std::mutex> lock(detail::HttpProxyMutex());
    detail::HttpProxyStorage() = std::move(server);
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

} // namespace pulse::app
