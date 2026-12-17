// http_proxy.h - Optional independent HTTP proxy for every WinHTTP request.
//
// Configured by packs.json ("http_proxy") or the PULSE_HTTP_PROXY environment
// variable (the environment variable wins when set). Accepted values are
// "http://host:port" or "host:port"; an empty value keeps the previous
// system-proxy behaviour. When a proxy is configured, sessions use
// WINHTTP_ACCESS_TYPE_NAMED_PROXY with no bypass list, so Windows system proxy
// settings (IE/WinInet, PAC, netsh winhttp) are never consulted for requests.
// SOCKS proxies are not supported by WinHTTP and are rejected here.
//
// The implementation is shared with extensions through
// common/network_diagnostics.h; these aliases keep the existing app API.
#pragma once

#include "../common/windows_compat.h"
#include "../common/network_diagnostics.h"

namespace pulse::app {

using ::pulse::netdiag::ApplyConfiguredHttpProxy;
using ::pulse::netdiag::ApplyHttpProxySetting;
using ::pulse::netdiag::CurrentHttpProxy;
using ::pulse::netdiag::CurrentHttpProxyInfo;
using ::pulse::netdiag::HttpProxyEnabled;
using ::pulse::netdiag::OpenConfiguredPulseWinHttpSession;
using ::pulse::netdiag::OpenPulseWinHttpSession;
using ::pulse::netdiag::ProxyInfo;
using ::pulse::netdiag::SetHttpProxy;

namespace detail {

using ::pulse::netdiag::detail::HasHttpProxyPrefix;
using ::pulse::netdiag::detail::HttpProxyMutex;
using ::pulse::netdiag::detail::HttpProxyStorage;
using ::pulse::netdiag::detail::NormalizeHttpProxy;
using ::pulse::netdiag::detail::TrimHttpProxy;

} // namespace detail

} // namespace pulse::app
