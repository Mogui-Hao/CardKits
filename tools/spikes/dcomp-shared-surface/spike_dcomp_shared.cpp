// SPDX-License-Identifier: MIT
// Spike 3: DCompositionCreateSurfaceHandle + DuplicateHandle + CreateSurfaceFromHandle (zero-copy shared composition surface)
// Host creates a composition surface handle, duplicates it into an AppContainer Provider.
// Provider (no window) wraps it with its own DComp device (created with its DXGI device), BeginDraw -> render -> EndDraw.
// Host wraps the same handle on its DComp device and SetContent(surface) + Commit -> screenshot.
// Build (MinGW): g++ -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -D_WIN32_WINNT=0x0A00 spike_dcomp_shared.cpp -o build/spike_dcomp_shared.exe -ld3d11 -ldxgi -ldcomp -ldwmapi -luserenv -ladvapi32 -luser32 -lgdi32 -lole32 -luuid
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <userenv.h>
#include <sddl.h>
#include <dwmapi.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstdarg>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>

#ifndef COMPOSITIONOBJECT_ALL_ACCESS
#define COMPOSITIONOBJECT_ALL_ACCESS 0x0003
#endif

// MinGW's dcomp.h lacks __mingw_uuidof specializations for these interfaces; use the SDK IID values directly.
static const GUID kIID_IDCompositionSurface = {0xbb8a4953, 0x2c99, 0x4f5a, {0x96, 0xf5, 0x48, 0x19, 0x02, 0x7f, 0xa3, 0xac}};

static const UINT kW = 256;
static const UINT kH = 256;
static const wchar_t* kProfileName = L"cardkit.spike.dcomp3";
static const int kFrames = 3;
static const float kColors[kFrames][4] = {
    {0.10f, 0.20f, 0.30f, 1.0f},
    {0.20f, 0.80f, 0.20f, 1.0f},
    {0.80f, 0.20f, 0.20f, 1.0f},
};

static void Log(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); fflush(stdout);
}
static bool CheckHr(const char* what, HRESULT hr) {
    if (SUCCEEDED(hr)) { Log("[ok] %s hr=0x%08X\n", what, (unsigned)hr); return true; }
    Log("[FAIL] %s hr=0x%08X\n", what, (unsigned)hr); return false;
}
static std::wstring ExePath() { wchar_t b[32768]; DWORD n = GetModuleFileNameW(nullptr, b, 32768); return std::wstring(b, n); }
static std::wstring DirName(const std::wstring& p) { size_t i = p.find_last_of(L"\\/"); return i == std::wstring::npos ? L"." : p.substr(0, i); }
static LRESULT CALLBACK BasicWndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

struct Captured { int r = -1, g = -1, b = -1; bool saved = false; };
static Captured CaptureWindow(HWND hwnd, const std::wstring& bmpPath) {
    Captured out;
    RECT rc{}; GetWindowRect(hwnd, &rc); int w = rc.right - rc.left, h = rc.bottom - rc.top;
    HDC screen = GetDC(nullptr); HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi{}; bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = w; bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr; HBITMAP bmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { Log("CaptureWindow: CreateDIBSection failed err=%lu\n", GetLastError()); DeleteDC(mem); ReleaseDC(nullptr, screen); return out; }
    HGDIOBJ old = SelectObject(mem, bmp);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, rc.left, rc.top, SRCCOPY | CAPTUREBLT);
    DWORD err = GetLastError();
    Log("CaptureWindow rect=(%ld,%ld)-(%ld,%ld) BitBlt=%d err=%lu\n", rc.left, rc.top, rc.right, rc.bottom, (int)ok, err);
    if (ok) {
        const unsigned char* p = (const unsigned char*)bits + ((size_t)(h / 2) * w + (w / 2)) * 4;
        out.b = p[0]; out.g = p[1]; out.r = p[2];
        Log("CaptureWindow center pixel: R=%d G=%d B=%d\n", out.r, out.g, out.b);
        BITMAPFILEHEADER fh{}; fh.bfType = 0x4D42; fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER); fh.bfSize = fh.bfOffBits + (DWORD)(w * h * 4);
        BITMAPINFOHEADER ih = bmi.bmiHeader;
        HANDLE f = CreateFileW(bmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD wr = 0;
            bool good = WriteFile(f, &fh, sizeof(fh), &wr, nullptr) && WriteFile(f, &ih, sizeof(ih), &wr, nullptr) && WriteFile(f, bits, (DWORD)(w * h * 4), &wr, nullptr);
            CloseHandle(f); out.saved = good; Log("Screenshot saved=%d -> %ls\n", good ? 1 : 0, bmpPath.c_str());
        } else { Log("CreateFile screenshot failed err=%lu\n", GetLastError()); }
    }
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); ReleaseDC(nullptr, screen);
    return out;
}

static int RunProvider() {
    Log("Provider[3]: starting, pid=%lu\n", GetCurrentProcessId());
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) { DWORD isAc = 0, ret = 0; if (GetTokenInformation(tok, TokenIsAppContainer, &isAc, sizeof(isAc), &ret)) Log("Provider[3]: TokenIsAppContainer=%lu\n", isAc); CloseHandle(tok); }
    char line[256]{};
    if (!fgets(line, sizeof(line), stdin)) { Log("Provider[3]: failed to read handle line\n"); return 2; }
    unsigned long long surfVal = 0, readyVal = 0, doneVal = 0;
    if (sscanf(line, "%llX %llX %llX", &surfVal, &readyVal, &doneVal) != 3) { Log("Provider[3]: bad handle line: %s\n", line); return 3; }
    Log("Provider[3]: received surface handle=0x%llX readyEvent=0x%llX doneEvent=0x%llX\n", surfVal, readyVal, doneVal);
    HANDLE readyEvent = (HANDLE)(uintptr_t)readyVal, doneEvent = (HANDLE)(uintptr_t)doneVal;

    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr; D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (!CheckHr("Provider[3] D3D11CreateDevice(BGRA_SUPPORT)", hr)) return 4;
    Log("Provider[3]: feature level=0x%X\n", (unsigned)fl);
    IDXGIDevice* dxgiDev = nullptr;
    hr = dev->QueryInterface(IID_PPV_ARGS(&dxgiDev));
    if (!CheckHr("Provider[3] QI IDXGIDevice", hr)) return 5;

    // Test the review's "DCompositionCreateDevice(nullptr, ...)" claim, then use the proper DXGI-device form.
    IDCompositionDevice* nullDcomp = nullptr;
    HRESULT nullHr = DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&nullDcomp));
    Log("Provider[3]: DCompositionCreateDevice(nullptr) hr=0x%08X\n", (unsigned)nullHr);
    if (nullDcomp) { nullDcomp->Release(); nullDcomp = nullptr; }

    IDCompositionDevice* dcomp = nullptr;
    hr = DCompositionCreateDevice(dxgiDev, IID_PPV_ARGS(&dcomp));
    if (!CheckHr("Provider[3] DCompositionCreateDevice(own IDXGIDevice, no window)", hr)) return 6;

    IUnknown* surfUnk = nullptr;
    hr = dcomp->CreateSurfaceFromHandle((HANDLE)(uintptr_t)surfVal, &surfUnk);
    if (!CheckHr("Provider[3] IDCompositionDevice::CreateSurfaceFromHandle", hr)) return 7;
    IDCompositionSurface* surface = nullptr;
    hr = surfUnk->QueryInterface(kIID_IDCompositionSurface, (void**)&surface);
    if (!CheckHr("Provider[3] QI IDCompositionSurface", hr)) return 8;

    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Texture2D* staging = nullptr;
    D3D11_TEXTURE2D_DESC stageDesc{};
    bool allOk = true;

    for (int i = 0; i < kFrames; ++i) {
        POINT off{};
        IDXGISurface* upd = nullptr;
        hr = surface->BeginDraw(nullptr, IID_IDXGISurface, (void**)&upd, &off);
        Log("Provider[3]: frame %d BeginDraw(iid=IDXGISurface) hr=0x%08X offset=(%ld,%ld)\n", i, (unsigned)hr, off.x, off.y);
        if (FAILED(hr) || !upd) { allOk = false; break; }
        ID3D11Texture2D* tex = nullptr;
        hr = upd->QueryInterface(IID_PPV_ARGS(&tex));
        upd->Release();
        if (!CheckHr("Provider[3] QI update -> ID3D11Texture2D", hr)) { surface->SuspendDraw(); allOk = false; break; }

        D3D11_TEXTURE2D_DESC td{}; tex->GetDesc(&td);
        if (i == 0) Log("Provider[3]: BeginDraw update texture %ux%u format=%d usage=%d\n", td.Width, td.Height, (int)td.Format, (int)td.Usage);

        if (rtv) { rtv->Release(); rtv = nullptr; }
        D3D11_RENDER_TARGET_VIEW_DESC rd{}; rd.Format = td.Format; rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        hr = dev->CreateRenderTargetView(tex, &rd, &rtv);
        if (!CheckHr("Provider[3] CreateRenderTargetView(update tex)", hr)) { tex->Release(); surface->SuspendDraw(); allOk = false; break; }
        ctx->ClearRenderTargetView(rtv, kColors[i]);
        ctx->Flush();

        // Read back BEFORE EndDraw (item 6 of the spike request): copy the update texture to a staging texture and map it.
        if (!staging) {
            stageDesc = td; stageDesc.Usage = D3D11_USAGE_STAGING; stageDesc.BindFlags = 0; stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; stageDesc.MiscFlags = 0;
            hr = dev->CreateTexture2D(&stageDesc, nullptr, &staging);
            if (!CheckHr("Provider[3] CreateTexture2D(staging)", hr)) { allOk = false; }
        }
        if (staging && td.Width == stageDesc.Width && td.Height == stageDesc.Height && td.Format == stageDesc.Format) {
            ctx->CopyResource(staging, tex);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            hr = ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
            if (SUCCEEDED(hr)) {
                const unsigned char* p = (const unsigned char*)mapped.pData + (off.y + 128) * mapped.RowPitch + (off.x + 128) * 4;
                int b = p[0], g = p[1], r = p[2], a = p[3];
                int er = (int)(kColors[i][0] * 255.0f + 0.5f), eg = (int)(kColors[i][1] * 255.0f + 0.5f), eb = (int)(kColors[i][2] * 255.0f + 0.5f);
                bool match = std::abs(r - er) <= 3 && std::abs(g - eg) <= 3 && std::abs(b - eb) <= 3 && a == 255;
                Log("Provider[3]: frame %d readback at offset+128 BGRA=(%d,%d,%d,%d) expected RGB=(%d,%d,%d) match=%d\n", i, b, g, r, a, er, eg, eb, (int)match);
                if (!match) allOk = false;
                ctx->Unmap(staging, 0);
            } else { Log("Provider[3]: Map staging FAILED hr=0x%08X\n", (unsigned)hr); allOk = false; }
        } else if (staging) { Log("Provider[3]: update texture desc changed; staging not matching (%ux%u vs %ux%u)\n", td.Width, td.Height, stageDesc.Width, stageDesc.Height); }

        hr = surface->EndDraw();
        Log("Provider[3]: frame %d EndDraw hr=0x%08X\n", i, (unsigned)hr);
        if (FAILED(hr)) { allOk = false; }
        tex->Release();

        SetEvent(readyEvent);
        DWORD w = WaitForSingleObject(doneEvent, 20000);
        if (w != WAIT_OBJECT_0) { Log("Provider[3]: wait doneEvent FAILED ret=%lu\n", (unsigned long)w); allOk = false; break; }
    }

    Log("Provider[3]: done allOk=%d\n", allOk ? 1 : 0);
    return allOk ? 0 : 9;
}

static bool InitHostDComp(ID3D11Device* dev, HWND* outHwnd, IDCompositionDevice** outDcomp, IDCompositionTarget** outTarget, IDCompositionVisual** outRoot, IDCompositionVisual** outCard) {
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = BasicWndProc; wc.hInstance = hinst; wc.lpszClassName = L"CardKitSpikeDCompShared";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { Log("RegisterClassExW failed err=%lu\n", GetLastError()); return false; }
    HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, wc.lpszClassName, L"CardKit Spike 3", WS_POPUP, 120, 120, (int)kW, (int)kH, nullptr, nullptr, hinst, nullptr);
    if (!hwnd) { Log("CreateWindowExW failed err=%lu\n", GetLastError()); return false; }
    ShowWindow(hwnd, SW_SHOWNOACTIVATE); UpdateWindow(hwnd);
    IDXGIDevice* dxgiDev = nullptr; HRESULT hr = dev->QueryInterface(IID_PPV_ARGS(&dxgiDev)); if (!CheckHr("Host QI IDXGIDevice", hr)) return false;
    IDCompositionDevice* dcomp = nullptr; hr = DCompositionCreateDevice(dxgiDev, IID_PPV_ARGS(&dcomp)); dxgiDev->Release(); if (!CheckHr("Host DCompositionCreateDevice", hr)) return false;
    IDCompositionTarget* target = nullptr; hr = dcomp->CreateTargetForHwnd(hwnd, TRUE, &target); if (!CheckHr("Host CreateTargetForHwnd", hr)) return false;
    IDCompositionVisual* root = nullptr; hr = dcomp->CreateVisual(&root); if (!CheckHr("Host CreateVisual(root)", hr)) return false;
    hr = target->SetRoot(root); if (!CheckHr("Host target->SetRoot", hr)) return false;
    IDCompositionVisual* card = nullptr; hr = dcomp->CreateVisual(&card); if (!CheckHr("Host CreateVisual(card)", hr)) return false;
    hr = root->AddVisual(card, FALSE, nullptr); if (!CheckHr("Host root->AddVisual(card)", hr)) return false;
    hr = dcomp->Commit(); if (!CheckHr("Host dcomp->Commit(initial)", hr)) return false;
    *outHwnd = hwnd; *outDcomp = dcomp; *outTarget = target; *outRoot = root; *outCard = card; return true;
}

static int RunHost() {
    std::wstring exe = ExePath(), dir = DirName(exe);
    bool allOk = true;
    Log("Host[3]: exe=%ls\n", exe.c_str());
    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr; D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (!CheckHr("Host[3] D3D11CreateDevice", hr)) return 1;

    HANDLE hSurf = nullptr;
    hr = DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &hSurf);
    if (!CheckHr("Host[3] DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS)", hr)) return 1;
    Log("Host[3]: shared composition surface handle=%p\n", (void*)hSurf);

    // AppContainer profile
    HRESULT del = DeleteAppContainerProfile(kProfileName); Log("Host[3]: DeleteAppContainerProfile(pre) hr=0x%08X\n", (unsigned)del);
    PSID sid = nullptr; hr = CreateAppContainerProfile(kProfileName, L"CardKit Spike DComp Shared", L"Spike 3: shared composition surface", nullptr, 0, &sid);
    if (!CheckHr("CreateAppContainerProfile", hr)) return 1;
    LPWSTR sidStr = nullptr; if (!ConvertSidToStringSidW(sid, &sidStr)) { Log("ConvertSidToStringSidW failed err=%lu\n", GetLastError()); return 1; }
    Log("Host[3]: AppContainer SID=%ls\n", sidStr);
    std::wstring grantCmd = L"icacls \"" + dir + L"\" /grant \"*" + sidStr + L":(OI)(CI)RX\" /Q >NUL 2>&1";
    int irc = _wsystem(grantCmd.c_str()); Log("Host[3]: icacls grant RX on build dir rc=%d\n", irc); if (irc != 0) allOk = false;

    SECURITY_ATTRIBUTES saInherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE inRead = nullptr, inWrite = nullptr; if (!CreatePipe(&inRead, &inWrite, &saInherit, 0)) { Log("CreatePipe failed\n"); return 1; }
    SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
    HANDLE readyEvent = CreateEventW(&saInherit, FALSE, FALSE, nullptr);
    HANDLE doneEvent = CreateEventW(&saInherit, FALSE, FALSE, nullptr);
    HANDLE hLog = CreateFileW((dir + L"\\provider.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &saInherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &saInherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hLog == INVALID_HANDLE_VALUE || !readyEvent || !doneEvent) { Log("handle setup failed err=%lu\n", GetLastError()); return 1; }
    Log("Host[3]: inherited event handles ready=%p done=%p\n", (void*)readyEvent, (void*)doneEvent);

    SIZE_T attrSize = 0; InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<BYTE> attrBuf(attrSize); LPPROC_THREAD_ATTRIBUTE_LIST attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize)) { Log("InitializeProcThreadAttributeList failed err=%lu\n", GetLastError()); return 1; }
    SECURITY_CAPABILITIES sc{}; sc.AppContainerSid = sid; sc.Capabilities = nullptr; sc.CapabilityCount = 0; sc.Reserved = 0;
    if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sc, sizeof(sc), nullptr, nullptr)) { Log("UpdateProcThreadAttribute failed err=%lu\n", GetLastError()); return 1; }
    STARTUPINFOEXW si{}; si.StartupInfo.cb = sizeof(si); si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = inRead; si.StartupInfo.hStdOutput = hLog; si.StartupInfo.hStdError = hLog; si.lpAttributeList = attrs;
    std::wstring cmdline = L"\"" + exe + L"\" --provider";
    std::vector<wchar_t> cmdBuf(cmdline.begin(), cmdline.end()); cmdBuf.push_back(0);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, dir.c_str(), &si.StartupInfo, &pi);
    DWORD err = GetLastError(); Log("Host[3]: CreateProcessW(AppContainer, suspended) ok=%d err=%lu\n", (int)ok, err);
    if (!ok) { allOk = false; return 1; }
    DeleteProcThreadAttributeList(attrs);

    HANDLE remote = nullptr;
    ok = DuplicateHandle(GetCurrentProcess(), hSurf, pi.hProcess, &remote, 0, FALSE, DUPLICATE_SAME_ACCESS);
    err = GetLastError(); Log("Host[3]: DuplicateHandle(shared composition surface -> provider) ok=%d remote=%p err=%lu\n", (int)ok, (void*)remote, err);
    if (!ok) { allOk = false; TerminateProcess(pi.hProcess, 1); return 1; }
    char msg[128]; int n = snprintf(msg, sizeof(msg), "%llX %llX %llX\n", (unsigned long long)(uintptr_t)remote, (unsigned long long)(uintptr_t)readyEvent, (unsigned long long)(uintptr_t)doneEvent);
    DWORD written = 0; ok = WriteFile(inWrite, msg, (DWORD)n, &written, nullptr); Log("Host[3]: sent handles to provider over pipe ok=%d bytes=%lu\n", (int)ok, written);
    CloseHandle(inWrite); CloseHandle(inRead); CloseHandle(hNul);
    ResumeThread(pi.hThread);

    HWND hwnd = nullptr; IDCompositionDevice* dcomp = nullptr; IDCompositionTarget* target = nullptr; IDCompositionVisual* root = nullptr; IDCompositionVisual* card = nullptr;
    if (!InitHostDComp(dev, &hwnd, &dcomp, &target, &root, &card)) { allOk = false; }

    // Host wraps the same shared composition surface.
    IUnknown* hostSurfUnk = nullptr;
    hr = dcomp->CreateSurfaceFromHandle(hSurf, &hostSurfUnk);
    if (!CheckHr("Host[3] IDCompositionDevice::CreateSurfaceFromHandle", hr)) allOk = false;
    IDCompositionSurface* hostSurface = nullptr;
    if (hostSurfUnk) { hr = hostSurfUnk->QueryInterface(kIID_IDCompositionSurface, (void**)&hostSurface); CheckHr("Host[3] QI host IDCompositionSurface", hr); }

    for (int i = 0; i < kFrames && allOk; ++i) {
        DWORD w = WaitForSingleObject(readyEvent, 25000);
        if (w != WAIT_OBJECT_0) { Log("Host[3]: wait readyEvent frame %d FAILED ret=%lu\n", i, (unsigned long)w); allOk = false; break; }
        LARGE_INTEGER t0, t1, freq; QueryPerformanceCounter(&t0);
        hr = card->SetContent(hostSurface);
        HRESULT hc = dcomp->Commit();
        QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&freq);
        double commitUs = (double)(t1.QuadPart - t0.QuadPart) * 1e6 / (double)freq.QuadPart;
        Log("Host[3]: frame %d ready -> SetContent hr=0x%08X, Commit hr=0x%08X, immediate commit path %.1f us\n", i, (unsigned)hr, (unsigned)hc, commitUs);
        if (FAILED(hr) || FAILED(hc)) { allOk = false; SetEvent(doneEvent); break; }
        HRESULT df = DwmFlush(); Log("Host[3]: frame %d DwmFlush hr=0x%08X\n", i, (unsigned)df);
        Sleep(150);
        MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Captured cap = CaptureWindow(hwnd, dir + L"\\spike_dcomp_shared_screenshot.bmp");
        int er = (int)(kColors[i][0] * 255.0f + 0.5f), eg = (int)(kColors[i][1] * 255.0f + 0.5f), eb = (int)(kColors[i][2] * 255.0f + 0.5f);
        bool match = std::abs(cap.r - er) <= 10 && std::abs(cap.g - eg) <= 10 && std::abs(cap.b - eb) <= 10;
        Log("Host[3]: frame %d screenshot center RGB=(%d,%d,%d) expected=(%d,%d,%d) match=%d\n", i, cap.r, cap.g, cap.b, er, eg, eb, (int)match);
        if (!match) allOk = false;
        SetEvent(doneEvent);
    }

    DWORD wait = WaitForSingleObject(pi.hProcess, 8000);
    Log("Host[3]: WaitForSingleObject(provider) = %lu\n", (unsigned long)wait);
    if (wait == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); allOk = false; }
    DWORD code = 999; GetExitCodeProcess(pi.hProcess, &code); Log("Host[3]: provider exit code=%lu\n", (unsigned long)code);
    if (wait == WAIT_TIMEOUT || code != 0) allOk = false;

    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); CloseHandle(hLog); CloseHandle(readyEvent); CloseHandle(doneEvent);
    if (hostSurface) hostSurface->Release(); if (hostSurfUnk) hostSurfUnk->Release();
    if (root) root->Release(); if (card) card->Release(); if (target) target->Release(); if (dcomp) dcomp->Release();
    if (hwnd) DestroyWindow(hwnd);
    if (hSurf) CloseHandle(hSurf);
    if (ctx) ctx->Release(); if (dev) dev->Release();

    HRESULT d = DeleteAppContainerProfile(kProfileName); Log("Host[3]: DeleteAppContainerProfile(post) hr=0x%08X\n", (unsigned)d);
    std::wstring revokeCmd = L"icacls \"" + dir + L"\" /remove:g \"*" + sidStr + L"\" /T /Q >NUL 2>&1";
    int rrc = _wsystem(revokeCmd.c_str()); Log("Host[3]: icacls revoke rc=%d\n", rrc);
    LocalFree(sidStr); if (sid) FreeSid(sid);
    Log("SPIKE3 RESULT: %s\n", allOk ? "PASS" : "FAIL");
    return allOk ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc >= 2 && strcmp(argv[1], "--provider") == 0) return RunProvider();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = RunHost();
    CoUninitialize();
    return rc;
}
