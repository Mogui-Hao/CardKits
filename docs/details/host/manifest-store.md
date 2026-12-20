<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Provider Manifest 发现（步骤 8 第一片，MVP）

> 实现：[host/store/manifest_store.h](../../../host/store/manifest_store.h)、[manifest_store.cpp](../../../host/store/manifest_store.cpp)；测试 [manifest_store_test.cpp](../../../host/store/tests/manifest_store_test.cpp)。对应框架 [02-provider.md](../../framework/02-provider.md) §7。

## 1. 范围（本轮只做发现/解析，不启动 Provider）

- `DefaultManifestDir()` = `%LOCALAPPDATA%\CardKit\providers`（通过 `GetEnvironmentVariableW(LOCALAPPDATA)`，不写死盘符/用户名）。
- `ManifestStore(dir).Scan(&warnings)`：扫描目录下 `*.json` 普通文件（忽略其他扩展名/子目录），逐个 `LoadManifest`；**无效文件跳过并写入 warnings**；返回按 `card_type` 排序的 manifest 列表。
- `LoadManifest(file, out, &error)`：自实现的小型 JSON 解析器（object/array/string/number/bool/null；**UTF-8 BOM 会被跳过**；不支持 `\uXXXX` 转义，非 ASCII 请直接写 UTF-8；重复 key 保留第一个；`strtod` 会接受 `NaN`/`Infinity`/`+1` 前缀，属 V1 收紧 backlog）。校验后填充 `Manifest`。
- **可选字段类型错误不再被吞**：`appcontainer_name` / `display_name` / `version` 若不是 string，`LoadManifest` 返回 false 并给出带字段名的错误。
- **重复 card_type**：`Scan` 先按 `(card_type, source filename)` 排序，保留文件名最小的那个，其余重复项写入 warnings（`duplicate card_type ... ignored`）并跳过。用户应手动解决冲突。V1 backlog：若两者都有 `version`，优先比较 version（大者胜），相同才按文件名。
- **目录不存在**：`Scan` 返回空 vector 且**不写 warning**（首次运行正常情况）。

## 2. 已解析字段

| Manifest 字段 | 类型/默认 | 说明 |
| --- | --- | --- |
| `card_type` | 必填非空 string | 发现主键；重复 card_type 目前未去重（Scan 按排序返回，V1 需冲突策略） |
| `exe` | 必填非空 string → wstring | 仅保存路径；**本模块不检查文件存在/签名/哈希，也不启动** |
| `args` | string[]，默认空 | 固定参数（`vector<wstring>`；StartProvider 追加 `--pipe-name/--connect-token`） |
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

- `cardkit_manifest_store_tests`：**63 checks，0 failures**（含用户配置测试与 args 解析）。
- 覆盖：临时目录扫描两个有效 manifest（weather 全字段 + clock 仅必填）；无效 JSON 跳过并 warning；`trust_policy=dev` manifest 被拒并 warning；非 `.json` 文件忽略；字段值/默认值/排序/来源文件；`LoadManifest` 缺失文件失败；`DefaultManifestDir()` 以 `CardKit\providers` 结尾；**UTF-8 BOM 接受**；**可选字段类型错误分别报错**；**重复 card_type 只保留文件名最小者并 warning**；**缺失目录返回空且无 warning**；**LOCALAPPDATA 未设时 DefaultManifestDir 为空**。
- 未覆盖/未做：真实 `%LOCALAPPDATA%` 目录端到端扫描；JSON 的 `NaN`/`Infinity`/`+1` 非标准语法收紧；`\uXXXX` 转义支持；用户配置目前只有 `trust_policy` 一个字段。

## 4. 用户配置与信任策略优先级（步骤 8 续）

- `DefaultUserConfigPath()` = `%LOCALAPPDATA%\CardKit\config.json`（`DefaultManifestDir().parent_path()/config.json`；无 LOCALAPPDATA 时为空）。
- `LoadUserConfig(file, out, error)`：文件不存在是正常状态（`has_trust_policy=false`，返回 true）；支持 UTF-8 BOM；目前仅解析可选 `"trust_policy"`：必须是字符串且为 `dev`/`warn`/`strict` 之一，否则返回 false + error。
- `ResolveTrustPolicy(user_config, manifest)`：**用户配置 > manifest 建议 > 默认 `warn`**；返回 `{policy, source}`，source ∈ `user-config` / `manifest` / `default`。`dev` 只能来自用户配置（manifest 声明 `dev` 已被 LoadManifest 拒绝）。`Manifest.trust_policy_specified` 区分 manifest 是否显式给出 trust_policy。
- 测试：`config-missing` 正常缺席；manifest 显式 warn/strict 优先级；无 manifest 建议 → 默认 warn/source default；用户 `dev` 覆盖 manifest（即便是 strict）→ source user-config；非法字符串/类型被拒；config 带 BOM 可加载。

## 5. 尚未实现（步骤 8 其余）

- `StartProvider`：AppContainer profile/ACL + `CreateProcess` + Job Object；manifest→启动参数（含 Python 脚本 `--pipe-name/--connect-token` 的映射）；
- 启动前完整性检查（`provider-integrity.md`：PE/Authenticode/SHA-256/信任策略/自签证书/警告 UI）——信任策略解析已就绪（本文件 §4），检查/UI 尚未实现；
- 网格布局（Layout Engine → 卡片位置/实例）；
- 真实 `%LOCALAPPDATA%\CardKit\providers` 目录里的 manifest 安装/卸载工具。
