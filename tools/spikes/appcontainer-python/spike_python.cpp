// SPDX-License-Identifier: MIT
// Spike 2 launcher: run a minimal Python runtime inside an unpackaged AppContainer.
// Build: g++ -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -municode -D_WIN32_WINNT=0x0A00 spike_python.cpp -o build/spike_python.exe -luserenv -ladvapi32 -luser32 -lole32 -luuid
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <userenv.h>
#include <sddl.h>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static const wchar_t* kProfileName = L"cardkit.spike.python";

static void Log(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); fflush(stdout);
}
static std::wstring ExePath() {
    wchar_t buf[32768]; DWORD n = GetModuleFileNameW(nullptr, buf, 32768); return std::wstring(buf, n);
}
static std::wstring DirName(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/"); return i == std::wstring::npos ? L"." : p.substr(0, i);
}
static std::wstring Join(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    wchar_t c = a[a.size() - 1];
    return (c == L'\\' || c == L'/') ? a + b : a + L"\\" + b;
}
static bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
    if (s.size() < suffix.size()) return false;
    return _wcsicmp(s.c_str() + s.size() - suffix.size(), suffix.c_str()) == 0;
}

// Minimal recursive directory delete for our own build/copy trees (no reparse points expected).
static void RemoveTree(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return;
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(Join(path, L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                RemoveTree(Join(path, fd.cFileName));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        RemoveDirectoryW(path.c_str());
    } else {
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path.c_str());
    }
}

static bool CopyFileTo(const std::wstring& src, const std::wstring& dst) {
    if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) { Log("CopyFile failed %lu -> %ls\n", GetLastError(), dst.c_str()); return false; }
    return true;
}
static bool CopyFileIfExists(const std::wstring& src, const std::wstring& dst) {
    DWORD a = GetFileAttributesW(src.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    return CopyFileTo(src, dst);
}
static bool CopyDirFiles(const std::wstring& srcDir, const std::wstring& dstDir) {
    CreateDirectoryW(dstDir.c_str(), nullptr);
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(Join(srcDir, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring s = Join(srcDir, fd.cFileName), d = Join(dstDir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!CopyDirFiles(s, d)) return false;
        } else {
            if (!CopyFileTo(s, d)) return false;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

static void PrintLastError(const char* what, DWORD err) { Log("%s failed err=%lu\n", what, err); }

// Build a minimal python-mini copy from the installed Python 3.13 distribution.
static bool BuildMiniPython(const std::wstring& fullPythonHome, const std::wstring& miniDir) {
    Log("BuildMiniPython: src=%ls dst=%ls\n", fullPythonHome.c_str(), miniDir.c_str());
    RemoveTree(miniDir);
    CreateDirectoryW(miniDir.c_str(), nullptr);
    CreateDirectoryW(Join(miniDir, L"Lib").c_str(), nullptr);
    CreateDirectoryW(Join(miniDir, L"Lib\\site-packages").c_str(), nullptr);
    for (const wchar_t* f : {L"python.exe", L"pythonw.exe", L"python3.dll", L"python313.dll", L"vcruntime140.dll", L"vcruntime140_1.dll"}) {
        if (!CopyFileIfExists(Join(fullPythonHome, f), Join(miniDir, f))) return false;
    }
    if (!CopyDirFiles(Join(fullPythonHome, L"DLLs"), Join(miniDir, L"DLLs"))) return false;
    // Copy stdlib except heavy/unneeded directories.
    CreateDirectoryW(Join(miniDir, L"Lib").c_str(), nullptr);
    const wchar_t* skip[] = {L"site-packages", L"test", L"idlelib", L"tkinter", L"ensurepip", L"venv", L"turtledemo", L"pydoc_data"};
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(Join(Join(fullPythonHome, L"Lib"), L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring name = fd.cFileName;
            bool skipped = false;
            for (auto s : skip) if (_wcsicmp(name.c_str(), s) == 0) skipped = true;
            if (skipped) continue;
            if (EndsWithNoCase(name, L"__pycache__")) continue;
            std::wstring s = Join(Join(fullPythonHome, L"Lib"), name), d = Join(Join(miniDir, L"Lib"), name);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (!CopyDirFiles(s, d)) { FindClose(h); return false; } }
            else { if (!CopyFileIfExists(s, d)) { FindClose(h); return false; } }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // Pillow only (no other site-packages needed for the spike).
    if (!CopyDirFiles(Join(fullPythonHome, L"Lib\\site-packages\\PIL"), Join(miniDir, L"Lib\\site-packages\\PIL"))) return false;
    Log("BuildMiniPython: done\n");
    return true;
}

int wmain(int argc, wchar_t** argv) {
    std::wstring pythonExe, scriptPath, outDir, fontPath;
    std::wstring fullPythonHome;   // provide via --full-python-home <dir>; no machine-specific default
    for (int i = 1; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--python") && i + 1 < argc) pythonExe = argv[++i];
        else if (!wcscmp(argv[i], L"--script") && i + 1 < argc) scriptPath = argv[++i];
        else if (!wcscmp(argv[i], L"--out") && i + 1 < argc) outDir = argv[++i];
        else if (!wcscmp(argv[i], L"--font") && i + 1 < argc) fontPath = argv[++i];
        else if (!wcscmp(argv[i], L"--full-python-home") && i + 1 < argc) fullPythonHome = argv[++i];
        else if (!wcscmp(argv[i], L"--prepare-mini") && i + 1 < argc) {
            return BuildMiniPython(fullPythonHome, argv[++i]) ? 0 : 1;
        }
    }
    if (fontPath.empty()) fontPath = L"C:\\Windows\\Fonts\\arial.ttf";
    std::wstring dir = DirName(ExePath());
    std::wstring logPath = Join(dir, L"python-provider.log");
    bool allOk = true;
    Log("Spike2 launcher: exeDir=%ls\n", dir.c_str());
    if (pythonExe.empty() || scriptPath.empty() || outDir.empty()) { Log("usage: --python <python.exe> --script <script.py> --out <dir> [--font <ttf>]\n"); return 2; }
    CreateDirectoryW(outDir.c_str(), nullptr);

    // 1. AppContainer profile
    HRESULT hr = DeleteAppContainerProfile(kProfileName);
    Log("DeleteAppContainerProfile(pre) hr=0x%08X\n", (unsigned)hr);
    PSID sid = nullptr;
    hr = CreateAppContainerProfile(kProfileName, L"CardKit Spike Python", L"Spike 2: Python runtime in AppContainer", nullptr, 0, &sid);
    if (FAILED(hr)) { Log("CreateAppContainerProfile FAILED hr=0x%08X\n", (unsigned)hr); return 1; }
    LPWSTR sidW = nullptr;
    if (!ConvertSidToStringSidW(sid, &sidW)) { Log("ConvertSidToStringSidW failed err=%lu\n", GetLastError()); return 1; }
    Log("AppContainer SID=%ls\n", sidW);
    std::wstring sidArg = L"*" + std::wstring(sidW);

    // 2. ACL grants: RX on launcher/build tree (contains python-mini + script), Modify on out dir.
    std::wstring grantRx = L"icacls \"" + dir + L"\" /grant \"" + sidArg + L":(OI)(CI)RX\" /T /Q >NUL 2>&1";
    int rc1 = _wsystem(grantRx.c_str());
    std::wstring grantM = L"icacls \"" + outDir + L"\" /grant \"" + sidArg + L":(OI)(CI)M\" /Q >NUL 2>&1";
    int rc2 = _wsystem(grantM.c_str());
    Log("icacls grant RX on build tree rc=%d; grant Modify on out rc=%d\n", rc1, rc2);
    if (rc1 != 0 || rc2 != 0) { allOk = false; }

    // 3. Environment for the child (inherited)
    SetEnvironmentVariableW(L"PYTHONDONTWRITEBYTECODE", L"1");
    SetEnvironmentVariableW(L"PYTHONNOUSERSITE", L"1");
    SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
    SetEnvironmentVariableW(L"PYTHONUTF8", L"1");
    SetEnvironmentVariableW(L"TEMP", outDir.c_str());
    SetEnvironmentVariableW(L"TMP", outDir.c_str());

    // 4. Handles / STARTUPINFOEX
    SECURITY_ATTRIBUTES saInherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE hLog = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &saInherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hLog == INVALID_HANDLE_VALUE) { Log("CreateFile log failed err=%lu\n", GetLastError()); return 1; }
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &saInherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<BYTE> attrBuf(attrSize);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize)) { Log("InitializeProcThreadAttributeList failed err=%lu\n", GetLastError()); return 1; }
    SECURITY_CAPABILITIES sc{};
    sc.AppContainerSid = sid; sc.Capabilities = nullptr; sc.CapabilityCount = 0; sc.Reserved = 0;
    if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sc, sizeof(sc), nullptr, nullptr)) { Log("UpdateProcThreadAttribute failed err=%lu\n", GetLastError()); return 1; }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = hNul;
    si.StartupInfo.hStdOutput = hLog;
    si.StartupInfo.hStdError = hLog;
    si.lpAttributeList = attrs;
    std::wstring cmdline = L"\"" + pythonExe + L"\" -X utf8 \"" + scriptPath + L"\" \"" + outDir + L"\" \"" + fontPath + L"\"";
    Log("CreateProcess cmdline: %ls\n", cmdline.c_str());
    std::vector<wchar_t> cmdBuf(cmdline.begin(), cmdline.end()); cmdBuf.push_back(0);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(pythonExe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
        CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, dir.c_str(), &si.StartupInfo, &pi);
    DWORD err = GetLastError();
    Log("CreateProcessW(AppContainer python) ok=%d err=%lu\n", (int)ok, err);
    if (!ok) { allOk = false; return 1; }
    DeleteProcThreadAttributeList(attrs);

    // Child token sanity check from Host side
    HANDLE tok = nullptr;
    if (OpenProcessToken(pi.hProcess, TOKEN_QUERY, &tok)) {
        DWORD isAc = 0, ret = 0;
        if (GetTokenInformation(tok, TokenIsAppContainer, &isAc, sizeof(isAc), &ret)) Log("Host sees child TokenIsAppContainer=%lu\n", isAc);
        CloseHandle(tok);
    } else { Log("OpenProcessToken(child) failed err=%lu\n", GetLastError()); }

    ResumeThread(pi.hThread);
    // Can the Host see a window that the AppContainer child creates? (window creation observation)
    HWND childWin = nullptr;
    for (int i = 0; i < 60 && !childWin; ++i) {
        childWin = FindWindowW(nullptr, L"CardKitSpike2Window");
        if (!childWin) Sleep(100);
    }
    if (childWin) {
        DWORD childPid = 0; GetWindowThreadProcessId(childWin, &childPid);
        Log("Host FindWindow(CardKitSpike2Window) FOUND hwnd=%p pid=%lu (child pid=%lu) visible=%d\n", (void*)childWin, (unsigned long)childPid, (unsigned long)pi.dwProcessId, (int)IsWindowVisible(childWin));
    } else {
        Log("Host FindWindow(CardKitSpike2Window) NOT FOUND within 6s\n");
    }
    DWORD wait = WaitForSingleObject(pi.hProcess, 45000);
    if (wait == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); Log("Child timed out; terminated\n"); }
    DWORD code = 999; GetExitCodeProcess(pi.hProcess, &code);
    Log("Child wait=%lu exitCode=%lu\n", (unsigned long)wait, (unsigned long)code);
    if (wait == WAIT_TIMEOUT || code != 0) allOk = false;

    std::wstring resPath = Join(outDir, L"result.json");
    std::wstring pngPath = Join(outDir, L"pillow.png");
    bool hasRes = GetFileAttributesW(resPath.c_str()) != INVALID_FILE_ATTRIBUTES;
    bool hasPng = GetFileAttributesW(pngPath.c_str()) != INVALID_FILE_ATTRIBUTES;
    Log("artifacts: result.json=%d pillow.png=%d\n", (int)hasRes, (int)hasPng);
    if (!hasRes || !hasPng) allOk = false;

    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); CloseHandle(hLog); if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    // 5. Cleanup: revoke ACLs, delete profile
    std::wstring revoke = L"icacls \"" + dir + L"\" /remove:g \"" + sidArg + L"\" /T /Q >NUL 2>&1";
    int rrc = _wsystem(revoke.c_str());
    Log("icacls revoke RX/Modify from build tree rc=%d\n", rrc);
    HRESULT del = DeleteAppContainerProfile(kProfileName);
    Log("DeleteAppContainerProfile(post) hr=0x%08X\n", (unsigned)del);

    LocalFree(sidW); if (sid) FreeSid(sid);
    Log("SPIKE2 LAUNCHER: %s\n", allOk ? "PASS" : "FAIL");
    return allOk ? 0 : 1;
}
