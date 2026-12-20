<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# LayoutSnapshot 持久化（步骤 9）

> 实现：[host/layout/layout_snapshot.h](../../../host/layout/layout_snapshot.h)、[layout_snapshot.cpp](../../../host/layout/layout_snapshot.cpp)；测试 [layout_snapshot_test.cpp](../../../host/layout/tests/layout_snapshot_test.cpp)。

## 数据与 API

```cpp
struct LayoutCard { uint64_t instance_id; std::string card_type; LayoutRect rect; };
struct LayoutSnapshot { uint32_t schema_version = 1; std::vector<LayoutCard> cards; };
std::filesystem::path DefaultLayoutSnapshotPath(); // %LOCALAPPDATA%\CardKit\layout.json
bool LoadLayoutSnapshot(path, LayoutSnapshot&, std::wstring* error = nullptr);
bool SaveLayoutSnapshot(path, const LayoutSnapshot&, std::wstring* error = nullptr);
bool UpsertLayoutCard(LayoutSnapshot&, const LayoutCard&);
```

- 文件：`%LOCALAPPDATA%\CardKit\layout.json`（`schema_version: 1` + `cards` 数组：instance_id/card_type/x/y/w/h）。
- 原子写：写同目录 `<layout.json>.tmp`，`MoveFileExW(temp, file, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`；失败清理 tmp 并返回 error。
- `LoadLayoutSnapshot`：文件不存在返回 true + 空快照；schema_version 非 1/解析失败返回 false + error。
- `UpsertLayoutCard`：按 instance_id 更新已有卡（位置/尺寸），否则追加。
- 测试 **24 checks, 0 failures**：缺失文件空快照、保存/加载两卡、字段/位置、Upsert 不重复并更新 rect、覆盖保存、无 `.tmp` 残留、默认路径 `CardKit\layout.json`、非法 JSON 报错。

## 尚未完成

- **未编写/接线 step 9 restart E2E**：尚未实现“启动→两卡呈现→保存快照→关闭 Host→重启→按快照恢复两卡同位置→截图验证”。
- 尚未把 LayoutSnapshot 接入 HostScheduler/启动流程（当前没有 Host main）；尚未在位置/尺寸变化时自动 Upsert+Save（API 已提供）。
