#include "../app/http_proxy.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;
int checks = 0;

void Check(const char* name, bool passed) {
    ++checks;
    std::printf("[%s] %s\n", passed ? "PASS" : "FAIL", name);
    if (!passed) ++failures;
}

void TestNormalization() {
    using namespace pulse::app;
    std::wstring server;
    Check("empty is rejected as a proxy", !detail::NormalizeHttpProxy(L"", server));
    Check("host:port is accepted", detail::NormalizeHttpProxy(L"127.0.0.1:7890", server) && server == L"127.0.0.1:7890");
    Check("http:// prefix is accepted", detail::NormalizeHttpProxy(L"http://proxy.local:8080", server) &&
                                        server == L"proxy.local:8080");
    Check("HTTP:// prefix is accepted", detail::NormalizeHttpProxy(L"  HTTP://proxy.local:8080  ", server) &&
                                        server == L"proxy.local:8080");
    Check("IPv6 literal is accepted", detail::NormalizeHttpProxy(L"[::1]:1080", server) && server == L"[::1]:1080");
    Check("port is normalized", detail::NormalizeHttpProxy(L"proxy.local:00080", server) &&
                                 server == L"proxy.local:80");
    Check("socks5 scheme is rejected", !detail::NormalizeHttpProxy(L"socks5://127.0.0.1:1080", server));
    Check("https scheme is rejected", !detail::NormalizeHttpProxy(L"https://proxy.local:443", server));
    Check("missing port is rejected", !detail::NormalizeHttpProxy(L"proxy.local", server));
    Check("port zero is rejected", !detail::NormalizeHttpProxy(L"proxy.local:0", server));
    Check("port over 65535 is rejected", !detail::NormalizeHttpProxy(L"proxy.local:65536", server));
    Check("URL path is rejected", !detail::NormalizeHttpProxy(L"http://proxy.local:80/path", server));
    Check("credentials are rejected", !detail::NormalizeHttpProxy(L"user:pass@proxy.local:80", server));
    Check("whitespace is rejected", !detail::NormalizeHttpProxy(L"proxy local:80", server));
    Check("unbracketed IPv6 is rejected", !detail::NormalizeHttpProxy(L"::1:80", server));
    Check("canonical helper exposes the normalized proxy",
          pulse::netdiag::CanonicalHttpProxy(L"http://proxy.local:8080", server) && server == L"proxy.local:8080");
    Check("canonical helper rejects SOCKS", !pulse::netdiag::CanonicalHttpProxy(L"socks5://127.0.0.1:1080", server));
}

void TestRuntimeSetting() {
    using namespace pulse::app;
    Check("setting clears to system proxy", SetHttpProxy(L"") && !HttpProxyEnabled() && CurrentHttpProxy().empty());
    Check("setting stores normalized proxy", SetHttpProxy(L"http://127.0.0.1:7890") &&
                                               HttpProxyEnabled() && CurrentHttpProxy() == L"127.0.0.1:7890");
    wchar_t child_proxy[128]{};
    Check("custom proxy is published for Git",
          GetEnvironmentVariableW(L"PULSE_GIT_HTTP_PROXY", child_proxy, 128) > 0 &&
              std::wstring(child_proxy) == L"http://127.0.0.1:7890");
    Check("invalid update keeps current proxy", !SetHttpProxy(L"socks5://127.0.0.1:1080") &&
                                                 CurrentHttpProxy() == L"127.0.0.1:7890");
    Check("empty clears again", SetHttpProxy(L"   ") && !HttpProxyEnabled());
    Check("clearing removes the Git proxy",
          GetEnvironmentVariableW(L"PULSE_GIT_HTTP_PROXY", child_proxy, 128) == 0);
    SetEnvironmentVariableW(L"PULSE_HTTP_PROXY", L"http://env-proxy:3128");
    Check("environment variable overrides packs.json", ApplyHttpProxySetting(L"127.0.0.1:7890") &&
                                                        CurrentHttpProxy() == L"env-proxy:3128");
    SetEnvironmentVariableW(L"PULSE_HTTP_PROXY", nullptr);
    Check("packs.json value applies without environment variable", ApplyHttpProxySetting(L"127.0.0.1:7890") &&
                                                                    CurrentHttpProxy() == L"127.0.0.1:7890");
    SetHttpProxy(L"");
}

void TestNetworkLogSwitch() {
    using namespace pulse::netdiag;
    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) {
        Check("temporary directory is available for network log test", false);
        return;
    }
    const std::wstring root = std::wstring(temp) + L"pulse_proxy_test_" +
        std::to_wstring(GetCurrentProcessId());
    wchar_t previous_buffer[32768]{};
    const DWORD previous_length = GetEnvironmentVariableW(L"PULSE_DATA_ROOT", previous_buffer,
                                                           ARRAYSIZE(previous_buffer));
    const std::wstring previous = previous_length > 0 && previous_length < ARRAYSIZE(previous_buffer)
        ? std::wstring(previous_buffer, previous_length) : std::wstring{};
    CreateDirectoryW(root.c_str(), nullptr);
    SetEnvironmentVariableW(L"PULSE_DATA_ROOT", root.c_str());

    const bool disabled = SetNetworkLogEnabled(false);
    Check("network log can be disabled", disabled && !NetworkLogEnabled());
    AppendNetworkEventLine("{\"test\":true}\n");
    const std::wstring log = NetworkLogPath();
    Check("disabled network log does not create a file",
          !log.empty() && GetFileAttributesW(log.c_str()) == INVALID_FILE_ATTRIBUTES);
    Check("network log can be enabled", SetNetworkLogEnabled(true) && NetworkLogEnabled());
    AppendNetworkEventLine("{\"test\":true}\n");
    Check("enabled network log writes a file",
          !log.empty() && GetFileAttributesW(log.c_str()) != INVALID_FILE_ATTRIBUTES);

    DeleteFileW((root + L"\\logs\\network.jsonl").c_str());
    DeleteFileW((root + L"\\logs\\network.disabled").c_str());
    RemoveDirectoryW((root + L"\\logs").c_str());
    RemoveDirectoryW(root.c_str());
    SetEnvironmentVariableW(L"PULSE_DATA_ROOT", previous.empty() ? nullptr : previous.c_str());
}

} // namespace

int main() {
    TestNormalization();
    TestRuntimeSetting();
    TestNetworkLogSwitch();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
