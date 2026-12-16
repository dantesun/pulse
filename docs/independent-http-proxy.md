# 独立 HTTP 代理配置

Pulse 的网络请求（更新检查与下载、增强包下载、AI 模型接口、联网搜索、语音服务等）都通过 WinHTTP。本分支增加了一个可选的独立 HTTP 代理配置：配置后所有 Pulse 的 WinHTTP 会话使用 `WINHTTP_ACCESS_TYPE_NAMED_PROXY`，不再读取 Windows 系统代理（IE/WinINet、PAC、`netsh winhttp`）。

## 配置方式

二选一，环境变量优先：

1. 启动前设置环境变量：

   ```powershell
   $env:PULSE_HTTP_PROXY = 'http://127.0.0.1:7890'
   ```

2. 编辑 `%LOCALAPPDATA%\Pulse\packs\packs.json`，加入：

   ```json
   "http_proxy": "http://127.0.0.1:7890"
   ```

取值接受 `http://host:port` 或 `host:port`，仅支持 HTTP 代理（不接受 `socks5://`、`https://` 或带路径/凭据的地址）。留空表示沿用原来的 Windows 系统代理行为。修改后重启 Pulse 生效；在应用内保存设置时也会重新应用。

## 实现位置

- `src/app/http_proxy.h`：代理地址解析、线程安全保存、`OpenPulseWinHttpSession()`。
- `src/app/update_transport.cpp`、`src/app/ai_mcp_client.cpp`、`src/app/ai_web_search.cpp`、`src/app/ai_model_stream.cpp`、`src/app/ai_voice_service.cpp`：全部改用 `OpenPulseWinHttpSession()`。
- `src/common/preview_packs.h`：`packs.json` 读写 `http_proxy`。
- `src/app/app_main.cpp`、`src/app/settings_controller.cpp`：启动与保存时应用配置。

## 便携版

`.github/workflows/portable-release.yml` 在 `portable-v*` 标签或手动触发时构建 Windows x64 便携 ZIP，并发布到 fork 仓库的 Releases。
