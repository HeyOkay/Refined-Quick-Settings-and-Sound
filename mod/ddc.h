#pragma once
#include <windows.h>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <map>
#include <vector>
#include <algorithm>
#include <cmath>
#include "hdr.h"
// Monitor brightness over DDC/CI (dxva2, loaded at run time) for displays
// without a native brightness slider. All monitor I/O runs on one worker
// thread: a DDC/CI request takes tens of milliseconds and must not block the
// shell's UI thread. Writes are coalesced to the latest value and spaced at
// least 50 ms apart, which monitors tolerate.
namespace native {
struct PhysicalMonitor {
  HANDLE handle;
  WCHAR description[128];
};
class Ddc {
public:
  enum class Backend { None, Ddc, HdrSdrWhiteLevel };
  struct Result {
    HMONITOR monitor = nullptr;
    bool supported = false;
    int value = -1;
    unsigned revision = 0;
    int error = 0;
    Backend backend = Backend::None;
  };

private:
  using CountFn = BOOL(WINAPI *)(HMONITOR, DWORD *);
  using GetFn = BOOL(WINAPI *)(HMONITOR, DWORD, PhysicalMonitor *);
  using DestroyFn = BOOL(WINAPI *)(DWORD, PhysicalMonitor *);
  using ReadFn = BOOL(WINAPI *)(HANDLE, DWORD *, DWORD *, DWORD *);
  using WriteFn = BOOL(WINAPI *)(HANDLE, DWORD);
  struct Api {
    CountFn count = nullptr;
    GetFn get = nullptr;
    DestroyFn destroy = nullptr;
    ReadFn read = nullptr;
    WriteFn write = nullptr;
    bool ok = false;
  };
  static Api const &Functions() {
    static Api api = [] {
      Api a;
      auto dll = LoadLibraryExW(L"dxva2.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      if (!dll)
        return a;
      a.count =
          reinterpret_cast<CountFn>(GetProcAddress(dll, "GetNumberOfPhysicalMonitorsFromHMONITOR"));
      a.get = reinterpret_cast<GetFn>(GetProcAddress(dll, "GetPhysicalMonitorsFromHMONITOR"));
      a.destroy = reinterpret_cast<DestroyFn>(GetProcAddress(dll, "DestroyPhysicalMonitors"));
      a.read = reinterpret_cast<ReadFn>(GetProcAddress(dll, "GetMonitorBrightness"));
      a.write = reinterpret_cast<WriteFn>(GetProcAddress(dll, "SetMonitorBrightness"));
      a.ok = a.count && a.get && a.destroy && a.read && a.write;
      return a;
    }();
    return api;
  }
  struct Range {
    DWORD low = 0, high = 100;
    bool known = false;
  };
  std::mutex lock_;
  std::function<void()> notify_;
  std::condition_variable wake_;
  std::thread worker_;
  bool stop_ = false;
  HMONITOR readMonitor_ = nullptr, writeMonitor_ = nullptr;
  Backend writeBackend_ = Backend::Ddc;
  int want_ = -1;
  std::map<HMONITOR, Range> ranges_;
  Result result_;
  template <class F> static bool Each(HMONITOR monitor, LONG &error, F &&f) {
    auto &api = Functions();
    if (!api.ok || !monitor) {
      error = ERROR_NOT_SUPPORTED;
      return false;
    }
    DWORD n = 0;
    if (!api.count(monitor, &n)) {
      error = LONG(GetLastError());
      return false;
    }
    if (!n) {
      error = ERROR_NOT_SUPPORTED;
      return false;
    }
    std::vector<PhysicalMonitor> list(n);
    if (!api.get(monitor, n, list.data())) {
      error = LONG(GetLastError());
      return false;
    }
    bool any = false;
    for (auto &m : list)
      any |= f(m.handle);
    // Preserve the I/O error before handle cleanup can overwrite LastError.
    if (!any && !error)
      error = ERROR_NOT_SUPPORTED;
    api.destroy(n, list.data());
    return any;
  }
  bool ReadDdc(HMONITOR monitor, Range &range, int &current, LONG &error) {
    return Each(monitor, error, [&](HANDLE h) {
      DWORD lo = 0, cur = 0, hi = 0;
      if (!Functions().read(h, &lo, &cur, &hi)) {
        error = LONG(GetLastError());
        return false;
      }
      if (hi <= lo || cur < lo || cur > hi) {
        error = ERROR_INVALID_DATA;
        return false;
      }
      if (current < 0) {
        range = {lo, hi, true};
        current = int(std::lround((cur - lo) * 100. / (hi - lo)));
      }
      return true;
    });
  }
  Result Current(HMONITOR monitor) {
    Result result;
    result.monitor = monitor;
    auto state = hdr::Probe(monitor);
    LONG error = ERROR_SUCCESS;
    if (state.error && !state.enabled) {
      // Unknown topology/color state is not evidence that HDR is off.
      result.error = int(state.error);
      ranges_.erase(monitor);
      return result;
    }
    if (state.enabled) {
      result.backend = Backend::HdrSdrWhiteLevel;
      error = state.error;
      if (!error)
        error = hdr::Read(state.target, result.value);
      result.supported = error == ERROR_SUCCESS;
      // Discard hardware ranges on HDR transitions/hotplug.
      ranges_.erase(monitor);
    } else {
      result.backend = Backend::Ddc;
      Range range;
      result.supported = ReadDdc(monitor, range, result.value, error);
      if (result.supported) {
        ranges_[monitor] = range;
        error = ERROR_SUCCESS;
      } else {
        ranges_.erase(monitor);
      }
    }
    result.error = int(error);
    return result;
  }
  void Publish(Result result, LONG writeError = ERROR_SUCCESS) {
    std::function<void()> notify;
    {
      std::lock_guard guard(lock_);
      result.revision = result_.revision + 1;
      if (writeError)
        result.error = int(writeError);
      result_ = result;
      notify = notify_;
    }
    if (notify)
      notify();
  }
  LONG Apply(HMONITOR monitor, int value, Backend expected) {
    auto state = hdr::Probe(monitor);
    if (state.error)
      return state.error;
    Backend current = state.enabled ? Backend::HdrSdrWhiteLevel : Backend::Ddc;
    // A queued SDR-white value must not become a backlight write (or vice
    // versa) if HDR changes while the worker is servicing another request.
    if (current != expected)
      return ERROR_RETRY;
    if (state.enabled)
      return state.error ? state.error : hdr::Write(state.target, value);
    LONG error = ERROR_SUCCESS;
    Range range = ranges_[monitor];
    if (!range.known) {
      int ignored = -1;
      if (!ReadDdc(monitor, range, ignored, error))
        return error;
    }
    bool ok = Each(monitor, error, [&](HANDLE h) {
      if (Functions().write(
              h, range.low + DWORD(std::lround(value * (range.high - range.low) / 100.))))
        return true;
      error = LONG(GetLastError());
      return false;
    });
    return ok ? ERROR_SUCCESS : error;
  }
  void Run() {
    for (;;) {
      HMONITOR read = nullptr, write = nullptr;
      Backend backend = Backend::Ddc;
      int value = -1;
      {
        std::unique_lock guard(lock_);
        wake_.wait(guard, [&] { return stop_ || readMonitor_ || want_ >= 0; });
        if (stop_)
          return;
        read = readMonitor_;
        readMonitor_ = nullptr;
        write = writeMonitor_;
        backend = writeBackend_;
        value = want_;
        want_ = -1;
      }
      if (write && value >= 0) {
        LONG error = Apply(write, value, backend);
        // Even a rejected write reports the real level. The UI can restore its
        // optimistic thumb and log the returned error once rather than leaving
        // a slider which moves without changing the display.
        Publish(Current(write), error);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (read == write)
          read = nullptr;
      }
      if (read)
        Publish(Current(read));
    }
  }

public:
  Ddc() {
    worker_ = std::thread([this] { Run(); });
  }
  Ddc(Ddc const &) = delete;
  Ddc &operator=(Ddc const &) = delete;
  ~Ddc() {
    {
      std::lock_guard guard(lock_);
      stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable())
      worker_.join();
  }
  void SetNotify(std::function<void()> notify) {
    std::lock_guard guard(lock_);
    notify_ = std::move(notify);
  }
  void Read(HMONITOR monitor) {
    {
      std::lock_guard guard(lock_);
      readMonitor_ = monitor;
    }
    wake_.notify_all();
  }
  void Write(HMONITOR monitor, int value, Backend expected = Backend::Ddc) {
    {
      std::lock_guard guard(lock_);
      writeMonitor_ = monitor;
      writeBackend_ = expected;
      want_ = std::clamp(value, 0, 100);
    }
    wake_.notify_all();
  }
  Result Latest() {
    std::lock_guard guard(lock_);
    return result_;
  }
};
} // namespace native
