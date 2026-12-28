#include <windows.h>

#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <initializer_list>

#include "xbox_one_screen.h"

/* Compiled from shaders/ by the build. */
#include "interface_ps.h"
#include "screen_vs.h"
#include "video_ps.h"

using Microsoft::WRL::ComPtr;

namespace {

struct Texture {
  ComPtr<ID3D11Texture2D> pixels;
  ComPtr<ID3D11ShaderResourceView> view;
  UINT width = 0, height = 0;
};

struct Screen {
  UINT width = 0, height = 0;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<IDXGISwapChain1> chain;
  ComPtr<ID3D11VertexShader> corners;
  ComPtr<ID3D11PixelShader> video, interface_;
  ComPtr<ID3D11SamplerState> smooth;
  ComPtr<ID3D11BlendState> over;
  ComPtr<ID3D11Buffer> colors;
  Texture picture;
  Texture planes[3];
  /* What planes holds. */
  const uint8_t *shown_pixels = nullptr;
  uint64_t shown_pts = 0;
  bool shown_full_range = false, shown_bt709 = false;
};

Screen g_screen;

HRESULT make_texture(Texture &t, UINT w, UINT h, DXGI_FORMAT format) {
  t = {};
  D3D11_TEXTURE2D_DESC desc = {};
  desc.Width = w;
  desc.Height = h;
  desc.MipLevels = desc.ArraySize = 1;
  desc.Format = format;
  desc.SampleDesc.Count = 1;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  HRESULT hr = g_screen.device->CreateTexture2D(&desc, nullptr,
                                                t.pixels.GetAddressOf());
  if (SUCCEEDED(hr)) {
    hr = g_screen.device->CreateShaderResourceView(t.pixels.Get(), nullptr,
                                                   t.view.GetAddressOf());
  }
  if (SUCCEEDED(hr)) {
    t.width = w;
    t.height = h;
  }
  return hr;
}

HRESULT open_device() {
  constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  HRESULT hr = E_FAIL;
  /* The second is for a PC without a GPU. */
  for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
    hr = D3D11CreateDevice(nullptr, type, nullptr, flags, nullptr, 0,
                           D3D11_SDK_VERSION,
                           g_screen.device.ReleaseAndGetAddressOf(), nullptr,
                           g_screen.context.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) {
      break;
    }
  }
  return hr;
}

HRESULT open_chain(IUnknown *core_window) {
  ComPtr<IDXGIDevice1> dxgi;
  HRESULT hr = g_screen.device.As(&dxgi);
  if (FAILED(hr)) {
    return hr;
  }
  /* Three frames wait by default, and the picture would trail the sound. */
  (void)dxgi->SetMaximumFrameLatency(1);
  ComPtr<IDXGIAdapter> adapter;
  hr = dxgi->GetAdapter(adapter.GetAddressOf());
  if (FAILED(hr)) {
    return hr;
  }
  ComPtr<IDXGIFactory2> factory;
  hr = adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf()));
  if (FAILED(hr)) {
    return hr;
  }
  DXGI_SWAP_CHAIN_DESC1 desc = {};
  desc.Width = g_screen.width;
  desc.Height = g_screen.height;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.BufferCount = 2;
  desc.Scaling = DXGI_SCALING_STRETCH;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
  desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
  return factory->CreateSwapChainForCoreWindow(g_screen.device.Get(),
                                               core_window, &desc, nullptr,
                                               g_screen.chain.GetAddressOf());
}

HRESULT open_pipeline() {
  ID3D11Device *d = g_screen.device.Get();
  HRESULT hr = d->CreateVertexShader(g_screen_vs, sizeof(g_screen_vs), nullptr,
                                     g_screen.corners.GetAddressOf());
  if (SUCCEEDED(hr)) {
    hr = d->CreatePixelShader(g_video_ps, sizeof(g_video_ps), nullptr,
                              g_screen.video.GetAddressOf());
  }
  if (SUCCEEDED(hr)) {
    hr = d->CreatePixelShader(g_interface_ps, sizeof(g_interface_ps), nullptr,
                              g_screen.interface_.GetAddressOf());
  }
  if (SUCCEEDED(hr)) {
    D3D11_SAMPLER_DESC desc = {};
    desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    desc.MaxLOD = D3D11_FLOAT32_MAX;
    hr = d->CreateSamplerState(&desc, g_screen.smooth.GetAddressOf());
  }
  if (SUCCEEDED(hr)) {
    /* shown = picture + video * (1 - A), as MPX_FB_PIX_ABGR8888_OVER_VIDEO. */
    D3D11_BLEND_DESC desc = {};
    D3D11_RENDER_TARGET_BLEND_DESC &rt = desc.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    hr = d->CreateBlendState(&desc, g_screen.over.GetAddressOf());
  }
  if (SUCCEEDED(hr)) {
    D3D11_BUFFER_DESC desc = {};
    desc.ByteWidth = 12 * sizeof(float);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    hr = d->CreateBuffer(&desc, nullptr, g_screen.colors.GetAddressOf());
  }
  return SUCCEEDED(hr) ? make_texture(g_screen.picture, g_screen.width,
                                      g_screen.height,
                                      DXGI_FORMAT_R8G8B8A8_UNORM)
                       : hr;
}

void set_colors(bool bt709, bool full_range) {
  const float kr = bt709 ? 0.2126f : 0.299f, kb = bt709 ? 0.0722f : 0.114f;
  const float kg = 1.0f - kr - kb;
  const float y = full_range ? 1.0f : 255.0f / 219.0f;
  const float c = full_range ? 1.0f : 255.0f / 224.0f;
  const float black = full_range ? 0.0f : 16.0f / 255.0f;
  const float grey = 128.0f / 255.0f;
  const float rv = 2.0f * (1.0f - kr) * c, bu = 2.0f * (1.0f - kb) * c;
  const float gv = -rv * kr / kg, gu = -bu * kb / kg;
  const float rows[12] = {
      y, 0.0f, rv,   -y * black - rv * grey,
      y, gu,   gv,   -y * black - (gu + gv) * grey,
      y, bu,   0.0f, -y * black - bu * grey,
  };
  g_screen.context->UpdateSubresource(g_screen.colors.Get(), 0, nullptr, rows,
                                      0, 0);
}

/* Hands the picture to the graphics chip, unless it has it. */
bool take_picture(const MpxFbVideoFrame &v) {
  Screen &s = g_screen;
  if (v.format != MPX_FB_VIDEO_YUV420P || v.y_or_rgba == nullptr ||
      v.u_plane == nullptr || v.v_plane == nullptr) {
    return false;
  }
  const uint8_t *from[3] = {v.y_or_rgba, v.u_plane, v.v_plane};
  bool same = s.shown_pixels == v.y_or_rgba && s.shown_pts == v.pts_ms &&
              s.shown_full_range == v.full_range && s.shown_bt709 == v.bt709;
  for (int i = 0; i < 3; ++i) {
    const UINT w = i == 0 ? v.width : (v.width + 1u) / 2u;
    const UINT h = i == 0 ? v.height : (v.height + 1u) / 2u;
    Texture &plane = s.planes[i];
    if (plane.width != w || plane.height != h) {
      same = false;
      if (FAILED(make_texture(plane, w, h, DXGI_FORMAT_R8_UNORM))) {
        return false;
      }
    }
  }
  if (same) {
    return true;
  }
  for (int i = 0; i < 3; ++i) {
    s.context->UpdateSubresource(s.planes[i].pixels.Get(), 0, nullptr, from[i],
                                 i == 0 ? v.y_stride : v.uv_stride, 0);
  }
  set_colors(v.bt709, v.full_range);
  s.shown_pixels = v.y_or_rgba;
  s.shown_pts = v.pts_ms;
  s.shown_full_range = v.full_range;
  s.shown_bt709 = v.bt709;
  return true;
}

void draw_over(X1Rect at) {
  const D3D11_VIEWPORT view = {
      static_cast<float>(at.x0),         static_cast<float>(at.y0),
      static_cast<float>(at.x1 - at.x0), static_cast<float>(at.y1 - at.y0),
      0.0f,                              1.0f};
  g_screen.context->RSSetViewports(1, &view);
  g_screen.context->Draw(4, 0);
}

} // namespace

HRESULT x1_screen_open(IUnknown *core_window, UINT w, UINT h) {
  g_screen.width = w;
  g_screen.height = h;
  HRESULT hr = open_device();
  if (SUCCEEDED(hr)) {
    hr = open_chain(core_window);
  }
  if (SUCCEEDED(hr)) {
    hr = open_pipeline();
  }
  if (FAILED(hr)) {
    x1_screen_close();
  }
  return hr;
}

void x1_screen_close() { g_screen = {}; }

void x1_screen_update(const uint32_t *pixels, uint32_t stride_px, X1Rect part) {
  if (!g_screen.chain) {
    return;
  }
  const D3D11_BOX box = {static_cast<UINT>(part.x0), static_cast<UINT>(part.y0),
                         0u,
                         static_cast<UINT>(part.x1), static_cast<UINT>(part.y1),
                         1u};
  g_screen.context->UpdateSubresource(
      g_screen.picture.pixels.Get(), 0, &box,
      pixels + static_cast<size_t>(part.y0) * stride_px + part.x0,
      stride_px * 4u, 0);
}

void x1_screen_present(const MpxFbVideoFrame *picture_opt, X1Rect at,
                       MpxColor behind) {
  Screen &s = g_screen;
  if (!s.chain) {
    return;
  }
  ComPtr<ID3D11Texture2D> back;
  ComPtr<ID3D11RenderTargetView> target;
  if (FAILED(s.chain->GetBuffer(0, IID_PPV_ARGS(back.GetAddressOf()))) ||
      FAILED(s.device->CreateRenderTargetView(back.Get(), nullptr,
                                              target.GetAddressOf()))) {
    return;
  }
  ID3D11DeviceContext *c = s.context.Get();
  const float clear[4] = {(behind >> 24) / 255.0f,
                          (behind >> 16 & 0xffu) / 255.0f,
                          (behind >> 8 & 0xffu) / 255.0f, 1.0f};
  c->ClearRenderTargetView(target.Get(), clear);
  c->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
  c->VSSetShader(s.corners.Get(), nullptr, 0);
  c->PSSetSamplers(0, 1, s.smooth.GetAddressOf());
  if (picture_opt != nullptr && at.x1 > at.x0 && at.y1 > at.y0 &&
      take_picture(*picture_opt)) {
    ID3D11ShaderResourceView *planes[3] = {
        s.planes[0].view.Get(), s.planes[1].view.Get(), s.planes[2].view.Get()};
    c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
    c->PSSetShader(s.video.Get(), nullptr, 0);
    c->PSSetConstantBuffers(0, 1, s.colors.GetAddressOf());
    c->PSSetShaderResources(0, 3, planes);
    draw_over(at);
  }
  c->OMSetBlendState(s.over.Get(), nullptr, 0xffffffffu);
  c->PSSetShader(s.interface_.Get(), nullptr, 0);
  c->PSSetShaderResources(0, 1, s.picture.view.GetAddressOf());
  draw_over({0, 0, static_cast<int32_t>(s.width),
             static_cast<int32_t>(s.height)});
  (void)s.chain->Present(1, 0);
}
