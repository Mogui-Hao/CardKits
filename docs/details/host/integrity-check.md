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
