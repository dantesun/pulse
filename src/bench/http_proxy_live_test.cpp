// http_proxy_live_test.cpp - Real WinHTTP request through a local HTTP proxy.
//
// Runs on Windows: starts an in-process proxy on 127.0.0.1, configures Pulse's
// independent proxy via PULSE_HTTP_PROXY and the packs.json value, then makes
// WinHTTP requests to a reserved .invalid host. The only way those requests can
// succeed is through the local proxy, which records the absolute-form request
// line. This exercises the same OpenPulseWinHttpSession() used by Pulse.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "../app/http_proxy.h"
#include <winhttp.h>

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>

namespace {

int failures = 0;
int checks = 0;

void Check(const char* name, bool passed) {
    ++checks;
    std::printf("[%s] %s\n", passed ? "PASS" : "FAIL", name);
    if (!passed) ++failures;
}

bool SendAll(SOCKET socket, const char* data, int length) {
    int sent = 0;
    while (sent < length) {
        const int count = send(socket, data + sent, length - sent, 0);
        if (count <= 0) return false;
        sent += count;
    }
    return true;
}

struct ProxyServer {
    SOCKET listener = INVALID_SOCKET;
    unsigned short port = 0;
    int expected_requests = 2;
    int accepted = 0;
    std::atomic<bool> stop{false};
    std::string error;
    std::string requests[2];

    bool Start() {
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET) {
            error = "socket() failed";
            return false;
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR) {
            error = "bind() failed";
            return false;
        }
        int length = sizeof(address);
        if (getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) == SOCKET_ERROR) {
            error = "getsockname() failed";
            return false;
        }
        port = ntohs(address.sin_port);
        if (listen(listener, SOMAXCONN) == SOCKET_ERROR) {
            error = "listen() failed";
            return false;
        }
        return true;
    }

    void Serve() {
        while (accepted < expected_requests && !stop.load(std::memory_order_relaxed)) {
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(listener, &readable);
            timeval timeout{};
            timeout.tv_sec = 0;
            timeout.tv_usec = 200 * 1000;
            const int ready = select(0, &readable, nullptr, nullptr, &timeout);
            if (ready == SOCKET_ERROR) {
                error = "select() failed";
                return;
            }
            if (ready == 0) continue;
            SOCKET client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                error = "accept() failed";
                return;
            }
            DWORD receive_timeout = 5000;
            setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
                       reinterpret_cast<const char*>(&receive_timeout),
                       static_cast<int>(sizeof(receive_timeout)));
            std::string request;
            char buffer[4096];
            while (request.find("\r\n\r\n") == std::string::npos && request.size() < 32768) {
                const int count = recv(client, buffer, static_cast<int>(sizeof(buffer)), 0);
                if (count <= 0) break;
                request.append(buffer, static_cast<size_t>(count));
            }
            if (request.empty()) {
                error = "proxy received an empty request";
                closesocket(client);
                return;
            }
            requests[accepted] = request;
            ++accepted;
            constexpr char kResponse[] =
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: text/plain\r\n"
                "Content-Length: 12\r\n"
                "Connection: close\r\n"
                "\r\n"
                "PROXY_WORKED";
            if (!SendAll(client, kResponse, static_cast<int>(sizeof(kResponse) - 1))) {
                error = "send() failed";
            }
            shutdown(client, SD_SEND);
            closesocket(client);
        }
    }

    void Close() {
        if (listener != INVALID_SOCKET) {
            closesocket(listener);
            listener = INVALID_SOCKET;
        }
    }
};

struct Reply {
    DWORD status = 0;
    DWORD error = 0;
    std::string body;
};

struct WinHttpHandle {
    HINTERNET value = nullptr;
    ~WinHttpHandle() {
        if (value) WinHttpCloseHandle(value);
    }
};

Reply Fetch(const wchar_t* host, const wchar_t* path) {
    Reply reply;
    WinHttpHandle session{pulse::app::OpenPulseWinHttpSession(L"PulseProxyLiveTest")};
    if (!session.value) {
        reply.error = GetLastError();
        return reply;
    }
    WinHttpSetTimeouts(session.value, 5000, 5000, 5000, 5000);
    WinHttpHandle connection{WinHttpConnect(session.value, host, INTERNET_DEFAULT_HTTP_PORT, 0)};
    if (!connection.value) {
        reply.error = GetLastError();
        return reply;
    }
    WinHttpHandle request{WinHttpOpenRequest(connection.value, L"GET", path, nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0)};
    if (!request.value) {
        reply.error = GetLastError();
        return reply;
    }
    if (!WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) {
        reply.error = GetLastError();
        return reply;
    }
    DWORD status_size = sizeof(reply.status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &reply.status, &status_size,
                             WINHTTP_NO_HEADER_INDEX)) {
        reply.error = GetLastError();
        return reply;
    }
    char buffer[1024];
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(request.value, buffer, static_cast<DWORD>(sizeof(buffer)), &read)) {
            reply.error = GetLastError();
            return reply;
        }
        if (read == 0) break;
        reply.body.append(buffer, static_cast<size_t>(read));
        if (reply.body.size() > 4096) break;
    }
    return reply;
}

bool HasAbsoluteRequestLine(const std::string& request, const char* host, const char* path) {
    const std::string expected = std::string("GET http://") + host + path + " HTTP/1.1\r\n";
    return request.rfind(expected, 0) == 0;
}

} // namespace

int main() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::printf("[FAIL] WSAStartup failed\n");
        return 1;
    }
    ProxyServer server;
    const bool started = server.Start();
    Check("local proxy listener started", started);
    if (!started) {
        std::printf("proxy setup error: %s\n", server.error.c_str());
        server.Close();
        WSACleanup();
        return 1;
    }
    std::thread worker([&server] { server.Serve(); });

    const std::wstring canonical = L"127.0.0.1:" + std::to_wstring(server.port);
    const std::wstring configured = L"http://" + canonical;
    SetEnvironmentVariableW(L"PULSE_HTTP_PROXY", configured.c_str());
    Check("PULSE_HTTP_PROXY is applied by ApplyHttpProxySetting",
          pulse::app::ApplyHttpProxySetting(L"127.0.0.1:1") &&
              pulse::app::CurrentHttpProxy() == canonical &&
              pulse::app::HttpProxyEnabled());
    const Reply env_reply = Fetch(L"pulse-proxy-check.invalid", L"/proxy-probe?source=env");
    Check("env-configured proxy returns HTTP 200 for .invalid host",
          env_reply.error == 0 && env_reply.status == 200 && env_reply.body == "PROXY_WORKED");

    SetEnvironmentVariableW(L"PULSE_HTTP_PROXY", nullptr);
    Check("packs.json value is applied without PULSE_HTTP_PROXY",
          pulse::app::ApplyHttpProxySetting(configured) &&
              pulse::app::CurrentHttpProxy() == canonical);
    const Reply pack_reply = Fetch(L"pulse-proxy-check.invalid", L"/proxy-probe?source=packs");
    Check("packs.json-configured proxy returns HTTP 200 for .invalid host",
          pack_reply.error == 0 && pack_reply.status == 200 && pack_reply.body == "PROXY_WORKED");

    pulse::app::SetHttpProxy(L"");
    server.stop.store(true, std::memory_order_relaxed);
    worker.join();
    server.Close();
    WSACleanup();

    if (!server.error.empty()) std::printf("proxy server error: %s\n", server.error.c_str());
    Check("local proxy handled both requests", server.accepted == 2 && server.error.empty());
    Check("env request used proxy absolute-form URL",
          server.accepted >= 1 &&
              HasAbsoluteRequestLine(server.requests[0], "pulse-proxy-check.invalid", "/proxy-probe?source=env"));
    Check("packs request used proxy absolute-form URL",
          server.accepted >= 2 &&
              HasAbsoluteRequestLine(server.requests[1], "pulse-proxy-check.invalid", "/proxy-probe?source=packs"));

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
