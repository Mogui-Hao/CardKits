// SPDX-License-Identifier: MIT
// Spike 1: AppContainer + D3D11 shared texture (Host-created, NTHANDLE + KEYEDMUTEX) + DComp
// Build (MinGW): g++ -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -D_WIN32_WINNT=0x0A00 spike_d3d11.cpp -o build/spike_d3d11.exe -ld3d11 -ldxgi -ldcomp -ldwmapi -luserenv -ladvapi32 -luser32 -lgdi32 -lole32 -luuid
// Mode: no args = Host; "--provider" = child provider, reads shared NT handle (hex) from stdin.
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

static const UINT kW = 256;
static const UINT kH = 256;
static const wchar_t* kProfileName = L"cardkit.spike.d3d11";
static const int kFrames = 3;
static const float kColors[kFrames][4] = {
    {0.10f, 0.20f, 0.30f, 1.0f},
    {0.20f, 0.80f, 0.20f, 1.0f},
    {0.80f, 0.20f, 0.20f, 1.0f},
};

static void Log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
}

static bool CheckHr(const char* what, HRESULT hr) {
    if (SUCCEEDED(hr)) { Log("[ok] %s hr=0x%08X\n", what, (unsigned)hr); return true; }
    Log("[FAIL] %s hr=0x%08X\n", what, (unsigned)hr);
    return false;
}

static std::wstring ExePath() {
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    return std::wstring(buf, n);
}
static std::wstring DirName(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? L"." : p.substr(0, i);
}

static LRESULT CALLBACK BasicWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    return DefWindowProcW(h, m, w, l);
}

struct Captured {
    int r = -1, g = -1, b = -1;
    bool saved = false;
};

static Captured CaptureWindow(HWND hwnd, const std::wstring& bmpPath) {
    Captured out;
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) { Log("GetWindowRect failed err=%lu\n", GetLastError()); return out; }
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { Log("CreateDIBSection failed err=%lu\n", GetLastError()); DeleteDC(mem); ReleaseDC(nullptr, screen); return out; }
    HGDIOBJ old = SelectObject(mem, bmp);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, rc.left, rc.top, SRCCOPY | CAPTUREBLT);
    DWORD err = GetLastError();
    Log("CaptureWindow rect=(%ld,%ld)-(%ld,%ld) BitBlt=%d err=%lu\n", rc.left, rc.top, rc.right, rc.bottom, (int)ok, err);
    if (ok) {
        const unsigned char* p = (const unsigned char*)bits + ((size_t)(h / 2) * w + (w / 2)) * 4;
        out.b = p[0]; out.g = p[1]; out.r = p[2];
        Log("CaptureWindow center pixel: R=%d G=%d B=%d\n", out.r, out.g, out.b);
        // save BMP (top-down 32bpp)
        BITMAPFILEHEADER fh{};
        fh.bfType = 0x4D42;
        fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        fh.bfSize = fh.bfOffBits + (DWORD)(w * h * 4);
        BITMAPINFOHEADER ih = bmi.bmiHeader;
        HANDLE f = CreateFileW(bmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD wr = 0;
            bool good = WriteFile(f, &fh, sizeof(fh), &wr, nullptr) && WriteFile(f, &ih, sizeof(ih), &wr, nullptr) && WriteFile(f, bits, (DWORD)(w * h * 4), &wr, nullptr);
            CloseHandle(f);
            out.saved = good;
            Log("Screenshot saved=%d -> %ls\n", good ? 1 : 0, bmpPath.c_str());
        } else {
            Log("CreateFile screenshot failed err=%lu\n", GetLastError());
        }
    }
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return out;
}

static int RunProvider() {
    Log("Provider: AppContainer child starting, pid=%lu\n", GetCurrentProcessId());
    // Confirm token is AppContainer
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        DWORD isAc = 0, ret = 0;
        if (GetTokenInformation(tok, TokenIsAppContainer, &isAc, sizeof(isAc), &ret)) Log("Provider: TokenIsAppContainer=%lu\n", isAc);
        CloseHandle(tok);
    }
    // Read the shared NT handle value (hex) sent by Host over stdin pipe (simulates SurfaceAllocated control message)
    char line[128]{};
    if (!fgets(line, sizeof(line), stdin)) { Log("Provider: failed to read handle line from stdin\n"); return 2; }
    unsigned long long hval = _strtoui64(line, nullptr, 16);
    Log("Provider: received shared handle value=0x%llX\n", hval);
    if (!hval) return 3;

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (!CheckHr("Provider D3D11CreateDevice", hr)) return 4;
    Log("Provider: feature level=0x%X\n", (unsigned)fl);

    ID3D11Device1* dev1 = nullptr;
    hr = dev->QueryInterface(IID_PPV_ARGS(&dev1));
    if (!CheckHr("Provider QI ID3D11Device1", hr)) return 5;

    ID3D11Texture2D* tex = nullptr;
    hr = dev1->OpenSharedResource1((HANDLE)(uintptr_t)hval, IID_PPV_ARGS(&tex));
    if (!CheckHr("Provider OpenSharedResource1", hr)) return 6;

    D3D11_TEXTURE2D_DESC td{};
    tex->GetDesc(&td);
    Log("Provider: opened texture %ux%u format=%d misc=0x%X\n", td.Width, td.Height, (int)td.Format, td.MiscFlags);

    IDXGIKeyedMutex* km = nullptr;
    hr = tex->QueryInterface(IID_PPV_ARGS(&km));
    if (!CheckHr("Provider QI IDXGIKeyedMutex", hr)) return 7;

    ID3D11RenderTargetView* rtv = nullptr;
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    rd.Format = td.Format;
    rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    hr = dev->CreateRenderTargetView(tex, &rd, &rtv);
    if (!CheckHr("Provider CreateRenderTargetView", hr)) return 8;

    for (int i = 0; i < kFrames; ++i) {
        hr = km->AcquireSync(0, 15000);
        if (hr != S_OK) { Log("Provider: AcquireSync(0) frame %d -> hr=0x%08X\n", i, (unsigned)hr); break; }
        ctx->ClearRenderTargetView(rtv, kColors[i]);
        ctx->Flush();
        hr = km->ReleaseSync(1);
        Log("Provider: frame %d rendered and ReleaseSync(1) -> hr=0x%08X\n", i, (unsigned)hr);
        if (i == kFrames - 1) {
            Sleep(3000); // keep the final frame stable while Host captures the DComp window
        }
    }
    Log("Provider: done\n");
    return 0;
}

static bool InitDCompAndWindow(ID3D11Device* dev, HWND* outHwnd, IDCompositionDevice** outDcomp,
                               IDCompositionTarget** outTarget, IDCompositionVisual** outRoot, IDCompositionVisual** outCard) {
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = BasicWndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = L"CardKitSpikeD3D11";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { Log("RegisterClassExW failed err=%lu\n", GetLastError()); return false; }
    HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        wc.lpszClassName, L"CardKit Spike D3D11", WS_POPUP,
        120, 120, (int)kW, (int)kW, nullptr, nullptr, hinst, nullptr);
    if (!hwnd) { Log("CreateWindowExW failed err=%lu\n", GetLastError()); return false; }
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd);

    IDXGIDevice* dxgiDev = nullptr;
    HRESULT hr = dev->QueryInterface(IID_PPV_ARGS(&dxgiDev));
    if (!CheckHr("QI IDXGIDevice", hr)) return false;
    IDCompositionDevice* dcomp = nullptr;
    hr = DCompositionCreateDevice(dxgiDev, IID_PPV_ARGS(&dcomp));
    dxgiDev->Release();
    if (!CheckHr("DCompositionCreateDevice", hr)) return false;

    IDCompositionTarget* target = nullptr;
    hr = dcomp->CreateTargetForHwnd(hwnd, TRUE, &target);
    if (!CheckHr("CreateTargetForHwnd", hr)) return false;
    IDCompositionVisual* root = nullptr;
    hr = dcomp->CreateVisual(&root);
    if (!CheckHr("CreateVisual(root)", hr)) return false;
    hr = target->SetRoot(root);
    if (!CheckHr("target->SetRoot", hr)) return false;
    IDCompositionVisual* card = nullptr;
    hr = dcomp->CreateVisual(&card);
    if (!CheckHr("CreateVisual(card)", hr)) return false;
    hr = root->AddVisual(card, FALSE, nullptr);
    if (!CheckHr("root->AddVisual(card)", hr)) return false;
    hr = dcomp->Commit();
    if (!CheckHr("dcomp->Commit (initial)", hr)) return false;

    *outHwnd = hwnd; *outDcomp = dcomp; *outTarget = target; *outRoot = root; *outCard = card;
    return true;
}

static int RunHost() {
    std::wstring exe = ExePath();
    std::wstring dir = DirName(exe);
    bool allOk = true;
    Log("Host: exe=%ls\n", exe.c_str());
    Log("Host: session=%lu desktop=%ls\n", (unsigned long)GetCurrentProcessId(), L"");

    // 1. D3D11 device + Host-created shared texture
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (!CheckHr("Host D3D11CreateDevice", hr)) return 1;
    Log("Host: feature level=0x%X\n", (unsigned)fl);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = kW; desc.Height = kH; desc.MipLevels = 1; desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ID3D11Texture2D* sharedTex = nullptr;
    hr = dev->CreateTexture2D(&desc, nullptr, &sharedTex);
    if (!CheckHr("Host CreateTexture2D(SHARED_NTHANDLE|KEYEDMUTEX)", hr)) return 1;
    IDXGIKeyedMutex* hostKm = nullptr;
    hr = sharedTex->QueryInterface(IID_PPV_ARGS(&hostKm));
    if (!CheckHr("Host QI IDXGIKeyedMutex", hr)) return 1;
    IDXGIResource1* res1 = nullptr;
    hr = sharedTex->QueryInterface(IID_PPV_ARGS(&res1));
    if (!CheckHr("Host QI IDXGIResource1", hr)) return 1;
    HANDLE sharedNt = nullptr;
    hr = res1->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &sharedNt);
    if (!CheckHr("Host IDXGIResource1::CreateSharedHandle", hr)) return 1;
    Log("Host: shared NT handle=%p\n", sharedNt);

    // staging texture for readback
    D3D11_TEXTURE2D_DESC sd = desc;
    sd.MiscFlags = 0; sd.BindFlags = 0; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    hr = dev->CreateTexture2D(&sd, nullptr, &staging);
    if (!CheckHr("Host CreateTexture2D(staging)", hr)) return 1;

    // DComp content texture: local (non-shared, no keyed mutex) copy target for the workaround test.
    D3D11_TEXTURE2D_DESC dd = desc;
    dd.MiscFlags = 0;
    ID3D11Texture2D* dcompTex = nullptr;
    hr = dev->CreateTexture2D(&dd, nullptr, &dcompTex);
    if (!CheckHr("Host CreateTexture2D(dcomp local)", hr)) return 1;

    // 2. AppContainer profile
    HRESULT del = DeleteAppContainerProfile(kProfileName);
    Log("Host: DeleteAppContainerProfile(pre) hr=0x%08X\n", (unsigned)del);
    PSID sid = nullptr;
    hr = CreateAppContainerProfile(kProfileName, L"CardKit Spike D3D11", L"Spike 1: D3D11 shared texture", nullptr, 0, &sid);
    if (!CheckHr("CreateAppContainerProfile", hr)) return 1;
    LPWSTR sidStr = nullptr;
    if (!ConvertSidToStringSidW(sid, &sidStr)) { Log("ConvertSidToStringSidW failed err=%lu\n", GetLastError()); return 1; }
    Log("Host: AppContainer SID=%ls\n", sidStr);

    // 3. Grant the AppContainer SID RX on the build directory (exe + any DLLs)
    std::wstring grantCmd = L"icacls \"" + dir + L"\" /grant \"*" + sidStr + L":(OI)(CI)RX\" /Q >NUL 2>&1";
    int irc = _wsystem(grantCmd.c_str());
    Log("Host: icacls grant RX on build dir rc=%d\n", irc);
    if (irc != 0) allOk = false;

    // 4. Create pipes/handles and STARTUPINFOEX
    SECURITY_ATTRIBUTES saInherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE inRead = nullptr, inWrite = nullptr;
    if (!CreatePipe(&inRead, &inWrite, &saInherit, 0)) { Log("CreatePipe failed err=%lu\n", GetLastError()); return 1; }
    SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
    HANDLE hLog = CreateFileW((dir + L"\\provider.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &saInherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hLog == INVALID_HANDLE_VALUE) { Log("CreateFile provider.log failed err=%lu\n", GetLastError()); return 1; }
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &saInherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<BYTE> attrBuf(attrSize);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize)) { Log("InitializeProcThreadAttributeList failed err=%lu\n", GetLastError()); return 1; }
    SECURITY_CAPABILITIES sc{};
    sc.AppContainerSid = sid;
    sc.Capabilities = nullptr;
    sc.CapabilityCount = 0;
    sc.Reserved = 0;
    if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sc, sizeof(sc), nullptr, nullptr)) { Log("UpdateProcThreadAttribute failed err=%lu\n", GetLastError()); return 1; }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = inRead;
    si.StartupInfo.hStdOutput = hLog;
    si.StartupInfo.hStdError = hLog;
    si.lpAttributeList = attrs;
    std::wstring cmdline = L"\"" + exe + L"\" --provider";
    std::vector<wchar_t> cmdBuf(cmdline.begin(), cmdline.end());
    cmdBuf.push_back(0);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
        CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
        nullptr, dir.c_str(), &si.StartupInfo, &pi);
    DWORD err = GetLastError();
    Log("Host: CreateProcessW(AppContainer, suspended) ok=%d err=%lu\n", (int)ok, err);
    if (!ok) { allOk = false; return 1; }
    DeleteProcThreadAttributeList(attrs);

    // 5. Duplicate the shared NT handle INTO the suspended AppContainer process
    HANDLE remote = nullptr;
    ok = DuplicateHandle(GetCurrentProcess(), sharedNt, pi.hProcess, &remote, 0, FALSE, DUPLICATE_SAME_ACCESS);
    err = GetLastError();
    Log("Host: DuplicateHandle(sharedNt -> provider process) ok=%d remote=0x%llX err=%lu\n", (int)ok, (unsigned long long)(uintptr_t)remote, err);
    if (!ok) { TerminateProcess(pi.hProcess, 1); allOk = false; return 1; }

    // 6. Send handle value over inherited stdin pipe (simulates SurfaceAllocated control message)
    char msg[64];
    int n = snprintf(msg, sizeof(msg), "%llX\n", (unsigned long long)(uintptr_t)remote);
    DWORD written = 0;
    ok = WriteFile(inWrite, msg, (DWORD)n, &written, nullptr);
    Log("Host: sent handle value to provider over pipe ok=%d bytes=%lu\n", (int)ok, written);
    CloseHandle(inWrite);
    CloseHandle(inRead);
    CloseHandle(hNul);
    ResumeThread(pi.hThread);

    // 7. DComp window
    HWND hwnd = nullptr; IDCompositionDevice* dcomp = nullptr; IDCompositionTarget* target = nullptr;
    IDCompositionVisual* root = nullptr; IDCompositionVisual* card = nullptr;
    if (!InitDCompAndWindow(dev, &hwnd, &dcomp, &target, &root, &card)) { allOk = false; }
    Log("Host: DComp window created, visible; waiting for provider frames...\n");

    // DComp content must be an IDCompositionSurface / IDXGISwapChain1 (not an ID3D11Texture2D).
    IDCompositionSurface* compSurface = nullptr;
    if (dcomp) {
        hr = dcomp->CreateSurface(kW, kH, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &compSurface);
        if (!CheckHr("Host IDCompositionDevice::CreateSurface", hr)) allOk = false;
    }

    // 8. Consume frames through keyed mutex, verify readback
    for (int i = 0; i < kFrames && allOk; ++i) {
        hr = hostKm->AcquireSync(1, 20000);
        if (hr != S_OK) { Log("Host: AcquireSync(1) frame %d FAILED hr=0x%08X\n", i, (unsigned)hr); allOk = false; break; }
        Log("Host: AcquireSync(1) frame %d OK\n", i);
        ctx->CopyResource(staging, sharedTex);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) { Log("Host: Map staging FAILED hr=0x%08X\n", (unsigned)hr); allOk = false; }
        else {
            const unsigned char* p = (const unsigned char*)mapped.pData + 128 * mapped.RowPitch + 128 * 4;
            int b = p[0], g = p[1], r = p[2], a = p[3];
            int er = (int)(kColors[i][0] * 255.0f + 0.5f), eg = (int)(kColors[i][1] * 255.0f + 0.5f), eb = (int)(kColors[i][2] * 255.0f + 0.5f);
            bool match = std::abs(r - er) <= 3 && std::abs(g - eg) <= 3 && std::abs(b - eb) <= 3 && a == 255;
            Log("Host: frame %d readback BGRA=(%d,%d,%d,%d) expected RGB=(%d,%d,%d) match=%d\n", i, b, g, r, a, er, eg, eb, (int)match);
            if (!match) allOk = false;
            ctx->Unmap(staging, 0);
        }
        if (i == kFrames - 1) {
            // Present the final frame in DComp and let DWM compose it; provider keeps the texture unchanged for 3s.
            if (dcomp && card) {
                // (a) Direct use of the keyed-mutex shared texture as DComp content (expected to fail).
                HRESULT hDirect = card->SetContent(sharedTex);
                Log("Host: DComp SetContent(keyed-mutex shared texture) hr=0x%08X\n", (unsigned)hDirect);
                // (b) Control: SetContent(local non-shared texture) also fails (texture is not valid DComp content).
                ctx->CopyResource(dcompTex, sharedTex);
                D3D11_QUERY_DESC qd{}; qd.Query = D3D11_QUERY_EVENT;
                ID3D11Query* q = nullptr; dev->CreateQuery(&qd, &q);
                if (q) { ctx->End(q); BOOL done = FALSE; while (ctx->GetData(q, &done, sizeof(done), 0) == S_FALSE) SwitchToThread(); q->Release(); }
                HRESULT hLocal = card->SetContent(dcompTex);
                Log("Host: DComp SetContent(local non-shared texture) hr=0x%08X\n", (unsigned)hLocal);
                // (c) Working path candidate: copy into a DComp-owned IDCompositionSurface via BeginDraw/EndDraw.
                if (compSurface) {
                    HRESULT hSet = card->SetContent(compSurface);
                    Log("Host: DComp SetContent(IDCompositionSurface) hr=0x%08X\n", (unsigned)hSet);
                    POINT updOff{};
                    IDXGISurface* upd = nullptr;
                    HRESULT hb = compSurface->BeginDraw(nullptr, IID_IDXGISurface, (void**)&upd, &updOff);
                    Log("Host: IDCompositionSurface::BeginDraw hr=0x%08X offset=(%ld,%ld)\n", (unsigned)hb, updOff.x, updOff.y);
                    if (SUCCEEDED(hb) && upd) {
                        ID3D11Texture2D* updTex = nullptr;
                        HRESULT hq = upd->QueryInterface(IID_PPV_ARGS(&updTex));
                        HRESULT he = E_FAIL;
                        if (SUCCEEDED(hq)) {
                            ctx->CopySubresourceRegion(updTex, 0, updOff.x, updOff.y, 0, sharedTex, 0, nullptr);
                            ID3D11Query* q2 = nullptr; dev->CreateQuery(&qd, &q2);
                            if (q2) { ctx->End(q2); BOOL done2 = FALSE; while (ctx->GetData(q2, &done2, sizeof(done2), 0) == S_FALSE) SwitchToThread(); q2->Release(); }
                            updTex->Release();
                            he = compSurface->EndDraw();
                        }
                        upd->Release();
                        Log("Host: BeginDraw update copy hr=0x%08X EndDraw hr=0x%08X\n", (unsigned)hq, (unsigned)he);
                        if (FAILED(hq) || FAILED(he)) allOk = false;
                    } else { allOk = false; }
                    HRESULT hc = dcomp->Commit();
                    Log("Host: DComp Commit(surface path) hr=0x%08X\n", (unsigned)hc);
                    if (FAILED(hSet) || FAILED(hc)) allOk = false;
                } else { allOk = false; }
            }
            hr = hostKm->ReleaseSync(0);
            Log("Host: ReleaseSync(0) after final frame -> hr=0x%08X\n", (unsigned)hr);
            if (dcomp) { HRESULT df = DwmFlush(); Log("Host: DwmFlush hr=0x%08X\n", (unsigned)df); }
            Sleep(700);
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            if (hwnd) {
                Captured cap = CaptureWindow(hwnd, dir + L"\\spike_d3d11_screenshot.bmp");
                int er = (int)(kColors[2][0] * 255.0f + 0.5f), eg = (int)(kColors[2][1] * 255.0f + 0.5f), eb = (int)(kColors[2][2] * 255.0f + 0.5f);
                bool match = std::abs(cap.r - er) <= 10 && std::abs(cap.g - eg) <= 10 && std::abs(cap.b - eb) <= 10;
                Log("Host: DComp screenshot center RGB=(%d,%d,%d) expected=(%d,%d,%d) match=%d\n", cap.r, cap.g, cap.b, er, eg, eb, (int)match);
                if (!match) allOk = false;
            }
        } else {
            hr = hostKm->ReleaseSync(0);
            Log("Host: ReleaseSync(0) frame %d -> hr=0x%08X\n", i, (unsigned)hr);
            if (FAILED(hr)) allOk = false;
        }
    }

    // 9. Wait for provider, cleanup
    DWORD wait = WaitForSingleObject(pi.hProcess, 7000);
    Log("Host: WaitForSingleObject(provider) = %lu\n", (unsigned long)wait);
    if (wait == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); Log("Host: provider timed out, terminated\n"); }
    DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code); Log("Host: provider exit code=%lu\n", (unsigned long)code);
    if (wait == WAIT_TIMEOUT || code != 0) allOk = false;

    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); CloseHandle(hLog);
    if (root) root->Release(); if (card) card->Release(); if (compSurface) compSurface->Release(); if (target) target->Release(); if (dcomp) dcomp->Release();
    if (hwnd) DestroyWindow(hwnd);
    if (hostKm) hostKm->Release(); if (res1) res1->Release(); if (sharedNt) CloseHandle(sharedNt);
    if (staging) staging->Release(); if (dcompTex) dcompTex->Release(); if (sharedTex) sharedTex->Release(); if (ctx) ctx->Release(); if (dev) dev->Release();

    // 10. Clean profile and the ACE we added to build dir
    HRESULT d = DeleteAppContainerProfile(kProfileName);
    Log("Host: DeleteAppContainerProfile(post) hr=0x%08X\n", (unsigned)d);
    std::wstring revokeCmd = L"icacls \"" + dir + L"\" /remove:g \"*" + sidStr + L"\" /T /Q >NUL 2>&1";
    int rrc = _wsystem(revokeCmd.c_str());
    Log("Host: icacls revoke rc=%d\n", rrc);
    LocalFree(sidStr);
    if (sid) FreeSid(sid);

    Log("SPIKE1 RESULT: %s\n", allOk ? "PASS" : "FAIL");
    return allOk ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc >= 2 && strcmp(argv[1], "--provider") == 0) {
        return RunProvider();
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = RunHost();
    CoUninitialize();
    return rc;
}
