#define WH_EDITING
#define WH_MOD
#define WH_MOD_ID L"quick-volume-notification-test"
#include <windhawk_api.h>
#include "quick-volume.h"
#include "registry-watch.h"
#include <cstdio>
#include <stdexcept>

namespace native {
struct QuickVolumeTestAccess {
  static auto VolumeCallback(QuickVolume &volume) {
    return winrt::make_self<QuickVolume::VolumeNotify>(volume.state_);
  }
  static auto DeviceCallback(QuickVolume &volume) {
    return winrt::make_self<QuickVolume::DeviceNotify>(volume.state_);
  }
  static void Configure(QuickVolume &volume, std::shared_ptr<VolumePulse> pulse,
                        std::function<void(float, bool)> changed, std::function<void()> reopened = {}) {
    volume.SetPulse(std::move(pulse));
    volume.changed_ = std::move(changed);
    volume.reopened_ = std::move(reopened);
  }
};
void CheckVolume(bool result, char const *message) {
  if (!result)
    throw std::runtime_error(message);
}
struct NotificationWindow {
  HWND window = nullptr;
  std::shared_ptr<VolumePulse> pulse;
  QuickVolume *volume = nullptr;
  int messages = 0;
  static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
      auto create = reinterpret_cast<CREATESTRUCTW*>(l);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto self = reinterpret_cast<NotificationWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && message == volumePulseMessage) {
      CheckVolume(w == 0 && l == 0, "notification contains a pointer or delegate");
      ++self->messages;
      self->pulse->queued = false;
      if (self->volume)
        self->volume->ProcessPending();
      return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
  }
  NotificationWindow() {
    WNDCLASSW cls{};
    cls.lpfnWndProc = Proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"QuickVolumeNotificationTest";
    RegisterClassW(&cls);
    // A message-only window never takes foreground focus or displays anything.
    window = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                              nullptr, cls.hInstance, this);
    CheckVolume(window != nullptr, "message-only window creation failed");
    pulse = std::make_shared<VolumePulse>(window);
  }
  void Pump() {
    MSG message;
    while (PeekMessageW(&message, window, volumePulseMessage, volumePulseMessage, PM_REMOVE))
      DispatchMessageW(&message);
  }
  ~NotificationWindow() {
    pulse->active = false;
    DestroyWindow(window);
  }
};
void VolumeNotificationTests() {
  NotificationWindow first;
  QuickVolume volume;
  first.volume = &volume;
  int calls = 0, reopened = 0;
  float observed = 0;
  QuickVolumeTestAccess::Configure(volume, first.pulse, [&](float value, bool muted) {
    CheckVolume(!muted, "latest mute state lost");
    observed = value;
    ++calls;
  }, [&] { ++reopened; });
  auto notify = QuickVolumeTestAccess::VolumeCallback(volume);
  auto device = QuickVolumeTestAccess::DeviceCallback(volume);
  AUDIO_VOLUME_NOTIFICATION_DATA data{};
  std::thread producer([&] {
    data.fMasterVolume = .2f;
    notify->OnNotify(&data);
    data.fMasterVolume = .7f;
    notify->OnNotify(&data);
  });
  producer.join();
  CheckVolume(calls == 0, "Core Audio callback ran UI work synchronously");
  first.Pump();
  CheckVolume(first.messages == 1 && calls == 1 && observed == .7f,
              "coalescing lost the final volume or posted extra messages");
  std::puts("PASS: integer notifications coalesce to the latest volume on the UI thread");

  data.fMasterVolume = .3f;
  notify->OnNotify(&data);
  device->OnDefaultDeviceChanged(eRender, eMultimedia, L"test-endpoint");
  first.Pump();
  CheckVolume(reopened == 1 && calls == 1, "old endpoint volume applied after device change");
  std::puts("PASS: default-device changes discard stale endpoint values");

  data.fMasterVolume = .8f;
  notify->OnNotify(&data);
  NotificationWindow replacement;
  replacement.volume = &volume;
  first.pulse->active = false;
  volume.SetPulse(replacement.pulse);
  replacement.Pump();
  first.Pump();
  CheckVolume(calls == 2 && observed == .8f, "window replacement lost a pending update");
  std::puts("PASS: replacing the pulse window preserves a pending notification");

  auto owner = std::make_shared<int>(1);
  std::weak_ptr<int> weakOwner = owner;
  QuickVolumeTestAccess::Configure(volume, replacement.pulse, [owner](float, bool) {});
  owner.reset();
  notify->OnNotify(&data);
  volume.Close();
  volume.Close();
  CheckVolume(weakOwner.expired(), "UI handler retained after Close");
  int before = replacement.messages;
  replacement.Pump(); // The earlier integer message is harmless after Close.
  notify->OnNotify(&data);
  device->OnDefaultDeviceChanged(eRender, eMultimedia, L"late-endpoint");
  replacement.Pump();
  CheckVolume(replacement.messages == before + 1, "late audio callback posted after Close");
  CheckVolume(weakOwner.expired(), "late callback resurrected the UI owner");
  std::puts("PASS: Close releases UI handlers and makes queued and late notifications harmless");
}
void RegistryNotificationTests() {
  struct TestKey {
    std::wstring path = L"Software\\RefinedQuickSettingsTest-" + std::to_wstring(GetCurrentProcessId());
    HKEY key = nullptr;
    TestKey() {
      CheckVolume(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0,
                                   KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS,
                  "test registry key creation failed");
    }
    ~TestKey() {
      RegCloseKey(key);
      RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
    }
  } test;
  RegistryChangeWatch watch(test.path);
  CheckVolume(watch.Changed(), "registry watcher skipped the initial read");
  CheckVolume(!watch.Changed(), "unchanged registry key reread immediately");
  DWORD value = 1;
  CheckVolume(RegSetValueExW(test.key, L"Data", 0, REG_DWORD,
                              reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS,
              "test registry write failed");
  CheckVolume(watch.Changed(), "registry change notification was lost");
  CheckVolume(!watch.Changed(), "registry watcher failed to rearm");
  value = 2;
  CheckVolume(RegSetValueExW(test.key, L"Data", 0, REG_DWORD,
                              reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS,
              "second test registry write failed");
  CheckVolume(watch.Changed(), "rearmed registry watcher missed a write");
  std::puts("PASS: registry values are reread only after change notifications, with rearming");
  CheckVolume(RegDeleteKeyW(HKEY_CURRENT_USER, test.path.c_str()) == ERROR_SUCCESS,
              "test key deletion failed");
  CheckVolume(watch.Changed(), "deleted registry key was not detected");
  CheckVolume(!watch.Changed(), "missing registry key retry is unbounded");
  std::puts("PASS: deleting a watched key safely switches to bounded retry");
}
}
int main() {
  try {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    native::VolumeNotificationTests();
    native::RegistryNotificationTests();
    return 0;
  } catch (std::exception const &error) {
    std::printf("FAIL: %s\n", error.what());
  } catch (winrt::hresult_error const &error) {
    std::printf("FAIL: Windows error 0x%08X\n", unsigned(error.code().value));
  }
  return 1;
}
