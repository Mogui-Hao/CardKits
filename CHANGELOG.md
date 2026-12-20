<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Changelog

All notable changes to CardKit are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.1.0] - 2026-12-20 — MVP

### Added
- Standalone `cardkit-host.exe` GUI entry (HostStartup + message loop + PollOnce + Stop; optional CLI).
- Manifest discovery/validation (`%LOCALAPPDATA%\CardKit\providers`), user trust policy config, AppContainer Provider launch (ACL, Job Object, pipe SDDL, CLI mapping).
- Pre-launch integrity checks (PE, Authenticode, SHA-256, trust policy), self-signed dev signing tool, card_type-confirmed warning prompt + integrity audit log.
- GridLayout + atomic LayoutSnapshot persistence (`%LOCALAPPDATA%\CardKit\layout.json`) + HostStartup restore and restart E2E.
- Python SDK `cardkit`: Pillow Canvas, ProviderRuntime, pybind11 native bridge, public enum constants EventType/HitKind/Cursor, explicit `__all__`.
- Python packaging: `sdk-python/pyproject.toml`, editable install `pip install -e sdk-python`, package-internal `_native` module + `_native.pyi` stubs, wheel `cardkits`.
- Tutorials (`docs/tutorials/`), API reference (`docs/api/python-sdk.md`), README quickstart and release instructions.
- Sample cards: Clock + Weather (tick / real mouse tap / temperature change).

### Changed
- Native module output moves to `sdk-python/cardkit/_native*.pyd`; Python code uses relative import.
- `StartProviderFromManifest` runs integrity checks; Warn uses default-deny unless `StartProviderFromManifestChecked` gets an approving prompt.

### Known limitations / V1 backlog
- Certificate revocation check disabled (`WTD_REVOKE_NONE`), expired-cert branch, full PKI; full GUI warning dialog / rate limit.
- Full wheel auto-build via scikit-build-core, PyPI publication; full C++ SDK ProviderRuntime/Canvas.
- Live card resize/drag UI; Host main remains a console-subsystem MVP with fixed grid window defaults.
- Docs tooling (pdoc/mkdocstrings) deferred per docs/api/python-sdk.md trigger conditions.

[0.1.0]: https://github.com/CardKit/cardkit/releases/tag/v0.1.0
