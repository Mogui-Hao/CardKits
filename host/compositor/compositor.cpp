// SPDX-License-Identifier: Apache-2.0
#include "compositor.h"

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi.h>
#include <dwmapi.h>
#include <wrl/client.h>

#include <cstdio>
#include <unordered_map>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace cardkit::host::compositor {
namespace {

constexpr wchar_t kWindowClassName[] = L"CardKitHostCompositorWindow";

void SetError(std::wstring* error, const wchar_t* what, HRESULT hr = S_OK) {
  if (!error) return;
  wchar_t buffer[256];
  if (hr != S_OK) swprintf_s(buffer, L"%s (hr=0x%08lX)", what, static_cast<unsigned long>(hr));
  else swprintf_s(buffer, L"%s", what);
  *error = buffer;
}

void SetLastErrorText(std::wstring* error, const wchar_t* what) {
  if (!error) return;
  wchar_t buffer[256];
  swprintf_s(buffer, L"%s (GetLastError=%lu)", what, static_cast<unsigned long>(GetLastError()));
  *error = buffer;
}

}  // namespace

struct Compositor::Impl {
  std::function<void(int32_t, int32_t)> pointer_handler;

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    Impl* self = nullptr;
    if (message == WM_NCCREATE) {
      auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
      self = static_cast<Impl*>(create->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
      self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self && message == WM_LBUTTONDOWN && self->pointer_handler) {
      const int32_t x = static_cast<int16_t>(LOWORD(lparam));
      const int32_t y = static_cast<int16_t>(HIWORD(lparam));
      self->pointer_handler(x, y);
      return 0;
    }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, message, wparam, lparam);
  }

  HINSTANCE instance = nullptr;
  HWND hwnd = nullptr;
  uint32_t window_width = 0;
  uint32_t window_height = 0;
  bool com_initialized = false;

  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<IDCompositionDevice> dcomp;
  ComPtr<IDCompositionTarget> target;
  ComPtr<IDCompositionVisual> root;

  struct CardEntry {
    ComPtr<IDCompositionVisual> visual;
    ComPtr<IDCompositionSurface> surface;
    ComPtr<ID3D11Texture2D> upload;
    ComPtr<ID3D11Query> query;  // cached D3D11_QUERY_EVENT, reused per card
    uint32_t width = 0;
    uint32_t height = 0;
  };
  std::unordered_map<uint64_t, CardEntry> cards;
};

Compositor::Compositor() : impl_(std::make_unique<Impl>()) {}
Compositor::~Compositor() { Shutdown(); }

HWND Compositor::window() const { return impl_ ? impl_->hwnd : nullptr; }

void Compositor::SetPointerDownHandler(std::function<void(int32_t, int32_t)> handler) {
  if (impl_) impl_->pointer_handler = std::move(handler);
}

void Compositor::PumpMessages() {
  MSG message{};
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
    if (message.message == WM_QUIT) continue;
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
}

bool Compositor::Initialize(HINSTANCE instance, const std::wstring& title, const WindowBounds& bounds, std::wstring* error) {
  if (!impl_) impl_ = std::make_unique<Impl>();
  Impl& s = *impl_;
  if (s.hwnd) { SetError(error, L"Compositor already initialized"); return false; }
  if (!instance) instance = GetModuleHandleW(nullptr);
  s.instance = instance;

  const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  s.com_initialized = SUCCEEDED(co);
  if (FAILED(co) && co != RPC_E_CHANGED_MODE) { SetError(error, L"CoInitializeEx failed", co); return false; }

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = &Impl::WndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kWindowClassName;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    SetLastErrorText(error, L"RegisterClassExW failed");
    Shutdown();
    return false;
  }

  s.hwnd = CreateWindowExW(
      WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
      kWindowClassName, title.c_str(), WS_POPUP,
      bounds.x, bounds.y, static_cast<int>(bounds.width), static_cast<int>(bounds.height),
      nullptr, nullptr, instance, &s);
  if (!s.hwnd) { SetLastErrorText(error, L"CreateWindowExW failed"); Shutdown(); return false; }
  s.window_width = bounds.width;
  s.window_height = bounds.height;
  ShowWindow(s.hwnd, SW_SHOWNOACTIVATE);
  UpdateWindow(s.hwnd);

  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 nullptr, 0, D3D11_SDK_VERSION, s.device.GetAddressOf(), nullptr, s.context.GetAddressOf());
  if (FAILED(hr)) { SetError(error, L"D3D11CreateDevice failed", hr); Shutdown(); return false; }
  ComPtr<IDXGIDevice> dxgi_device;
  hr = s.device.As(&dxgi_device);
  if (FAILED(hr)) { SetError(error, L"QueryInterface(IDXGIDevice) failed", hr); Shutdown(); return false; }
  hr = DCompositionCreateDevice(dxgi_device.Get(), IID_PPV_ARGS(s.dcomp.GetAddressOf()));
  if (FAILED(hr)) { SetError(error, L"DCompositionCreateDevice failed", hr); Shutdown(); return false; }
  hr = s.dcomp->CreateTargetForHwnd(s.hwnd, TRUE, s.target.GetAddressOf());
  if (FAILED(hr)) { SetError(error, L"CreateTargetForHwnd failed", hr); Shutdown(); return false; }
  hr = s.dcomp->CreateVisual(s.root.GetAddressOf());
  if (FAILED(hr)) { SetError(error, L"CreateVisual(root) failed", hr); Shutdown(); return false; }
  hr = s.target->SetRoot(s.root.Get());
  if (FAILED(hr)) { SetError(error, L"target->SetRoot failed", hr); Shutdown(); return false; }
  hr = s.dcomp->Commit();
  if (FAILED(hr)) { SetError(error, L"dcomp->Commit(initial) failed", hr); Shutdown(); return false; }
  return true;
}

bool Compositor::CreateCard(uint64_t instance_id, uint32_t width, uint32_t height, int32_t offset_x, int32_t offset_y, std::wstring* error) {
  Impl& s = *impl_;
  if (!s.dcomp || !s.root) { SetError(error, L"Compositor not initialized"); return false; }
  if (width == 0 || height == 0) { SetError(error, L"card size is zero"); return false; }
  if (s.cards.find(instance_id) != s.cards.end()) { SetError(error, L"card instance already exists"); return false; }
  Impl::CardEntry entry;
  entry.width = width;
  entry.height = height;
  HRESULT hr = s.dcomp->CreateVisual(entry.visual.GetAddressOf());
  if (FAILED(hr)) { SetError(error, L"CreateVisual(card) failed", hr); return false; }
  hr = s.dcomp->CreateSurface(width, height, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, entry.surface.GetAddressOf());
  if (FAILED(hr)) { SetError(error, L"IDCompositionDevice::CreateSurface failed", hr); return false; }
  hr = entry.visual->SetContent(entry.surface.Get());
  if (FAILED(hr)) { SetError(error, L"visual->SetContent(surface) failed", hr); return false; }
  hr = entry.visual->SetOffsetX(static_cast<float>(offset_x));
  if (FAILED(hr)) { SetError(error, L"visual->SetOffsetX failed", hr); return false; }
  hr = entry.visual->SetOffsetY(static_cast<float>(offset_y));
  if (FAILED(hr)) { SetError(error, L"visual->SetOffsetY failed", hr); return false; }
  hr = s.root->AddVisual(entry.visual.Get(), FALSE, nullptr);
  if (FAILED(hr)) { SetError(error, L"root->AddVisual failed", hr); return false; }
  hr = s.dcomp->Commit();
  if (FAILED(hr)) { SetError(error, L"dcomp->Commit(create card) failed", hr); return false; }
  s.cards.emplace(instance_id, std::move(entry));
  return true;
}

bool Compositor::UpdateCardBGRA(uint64_t instance_id, uint32_t width, uint32_t height, const uint8_t* bgra, uint32_t row_pitch, std::wstring* error) {
  Impl& s = *impl_;
  auto it = s.cards.find(instance_id);
  if (it == s.cards.end()) { SetError(error, L"unknown card instance"); return false; }
  Impl::CardEntry& entry = it->second;
  if (width != entry.width || height != entry.height) { SetError(error, L"frame dimensions do not match card surface"); return false; }
  if (bgra == nullptr || static_cast<uint64_t>(row_pitch) < static_cast<uint64_t>(width) * 4u) { SetError(error, L"invalid BGRA buffer or row pitch"); return false; }

  if (!entry.upload) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = entry.width;
    desc.Height = entry.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;
    HRESULT hr = s.device->CreateTexture2D(&desc, nullptr, entry.upload.GetAddressOf());
    if (FAILED(hr)) { SetError(error, L"CreateTexture2D(upload) failed", hr); return false; }
  }
  s.context->UpdateSubresource(entry.upload.Get(), 0, nullptr, bgra, row_pitch, 0);

  // Surface updates must go through IDCompositionSurface::BeginDraw/EndDraw. Never SetContent(ID3D11Texture2D).
  POINT update_offset{};
  ComPtr<IDXGISurface> update_surface;
  HRESULT hr = entry.surface->BeginDraw(nullptr, IID_IDXGISurface, reinterpret_cast<void**>(update_surface.GetAddressOf()), &update_offset);
  if (FAILED(hr)) { SetError(error, L"IDCompositionSurface::BeginDraw failed", hr); return false; }

  // From here on BeginDraw succeeded, so EndDraw must be called before returning (success or failure).
  ComPtr<ID3D11Texture2D> update_texture;
  hr = update_surface.As(&update_texture);
  if (FAILED(hr)) { entry.surface->EndDraw(); SetError(error, L"QueryInterface(ID3D11Texture2D from update surface) failed", hr); return false; }

  s.context->CopySubresourceRegion(update_texture.Get(), 0,
      static_cast<UINT>(update_offset.x), static_cast<UINT>(update_offset.y), 0,
      entry.upload.Get(), 0, nullptr);

  // Query is cached per card (created lazily) and reused; one outstanding Event query at a time.
  // NOTE: the wait below busy-spins on the calling thread until the GPU copy completes; do not call
  // UpdateCardBGRA from the IPC/IOCP worker thread. V1 will make this asynchronous and add a timeout.
  if (!entry.query) {
    D3D11_QUERY_DESC query_desc{};
    query_desc.Query = D3D11_QUERY_EVENT;
    hr = s.device->CreateQuery(&query_desc, entry.query.GetAddressOf());
    if (FAILED(hr)) { entry.surface->EndDraw(); SetError(error, L"CreateQuery(D3D11_QUERY_EVENT) failed", hr); return false; }
  }
  s.context->End(entry.query.Get());
  BOOL completed = FALSE;
  HRESULT data_hr = S_OK;
  while ((data_hr = s.context->GetData(entry.query.Get(), &completed, sizeof(completed), 0)) == S_FALSE) SwitchToThread();
  if (FAILED(data_hr)) { entry.surface->EndDraw(); SetError(error, L"ID3D11DeviceContext::GetData(query) failed", data_hr); return false; }
  update_texture.Reset();
  update_surface.Reset();

  hr = entry.surface->EndDraw();
  if (FAILED(hr)) { SetError(error, L"IDCompositionSurface::EndDraw failed", hr); return false; }
  hr = s.dcomp->Commit();
  if (FAILED(hr)) { SetError(error, L"dcomp->Commit(update) failed", hr); return false; }
  return true;
}

bool Compositor::RemoveCard(uint64_t instance_id, std::wstring* error) {
  Impl& s = *impl_;
  auto it = s.cards.find(instance_id);
  if (it == s.cards.end()) { SetError(error, L"unknown card instance"); return false; }
  HRESULT hr = s.root->RemoveVisual(it->second.visual.Get());
  if (FAILED(hr)) { SetError(error, L"root->RemoveVisual failed", hr); return false; }
  hr = s.dcomp->Commit();
  if (FAILED(hr)) { SetError(error, L"dcomp->Commit(remove card) failed", hr); return false; }
  s.cards.erase(it);
  return true;
}

void Compositor::Shutdown() {
  if (!impl_) return;
  Impl& s = *impl_;
  s.cards.clear();
  s.root.Reset();
  s.target.Reset();
  s.dcomp.Reset();
  s.context.Reset();
  s.device.Reset();
  if (s.hwnd) { DestroyWindow(s.hwnd); s.hwnd = nullptr; }
  if (s.com_initialized) { CoUninitialize(); s.com_initialized = false; }
}

}  // namespace cardkit::host::compositor
