#include "settings_network_ui.h"
#include "app_internal.h"
#include "http_proxy.h"
#include "../common/json_value.h"
#include "../common/localization.h"
#include "../common/preview_packs.h"
#include "../ui/form_dialog.h"
#include <memory>

namespace pulse {
namespace {
using I = l10n::StringId;

void ShowSaveError(HWND owner) {
    if (!owner || !IsWindow(owner)) return;
    MessageBoxW(owner, l10n::Get(I::NetworkSettingsSaveFailed).c_str(),
                l10n::Get(I::NetworkSettingsTitle).c_str(), MB_OK | MB_ICONWARNING);
}

void ShowHttpProxyForm(AppState& state, std::wstring initial, bool invalid) {
    const HWND owner = state.hwnd;
    const AppState* identity = &state;
    auto dialog = std::make_shared<ui::FormDialog>();
    ui::FormDialogSpec spec;
    spec.title = l10n::Get(I::NetworkProxyDialogTitle);
    spec.message = l10n::Get(invalid ? I::NetworkProxyInvalid : I::NetworkProxyPrompt);
    spec.width_dip = 460;
    spec.form_height_dip = 60;
    spec.buttons = {{l10n::Get(I::Save), ui::FormDialogButtonKind::Primary},
                    {l10n::Get(I::Cancel)}};
    spec.default_button = 0;
    spec.cancel_button = 1;
    extensions::UiTree tree;
    tree.root.id = "settings_http_proxy_form";
    extensions::UiNode input;
    input.id = "proxy";
    input.type = extensions::UiNodeType::TextInput;
    input.state = "proxy";
    input.placeholder = L"http://127.0.0.1:7890";
    input.validation = extensions::UiValidation{
        false, 0, 260, json::Utf8(l10n::Get(I::NetworkProxyInvalid))};
    tree.root.children.push_back(std::move(input));
    tree.state = {{"proxy", json::Utf8(initial)}};
    spec.form = std::move(tree);
    // FormDialog clears its callback before invoking it, releasing this keepalive.
    spec.on_closed = [dialog, owner, identity](int button,
                        std::vector<extensions::UiStateEntry> states) {
        if (button != 0 || !IsWindow(owner) || GetAppState(owner) != identity) return;
        AppState* live = GetAppState(owner);
        std::wstring typed;
        for (const auto& entry : states)
            if (entry.key == "proxy") typed = json::Wide(entry.value);
        std::wstring canonical;
        if (!pulse::netdiag::detail::TrimHttpProxy(typed).empty() &&
            !netdiag::CanonicalHttpProxy(typed, canonical)) {
            ShowHttpProxyForm(*live, std::move(typed), true);
            return;
        }
        packs::PackSettings settings = packs::LoadPackSettings();
        settings.http_proxy = std::move(canonical);
        if (!packs::SavePackSettings(settings)) {
            ShowSaveError(owner);
            return;
        }
        netdiag::ApplyHttpProxySetting(settings.http_proxy);
        live->settings.ClearError();
        InvalidateRect(owner, nullptr, FALSE);
    };
    if (!dialog->Show(owner, std::move(spec), state.darkMode, state.accentColor))
        dialog->Destroy();
}
} // namespace

void ShowHttpProxyDialog(AppState& state) {
    if (!state.hwnd) return;
    ShowHttpProxyForm(state, packs::LoadPackSettings().http_proxy, false);
}

void ClearHttpProxySetting(AppState& state) {
    if (!state.hwnd) return;
    packs::PackSettings settings = packs::LoadPackSettings();
    if (!settings.http_proxy.empty()) {
        settings.http_proxy.clear();
        if (!packs::SavePackSettings(settings)) {
            ShowSaveError(state.hwnd);
            return;
        }
    }
    netdiag::ApplyHttpProxySetting(settings.http_proxy);
    state.settings.ClearError();
    InvalidateRect(state.hwnd, nullptr, FALSE);
}

} // namespace pulse
