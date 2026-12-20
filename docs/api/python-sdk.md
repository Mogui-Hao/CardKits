<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# CardKit Python SDK API 参考（MVP 0.1.0）

包名：`cardkit`（PyPI 分发名 `cardkits`）。手写单页参考；自动生成工具链为 V1 backlog（见文末）。
公开 API：`ProviderRuntime`、`Canvas`、`Frame`、`normalize_color`、`EventType`、`HitKind`、`Cursor`（`from cardkit import ...`；`sdk-python/cardkit/__init__.py` 的 `__all__` 显式声明）。

## ProviderRuntime
```python
class ProviderRuntime:
    def __init__(self, pipe_name: str, connect_token: str, card_types: Sequence[str],
                 draw: Callable[[Canvas], None], tick_seconds: Optional[float] = None,
                 max_seconds: Optional[float] = None,
                 on_event: Optional[Callable[[dict], bool]] = None,
                 hits: Optional[Callable[[], Sequence[dict]]] = None): ...
    def run(self) -> None: ...
```
| 参数 | 类型 | 默认 | 用途 |
| --- | --- | --- | --- |
| `pipe_name` | str | 必填 | Host 的 Named Pipe（通常由 Host 通过 CLI `--pipe-name` 传入） |
| `connect_token` | str | 必填 | Host 握手 token（`--connect-token`） |
| `card_types` | Sequence[str] | 必填 | 本 Provider 支持的 card_type 列表（如 `['com.example.clock']`） |
| `draw` | `(Canvas) -> None` | 必填 | 需要重画时调用；由 runtime 提供 `Canvas` |
| `tick_seconds` | float\|None | None | 本地定时器周期（秒）；None 仅响应 Host 消息 |
| `max_seconds` | float\|None | None | 运行多少秒后退出；None = 直到 Host 关闭 |
| `on_event` | `(dict) -> bool` 或 None | None | 处理 `event` 消息；返回 True 才重画并发布 |
| `hits` | `() -> Sequence[dict]` 或 None | None | 每次发布帧前调用的命中区域列表 |

`run()`：连接 pipe（最多重试 4 秒）→ 握手 → 等 welcome/create_instance/surface_allocated → 建 Canvas + FrameTransport → 循环读取消息（50ms 超时）、自动 Ack（welcome/create_instance/surface_allocated/request_update/resize/visible/event/state_changed/destroy_instance）、处理 tick/heartbeat（每 5 秒）；退出时关闭 transport 和 channel。

回调：
- `draw(canvas)`：每次 `surface_allocated`、`request_update`、`visible=true`、`event` 且 on_event 返回 True、`state_changed`、本地 tick 都调用。
- `on_event(msg) -> bool`：只在 `msg['type'] == 'event'` 时调用；True → draw+发布。
- `hits() -> list[dict]`：每次成功发布帧调用（包括 pending flush）。

### 消息字典字段
所有消息有公共字段 `seq`（int）、`protocol_version`（int）、`type`（str）。按 `type` 追加：
| type | 追加字段 |
| --- | --- |
| `welcome` | `selected`(str), `session_id`(str), `host_version`(str), `dpi`(int) |
| `create_instance` | `instance_id`(int), `card_type`(str), `size_w`(int), `size_h`(int), `init_kv_json`(str) |
| `destroy_instance` | `instance_id` |
| `request_update` | `instance_id`, `reason`(int；1=TICK 2=USER 3=VISIBLE) |
| `resize` | `instance_id`, `size_w`, `size_h`, `pixel_w`, `pixel_h`, `dpi` |
| `visible` | `instance_id`, `visible`(bool) |
| `event` | `instance_id`, `event_type`(int), `hit_id`(int), `local_x`(int), `local_y`(int), `modifiers`(int) |
| `state_changed` | `instance_id`, `kv_json`(str) |
| `surface_allocated` | `instance_id`, `generation`, `handle`(int), `slot_count`, `slot_stride`, `header_size`, `width`, `height` |
| `surface_released` | `instance_id`, `generation` |
| `frame_ack` | `instance_id`, `frame_seq` |
| `ack` | `ack_seq`, `code`, `message` |
| `action_request` | `instance_id` |
| `other` | `body_case`(int)（当前 runtime 忽略） |

`event` 的 `event_type` 对照 `EventType`；`local_x/local_y` 相对卡片左上角。`modifiers` 位掩码（Ctrl/Shift/Alt 等，见 proto）。`frame_ack` 触发的 pending 重发是内部行为，不调用 `on_event`。

### hits() 返回格式
list[dict]，每项：
| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `id` | int | 命中 id；事件 `hit_id` 回传 |
| `x`,`y`,`w`,`h` | int | 卡片局部像素矩形 |
| `kind` | int / `HitKind` | 命中类型，默认 0（UNKNOWN） |
| `pass_through` | bool（可选） | 是否把事件继续传给下层 |
| `cursor` | int / `Cursor`（可选） | 期望光标 |
例：`[{'id': 1, 'x': 10, 'y': 95, 'w': 86, 'h': 36, 'kind': HitKind.TAP, 'cursor': Cursor.HAND}]`。

## Canvas
所有绘制方法返回 `self`（链式）；坐标系为设备像素，左上角 `(0,0)`。
| 方法（签名） | 默认值 | 说明 |
| --- | --- | --- |
| `clear(color=(0,0,0,0)) -> Canvas` | 透明 | 用颜色填满整张画布 |
| `fill_rect(x, y, w, h, color, radius=0) -> Canvas` | `radius=0` | 填充矩形（含像素闭区间）；`radius>0` 圆角；`w<=0`/`h<=0` 返回 self |
| `text(x, y, text, size=20, color=(255,255,255,255), anchor='la', font_path=None) -> Canvas` | 见左 | Pillow 文字；不传 font_path 用默认字体（可选 size） |
| `image(x, y, source, w=None, h=None) -> Canvas` | 原尺寸 | source 为路径 / bytes / PIL.Image；RGBA alpha 合成；指定 w/h 时 LANCZOS resize |
| `commit() -> Frame` | — | 冻结当前图像：RGBA → premultiplied BGRA 的 `Frame` |

`normalize_color(color, alpha=None) -> (r,g,b,a)`：接受 `(r,g,b)`、`(r,g,b,a)`、`'#RRGGBB'`、`'#RRGGBBAA'`；越界/格式错抛 `ValueError`。`alpha` 可选覆盖 alpha（0..255），非法抛 `ValueError`。

## Frame
`@dataclass(frozen=True)`：
| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `width` | int | 像素宽（= Canvas.width） |
| `height` | int | 像素高 |
| `bgra` | bytes | 预乘 BGRA，长度严格 `width*height*4` |

颜色换算：Pillow 用 straight RGBA；`commit()` 调 native 转 premultiplied：$B'=\lfloor B\cdot A/255\rfloor$、$G'=\lfloor G\cdot A/255\rfloor$、$R'=\lfloor R\cdot A/255\rfloor$、$A'=A$，字节序 B,G,R,A。

## 枚举（`cardkit.EventType` / `HitKind` / `Cursor`，IntEnum）
`EventType`：`UNKNOWN=0, TAP=1, PRESS=2, RELEASE=3, HOVER_ENTER=4, HOVER_LEAVE=5, HOVER_MOVE=6`。

`HitKind`：`UNKNOWN=0, TAP=1, PRESS=2, DRAG=3, HOVER=4`。

`Cursor`：`UNKNOWN=0, DEFAULT=1, HAND=2, TEXT=3, WAIT=4, CROSS=5, PROHIBIT=6, RESIZE_NS=7, RESIZE_EW=8`。

用法：`if msg['event_type'] == EventType.TAP:`，而不是写 `== 1`。

## 异常语义
| 场景 | 异常 |
| --- | --- |
| `_native` 未构建时 `Canvas.commit()` | `RuntimeError('cardkit._native is not built...')` |
| `_native` 未构建时 `ProviderRuntime(...)` / `run()` | `RuntimeError` |
| `normalize_color` 颜色非法（长度/hex/分量越界） | `ValueError` |
| `Canvas` 宽高 <=0 | `ValueError('canvas dimensions must be positive')` |
| `ProviderChannel.connect` 失败 | `RuntimeError('ProviderChannel connect/handshake failed')` |
| `ProviderFrameTransport.open` 失败 | `RuntimeError('ProviderFrameTransport.open(handle) failed')` |
| transport commit 返回 2（bytes 长度不对等） | `RuntimeError('ProviderFrameTransport.commit returned error')` |
| 发送 FrameUpdate 失败 | `RuntimeError('send_frame_update failed')` |

## 私有桥（`cardkit._native`）
编译产物是 package 内 `sdk-python/cardkit/_native*.pyd`，同时提供 `_native.pyi` 类型存根与 `py.typed`。可用的原生 helper：`premultiply_bgra(rgba,width,height)`、`ProviderChannel`（connect/read/send_ack/send_heartbeat/send_frame_update/close）、`ProviderFrameTransport`（open/commit/flush_pending/has_pending/slot_state/width/height/last_published_seq/last_published_slot/close）。面向用户的卡片只应依赖 `cardkit` 的公开 API。

## 文档工具链 V1 backlog
Sphinx / MkDocs / pdoc / docfx 与自动 API 参考、API stability 标注、schema 版本化/迁移指南**现在不做**。触发条件：公开 API 超 50 个方法/类，或 C++ SDK 完整，或有第三方语言绑定，或开始频繁 breaking change —— 再用 pdoc / mkdocstrings。
