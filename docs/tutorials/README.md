<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# CardKit Python 卡片教程

面向**写卡片的人**：用 Python + Pillow 画界面，通过 CardKit Provider SDK 把帧交给 Host。C++ SDK 教程与完整 ProviderRuntime/Canvas 后端暂列 V1。

## 学习路径
1. [01 第一张卡片](01-first-card.md) — 目录、manifest、`draw(canvas)`、放进 `%LOCALAPPDATA%\CardKit\providers\`、运行 `host.exe`。
2. [02 Canvas 绘制](02-canvas-drawing.md) — `clear` / `fill_rect` / `text` / `image`、坐标、颜色与预乘 BGRA。
3. [03 点击区域](03-hit-regions.md) — `hits()` 与 `on_event(msg)`。
4. [04 定时更新](04-timer-updates.md) — `tick_seconds`、`request_update`、`visible`、pending/latest-wins。
5. [05 调试](05-debugging.md) — 日志、常见错误、复现命令。
6. [06 打包](06-packaging.md) — 占位，V1。

API 细节见 [docs/api/python-sdk.md](../../api/python-sdk.md)。完整示例：
- [samples/clock-python](../../../samples/clock-python/main.py)：本地 tick + 时间文本；
- [samples/weather-python](../../../samples/weather-python/main.py)：hit region + `on_event` 点击切换。

## 前置条件
- Windows 11 + 可交互桌面（Host 是顶层 DComp 窗口）。
- PowerShell 7（推荐）或 Windows PowerShell 5.1；CMake ≥3.24；Visual Studio 2026 MSVC。
- Python 3.13；在仓库根目录：
```powershell
python -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install pybind11 pillow
pip install -e .\sdk-python
```
- 构建 Host 与 native 模块：
```powershell
$pydir = (python -m pybind11 --cmakedir).Trim()
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON -Dpybind11_DIR="$pydir" -DPython_EXECUTABLE="$PWD\.venv\Scripts\python.exe"
cmake --build build --config Release --target cardkit-host cardkit_python_native -- /m
```
- `python-mini`（AppContainer 里的最小 Python 运行时，Spike 2 产物）：若 `tools\spikes\appcontainer-python\build\python-mini\python.exe` 不存在，先按 README「快速开始」第 3 步生成。
- 安装两个示例 manifest：`\.\tools\setup-samples.ps1`。

流程图（一次帧更新）：
```mermaid
sequenceDiagram
    participant P as Provider (Python)
    participant T as ProviderFrameTransport
    participant C as Compositor
    P->>P: draw(canvas)
    P->>T: commit(seq, frame.bgra)
    T-->>P: 0 published / 1 pending
    P->>C: send_frame_update(instance_id, seq, slot, generation, hits)
    C->>C: UpdateCardBGRA()
```
