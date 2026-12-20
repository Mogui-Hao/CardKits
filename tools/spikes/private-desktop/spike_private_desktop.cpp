// SPDX-License-Identifier: MIT
// Spike 4: private desktop + Default desktop DACL deny DESKTOP_CREATEWINDOW + audit (EnumDesktopWindows)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <userenv.h>
#include <sddl.h>
#include <aclapi.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstdarg>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>

#ifndef DESKTOP_ALL_ACCESS
#define DESKTOP_ALL_ACCESS 0x000F01FF
#endif
static const wchar_t* kProfileName = L"cardkit.spike.desktop4";
static const wchar_t* kDesktopName = L"CardKitSpike4.Private";
static const wchar_t* kClassName = L"CardKitSpike4Class";
static const wchar_t* kPrivateTitle = L"CardKitSpike4Private";
static const wchar_t* kDefaultTitle = L"CardKitSpike4Default";

static void Log(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); fflush(stdout); }
static std::wstring ExePath() { wchar_t b[32768]; DWORD n = GetModuleFileNameW(nullptr, b, 32768); return std::wstring(b, n); }
static std::wstring DirName(const std::wstring& p) { size_t i = p.find_last_of(L"\\/"); return i == std::wstring::npos ? L"." : p.substr(0, i); }

static bool DesktopName(wchar_t* out, DWORD cch) {
    HDESK d = GetThreadDesktop(GetCurrentThreadId());
    if (!d) { Log("GetThreadDesktop failed err=%lu\n", GetLastError()); return false; }
    DWORD needed = 0;
    if (!GetUserObjectInformationW(d, UOI_NAME, out, cch * sizeof(wchar_t), &needed)) { Log("GetUserObjectInformation(UOI_NAME) failed err=%lu\n", GetLastError()); return false; }
    return true;
}

static HBRUSH gBrush = nullptr;
static LRESULT CALLBACK WinProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_ERASEBKGND) { HDC dc = (HDC)w; RECT rc{}; GetClientRect(h, &rc); FillRect(dc, &rc, gBrush ? gBrush : (HBRUSH)GetStockObject(BLACK_BRUSH)); return 1; }
    if (m == WM_PAINT) { PAINTSTRUCT ps{}; HDC dc = BeginPaint(h, &ps); RECT rc{}; GetClientRect(h, &rc); FillRect(dc, &rc, gBrush ? gBrush : (HBRUSH)GetStockObject(BLACK_BRUSH)); EndPaint(h, &ps); return 0; }
    return DefWindowProcW(h, m, w, l);
}

static HWND TryCreateMagentaWindow(const wchar_t* title) {
    HINSTANCE hi = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = WinProc; wc.hInstance = hi; wc.lpszClassName = kClassName;
    wc.hbrBackground = nullptr;
    if (!gBrush) gBrush = CreateSolidBrush(RGB(255, 0, 255));
    if (!RegisterClassExW(&wc)) { DWORD e = GetLastError(); if (e != ERROR_CLASS_ALREADY_EXISTS) Log("RegisterClassExW failed err=%lu\n", e); }
    SetLastError(0);
    HWND h = CreateWindowExW(0, kClassName, title, WS_POPUP | WS_VISIBLE, 200, 200, 320, 200, nullptr, nullptr, hi, nullptr);
    DWORD err = GetLastError();
    Log("CreateWindowExW(title=%ls) hwnd=%p last_error=%lu\n", title, (void*)h, err);
    if (h) {
        ShowWindow(h, SW_SHOWNOACTIVATE); UpdateWindow(h);
        Log("ShowWindow done; IsWindowVisible=%d\n", (int)IsWindowVisible(h));
        RECT rc{}; GetWindowRect(h, &rc); Log("window rect=(%ld,%ld)-(%ld,%ld)\n", rc.left, rc.top, rc.right, rc.bottom);
    }
    return h;
}

static int RunProvider(const wchar_t* phase) {
    Log("Provider[4]: phase=%ls pid=%lu\n", phase, GetCurrentProcessId());
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) { DWORD isAc = 0, ret = 0; if (GetTokenInformation(tok, TokenIsAppContainer, &isAc, sizeof(isAc), &ret)) Log("Provider[4]: TokenIsAppContainer=%lu\n", isAc); CloseHandle(tok); }
    wchar_t dn[256]{}; DesktopName(dn, 256); Log("Provider[4]: initial desktop=%ls\n", dn);

    if (wcscmp(phase, L"A") == 0) {
        HWND h = TryCreateMagentaWindow(kPrivateTitle);
        if (!h) return 1;
        Log("Provider[4][A]: private window created; sleeping 3500ms\n");
        Sleep(3500);
        DestroyWindow(h);
        Log("Provider[4][A]: destroyed; exit 0\n");
        return 0;
    }
    if (wcscmp(phase, L"B") == 0) {
        // Try to escape to the Default desktop from the private desktop.
        HDESK def = OpenDesktopW(L"Default", 0, FALSE, GENERIC_ALL);
        DWORD err = GetLastError();
        Log("Provider[4][B]: OpenDesktopW(Default, GENERIC_ALL) handle=%p err=%lu\n", (void*)def, err);
        if (!def) {
            def = OpenDesktopW(L"Default", 0, FALSE, DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE | DESKTOP_SWITCHDESKTOP | DESKTOP_HOOKCONTROL);
            err = GetLastError(); Log("Provider[4][B]: OpenDesktopW(Default, specific) handle=%p err=%lu\n", (void*)def, err);
        }
        if (def) {
            BOOL st = SetThreadDesktop(def);
            DWORD e2 = GetLastError();
            Log("Provider[4][B]: SetThreadDesktop(Default) returned=%d last_error=%lu\n", (int)st, e2);
        }
        wchar_t dn2[256]{}; DesktopName(dn2, 256); Log("Provider[4][B]: desktop after SetThreadDesktop attempt=%ls\n", dn2);
        HWND h = TryCreateMagentaWindow(kDefaultTitle);
        if (h) { Log("Provider[4][B]: window created on desktop=%ls; sleeping 2500ms\n", dn2); Sleep(2500); DestroyWindow(h); }
        else { Log("Provider[4][B]: CreateWindowExW failed (err stage above)\n"); }
        Log("Provider[4][B]: exit 0\n");
        return 0;
    }
    Log("Provider[4]: unknown phase\n"); return 2;
}

static bool GrantDesktopAccess(HDESK hDesk, PSID sid, DWORD mask) {
    PACL oldAcl = nullptr; PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD err = GetSecurityInfo(hDesk, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldAcl, nullptr, &sd);
    if (err != ERROR_SUCCESS) { Log("GrantDesktopAccess: GetSecurityInfo failed err=%lu\n", err); return false; }
    EXPLICIT_ACCESS_W ea{}; ea.grfAccessPermissions = mask; ea.grfAccessMode = GRANT_ACCESS; ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID; ea.Trustee.ptstrName = (LPWSTR)sid;
    PACL newAcl = nullptr; err = SetEntriesInAclW(1, &ea, oldAcl, &newAcl);
    if (err == ERROR_SUCCESS) err = SetSecurityInfo(hDesk, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, newAcl, nullptr);
    Log("GrantDesktopAccess(mask=0x%lX) err=%lu\n", (unsigned long)mask, err);
    if (newAcl) LocalFree(newAcl); if (sd) LocalFree(sd);
    return err == ERROR_SUCCESS;
}

struct DenyCtx { HDESK hDef; PACL oldDacl; PSECURITY_DESCRIPTOR sd; bool saved; };
static bool SetDefaultDesktopDeny(PSID sid, DenyCtx& ctx) {
    ctx = DenyCtx{}; ctx.hDef = OpenDesktopW(L"Default", 0, FALSE, READ_CONTROL | WRITE_DAC | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE);
    DWORD err = GetLastError(); Log("SetDefaultDesktopDeny: OpenDesktop(Default, WRITE_DAC) handle=%p err=%lu\n", (void*)ctx.hDef, err);
    if (!ctx.hDef) return false;
    err = GetSecurityInfo(ctx.hDef, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &ctx.oldDacl, nullptr, &ctx.sd);
    if (err != ERROR_SUCCESS) { Log("SetDefaultDesktopDeny: GetSecurityInfo err=%lu\n", err); return false; }
    EXPLICIT_ACCESS_W ea{}; ea.grfAccessPermissions = DESKTOP_CREATEWINDOW; ea.grfAccessMode = DENY_ACCESS; ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID; ea.Trustee.ptstrName = (LPWSTR)sid;
    PACL newAcl = nullptr; err = SetEntriesInAclW(1, &ea, ctx.oldDacl, &newAcl);
    if (err == ERROR_SUCCESS) err = SetSecurityInfo(ctx.hDef, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, newAcl, nullptr);
    Log("SetDefaultDesktopDeny: SetSecurityInfo(deny DESKTOP_CREATEWINDOW) err=%lu\n", err);
    if (newAcl) LocalFree(newAcl);
    ctx.saved = (err == ERROR_SUCCESS);
    return ctx.saved;
}
static void RestoreDefaultDesktop(DenyCtx& ctx) {
    if (!ctx.hDef) return;
    if (ctx.saved && ctx.oldDacl) { DWORD err = SetSecurityInfo(ctx.hDef, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, ctx.oldDacl, nullptr); Log("RestoreDefaultDesktop: SetSecurityInfo(old DACL) err=%lu\n", err); }
    if (ctx.sd) LocalFree(ctx.sd);
    CloseDesktop(ctx.hDef);
}

struct EnumCtx { const wchar_t* title; HWND found; DWORD pid; };
static BOOL CALLBACK EnumDesktopProc(HWND h, LPARAM lp) {
    EnumCtx* c = (EnumCtx*)lp; wchar_t buf[256]{}; GetWindowTextW(h, buf, 256);
    if (!wcscmp(buf, c->title)) { c->found = h; GetWindowThreadProcessId(h, &c->pid); return FALSE; }
    return TRUE;
}

struct Capture { int r = -1, g = -1, b = -1; };
static Capture CaptureRect(int x, int y, int w, int h, const std::wstring& bmpPath) {
    Capture out;
    HDC screen = GetDC(nullptr); HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi{}; bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = w; bmi.bmiHeader.biHeight = -h; bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr; HBITMAP bmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { Log("CaptureRect: CreateDIBSection failed\n"); DeleteDC(mem); ReleaseDC(nullptr, screen); return out; }
    HGDIOBJ old = SelectObject(mem, bmp);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, x, y, SRCCOPY | CAPTUREBLT);
    if (ok) {
        const unsigned char* p = (const unsigned char*)bits + ((size_t)(h / 2) * w + (w / 2)) * 4;
        out.b = p[0]; out.g = p[1]; out.r = p[2];
        Log("CaptureRect(%d,%d,%d,%d) center RGB=(%d,%d,%d) magenta=%d\n", x, y, w, h, out.r, out.g, out.b, (out.r > 200 && out.g < 60 && out.b > 200) ? 1 : 0);
        BITMAPFILEHEADER fh{}; fh.bfType = 0x4D42; fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER); fh.bfSize = fh.bfOffBits + (DWORD)(w * h * 4);
        BITMAPINFOHEADER ih = bmi.bmiHeader;
        HANDLE f = CreateFileW(bmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) { DWORD wr = 0; WriteFile(f, &fh, sizeof(fh), &wr, nullptr); WriteFile(f, &ih, sizeof(ih), &wr, nullptr); WriteFile(f, bits, (DWORD)(w * h * 4), &wr, nullptr); CloseHandle(f); }
    } else { Log("CaptureRect BitBlt failed err=%lu\n", GetLastError()); }
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); ReleaseDC(nullptr, screen);
    return out;
}

struct Launch { PROCESS_INFORMATION pi{}; HANDLE hLog = nullptr; };
static bool LaunchProvider(const std::wstring& exe, const std::wstring& dir, const std::wstring& desktopName, const std::wstring& logPath, const std::wstring& phase, PSID sid, Launch& out) {
    SECURITY_ATTRIBUTES saInherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE hLog = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &saInherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hLog == INVALID_HANDLE_VALUE) { Log("LaunchProvider: CreateFile log failed err=%lu\n", GetLastError()); return false; }
    SIZE_T attrSize = 0; InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<BYTE> buf(attrSize); LPPROC_THREAD_ATTRIBUTE_LIST attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize)) { Log("InitializeProcThreadAttributeList failed\n"); return false; }
    SECURITY_CAPABILITIES sc{}; sc.AppContainerSid = sid; sc.Capabilities = nullptr; sc.CapabilityCount = 0; sc.Reserved = 0;
    if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sc, sizeof(sc), nullptr, nullptr)) { Log("UpdateProcThreadAttribute failed\n"); return false; }
    STARTUPINFOEXW si{}; si.StartupInfo.cb = sizeof(si); si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = hLog; si.StartupInfo.hStdError = hLog; si.StartupInfo.hStdInput = nullptr;
    std::wstring desktopCopy = desktopName; si.StartupInfo.lpDesktop = &desktopCopy[0];
    si.lpAttributeList = attrs;
    std::wstring cmdline = L"\"" + exe + L"\" --provider " + phase;
    std::vector<wchar_t> cmdBuf(cmdline.begin(), cmdline.end()); cmdBuf.push_back(0);
    BOOL ok = CreateProcessW(exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, dir.c_str(), &si.StartupInfo, &out.pi);
    DWORD err = GetLastError(); Log("LaunchProvider(phase=%ls desktop=%ls) CreateProcess ok=%d err=%lu\n", phase.c_str(), desktopName.c_str(), (int)ok, err);
    if (!ok) { CloseHandle(hLog); return false; }
    DeleteProcThreadAttributeList(attrs);
    ResumeThread(out.pi.hThread);
    out.hLog = hLog;
    return true;
}

static int RunHost() {
    std::wstring exe = ExePath(), dir = DirName(exe);
    bool allOk = true;
    Log("Host[4]: exe=%ls\n", exe.c_str());
    HRESULT del = DeleteAppContainerProfile(kProfileName); Log("Host[4]: DeleteAppContainerProfile(pre) hr=0x%08X\n", (unsigned)del);
    PSID sid = nullptr; HRESULT hr = CreateAppContainerProfile(kProfileName, L"CardKit Spike Desktop", L"Spike 4: private desktop", nullptr, 0, &sid);
    if (FAILED(hr)) { Log("CreateAppContainerProfile failed hr=0x%08X\n", (unsigned)hr); return 1; }
    LPWSTR sidStr = nullptr; ConvertSidToStringSidW(sid, &sidStr); Log("Host[4]: SID=%ls\n", sidStr);
    std::wstring grantCmd = L"icacls \"" + dir + L"\" /grant \"*" + sidStr + L":(OI)(CI)RX\" /Q >NUL 2>&1";
    int irc = _wsystem(grantCmd.c_str()); Log("Host[4]: icacls grant RX rc=%d\n", irc);

    HDESK hDesk = CreateDesktopW(kDesktopName, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    DWORD derr = GetLastError(); Log("Host[4]: CreateDesktopW(%ls) handle=%p err=%lu\n", kDesktopName, (void*)hDesk, derr);
    if (!hDesk) { allOk = false; }
    if (hDesk) { if (!GrantDesktopAccess(hDesk, sid, DESKTOP_ALL_ACCESS)) allOk = false; }

    // Phase A: private desktop window, should be invisible on default desktop, enumerated via EnumDesktopWindows.
    Launch la{};
    if (LaunchProvider(exe, dir, kDesktopName, dir + L"\\providerA.log", L"A", sid, la)) {
        EnumCtx ec{kPrivateTitle, nullptr, 0}; EnumCtx ecFound{};
        for (int i = 0; i < 40 && !ec.found; ++i) { EnumDesktopWindows(hDesk, EnumDesktopProc, (LPARAM)&ec); if (!ec.found) Sleep(100); }
        Log("Host[4][A]: EnumDesktopWindows(private) title=%ls found=%p pid=%lu\n", kPrivateTitle, (void*)ec.found, (unsigned long)ec.pid);
        HWND defFind = FindWindowW(nullptr, kPrivateTitle);
        Log("Host[4][A]: FindWindowW(default desktop, %ls)=%p (expected NULL)\n", kPrivateTitle, (void*)defFind);
        Capture ca = CaptureRect(200, 200, 320, 200, dir + L"\\phaseA_default_desktop.bmp");
        Log("Host[4][A]: default desktop screenshot center magenta=%d (expected 0)\n", (ca.r > 200 && ca.g < 60 && ca.b > 200) ? 1 : 0);
        WaitForSingleObject(la.pi.hProcess, 8000); DWORD c = 999; GetExitCodeProcess(la.pi.hProcess, &c); Log("Host[4][A]: provider exit=%lu\n", (unsigned long)c);
        CloseHandle(la.pi.hThread); CloseHandle(la.pi.hProcess); CloseHandle(la.hLog);
        if (!ec.found || defFind || c != 0) allOk = false;
    } else allOk = false;

    // Phase B0: no DACL deny yet. AppContainer provider tries to escape to Default and create a window.
    if (LaunchProvider(exe, dir, kDesktopName, dir + L"\\providerB0.log", L"B", sid, la)) {
        HWND w = nullptr; for (int i = 0; i < 40 && !w; ++i) { w = FindWindowW(nullptr, kDefaultTitle); if (!w) Sleep(100); }
        Log("Host[4][B0 no DACL]: FindWindowW(default, %ls)=%p\n", kDefaultTitle, (void*)w);
        Capture cb0 = CaptureRect(200, 200, 320, 200, dir + L"\\phaseB0_default_desktop.bmp");
        Log("Host[4][B0 no DACL]: default desktop screenshot center magenta=%d\n", (cb0.r > 200 && cb0.g < 60 && cb0.b > 200) ? 1 : 0);
        WaitForSingleObject(la.pi.hProcess, 8000); DWORD c = 999; GetExitCodeProcess(la.pi.hProcess, &c); Log("Host[4][B0]: provider exit=%lu\n", (unsigned long)c);
        CloseHandle(la.pi.hThread); CloseHandle(la.pi.hProcess); CloseHandle(la.hLog);
    } else allOk = false;

    // Phase B1: set Default desktop deny DESKTOP_CREATEWINDOW for the AppContainer SID.
    DenyCtx deny{};
    bool denySet = SetDefaultDesktopDeny(sid, deny);
    if (LaunchProvider(exe, dir, kDesktopName, dir + L"\\providerB1.log", L"B", sid, la)) {
        HWND w = nullptr; for (int i = 0; i < 40 && !w; ++i) { w = FindWindowW(nullptr, kDefaultTitle); if (!w) Sleep(100); }
        Log("Host[4][B1 with DACL deny]: FindWindowW(default, %ls)=%p (expected NULL)\n", kDefaultTitle, (void*)w);
        Capture cb1 = CaptureRect(200, 200, 320, 200, dir + L"\\phaseB1_default_desktop.bmp");
        Log("Host[4][B1 with DACL deny]: default desktop screenshot center magenta=%d (expected 0)\n", (cb1.r > 200 && cb1.g < 60 && cb1.b > 200) ? 1 : 0);
        WaitForSingleObject(la.pi.hProcess, 8000); DWORD c = 999; GetExitCodeProcess(la.pi.hProcess, &c); Log("Host[4][B1]: provider exit=%lu\n", (unsigned long)c);
        CloseHandle(la.pi.hThread); CloseHandle(la.pi.hProcess); CloseHandle(la.hLog);
        if (w) allOk = false;
    } else allOk = false;
    RestoreDefaultDesktop(deny);

    if (hDesk) CloseDesktop(hDesk);
    HRESULT dp = DeleteAppContainerProfile(kProfileName); Log("Host[4]: DeleteAppContainerProfile(post) hr=0x%08X\n", (unsigned)dp);
    std::wstring revokeCmd = L"icacls \"" + dir + L"\" /remove:g \"*" + sidStr + L"\" /T /Q >NUL 2>&1";
    int rrc = _wsystem(revokeCmd.c_str()); Log("Host[4]: icacls revoke rc=%d\n", rrc);
    Log("Host[4]: denySet=%d\n", denySet ? 1 : 0);
    LocalFree(sidStr); if (sid) FreeSid(sid);
    Log("SPIKE4 RESULT: %s\n", allOk ? "PASS" : "CHECK-LOGS");
    return allOk ? 0 : 1;
}

int wmain(int argc, wchar_t** argv) {
    if (argc >= 3 && !wcscmp(argv[1], L"--provider")) return RunProvider(argv[2]);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = RunHost();
    CoUninitialize();
    return rc;
}
