<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 05 — 调试与常见错误

## 日志位置
- **完整性审计日志**：`%LOCALAPPDATA%\CardKit\logs\integrity.log`（JSON lines）。每次在高风险/普通警告中选择“继续”后追加：time、decision、card_type、exe、policy、signature、sha256、findings。
- **Provider stdout/stderr**：Host 默认不落盘；设置环境变量 `CARDKIT_PROVIDER_LOG_DIR=<目录>` 后，Host 启动每个 Provider 时把 stdout/stderr 重定向到 `<目录>\<appcontainer_name>.log`（例如 `cardkit.clock.log`、`cardkit.weather.log`）。运行 host.exe 前设置：
```powershell
$env:CARDKIT_PROVIDER_LOG_DIR = "$env:LOCALAPPDATA\CardKit\logs"
.\build\host\Release\cardkit-host.exe --duration 10
```
- **`--duration` 退出时**终端打印 `Frames copied to compositor: N`；N=0 表示 Provider 没连上或没发布帧。
- **layout**：`%LOCALAPPDATA%\CardKit\layout.json`（记录的 instance_id/card_type/x/y/w/h）；删除它可回到 GridLayout 默认位置。
- **测试 CTest**：`ctest --test-dir build -C Release -R <regex> --output-on-failure -V`（AppContainer E2E 依赖 CTest 注入的 PYTHONPATH 与 python-mini）。

## 常见错误
| 现象 | 原因 | 处理 |
| --- | --- | --- |
| `HostStartup Start failed: no valid provider manifests found` | 默认 providers 目录没有合法 manifest | 运行 `tools\setup-samples.ps1` 或检查 JSON 是否合法/目录路径 |
| `HostStartup Start failed: integrity check blocked or warning was declined` | exe 未签名/哈希不匹配或用户取消警告 | 用 python-mini 的已签名 python.exe；查看终端提示；必要时选继续并查 integrity.log |
| `ProviderChannel connect/handshake failed` | Provider 没在 4 秒内连上 pipe；Python 启动崩溃 | 设 `CARDKIT_PROVIDER_LOG_DIR` 看 `<name>.log`；检查 manifest 的 `args`/`exe`/allowed_dirs |
| log 里 `ModuleNotFoundError: No module named 'cardkit'` / `_native` | 样例脚本/sys.path 未包含 `sdk-python`；未执行 `pip install -e sdk-python` 或未 build `cardkit_python_native` | 重跑 `pip install -e sdk-python`；build native；确认 `sdk-python\cardkit\_native*.pyd` 存在 |
| `ModuleNotFoundError: No module named '_native'` | 旧路径/PYTHONPATH 指向 build 目录 | native 现在输出到 `sdk-python\cardkit\_native*.pyd`，重新 configure/build |
| `RuntimeError: cardkit._native is not built...` | `sdk-python\cardkit\_native*.pyd` 不存在 | `cmake --build build --config Release --target cardkit_python_native` |
| `ValueError: color components must be in 0..255` | 颜色分量越界 | 用 0..255 或 #RRGGBB |
| `ValueError: alpha must be in 0..255` | 显式 alpha 非法 | 同上 |
| `ValueError: color must be ...` | normalize_color 入参不是长度 3/4 或合法 hex | 修颜色写法 |
| `ImageFont` 相关错误 | font_path 不存在/字体不含字形 | 用默认字体或合法 TrueType 路径并确保在 allowed_dirs |
| 窗口里没有卡片但 host 在跑 | `--width/--height` 太小（第 3 张卡在 y=190 外）或 Provider 没发布帧 | 加大窗口例如 `--width 420 --height 360`；检查 Frames copied 计数 |

## 最小复现步骤
```powershell
.\.venv\Scripts\Activate.ps1
$env:CARDKIT_PROVIDER_LOG_DIR = "$env:LOCALAPPDATA\CardKit\logs"
.\tools\setup-samples.ps1
.\build\host\Release\cardkit-host.exe --duration 10
if (Test-Path "$env:LOCALAPPDATA\CardKit\logs") { Get-ChildItem "$env:LOCALAPPDATA\CardKit\logs" }
```

## 警告 UI（MVP）
当完整性检查为 Warn 时，host 在终端打印 findings、文件、card_type、policy：
- 普通警告输入 `y` / `yes`（回车默认取消）；
- 高风险（存在 High finding，如签名缺失且哈希不匹配）必须输入**完全匹配的 card_type** 才继续；
- 只对本次启动生效，不持久化；继续会写 `integrity.log`。

下一步：[06 打包](06-packaging.md)。
