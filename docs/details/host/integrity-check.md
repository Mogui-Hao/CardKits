<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 启动前完整性检查（MVP 步骤 8 核心）

> 实现：[host/integrity/integrity_check.h](../../../host/integrity/integrity_check.h)、[integrity_check.cpp](../../../host/integrity/integrity_check.cpp)；测试 [integrity_check_test.cpp](../../../host/integrity/tests/integrity_check_test.cpp)。对应 [provider-integrity.md](../host/provider-integrity.md)。

## 已实现

- `EvaluateIntegrity(file_path, trusted_hashes, require_signature, require_hash_match, effective_policy, card_type)`：
  - 文件可读检查（`ifstream`；失败 → `Blocking`）；
  - PE 头检查：MZ / e_lfanew / PE signature / Characteristics（必须 executable、拒绝 DLL）/ Subsystem CUI|GUI / SizeOfImage 非零 / 节表在文件范围内；
  - Authenticode：`WinVerifyTrust(WINTRUST_ACTION_GENERIC_VERIFY_V2)`，状态分类 Valid/Missing/Invalid/UntrustedRoot/Expired/Revoked/Unknown；
  - SHA-256：BCrypt CNG，输出小写 hex；`trusted_hashes` 匹配；`require_hash_match` 且空列表 → High；
  - Findings（kind/severity/message）与 decision `Allow/Warn/Block`。
- 策略：`strict` 有任何 finding → Block；`warn` High/Blocking → Block、Warning → Warn；`dev` 仅 Blocking（文件/PE）阻止，其余 Warn。
- `AuthorizeLaunch(report, prompt)`：Allow→true；Block→false；Warn 调用 prompt（无 prompt 默认拒绝）。`MessageBoxPrompt` 提供最小 Win32 消息框（MB_OKCANCEL | MB_DEFBUTTON2 取消为默认）。

## 测试（29 checks，0 failures）

- 未签名自测 exe（warn→Warn、dev→Warn、strict→Block）；
- SHA-256 格式/长度、hash match → Warn、hash mismatch → warn Block / dev Warn；`require_signature` 强制 → Block；`require_hash_match` 且空 hash → Block；
- 非 PE 文本文件 → dev 也 Block；缺失文件 → Block；
- 已签名 Python 可执行文件（D:\Python\Python313\python.exe，经 CMake Python_EXECUTABLE 注入宏，不硬编码）→ Signature Valid、无 findings、decision Allow；
- `AuthorizeLaunch` Allow/Warn(prompt yes/no)/Block；`SignatureStatusName`。

## 尚未完成 / 未接

- **未接入 StartProvider**：StartProvider 目前不调用 EvaluateIntegrity；也没有“检查到 CreateProcess 之间保持独占读句柄”（现有实现按路径两次打开）。
- **自签证书/根 CA 生成、签名工具链、EnableCertPaddingCheck 检查**尚未实现。
- **工程化 warning UI**：仅 `MessageBoxPrompt` 最小实现；尚无高风险“输入 card_type 才能继续”、仅本次继续不持久化/审计日志、结构化对话框、频率限制；`dev` 策略警告。
- 证书吊销在线检查（当前 `WTD_REVOKE_NONE`）；哈希/签名组合的完整 ADR-020 分层未全部覆盖（例如签名有效+哈希不匹配、过期等分支仅部分）。

## 接入 StartProvider（本轮续）

- `StartProviderFromManifestChecked(manifest, pipe, token, user_config, prompt, error, out_report)`：
  - 打开 `manifest.exe` 的 `CreateFileW(GENERIC_READ, FILE_SHARE_READ, ..., FILE_FLAG_SEQUENTIAL_SCAN)`（不共享写/删），**句柄保持到 `StartProvider` 返回（CreateProcessW 已返回）后才关闭**；
  - `ResolveTrustPolicy(user_config, manifest)` 得 effective policy → `EvaluateIntegrity(...)` → `AuthorizeLaunch(report, prompt)`：Allow 通过，Block/警告被拒则不启动；
  - `StartProviderFromManifest` 保持原签名，内部改为调用 Checked（无 prompt → Warn 默认拒绝）。既有测试改用 Checked 并显式传 prompt 验证“拒绝不启动 / 同意启动”。
- 测试：start-provider tests 增加 prompt=false 时 `denied == nullptr` 且 `prompt_called`、错误非空、随后 prompt=true 启动成功。
- `EnableCertPaddingCheckEnabled()`：读取 HKLM 两个 `EnableCertPaddingCheck` DWORD 并记录到 `IntegrityReport.cert_padding_check_enabled`。
- **注意**：start-provider 测试的 probe 是未签名 exe，所以走 Warn→prompt=true；AppContainer E2E 的 python-mini python.exe 有有效签名 → Allow（无 warnings）。

## MVP 收尾（第 25 轮）

### 失败分层最低覆盖（测试已加）

- 签名有效 + hash 不匹配 → `warn` 策略下 `Decision::Warn`（仅 Warning findings，不硬阻止）；
- 签名缺失 + hash 匹配 → `warn` 策略下 `Decision::Warn`；
- 签名缺失 + hash 不匹配 → `warn` 策略下 `Decision::Block`（`unsigned-hash-mismatch` High）；
- 测试附在 `cardkit_integrity_tests`（46 checks, 0 failures）。

### 工程化 warning UI 核心（`ConsoleWarningPrompt`）

- `ConsoleWarningPrompt(report, in, out, audit_path)`：输出每条 finding 的级别/消息、文件、card_type、policy；
  - 非高风险：要求输入 `y`/`yes` 才继续；默认取消（空输入/其他 = false）；
  - **高风险**（存在 severity=High finding，例如 dev 下 unsigned+hash mismatch）：必须输入完全匹配的 `card_type` 才继续；否则取消；
  - “仅本次继续”不写任何配置/manifest，不持久化；
  - 继续时调用 `AppendIntegrityAuditLog(report, L"continue_once", audit_path)` —— JSON line：time、decision、card_type、exe、policy、signature、sha256、findings；默认 `%LOCALAPPDATA%\CardKit\logs\integrity.log`。
- 测试覆盖：`n` 取消且无日志；`y` 继续并写日志；高风险错误 card_type 拒绝、正确 card_type 继续并写日志。
- 仍未做（V1）：完整对话框形态、频率限制（60s >3 次）、明确“信任此版本并更新 manifest”二次确认流程。

### 自签开发证书 + 最小签名工具链

- `tools/sign-dev-provider.ps1 -FilePath <exe>`：用 `New-SelfSignedCertificate -Type CodeSigningCert` 在 `Cert:\CurrentUser\My` 创建/复用开发者证书，`Export-Certificate`/`Import-Certificate` 到 `Cert:\CurrentUser\Root` 作为开发信任根，`Set-AuthenticodeSignature -HashAlgorithm SHA256` 签名目标 exe（先拷贝副本再签）；`-Cleanup` 删除 CurrentUser My/Root 中该主题证书。需要 PowerShell 7（`pwsh.exe`，Cert 盘可用）。
- 该脚本是开发工具，非入库证书/私钥；只用于让本机完整性 Allow 分支可实测。
- 测试：start-provider tests 复制 probe → 通过工具签名 → `EvaluateIntegrity` Signature Valid/Allow/findings empty → `StartProviderFromManifest` 无 prompt 也可启动（**37 checks, 0 failures**）。

- **V1 backlog**：`ConsoleWarningPrompt`（控制台）→ Win32 对话框（OverlayWindow 或独立对话框）；控制台提示仅 MVP（开发者从终端运行）可接受。
- 自签证书清理：`sign-dev-provider.ps1 -Cleanup` 删除 CurrentUser My/Root 中 `CN=CardKit Dev Code Signing` 证书；`start_provider_test` 的 signed-probe 测试结束时调用 Cleanup。
