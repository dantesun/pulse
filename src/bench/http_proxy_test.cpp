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
}

void TestRuntimeSetting() {
    using namespace pulse::app;
    Check("setting clears to system proxy", SetHttpProxy(L"") && !HttpProxyEnabled() && CurrentHttpProxy().empty());
    Check("setting stores normalized proxy", SetHttpProxy(L"http://127.0.0.1:7890") &&
                                               HttpProxyEnabled() && CurrentHttpProxy() == L"127.0.0.1:7890");
    Check("invalid update keeps current proxy", !SetHttpProxy(L"socks5://127.0.0.1:1080") &&
                                                 CurrentHttpProxy() == L"127.0.0.1:7890");
    Check("empty clears again", SetHttpProxy(L"   ") && !HttpProxyEnabled());
    SetEnvironmentVariableW(L"PULSE_HTTP_PROXY", L"http://env-proxy:3128");
    Check("environment variable overrides packs.json", ApplyHttpProxySetting(L"127.0.0.1:7890") &&
                                                        CurrentHttpProxy() == L"env-proxy:3128");
    SetEnvironmentVariableW(L"PULSE_HTTP_PROXY", nullptr);
    Check("packs.json value applies without environment variable", ApplyHttpProxySetting(L"127.0.0.1:7890") &&
                                                                    CurrentHttpProxy() == L"127.0.0.1:7890");
    SetHttpProxy(L"");
}

} // namespace

int main() {
    TestNormalization();
    TestRuntimeSetting();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
