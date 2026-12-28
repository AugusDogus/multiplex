/*
 * Universal Windows Platform layer for Xbox One: CoreWindow,
 * Windows.Gaming.Input and XAudio2. Clean-room MIT implementation.
 */
#include "xbox_one_keys.h"
#include "xbox_one_uwp.h"

#include <windows.h>

#include <gamingdeviceinformation.h>
#include <xaudio2.h>

#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.Display.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <cstdio>
#include <cstring>

namespace core = winrt::Windows::ApplicationModel::Core;
namespace gaming = winrt::Windows::Gaming::Input;
namespace ui = winrt::Windows::UI::Core;
namespace view = winrt::Windows::UI::ViewManagement;

namespace {

constexpr UINT32 kAudioBuffers = 8;

struct Sound {
  winrt::com_ptr<IXAudio2> engine;
  IXAudio2MasteringVoice *master = nullptr;
  IXAudio2SourceVoice *voice = nullptr;
  int16_t pcm[kAudioBuffers][X1_UWP_AUDIO_FRAMES * 2];
  UINT32 next = 0;
  uint64_t written = 0; /* frames */
  /* Without a device, when the sound written so far would have ended. */
  int64_t silent_until = 0;
};

Sound g_sound;
bool g_closed;
X1Keys g_keys;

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

int64_t ticks_per_second() {
  LARGE_INTEGER f;
  (void)QueryPerformanceFrequency(&f);
  return f.QuadPart;
}

int64_t ticks_now() {
  LARGE_INTEGER t;
  (void)QueryPerformanceCounter(&t);
  return t.QuadPart;
}

uint32_t key_button(winrt::Windows::System::VirtualKey key) {
  using K = winrt::Windows::System::VirtualKey;
  switch (key) {
  case K::Up:
    return MPX_BTN_UP;
  case K::Down:
    return MPX_BTN_DOWN;
  case K::Left:
    return MPX_BTN_LEFT;
  case K::Right:
    return MPX_BTN_RIGHT;
  case K::Enter:
    return MPX_BTN_ACCEPT;
  case K::Escape:
  case K::Back:
    return MPX_BTN_BACK;
  case K::Space:
    return MPX_BTN_PLAY_PAUSE;
  case K::M:
    return MPX_BTN_MENU;
  case K::Q:
    return MPX_BTN_L1;
  case K::E:
    return MPX_BTN_R1;
  default:
    return 0u;
  }
}

int16_t axis(double v) { return static_cast<int16_t>(v * 32767.0); }

/* A PC opens the app in a window; a console has only the whole screen. The first
 * request goes out before the window shows, for it to open full. Windows refuses
 * while another window is in front, so this asks again until the app has filled
 * the screen once. From then on it is up to whoever sits at the PC. */
void fill_screen() {
  static bool settled;
  static unsigned again;
  static int64_t next;
  if (settled) {
    return;
  }
  const auto window = ui::CoreWindow::GetForCurrentThread();
  const int64_t now = ticks_now();
  if (!window.Visible() || now < next) {
    return;
  }
  const auto view = view::ApplicationView::GetForCurrentView();
  settled = view.IsFullScreenMode() ||
            device_id() != GAMING_DEVICE_DEVICE_ID_NONE;
  if (settled) {
    std::printf("MPX_X1 full_screen=1 asked_again=%u\n", again);
    return;
  }
  ++again;
  next = now + ticks_per_second() / 2;
  if (view.TryEnterFullScreenMode()) {
    std::printf("MPX_X1 full_screen granted=1\n");
  }
}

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
    window.KeyDown([](auto &&, const ui::KeyEventArgs &e) {
      x1_keys_event(&g_keys, key_button(e.VirtualKey()), true);
    });
    window.KeyUp([](auto &&, const ui::KeyEventArgs &e) {
      x1_keys_event(&g_keys, key_button(e.VirtualKey()), false);
    });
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
    std::printf(
        "MPX_X1 full_screen granted=%d\n",
        view::ApplicationView::GetForCurrentView().TryEnterFullScreenMode());
    char name[] = "multiplex";
    char *argv[] = {name, nullptr};
    std::printf("MPX_X1 exit=%d\n", mpx_x1_main(1, argv));
  }

  void Uninitialize() {}
};

void close_sound() {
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

} // namespace

bool x1_uwp_open_screen(uint32_t w, uint32_t h) {
  const HRESULT hr = x1_screen_open(
      winrt::get_unknown(ui::CoreWindow::GetForCurrentThread()), w, h);
  if (FAILED(hr)) {
    log_failure("window", winrt::hresult_error(hr));
  }
  return SUCCEEDED(hr);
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
    close_sound();
    return false;
  }
}

uint32_t x1_uwp_audio_queued(void) {
  if (g_sound.voice == nullptr) {
    const int64_t left = g_sound.silent_until - ticks_now();
    return left > 0 ? static_cast<uint32_t>(left * 48000 / ticks_per_second())
                    : 0u;
  }
  XAUDIO2_VOICE_STATE state = {};
  g_sound.voice->GetState(&state);
  return static_cast<uint32_t>(g_sound.written - state.SamplesPlayed);
}

uint32_t x1_uwp_audio_device_lag(void) {
  if (g_sound.engine == nullptr) {
    return 0u;
  }
  XAUDIO2_PERFORMANCE_DATA data = {};
  g_sound.engine->GetPerformanceData(&data);
  return data.CurrentLatencyInSamples;
}

bool x1_uwp_audio_ready(void) {
  if (g_sound.voice == nullptr) {
    /* As much as a voice would hold, or whoever fills it would never finish. */
    return x1_uwp_audio_queued() < kAudioBuffers * X1_UWP_AUDIO_FRAMES;
  }
  XAUDIO2_VOICE_STATE state = {};
  g_sound.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
  return state.BuffersQueued < kAudioBuffers;
}

void x1_uwp_audio_write(const int16_t *stereo, size_t frames) {
  if (frames == 0u || frames > X1_UWP_AUDIO_FRAMES) {
    return;
  }
  if (g_sound.voice == nullptr) {
    const int64_t now = ticks_now();
    g_sound.silent_until =
        (g_sound.silent_until > now ? g_sound.silent_until : now) +
        static_cast<int64_t>(frames) * ticks_per_second() / 48000;
    return;
  }
  int16_t *pcm = g_sound.pcm[g_sound.next];
  std::memcpy(pcm, stereo, frames * 2u * sizeof(*pcm));
  XAUDIO2_BUFFER buffer = {};
  buffer.AudioBytes = static_cast<UINT32>(frames * 2u * sizeof(*pcm));
  buffer.pAudioData = reinterpret_cast<const BYTE *>(pcm);
  if (SUCCEEDED(g_sound.voice->SubmitSourceBuffer(&buffer))) {
    g_sound.next = (g_sound.next + 1u) % kAudioBuffers;
    g_sound.written += frames;
  }
}

void x1_uwp_close(void) {
  close_sound();
  x1_screen_close();
}

void x1_uwp_keep_bright(bool on) {
  static bool is_on;
  if (on == is_on) {
    return;
  }
  is_on = on; /* Once is enough, whatever Windows answers. */
  try {
    static winrt::Windows::System::Display::DisplayRequest request;
    if (on) {
      request.RequestActive();
    } else {
      request.RequestRelease();
    }
    std::printf("MPX_X1 keeps_bright=%d\n", static_cast<int>(on));
  } catch (const winrt::hresult_error &e) {
    log_failure("keeps_bright", e);
  }
}

bool x1_uwp_pump(void) {
  ui::CoreWindow::GetForCurrentThread().Dispatcher().ProcessEvents(
      ui::CoreProcessEventsOption::ProcessAllIfPresent);
  fill_screen();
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
  out->buttons_held |= x1_keys_frame(&g_keys);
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
