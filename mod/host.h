#pragma once
#include "bridge.h"
namespace native {
// Discovery uses only COM produce<> entry points, never the implementation's
// partially constructed `this`. Pattern validated in ControlCenter.pdb.
using Focus = int(WINAPI *)(void *, void *);
using Connect = int(WINAPI *)(void *, int, void *);
using MeasureMixer = int(WINAPI *)(void *, winrt::Windows::Foundation::Size,
                                  winrt::Windows::Foundation::Size *);
inline MeasureMixer originalMeasureMixer = nullptr;
using PageIntro = void(WINAPI *)(void *, X::UIElement *, X::UIElement *, bool);
using PendingDeepLink = void(WINAPI *)(void *, bool);
inline PageIntro originalPageIntro = nullptr;
inline PendingDeepLink originalPendingDeepLink = nullptr;
inline thread_local void *launchingView = nullptr;
inline Focus originalViewFocus = nullptr, originalPageFocus = nullptr;
inline Connect originalViewConnect = nullptr;
inline std::atomic<int> discoveryState{0}; // 0 waiting, 1 installing, 2 ready, 3 failed
inline std::mutex discoveryMutex;
inline std::mutex discoveryInstallMutex;
inline thread_local bool insideDiscovery = false;
enum class Discovery { Focus, Connect, Mixer };
inline void Discovered(void *object, Discovery source) noexcept {
  if (!object || stopping || insideDiscovery)
    return;
  insideDiscovery = true;
  try {
    X::FrameworkElement element{nullptr};
    // The DLL can share a MeasureOverride implementation between controls.
    // Only the mixer's first layout needs to participate in discovery.
    if (SUCCEEDED(static_cast<::IUnknown *>(object)->QueryInterface(
            winrt::guid_of<X::FrameworkElement>(), winrt::put_abi(element))) &&
        element && (source != Discovery::Mixer ||
                    (!element.IsLoaded() && Class(element) == L"ControlCenter.VolumeMixerList"))) {
      {
        // Unload crosses this lock before taking the runtime snapshot. It is
        // never held while the engine waits for work on the UI thread.
        std::lock_guard lock(discoveryMutex);
        if (!stopping && !runtime)
          runtime = std::make_unique<Runtime>(element);
      }
      if (!stopping && runtime) {
        if (source == Discovery::Mixer)
          runtime->DeferMixer(element);
        else if (source == Discovery::Connect)
          runtime->QueueDiscovery(element);
        else
          runtime->OnFocus(element);
      }
    }
  } catch (...) {
    Wh_Log(L"ControlCenter symbol callback: %08X", winrt::to_hresult());
  }
  insideDiscovery = false;
}
inline int WINAPI ViewFocus(void *self, void *args) {
  auto result = originalViewFocus(self, args);
  Discovered(self, Discovery::Focus);
  return result;
}
inline int WINAPI PageFocus(void *self, void *args) {
  auto result = originalPageFocus(self, args);
  Discovered(self, Discovery::Focus);
  return result;
}
inline int WINAPI ViewConnect(void *self, int id, void *target) {
  auto result = originalViewConnect(self, id, target);
  Discovered(target, Discovery::Connect);
  return result;
}
inline int WINAPI MixerMeasure(void *self, winrt::Windows::Foundation::Size available,
                               winrt::Windows::Foundation::Size *desired) {
  Discovered(self, Discovery::Mixer);
  return originalMeasureMixer(self, available, desired);
}
inline void WINAPI CenterLosingFocus(void *self) {
  if (!stopping && runtime && runtime->KeepForSound())
    return;
  originalCenterDeactivated(self);
}
// Control Center marks the view during a direct L2 launch, including keyboard
// activation. Match only that view on its own UI thread. The pointer is an
// identity, never dereferenced. In-panel navigation keeps both animations.
inline void WINAPI TrackDeepLink(void *self, bool pending) {
  if (pending && !stopping)
    launchingView = self;
  else if (launchingView == self)
    launchingView = nullptr;
  originalPendingDeepLink(self, pending);
}
inline void WINAPI PageIntroOnLaunch(void *self, X::UIElement *from, X::UIElement *to, bool forward) {
  if (stopping || !forward || launchingView != self || !from || !to) {
    originalPageIntro(self, from, to, forward);
    return;
  }
  launchingView = nullptr;
  // MS x64 passes these two non-trivial by-value UIElements indirectly.
  // The callee releases both temporaries even on the no-animation path.
  *from = nullptr;
  *to = nullptr;
}
inline bool HookControlCenter(HMODULE controlCenter, bool applyNow) {
  std::lock_guard installLock(discoveryInstallMutex);
  if (stopping)
    return false;
  int expected = 0;
  if (!discoveryState.compare_exchange_strong(expected, 1))
    return expected != 3;
  // Connect discovers newly created views before their first display. Focus
  // also discovers an existing view when the mod is enabled or reloaded after
  // InitializeComponent has already run. Keep both required: without Focus,
  // no Runtime exists to observe subsequent openings of that existing view.
  // The online symbol cache must contain all three entries; older cache files
  // fall back to the matching PDB rather than silently losing late discovery.
  WindhawkUtils::SYMBOL_HOOK controlCenterDllHooks[] = {
      {{LR"(public: virtual int __cdecl winrt::impl::produce<struct winrt::ControlCenter::implementation::ControlCenterView,struct winrt::Windows::UI::Xaml::Controls::IControlOverrides>::OnGotFocus(void *))"},
       &originalViewFocus,
       ViewFocus},
      {{LR"(public: virtual int __cdecl winrt::impl::produce<struct winrt::ControlCenter::implementation::ControlCenterView,struct winrt::Windows::UI::Xaml::Markup::IComponentConnector>::Connect(int,void *))"},
       &originalViewConnect,
       ViewConnect},
      {{LR"(public: virtual int __cdecl winrt::impl::produce<struct winrt::ControlCenter::implementation::FullScreenPage,struct winrt::Windows::UI::Xaml::Controls::IControlOverrides>::OnGotFocus(void *))"},
       &originalPageFocus,
       PageFocus},
      {{LR"(public: virtual int __cdecl winrt::impl::produce<struct winrt::ControlCenter::implementation::VolumeMixerList,struct winrt::Windows::UI::Xaml::IFrameworkElementOverrides>::MeasureOverride(struct winrt::Windows::Foundation::Size,struct winrt::Windows::Foundation::Size *))"},
       &originalMeasureMixer, MixerMeasure, true},
      {{L"private: void __cdecl winrt::ControlCenter::ControlCenterApplication::OnDeactivated(void)"},
       &originalCenterDeactivated, CenterLosingFocus, true},
      {{L"public: void __cdecl winrt::ControlCenter::implementation::ControlCenterView::IsPendingShowDeepLinkOnLaunch(bool)"},
       &originalPendingDeepLink, TrackDeepLink, true},
      {{LR"(private: void __cdecl winrt::ControlCenter::implementation::ControlCenterView::PlayIntroAnimation(struct winrt::Windows::UI::Xaml::UIElement,struct winrt::Windows::UI::Xaml::UIElement,bool))"},
       &originalPageIntro, PageIntroOnLaunch, true},
      {{L"public: static class winrt::ControlCenter::ControlCenterApplication & __cdecl winrt::ControlCenter::ControlCenterApplication::GetInstance(void)"},
       &centerInstance, nullptr, true},
  };
  bool ok = WindhawkUtils::HookSymbols(controlCenter, controlCenterDllHooks,
                                       ARRAYSIZE(controlCenterDllHooks)) &&
            originalViewFocus && originalViewConnect && originalPageFocus;
  if (ok)
    HookQuickRows(controlCenter);
  if (ok && applyNow)
    ok = Wh_ApplyHookOperations();
  discoveryState = ok ? 2 : 3;
  Wh_Log(L"ControlCenter.dll discovery hooks: %s", ok ? L"ready" : L"failed");
  return ok;
}
using HostLoad = decltype(&LoadLibraryExW);
inline HostLoad originalHostLoad = nullptr;
inline HMODULE WINAPI HostLoaded(LPCWSTR path, HANDLE file, DWORD flags) {
  auto result = originalHostLoad(path, file, flags);
  if (result && !stopping && discoveryState == 0 &&
      !(flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE |
                 LOAD_LIBRARY_AS_IMAGE_RESOURCE)) &&
      result == GetModuleHandleW(L"ControlCenter.dll"))
    HookControlCenter(result, true);
  return result;
}
inline bool InitializeHost() {
  auto kernel = GetModuleHandleW(L"kernelbase.dll");
  auto load =
      kernel ? reinterpret_cast<HostLoad>(GetProcAddress(kernel, "LoadLibraryExW")) : nullptr;
  if (!load || !WindhawkUtils::SetFunctionHook(load, HostLoaded, &originalHostLoad))
    return false;
  if (auto controlCenter = GetModuleHandleW(L"ControlCenter.dll"))
    return HookControlCenter(controlCenter, false);
  Wh_Log(L"Waiting for ControlCenter.dll to be loaded by the shell");
  return true;
}
inline void AfterHostInit() {
  // Close the race where the DLL loaded before the load hook was armed.
  if (!stopping)
    if (auto controlCenter = GetModuleHandleW(L"ControlCenter.dll"))
      HookControlCenter(controlCenter, true);
}
inline void StopHost() {
  {
    std::lock_guard installLock(discoveryInstallMutex);
    // Finish any symbol installation before the module can be unloaded.
  }
  {
    std::lock_guard lock(discoveryMutex);
    // stopping is already set by Wh_ModUninit; wait only for runtime creation.
  }
  StopBridge();
}
} // namespace native
