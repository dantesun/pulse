# 独立 HTTP 代理与网络诊断日志

Pulse 的网络请求（更新检查与下载、增强包下载、AI 模型接口、联网搜索、语音服务等）都通过 WinHTTP。本分支增加了一个可选的独立 HTTP 代理配置：配置后所有 Pulse 的 WinHTTP 会话使用 `WINHTTP_ACCESS_TYPE_NAMED_PROXY`，不再读取 Windows 系统代理（IE/WinINet、PAC、`netsh winhttp`）。Pulse 启动的 `git.exe` 也会使用同一个代理。

## 配置方式

三选一，优先级从高到低：

1. 启动前设置环境变量：

   ```powershell
   $env:PULSE_HTTP_PROXY = 'http://127.0.0.1:7890'
   ```

2. 在“设置 → 关于与诊断 → 网络与代理”中点击“设置代理…”，或点击“清除代理”。

3. 编辑 `packs\packs.json`（位于 `PulseData\` 下），加入：

   ```json
   "http_proxy": "http://127.0.0.1:7890"
   ```

取值接受 `http://host:port` 或 `host:port`，仅支持 HTTP 代理（不接受 `socks5://`、`https://` 或带路径/凭据的地址）。留空表示沿用原来的 Windows 系统代理行为。环境变量存在时优先于应用内设置。

“网络与代理”卡片还可开关网络诊断日志。日志写入 `PulseData\logs\network.jsonl`，超过 2 MiB 时轮转为 `network.jsonl.1`，只记录脱敏后的请求元数据，不含 URL 参数、请求头、正文或密钥。关闭日志会保留已有日志文件，并通过同目录的 `network.disabled` 标记让所有 Pulse 进程同步停止写入。

## 覆盖边界

- 受控：Pulse 进程内所有 WinHTTP 请求；Pulse 启动的 `git.exe` 通过 `-c http.proxy=... -c https.proxy=...` 使用同一代理。
- 不受控：`ShellExecuteW` 打开的外部浏览器或程序、stdio MCP 服务器、扩展自带子进程。它们可能使用自己的代理配置或系统代理，也不会写入 Pulse 的网络日志。

## 实现位置

- `src/common/network_diagnostics.h`：代理地址解析、线程安全保存、`OpenPulseWinHttpSession()`、网络事件日志与开关。
- `src/app/http_proxy.h`：主程序沿用的代理 API 别名。
- `src/app/settings_network_ui.cpp`：关于与诊断页的代理设置对话框和清除操作。
- `src/git_pack/git_runner.cpp`：为 Pulse 启动的 Git 命令注入代理参数。
- `src/common/preview_packs.h`：`packs.json` 读写 `http_proxy`。
- `src/app/about_info.cpp`、`src/common/diagnostics_report.cpp`：关于页与支持报告中的代理范围、日志状态和路径。

## 便携版

`.github/workflows/portable-release.yml` 在 `portable-v*` 标签或手动触发时构建 Windows x64 便携 ZIP，并发布到 fork 仓库的 Releases。
