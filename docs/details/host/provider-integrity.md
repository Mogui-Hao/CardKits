<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 启动前完整性检查与信任策略（Provider Integrity）

> 细节层，对应 [07-security.md](../../framework/07-security.md) §4、ADR-020，以及 [02-provider.md](../../framework/02-provider.md) §2/§7 的 `StartProvider(manifest)` 路径。

## 1. 范围与定位

`CreateProcess(provider.exe)` **之前**在 Host 中执行，与 AppContainer、私有桌面正交。目标是防“二进制被意外替换 / 恶意供应链 / 静默篡改”，**不是防本地提权的边界**；Host 自身完整性由系统（安装器签名、WDAC、启动链）保证，不在 CardKit 范围内。WDAC/AppLocker 属 V2/V3 企业部署加固项，不在代码里硬编码。

## 2. 检查流水线（严格按顺序）

```mermaid
flowchart TB
    A["0. 读 manifest：exe、trusted_hashes、require_signature、require_hash_match、trust_policy（建议）"] --> B
    B["1. 文件存在/可读：CreateFileW(GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING)；句柄保持到 CreateProcess 完成"] --> C
    C["2. PE 头检查：MZ / PE\\0\\0 / Subsystem / Characteristics / SizeOfImage 合法性"] --> D
    D["3. Authenticode：WinVerifyTrust + WINTRUST_ACTION_GENERIC_VERIFY_V2"] --> E
    E["4. SHA-256（BCrypt/CNG）对比 trusted_hashes"] --> F
    F["5. 有效 trust policy = 用户配置 > manifest.trust_policy 建议 > 默认 warn"] --> G
    G -->|"静默通过"| H["保留读句柄 → CreateProcess → 关闭句柄"]
    G -->|"需警告确认"| I["显示工程化警告 UI（默认取消）→ 继续才启动"]
    G -->|"硬阻止"| J["不启动；写审计日志/显示原因"]
```

### 2.1 第 1 步：文件存在/可读 + 独占读句柄

- 打开：`CreateFileW(exe, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)`；**不共享写/删**（`FILE_SHARE_READ` 之外不放开），使检查到 `CreateProcess` 完成期间其他进程不能写/删除该 exe。
- 句柄一直持有到 `CreateProcess` 返回后才关闭；PE 读取、哈希计算复用同一句柄（`SetFilePointerEx` 从头读取），保证检查对象与启动对象一致。
- 失败 → 硬阻止（启动必败；无需用户选择）。

### 2.2 第 2 步：PE 头基本检查

- 读取并验证：`IMAGE_DOS_HEADER.e_magic == IMAGE_DOS_SIGNATURE ('MZ')`；`e_lfanew` 在合理范围；`IMAGE_NT_HEADERS.Signature == IMAGE_NT_SIGNATURE ('PE\0\0')`；`OptionalHeader.Subsystem` 为合法值（CUI/GUI）；`FileHeader.Characteristics`：必须包含 `IMAGE_FILE_EXECUTABLE_IMAGE`，不得是 DLL（`IMAGE_FILE_DLL` 置位拒绝）；`OptionalHeader.SizeOfImage` 合法且非零、节表范围不越界、文件大小覆盖 headers 等。
- 失败 → 硬阻止（损坏/部分覆写/伪装成 exe 的 DLL 都不应启动）。

### 2.3 第 3 步：Authenticode 签名

- API：`WinVerifyTrust(nullptr, &WINTRUST_ACTION_GENERIC_VERIFY_V2, &WTD)`；`WINTRUST_FILE_INFO` 指向已打开文件路径；`dwUIChoice = WTD_UI_NONE`；按需设置 revocation 检查（`WTD_REVOKE_WHOLECHAIN` 或实现时确定）。
- 结果分类：有效（链可信且文件未篡改）；无签名；签名无效/摘要不符；证书过期；证书被吊销；不受信任根（MVP 的自签根需被 Host 信任，见 §4）；其他错误。
- **`EnableCertPaddingCheck`**：检查 `HKLM\SOFTWARE\Microsoft\Cryptography\Wintrust\Config` 与 `HKLM\SOFTWARE\WOW6432Node\Microsoft\Cryptography\Wintrust\Config` 下的 DWORD 值 `EnableCertPaddingCheck` 是否为 1；若缺失/为 0，记录警告（CVE-2013-3900：WinVerifyTrust 默认不校验签名后的附加内容）。Host 只检测并记录，不静默修改系统设置。
- 签名只证明“来自可信发布者且未被篡改”，不代表“这是我们批准的版本”——后者由 SHA-256 完成。

### 2.4 第 4 步：SHA-256 哈希

- CNG/BCrypt：`BCryptOpenAlgorithmProvider(BCRYPT_SHA256_ALGORITHM)` → `BCryptCreateHash` → 循环 `ReadFile` + `BCryptHashData` → `BCryptFinishHash`；输出 32 字节转小写 hex。
- `trusted_hashes` 为 manifest 中批准的 SHA-256 列表；`hash_matches = actual_hash ∈ trusted_hashes`。
- `trusted_hashes` 为空且 `require_hash_match == false` → 哈希状态 `NotProvided`（不当作不匹配）；`require_hash_match == true` 但列表为空 → 配置错误，按阻止处理。`require_hash_match == true` 时哈希不匹配是失败；`require_signature == true` 时签名缺失/无效是失败。

## 3. 信任策略与失败分层

### 3.1 生效策略

$$
\text{effective\_policy} = \operatorname{first\_defined}\big(\text{user\_config},\; \text{manifest.trust\_policy},\; \text{"warn"}\big)
$$

- 优先级：**用户配置 > manifest 的 `trust_policy` 建议 > 默认 `warn`**。
- `dev` **只能由用户本机显式设置**，manifest 自己不得声明 `dev`（manifest 写 `dev` 视为非法/降级为 `warn` 并告警）。
- 企业可通过注册表/WDAC 强制 `strict`，用户无权覆盖（V2/V3）。

| 模式 | 行为 | 阶段/适用 |
| --- | --- | --- |
| `strict` | 任何检查失败都硬阻止，用户无权覆盖 | V2 / 企业环境、系统内置、生产部署 |
| `warn`（默认） | 按失败类型分层：低风险警告、高风险硬阻止 | V1 默认；一般用户 |
| `dev` | 所有签名/哈希类检查失败都警告并允许继续，签名可选（文件不可读/PE 非法仍无法启动；企业策略强制禁止不可覆盖） | **MVP**开发者本机 |

### 3.2 失败类型 → 处理（`warn` 基准表；MVP `dev` 仅把可启动的检查降为警告）

| 失败类型 | 风险等级 | 处理 |
| --- | --- | --- |
| 文件不存在 / 不可读 | 无（启动必败） | **硬阻止**（任何模式都无法启动） |
| PE 头损坏 / 非合法 PE | 无（启动必败） | **硬阻止** |
| 签名有效 + 哈希匹配 manifest | 无 | **静默通过** |
| 签名有效 + 哈希不匹配 | 低（可能运维） | **警告** |
| 签名缺失/无效 + 哈希匹配 manifest | 中（开发版、过期） | **警告** |
| 签名缺失/无效 + 哈希不匹配 | **高** | **默认硬阻止**；需显式加白名单（不是确认对话框） |
| 证书被吊销 | 高（发布者明确意图） | **硬阻止**，用户无权覆盖 |
| 证书过期 | 中 | **警告** |
| 企业策略（WDAC/注册表）禁止 | — | **硬阻止**，用户无权覆盖 |
| 同 Provider 60 秒内拒绝/继续 > 3 次 | — | 暂停并提示“请检查配置” |

频率限制（同一 Provider）：

$$
\text{pause if } \#\{\text{deny/continue decisions in last }60\text{ s}\} > 3
$$

**覆盖规则**：“签名无效/缺失 + 哈希不匹配”的覆盖必须走**显式白名单**（把该哈希加入/更新 manifest 的“信任此版本”流程），不是普通确认对话框。

### 3.3 警告 UI 工程化（MVP 即做）

1. **内容具体**：失败原因、manifest 期望值、实际值（哈希/签名状态）、文件路径、可能原因；不写“未通过验证，是否继续？”这种用户看不懂的话。
2. **默认焦点在“取消”**，不在“继续”——按回车不会继续。
3. **“仅本次继续”不持久化**：下次启动仍警告；没有“永不再提示”按钮。要“不再提示”只能走“信任此版本并更新 manifest”，需二次确认（输入 Provider 名称或勾选复选框）。
4. **高风险场景的“继续”**需要输入卡片类型名才能继续（挡住习惯性点击）；高风险包括签名缺失/无效 + 哈希不匹配。
5. **审计日志**：任何一次“继续”都写日志：时间、Provider（card_type/exe/path）、失败类型、用户、签名状态、哈希期望/实际、决定（continue once / trust version / cancel）。
6. **结构化对话框数据**：`IntegrityFinding { kind, severity, message, expected, actual, filePath, signatureStatus, policy }`；UI 只从该结构渲染；按钮与默认焦点在逻辑层固定。

## 4. 证书与工具（MVP 自签名）

- **MVP**：Host 生成/信任自己的根 CA，Provider 用该 CA 签发的代码签名证书签名（`signtool sign /fd sha256` 或 `Set-AuthenticodeSignature`）。Host 把该根 CA 放入当前用户的信任根（或采用等价的显式信任链校验）；签名后的 exe 的 SHA-256 写入 manifest `trusted_hashes`。
- **V1**：换正式代码签名证书，只需换信任根；验证流水线不变。
- 签名与哈希都要更新：签名会改变 exe 字节，必须对签名后的文件计算 SHA-256。
- 证书/密钥管理：私钥只在构建/签名环境，不入库、不进 manifest。

## 5. 检查后仍必须做

1. 保持读句柄到 `CreateProcess` 返回后关闭；启动参数/路径使用规范化后的同一路径。
2. 启动后 pipe 握手：`GetNamedPipeClientProcessId` + `OpenProcessToken` + `TokenIsAppContainer` + `TokenAppContainerSid == manifest SID` + integrity level；不匹配立即断开。
3. Job Object `KILL_ON_JOB_CLOSE` 与限额继续生效。
4. 任何“继续”的审计日志落盘（建议 `%LOCALAPPDATA%\CardKit\logs\integrity.log`，JSON lines；细节可调整）。

## 6. TOCTOU 局限

- 用 `CreateFileW(..., FILE_SHARE_READ)` 保持句柄可以阻止其他人写/删该文件，**缩小**检查与启动之间的替换窗口，但 `CreateProcess` 以路径再次打开，仍存在理论窗口；不能把它宣传为强一致的防替换。
- 这不是防本地提权的边界：有管理员权限的攻击者可以绕过；Host 自身完整性由系统承担。
- 结论：defense-in-depth（AppContainer + Job Object + 私有桌面 + 完整性）而非单点万能。
