# Provider Manifest 发现（步骤 8 第一片，MVP）

> 实现：[host/store/manifest_store.h](../../../host/store/manifest_store.h)、[manifest_store.cpp](../../../host/store/manifest_store.cpp)；测试 [manifest_store_test.cpp](../../../host/store/tests/manifest_store_test.cpp)。对应框架 [02-provider.md](../../framework/02-provider.md) §7。

## 1. 范围（本轮只做发现/解析，不启动 Provider）

- `DefaultManifestDir()` = `%LOCALAPPDATA%\CardKit\providers`（通过 `GetEnvironmentVariableW(LOCALAPPDATA)`，不写死盘符/用户名）。
- `ManifestStore(dir).Scan(&warnings)`：扫描目录下 `*.json` 普通文件（忽略其他扩展名/子目录），逐个 `LoadManifest`；**无效文件跳过并写入 warnings**；返回按 `card_type` 排序的 manifest 列表。
- `LoadManifest(file, out, &error)`：自实现的小型 JSON 解析器（object/array/string/number/bool/null；**UTF-8 BOM 会被跳过**；不支持 `\uXXXX` 转义，非 ASCII 请直接写 UTF-8；重复 key 保留第一个；`strtod` 会接受 `NaN`/`Infinity`/`+1` 前缀，属 V1 收紧 backlog）。校验后填充 `Manifest`。
- **可选字段类型错误不再被吞**：`appcontainer_name` / `display_name` / `version` 若不是 string，`LoadManifest` 返回 false 并给出带字段名的错误。
- **重复 card_type**：`Scan` 先按 `(card_type, source filename)` 排序，保留文件名最小的那个，其余重复项写入 warnings（`duplicate card_type ... ignored`）并跳过。
- **目录不存在**：`Scan` 返回空 vector 且**不写 warning**（首次运行正常情况）。

## 2. 已解析字段

| Manifest 字段 | 类型/默认 | 说明 |
| --- | --- | --- |
| `card_type` | 必填非空 string | 发现主键；重复 card_type 目前未去重（Scan 按排序返回，V1 需冲突策略） |
| `exe` | 必填非空 string → wstring | 仅保存路径；**本模块不检查文件存在/签名/哈希，也不启动** |
| `appcontainer_name` | string，默认空 | 保存 |
| `display_name` / `version` | string，默认空 | 保存 |
| `capabilities` | string[]，默认空 | 保存（未校验命名空间） |
| `sizes` | `[w,h]` 数组，默认空 | 保存为 `pair<int,int>`，不校验 w/h >0 |
| `allowed_dirs` / `writable_dirs` | `[{path,access}]`，默认空 | `path` 非空 string→wstring；`access` string（不强制 RX/M） |
| `trust_policy` | string，默认 `"warn"` | 只接受 `warn` / `strict`；**manifest 声明 `dev` 直接拒绝**（ADR-020：dev 只能用户本机显式设置） |
| `trusted_hashes` | string[]，默认空 | 保存 |
| `require_signature` / `require_hash_match` | bool，默认 false | 保存 |
| `source_file` | 内部 | manifest 文件路径 |

## 3. 测试（2026-12-20）

- `cardkit_manifest_store_tests`：**42 checks，0 failures**。
- 覆盖：临时目录扫描两个有效 manifest（weather 全字段 + clock 仅必填）；无效 JSON 跳过并 warning；`trust_policy=dev` manifest 被拒并 warning；非 `.json` 文件忽略；字段值/默认值/排序/来源文件；`LoadManifest` 缺失文件失败；`DefaultManifestDir()` 以 `CardKit\providers` 结尾；**UTF-8 BOM 接受**；**可选字段类型错误分别报错**；**重复 card_type 只保留文件名最小者并 warning**；**缺失目录返回空且无 warning**；**LOCALAPPDATA 未设时 DefaultManifestDir 为空**。
- 未覆盖/未做：真实 `%LOCALAPPDATA%` 目录端到端扫描；**`dev` 用户配置读取尚未实现**（`%LOCALAPPDATA%\CardKit\config.json` 或注册表，优先级 用户配置 > manifest > 默认 warn；步骤 8 继续）；JSON 的 `NaN`/`Infinity`/`+1` 非标准语法收紧；`\uXXXX` 转义支持。

## 4. 尚未实现（步骤 8 其余）

- `StartProvider`：AppContainer profile/ACL + `CreateProcess` + Job Object；manifest→启动参数（含 Python 脚本 `--pipe-name/--connect-token` 的映射）；
- 启动前完整性检查（`provider-integrity.md`：PE/Authenticode/SHA-256/信任策略/自签证书/dev 策略/警告 UI）；
- 网格布局（Layout Engine → 卡片位置/实例）；
- 真实 `%LOCALAPPDATA%\CardKit\providers` 目录里的 manifest 安装/卸载工具。
