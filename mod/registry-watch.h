#pragma once
#include <windows.h>
#include <string>
#include <utility>

namespace native {
// Poll a kernel event, not the registry value. No worker or DLL callback is
// retained by Windows; closing the key cancels its pending notification.
class RegistryChangeWatch {
  std::wstring path_;
  HKEY key_ = nullptr;
  HANDLE event_ = nullptr;
  bool initialized_ = false, armed_ = false;
  ULONGLONG retryAt_ = 0;
public:
  explicit RegistryChangeWatch(std::wstring path) : path_(std::move(path)) {}
  RegistryChangeWatch(RegistryChangeWatch const &) = delete;
  RegistryChangeWatch &operator=(RegistryChangeWatch const &) = delete;
  ~RegistryChangeWatch() {
    if (key_)
      RegCloseKey(key_);
    if (event_)
      CloseHandle(event_);
  }
  bool Changed() {
    auto now = GetTickCount64();
    bool signaled = event_ && WaitForSingleObject(event_, 0) == WAIT_OBJECT_0;
    if (initialized_ && !signaled && (armed_ || now < retryAt_))
      return false;
    initialized_ = true;
    retryAt_ = now + 2000;
    if (!event_)
      event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!key_) {
      HKEY opened = nullptr;
      if (RegOpenKeyExW(HKEY_CURRENT_USER, path_.c_str(), 0, KEY_NOTIFY, &opened) == ERROR_SUCCESS)
        key_ = opened;
    }
    // Rearm before the caller reads the value so a concurrent write is not lost.
    auto result = key_ && event_
                      ? RegNotifyChangeKeyValue(key_, FALSE,
                            REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC, event_, TRUE)
                      : ERROR_INVALID_HANDLE;
    armed_ = result == ERROR_SUCCESS;
    if (result == ERROR_KEY_DELETED) {
      RegCloseKey(key_);
      key_ = nullptr;
    }
    // Missing keys or notification failures fall back to a bounded retry.
    return true;
  }
};
}
