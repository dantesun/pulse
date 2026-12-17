// settings_network_ui.h - HTTP proxy editing for the About & diagnostics page.
#pragma once

namespace pulse {

struct AppState;

void ShowHttpProxyDialog(AppState& state);
void ClearHttpProxySetting(AppState& state);

} // namespace pulse
