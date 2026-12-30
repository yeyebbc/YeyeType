// SPDX-License-Identifier: GPL-3.0-only
// Only linked by the test build. WinUI is drawn in the compositor, so
// GDI reads of this window's DC would only see a blank redirection bitmap.
#include "renderer.hpp"
#include <chrono>
#include <d3d11.h>
#include <mutex>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.h>
#pragma comment(lib, "d3d11.lib")
namespace yy::window_test {
using namespace winrt::Windows::Graphics::Capture;
namespace DX = winrt::Windows::Graphics::DirectX;
using winrt::check_hresult;
using winrt::com_ptr;
winrt::Windows::Foundation::IAsyncAction windowPixels(HWND hwnd,
                                                      yy::Image &image) {
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid != GetCurrentProcessId())
    throw std::runtime_error("Expected own test window");
  auto interop = winrt::get_activation_factory<GraphicsCaptureItem,
                                               IGraphicsCaptureItemInterop>();
  GraphicsCaptureItem item{nullptr};
  check_hresult(interop->CreateForWindow(
      hwnd, winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(item)));
  com_ptr<ID3D11Device> device;
  com_ptr<ID3D11DeviceContext> context;
  check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                  D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                  D3D11_SDK_VERSION, device.put(), nullptr,
                                  context.put()));
  com_ptr<IInspectable> projected;
  check_hresult(CreateDirect3D11DeviceFromDXGIDevice(
      device.as<IDXGIDevice>().get(), projected.put()));
  auto pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
      projected.as<DX::Direct3D11::IDirect3DDevice>(),
      DX::DirectXPixelFormat::B8G8R8A8UIntNormalized, 3, item.Size());
  auto capture = pool.CreateCaptureSession(item);
  capture.IsCursorCaptureEnabled(false);
  struct Frames {
    std::mutex mutex;
    Direct3D11CaptureFrame latest{nullptr};
    bool closed = false;
  };
  auto frames = std::make_shared<Frames>();
  auto signal = pool.FrameArrived(winrt::auto_revoke,
                                  [frames](auto const &sender, auto &&) {
                                    std::lock_guard lock(frames->mutex);
                                    if (frames->closed)
                                      return;
                                    if (auto frame = sender.TryGetNextFrame()) {
                                      if (frames->latest)
                                        frames->latest.Close();
                                      frames->latest = std::move(frame);
                                    }
                                  });
  capture.StartCapture();
  // The first frame can be the compositor's cached surface from before the
  // matte change. Leave the XAML dispatcher free to submit fresh frames.
  co_await winrt::resume_after(std::chrono::milliseconds(450));
  Direct3D11CaptureFrame frame{nullptr};
  {
    std::lock_guard lock(frames->mutex);
    frames->closed = true;
    frame = std::move(frames->latest);
  }
  if (!frame)
    throw std::runtime_error("Empty compositor frame");
  com_ptr<ID3D11Texture2D> source;
  auto access = frame.Surface()
                    .as<::Windows::Graphics::DirectX::Direct3D11::
                            IDirect3DDxgiInterfaceAccess>();
  check_hresult(access->GetInterface(IID_PPV_ARGS(source.put())));
  D3D11_TEXTURE2D_DESC desc{};
  source->GetDesc(&desc);
  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = desc.MiscFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  com_ptr<ID3D11Texture2D> copy;
  check_hresult(device->CreateTexture2D(&desc, nullptr, copy.put()));
  context->CopyResource(copy.get(), source.get());
  frame.Close();
  signal.revoke();
  capture.Close();
  pool.Close();
  image = yy::Image(int(desc.Width), int(desc.Height));
  D3D11_MAPPED_SUBRESOURCE mapping{};
  check_hresult(context->Map(copy.get(), 0, D3D11_MAP_READ, 0, &mapping));
  for (unsigned y = 0; y < desc.Height; ++y)
    memcpy(image.pixels.data() + size_t(y) * desc.Width,
           static_cast<BYTE *>(mapping.pData) + size_t(y) * mapping.RowPitch,
           desc.Width * 4);
  context->Unmap(copy.get(), 0);
  for (auto &p : image.pixels)
    p |= 0xff000000;
  co_return;
}
} // namespace yy::window_test
