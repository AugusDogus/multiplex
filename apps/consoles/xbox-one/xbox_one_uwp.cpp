/*
 * Universal Windows Platform layer for Xbox One: CoreWindow, Direct3D 11,
 * Windows.Gaming.Input and XAudio2. Clean-room MIT implementation.
 */
#include "xbox_one_uwp.h"

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_4.h>
#include <gamingdeviceinformation.h>
#include <xaudio2.h>

#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <cstdio>
#include <cstring>

namespace core = winrt::Windows::ApplicationModel::Core;
namespace gaming = winrt::Windows::Gaming::Input;
namespace ui = winrt::Windows::UI::Core;
namespace view = winrt::Windows::UI::ViewManagement;

namespace {

constexpr UINT32 kAudioBuffers = 4;

struct Screen {
  winrt::com_ptr<ID3D11Device> device;
  winrt::com_ptr<ID3D11DeviceContext> context;
  winrt::com_ptr<IDXGISwapChain1> chain;
};

struct Sound {
  winrt::com_ptr<IXAudio2> engine;
  IXAudio2MasteringVoice *master = nullptr;
  IXAudio2SourceVoice *voice = nullptr;
  int16_t pcm[kAudioBuffers][X1_UWP_AUDIO_FRAMES * 2];
  UINT32 next = 0;
};

Screen g_screen;
Sound g_sound;
bool g_closed;

void log_failure(const char *what, const winrt::hresult_error &e) {
  std::printf("MPX_X1 %s=unavailable hresult=0x%08x\n", what,
              static_cast<unsigned>(e.code().value));
}

GAMING_DEVICE_DEVICE_ID device_id() {
  GAMING_DEVICE_MODEL_INFORMATION info = {};
  return SUCCEEDED(GetGamingDeviceModelInformation(&info))
             ? info.deviceId
             : GAMING_DEVICE_DEVICE_ID_NONE;
}

/* A console has no terminal. Device Portal's file explorer shows this file. */
void open_log() {
  char path[300];
  if (!x1_uwp_storage_dir(path, sizeof(path) - 16)) {
    return;
  }
  strcat_s(path, "\\multiplex.log");
  /* Not freopen_s, which lets nobody read the file while the app runs. */
  if (std::freopen(path, "w", stdout) != nullptr) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
  }
}

int16_t axis(double v) { return static_cast<int16_t>(v * 32767.0); }

struct App : winrt::implements<App, core::IFrameworkViewSource,
                               core::IFrameworkView> {
  core::IFrameworkView CreateView() { return *this; }

  void Initialize(const core::CoreApplicationView &app) {
    app.Activated([](auto &&, auto &&) {
      ui::CoreWindow::GetForCurrentThread().Activate();
    });
  }

  void SetWindow(const ui::CoreWindow &window) {
    std::printf("MPX_X1 window\n");
    window.Closed([](auto &&, auto &&) { g_closed = true; });
    /* B is the interface's own Back; unhandled, it would leave the app. */
    ui::SystemNavigationManager::GetForCurrentView().BackRequested(
        [](auto &&, const ui::BackRequestedEventArgs &e) { e.Handled(true); });
    /* All of the screen, in its own pixels. The interface keeps its own
     * title-safe margin. */
    view::ApplicationView::GetForCurrentView().SetDesiredBoundsMode(
        view::ApplicationViewBoundsMode::UseCoreWindow);
    view::ApplicationViewScaling::TrySetDisableLayoutScaling(true);
  }

  void Load(const winrt::hstring &) {}

  void Run() {
    std::printf("MPX_X1 run\n");
    ui::CoreWindow::GetForCurrentThread().Activate();
    char name[] = "multiplex";
    char *argv[] = {name, nullptr};
    std::printf("MPX_X1 exit=%d\n", mpx_x1_main(1, argv));
  }

  void Uninitialize() {}
};

} // namespace

bool x1_uwp_open_screen(uint32_t w, uint32_t h) {
  try {
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
        D3D11_SDK_VERSION, g_screen.device.put(), nullptr,
        g_screen.context.put());
    if (FAILED(hr)) { /* A PC without a GPU. */
      winrt::check_hresult(D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
          D3D11_SDK_VERSION, g_screen.device.put(), nullptr,
          g_screen.context.put()));
    }
    winrt::com_ptr<IDXGIAdapter> adapter;
    winrt::check_hresult(
        g_screen.device.as<IDXGIDevice>()->GetAdapter(adapter.put()));
    winrt::com_ptr<IDXGIFactory2> factory;
    winrt::check_hresult(
        adapter->GetParent(__uuidof(IDXGIFactory2), factory.put_void()));
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = w;
    desc.Height = h;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    winrt::check_hresult(factory->CreateSwapChainForCoreWindow(
        g_screen.device.get(),
        winrt::get_unknown(ui::CoreWindow::GetForCurrentThread()), &desc,
        nullptr, g_screen.chain.put()));
    return true;
  } catch (const winrt::hresult_error &e) {
    log_failure("window", e);
    g_screen = {};
    return false;
  }
}

void x1_uwp_present(const uint32_t *pixels, uint32_t stride_px) {
  if (!g_screen.chain) {
    return;
  }
  winrt::com_ptr<ID3D11Texture2D> back;
  if (SUCCEEDED(g_screen.chain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                          back.put_void()))) {
    g_screen.context->UpdateSubresource(back.get(), 0, nullptr, pixels,
                                        stride_px * 4u, 0);
    (void)g_screen.chain->Present(1, 0);
  }
}

bool x1_uwp_open_audio(void) {
  try {
    winrt::check_hresult(XAudio2Create(g_sound.engine.put(), 0));
    winrt::check_hresult(
        g_sound.engine->CreateMasteringVoice(&g_sound.master));
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 2;
    format.nSamplesPerSec = 48000;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 4;
    format.nAvgBytesPerSec = 48000 * 4;
    winrt::check_hresult(
        g_sound.engine->CreateSourceVoice(&g_sound.voice, &format));
    winrt::check_hresult(g_sound.voice->Start(0));
    return true;
  } catch (const winrt::hresult_error &e) {
    log_failure("audio", e);
    x1_uwp_close();
    return false;
  }
}

bool x1_uwp_audio_ready(void) {
  if (g_sound.voice == nullptr) {
    return false;
  }
  XAUDIO2_VOICE_STATE state = {};
  g_sound.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
  return state.BuffersQueued < kAudioBuffers;
}

void x1_uwp_audio_write(const int16_t *stereo, size_t frames) {
  if (g_sound.voice == nullptr || frames == 0u ||
      frames > X1_UWP_AUDIO_FRAMES) {
    return;
  }
  int16_t *pcm = g_sound.pcm[g_sound.next];
  g_sound.next = (g_sound.next + 1u) % kAudioBuffers;
  std::memcpy(pcm, stereo, frames * 2u * sizeof(*pcm));
  XAUDIO2_BUFFER buffer = {};
  buffer.AudioBytes = static_cast<UINT32>(frames * 2u * sizeof(*pcm));
  buffer.pAudioData = reinterpret_cast<const BYTE *>(pcm);
  (void)g_sound.voice->SubmitSourceBuffer(&buffer);
}

void x1_uwp_close(void) {
  if (g_sound.voice != nullptr) {
    g_sound.voice->DestroyVoice();
    g_sound.voice = nullptr;
  }
  if (g_sound.master != nullptr) {
    g_sound.master->DestroyVoice();
    g_sound.master = nullptr;
  }
  g_sound.engine = nullptr;
}

bool x1_uwp_pump(void) {
  ui::CoreWindow::GetForCurrentThread().Dispatcher().ProcessEvents(
      ui::CoreProcessEventsOption::ProcessAllIfPresent);
  return !g_closed;
}

void x1_uwp_input(MpxInputState *out) {
  using B = gaming::GamepadButtons;
  static constexpr struct {
    B from;
    uint32_t to;
  } map[] = {
      {B::DPadUp, MPX_BTN_UP},       {B::DPadDown, MPX_BTN_DOWN},
      {B::DPadLeft, MPX_BTN_LEFT},   {B::DPadRight, MPX_BTN_RIGHT},
      {B::A, MPX_BTN_ACCEPT},        {B::B, MPX_BTN_BACK},
      {B::X, MPX_BTN_PLAY_PAUSE},    {B::Y, MPX_BTN_MENU},
      {B::Menu, MPX_BTN_MENU},       {B::View, MPX_BTN_MENU},
      {B::LeftShoulder, MPX_BTN_L1}, {B::RightShoulder, MPX_BTN_R1},
  };
  constexpr double kStick = 0.5, kTrigger = 0.5;
  for (const gaming::Gamepad &pad : gaming::Gamepad::Gamepads()) {
    const gaming::GamepadReading r = pad.GetCurrentReading();
    for (const auto &m : map) {
      if ((r.Buttons & m.from) == m.from) {
        out->buttons_held |= m.to;
      }
    }
    const double x = r.LeftThumbstickX, y = r.LeftThumbstickY;
    out->buttons_held |= (y > kStick ? MPX_BTN_UP : 0u) |
                         (y < -kStick ? MPX_BTN_DOWN : 0u) |
                         (x < -kStick ? MPX_BTN_LEFT : 0u) |
                         (x > kStick ? MPX_BTN_RIGHT : 0u) |
                         (r.LeftTrigger > kTrigger ? MPX_BTN_L2 : 0u) |
                         (r.RightTrigger > kTrigger ? MPX_BTN_R2 : 0u);
    if (x * x + y * y >
        (double(out->stick_x) * out->stick_x +
         double(out->stick_y) * out->stick_y) / (32767.0 * 32767.0)) {
      out->stick_x = axis(x);
      out->stick_y = axis(y);
    }
  }
}

bool x1_uwp_storage_dir(char *out, size_t cap) {
  const std::string path = winrt::to_string(
      winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path());
  if (path.size() >= cap) {
    return false;
  }
  std::memcpy(out, path.c_str(), path.size() + 1);
  return true;
}

bool x1_uwp_is_one_x(void) {
  const auto id = device_id();
  return id == GAMING_DEVICE_DEVICE_ID_XBOX_ONE_X ||
         id == GAMING_DEVICE_DEVICE_ID_XBOX_ONE_X_DEVKIT;
}

bool x1_uwp_is_one_s(void) {
  return device_id() == GAMING_DEVICE_DEVICE_ID_XBOX_ONE_S;
}

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  try {
    winrt::init_apartment();
    open_log();
    std::printf("MPX_X1 start\n");
    core::CoreApplication::Run(winrt::make<App>());
    return 0;
  } catch (const winrt::hresult_error &e) {
    std::printf("MPX_X1 stopped hresult=0x%08x %s\n",
                static_cast<unsigned>(e.code().value),
                winrt::to_string(e.message()).c_str());
    return 1;
  }
}
