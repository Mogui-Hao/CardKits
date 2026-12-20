// SPDX-License-Identifier: Apache-2.0
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdlib>
#include <cstdio>

int wmain(int argc, wchar_t** argv) {
  DWORD sleep_ms = 100;
  for (int i = 1; i < argc; ++i) {
    if (wcscmp(argv[i], L"--sleep-ms") == 0 && i + 1 < argc) sleep_ms = static_cast<DWORD>(_wtoi(argv[++i]));
  }
  Sleep(sleep_ms);
  return 0;
}
