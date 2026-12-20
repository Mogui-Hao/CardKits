# Canvas API（跨后端统一接口，MVP/步骤 6）

> 本文件先定义接口表面；Python SDK 的 Pillow 后端在步骤 6 实现它。C++ SDK 的 D2D 后端（V1）必须实现同一接口。**禁止在 Python 层直接用 Pillow 绕过 Canvas 接口**（否则会形成第二套 API）。

## 1. 数据模型

- **尺寸/坐标**：`width`/`height` 与所有绘制坐标都是**物理像素**（卡片本地，原点左上）；Canvas 不做 DPI 转换（Host 负责屏幕↔本地物理像素换算）。
- **颜色**：`(r,g,b)`、`(r,g,b,a)`（0..255）或 `'#RRGGBB'` / `'#RRGGBBAA'`（缺省 alpha=255）。
- **内部像素格式**：RGBA（Pillow 后端）；`commit()` 输出 **premultiplied BGRA**（`B,G,R,A` 顺序，与 frame transport 的 slot 像素格式一致）。
- **Frame**：`{ width: uint32, height: uint32, bgra: bytes }`（长度 `width*height*4`）。帧像素**不进入 Protobuf**；只用于 `FrameUpdate` 的 slot 引用。

## 2. 接口表面

| 方法 | 语义 |
| --- | --- |
| `Canvas(width, height)` | 新建透明 RGBA 画布（width/height > 0）；非法尺寸抛 `ValueError`。 |
| `width`,`height` | 只读属性（物理像素）。 |
| `clear(color = (0,0,0,0))` | 用 color 覆盖全部像素；返回 self（可链式）。 |
| `fill_rect(x, y, w, h, color, radius = 0)` | 填充矩形；`x,y` 左上、`w,h` 像素；越界由后端裁剪；`radius>0` 为圆角（可选）。返回 self。 |
| `text(x, y, text, size = 20, color = (255,255,255,255), anchor = 'la', font_path = None)` | 绘制单行文本；`anchor='la'` 表示左上锚点（Pillow anchor 语法）；`font_path` 为可选 TrueType 路径；不传时用 Pillow 默认字体。返回 self。 |
| `image(x, y, source, w = None, h = None)` | 贴图；`source` 为路径/编码字节/`PIL.Image`；RGBA 合成（尊重 alpha）；可选缩放到 w×h。返回 self。 |
| `commit() -> Frame` | 冻结当前画面为不可变 premultiplied BGRA 帧快照（Python: 构造 `Frame(width,height,bgra)`）。之后对 Canvas 的修改不影响已返回 Frame。 |

**语义约定**：`clear`/`fill_rect`/`text` 对像素做替换（非 alpha 混合）；`image` 做 source-over alpha 合成。MVP 无动画、无脏矩形输出（`commit` 总是整帧）；`dirty_rects` 由上层/后续实现提供整帧（空数组 = 整卡重绘）。Canvas 不持有 Host/连接/slot 状态（纯绘制）。

## 3. 后端状态（步骤 6）

### Python 3.13 / Pillow 12.2 后端（已实现）

- 包：`sdk-python/cardkit/`（`canvas.py`、`__init__.py`），模块 `cardkit`；`Canvas(width,height)`、`clear`、`fill_rect`、`text`、`image`、`commit` 全部实现。
- 绘制：Pillow `Image.new('RGBA', ...)` + `ImageDraw`（`rectangle`/`rounded_rectangle`/`text`）+ `alpha_composite`/`resize`。
- `commit()`：Pillow `tobytes()` 得 RGBA → **pybind11 原生扩展 `_native.premultiply_bgra(rgba,width,height)`** → premultiplied BGRA `Frame`。原生扩展源码 `sdk-python/native/module.cpp`（CMake target `cardkit_python_native`，输出 `_native*.pyd`）。
- 未接：`ProviderChannel`/`ProviderFrameTransport` 发布、事件循环、状态 KV、hit region、时钟/定时器（步骤 7 集成）。

### C++ 后端

- 现有 `sdk-cpp/canvas.h` `Canvas` **仅 CPU Fill（r,g,b,a）**，是最小骨架；**D2D Canvas 后端（V1）必须实现本文同一接口**（`Clear`/`FillRect`/`Text`/`Image`/`Commit` 对应 `clear`/`fill_rect`/`text`/`image`/`commit`），输出 premultiplied BGRA（或 Direct2D 共享纹理路径，ADR-018 已定 V1 用 `IDCompositionSurface` 拷贝）。
- 在 D2D 后端落地前，Python Clock/Weather 用 Pillow 后端满足同一 Canvas API；不得直接暴露 Pillow 类型给卡片业务逻辑（`image` 可接受 `PIL.Image` 为输入便利，但业务层不依赖其内部）。

## 4. 构建与测试（Python SDK）

```powershell
python -m pip install pybind11 pillow
$pydir = (python -m pybind11 --cmakedir).Trim()
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON -Dpybind11_DIR="$pydir"
cmake --build build --config Release --target cardkit_python_native
ctest --test-dir build -C Release -R cardkit_python_sdk_tests --output-on-failure
```

- `sdk-python/CMakeLists.txt`：`find_package(pybind11 CONFIG QUIET)`；未找到 pybind11 时跳过 native module（不使整仓配置失败）。
- 测试：`sdk-python/tests/test_canvas.py`，7 个 unittest 用例（clear/commit 背景、fill_rect、text 可见像素、image alpha、image from bytes、颜色/校验、alpha premultiplied 舍入）；CTest 名称 `cardkit_python_sdk_tests`。2026-12-20 实测通过。
- 运行测试的 `PYTHONPATH` 包含 `build/sdk-python`（`_native*.pyd`）与 `sdk-python/`（`cardkit` 包）；CTest 已设置（`ENVIRONMENT_MODIFICATION=PYTHONPATH=path_list_prepend:...`）。
- 备注：pip 的 `pybind11_DIR` 为安装目录下 `share/cmake/pybind11`，不要写死盘符；用 `python -m pybind11 --cmakedir` 取得。
