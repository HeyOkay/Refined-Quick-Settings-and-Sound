#pragma once
#include "layout.h"
#include "quick.h"
#include "tray-order.h"
// Public visual-tree discovery from ControlCenter.dll COM-interface hooks.
// No XAML Diagnostics connection, TAP, or diagnostic instance handles.
namespace native {
inline HWND ThreadWindow(DWORD id) {
  std::vector<HWND> found;
  EnumThreadWindows(
      id,
      [](HWND w, LPARAM p) -> BOOL {
        WCHAR name[96]{};
        GetClassNameW(w, name, 96);
        if (!_wcsicmp(name, L"ControlCenterWindow") ||
            !_wcsicmp(name, L"Windows.UI.Core.CoreWindow"))
          reinterpret_cast<std::vector<HWND> *>(p)->push_back(w);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&found));
  for (auto handle : found) {
    WCHAR name[96]{};
    GetClassNameW(handle, name, ARRAYSIZE(name));
    if (!_wcsicmp(name, L"ControlCenterWindow"))
      return handle;
  }
  return found.empty() ? nullptr : found.front();
}
inline UINT dispatchMessage = RegisterWindowMessageW(L"Windhawk.SoundNative.Dispatch.2");
struct Job {
  std::function<void()> action;
  bool succeeded = false;
};
inline std::mutex jobsMutex;
inline std::map<UINT_PTR, Job *> jobs;
inline std::atomic<UINT_PTR> nextJob = 0;
inline LRESULT CALLBACK DispatchHook(int code, WPARAM w, LPARAM l) {
  if (code >= 0) {
    auto msg = reinterpret_cast<CWPSTRUCT *>(l);
    if (msg->message == dispatchMessage) {
      Job *job = nullptr;
      {
        std::lock_guard lock(jobsMutex);
        auto i = jobs.find(msg->wParam);
        if (i != jobs.end())
          job = i->second;
      }
      if (job)
        try {
          job->action();
          job->succeeded = true;
        } catch (...) {
          Wh_Log(L"UI dispatch: %08X", winrt::to_hresult());
        }
    }
  }
  return CallNextHookEx(nullptr, code, w, l);
}
inline bool Dispatch(HWND window, std::function<void()> action) {
  auto thread = GetWindowThreadProcessId(window, nullptr);
  if (!thread)
    return false;
  if (thread == GetCurrentThreadId()) {
    try {
      action();
      return true;
    } catch (...) {
      Wh_Log(L"UI dispatch: %08X", winrt::to_hresult());
      return false;
    }
  }
  auto hook = SetWindowsHookExW(WH_CALLWNDPROC, DispatchHook, module, thread);
  if (!hook)
    return false;
  Job job{std::move(action)};
  auto cookie = ++nextJob;
  {
    std::lock_guard lock(jobsMutex);
    jobs[cookie] = &job;
  }
  SendMessageW(window, dispatchMessage, cookie, 0);
  {
    std::lock_guard lock(jobsMutex);
    jobs.erase(cookie);
  }
  UnhookWindowsHookEx(hook);
  return job.succeeded;
}

struct Runtime;
using CenterDeactivated = void(WINAPI *)(void *);
using CenterInstance = void *(WINAPI *)();
inline CenterDeactivated originalCenterDeactivated = nullptr;
inline CenterInstance centerInstance = nullptr;
inline void CALLBACK PanelVisibilityChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
inline std::mutex runtimesMutex;
inline std::map<DWORD, Runtime *> runtimes;
struct Runtime {
  HWND window = nullptr, pulseWindow = nullptr;
  UINT_PTR soundDismissTimer = 0;
  bool soundReleaseSeen = false;
  bool deactivating = false;
  winrt::Windows::UI::Composition::Visual soundExit{nullptr};
  winrt::Windows::Foundation::Numerics::float3 soundExitOffset{};
  void EndSoundExit() noexcept {
    if (auto visual = std::exchange(soundExit, nullptr)) {
      try {
        visual.StopAnimation(L"Offset");
        visual.Offset(soundExitOffset);
      } catch (...) {
      }
    }
  }
  // Start the outgoing motion on press, without dismissing the shared HWND.
  // Composition keeps moving while the UI thread prepares the Sound page.
  void BeginSoundExit() noexcept {
    try {
      if (soundExit || quickPages.size() != 1 ||
          !winrt::Windows::UI::ViewManagement::UISettings().AnimationsEnabled())
        return;
      auto view = quickPages.front()->View();
      if (!view || !view.IsLoaded())
        return;
      auto region = Parent(view);
      while (region && region.Name() != L"ControlCenterRegion")
        region = Parent(region);
      if (!region || region.ActualHeight() < 1)
        return;
      using winrt::Windows::Foundation::Numerics::float2;
      auto visual = X::Hosting::ElementCompositionPreview::GetElementVisual(region);
      auto compositor = visual.Compositor();
      auto motion = compositor.CreateVector3KeyFrameAnimation();
      auto target = soundExitOffset = visual.Offset();
      target.y += float(region.ActualHeight()) + 20;
      motion.InsertKeyFrame(1, target, compositor.CreateCubicBezierEasingFunction(
                                             float2{.55f, 0}, float2{1, 1}));
      motion.Duration(std::chrono::milliseconds(135));
      visual.StartAnimation(L"Offset", motion);
      soundExit = visual;
    } catch (...) {
      EndSoundExit();
    }
  }
  void CancelSoundDismiss() {
    if (soundDismissTimer && pulseWindow)
      KillTimer(pulseWindow, soundDismissTimer);
    soundDismissTimer = 0;
    soundReleaseSeen = false;
  }
  static bool PrimaryDown() {
    return (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) != 0;
  }
  bool OverSoundButton() const {
    POINT p{};
    if (!GetCursorPos(&p))
      return false;
    HWND bar = GetAncestor(WindowFromPoint(p), GA_ROOT);
    if (!bar)
      return false;
    auto bounds = reinterpret_cast<UINT_PTR>(GetPropW(bar, traySoundBounds));
    return bounds && MonitorFromWindow(bar, MONITOR_DEFAULTTONULL) == presentedMonitor &&
           ScreenToClient(bar, &p) && tray::InSoundBounds(bounds, p.x, p.y);
  }
  bool KeepForSound() {
    if (!appliedSettings.separateTrayButtons || !appliedSettings.quickSoundAccess ||
        !window || window != pulseWindow || window != presentedPanel ||
        presentedPage == tray::PanelPage::Sound || !centerInstance ||
        !PrimaryDown() || !OverSoundButton())
      return false;
    // During a direct Sound launch the L2 content can already be attached
    // while the last published page is still the root. Do not retain that
    // window or animate it out a second time on a rapid repeat press.
    if (presentedPage == tray::PanelPage::Quick) {
      try {
        auto frame = l2frame.get().try_as<C::ContentControl>();
        if (frame && frame.Visibility() == X::Visibility::Visible && !pages.empty() &&
            frame.Content() == pages.back()->Page())
          return false;
      } catch (...) {
        return false;
      }
    }
    // The tap sends Win+Ctrl+V immediately. The timer only recovers a drag,
    // cancelled gesture or failed shortcut. Activation cancels it on success.
    if (!soundDismissTimer) {
      soundDismissTimer = SetTimer(window, reinterpret_cast<UINT_PTR>(&soundDismissTimer), 80, nullptr);
      if (soundDismissTimer)
        BeginSoundExit();
    }
    return soundDismissTimer != 0;
  }
  HWND presentedSound = nullptr, presentedPanel = nullptr;
  HMONITOR presentedMonitor = nullptr;
  tray::PanelPage presentedPage = tray::PanelPage::Closed;
  winrt::weak_ref<X::FrameworkElement> identifiedPage;
  tray::PanelPage identifiedKind = tray::PanelPage::Other;
  winrt::Windows::UI::Core::CoreDispatcher dispatcher{nullptr};
  HWINEVENTHOOK showHook = nullptr, uncloakHook = nullptr, hideHook = nullptr, cloakHook = nullptr;
  X::DispatcherTimer timer{nullptr}, discoveryTimer{nullptr};
  winrt::event_token tick{}, discoveryTick{};
  std::vector<winrt::weak_ref<X::FrameworkElement>> discoveryCandidates;
  std::vector<X::FrameworkElement::Loading_revoker> loadingCandidates;
  unsigned discoveryAttempts = 0;
  bool busy = false, discovering = false;
  winrt::weak_ref<X::FrameworkElement> l2frame;
  int64_t frameToken = 0, frameVisibilityToken = 0;
  sound::Snapshot lastAudio;
  std::vector<std::unique_ptr<SoundPage>> pages;
  std::vector<std::unique_ptr<QuickPage>> quickPages;
  struct PageWatch {
    winrt::weak_ref<X::FrameworkElement> page;
    winrt::event_token loading{}, loaded{}, layout{};
    std::unique_ptr<Journal> firstFrame;
    std::unique_ptr<Journal> deferredMixer;
    ULONGLONG hiddenAt = 0;
    ULONGLONG deferredAt = 0;
  };
  std::vector<PageWatch> pageWatches;
  struct ViewWatch {
    winrt::weak_ref<X::FrameworkElement> view;
    winrt::event_token loaded{}, layout{};
  };
  std::vector<ViewWatch> viewWatches;
  std::shared_ptr<VolumePulse> volumePulse;
  ModSettings appliedSettings = SettingsSnapshot();
  bool volumeDuringRefresh = false;
  bool Hidden() const { return !WindowShown(window); }
  void ClearSoundPresentation() {
    if (presentedSound)
      RemovePropW(presentedSound, soundPageProperty);
    presentedSound = nullptr;
  }
  // Notify only on a real visibility, page or monitor change. Explorer reads
  // the latest state from the window even if several events arrived together.
  void PublishPanel(HWND next, HMONITOR monitor, tray::PanelPage page, bool hidden = false) {
    if (next == presentedPanel && monitor == presentedMonitor && page == presentedPage)
      return;
    auto old = presentedPanel;
    auto oldMonitor = presentedMonitor;
    if (next && !SetPropW(next, trayPageProperty, reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(page))))
      return;
    if (old && old != next)
      RemovePropW(old, trayPageProperty);
    presentedPanel = next;
    presentedMonitor = monitor;
    presentedPage = page;
    if (!next)
      identifiedPage = nullptr;
    if (!trayPageMessage)
      return;
    for (auto type : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
      for (HWND bar = nullptr; (bar = FindWindowExW(nullptr, bar, type, nullptr));) {
        auto target = MonitorFromWindow(bar, MONITOR_DEFAULTTONULL);
        if (target && (target == monitor || target == oldMonitor))
          PostMessageW(bar, trayPageMessage, reinterpret_cast<WPARAM>(next ? next : old), hidden);
      }
  }
  void ClearPresentation(bool hidden = false) {
    deactivating = false;
    EndSoundExit();
    CancelSoundDismiss();
    ClearSoundPresentation();
    PublishPanel(nullptr, nullptr, tray::PanelPage::Closed, hidden);
  }
  X::FrameworkElement VisibleSubpage() const {
    auto frame = l2frame.get().try_as<C::ContentControl>();
    auto page = frame ? frame.Content().try_as<X::FrameworkElement>() : nullptr;
    if (!page || !page.IsLoaded() || !page.XamlRoot())
      return nullptr;
    for (auto element = page; element; element = Parent(element))
      if (element.Visibility() != X::Visibility::Visible ||
          (element != page && element.Opacity() <= 0))
        return nullptr;
    return page;
  }
  tray::PanelPage IdentifyPage(X::FrameworkElement const &page, bool sound) {
    using Page = tray::PanelPage;
    if (!page)
      return Page::Quick;
    if (sound)
      return Page::Sound;
    if (identifiedPage.get() == page)
      return identifiedKind;
    // The title and list live inside the page template, outside its namescope.
    // Avoid walking the device list on each layout update.
    auto title = Named(page, L"PageTitle").try_as<C::TextBlock>();
    auto label = title ? title.Text() : winrt::hstring{};
    auto kind = Page::Other;
    if (label == L"Wi-Fi" || label == L"WLAN") {
      kind = Page::Network;
    } else {
      auto control = Find(page, [](auto const &e) {
        return e.Name() == L"WiFiNetworkListGrid" ||
               winrt::get_class_name(e) == L"ControlCenter.DevicesFlowWrapper";
      });
      if (control && control.Name() == L"WiFiNetworkListGrid")
        kind = Page::Network;
      else
        kind = tray::DevicePage(String(ModelValue(control, L"InnerControlType")), label);
    }
    if (kind != Page::Other || (!label.empty() && page.ActualWidth() > 0)) {
      identifiedPage = winrt::make_weak(page);
      identifiedKind = kind;
    }
    return kind;
  }
  void ReportPresentation(DWORD shownAt = 0) {
    auto page = VisibleSubpage();
    bool sound = page && Class(page).find(L"ControlCenter.FullScreenPage") != std::wstring::npos &&
                 (page.FindName(L"OutputGroupTitle") || Named(page, L"OutputGroupTitle"));
    bool split = appliedSettings.separateTrayButtons;
    auto monitor = (sound || split) && window ? MonitorFromWindow(window, MONITOR_DEFAULTTONULL) : nullptr;
    bool shown = monitor && !Hidden();
    if (split && shown)
      PublishPanel(window, monitor, IdentifyPage(page, sound));
    else if (presentedPanel)
      PublishPanel(nullptr, nullptr, tray::PanelPage::Closed, split && Hidden());
    if (presentedSound && (!sound || !shown || presentedSound != window))
      ClearSoundPresentation();
    if (!sound)
      return;
    if (shown && (GetPropW(window, soundPageProperty) == monitor ||
                  SetPropW(window, soundPageProperty, monitor)))
      presentedSound = window;
    if (!monitor || (!shown && !shownAt))
      return;
    // WinEvent callbacks can be queued behind a close. A show event for the
    // current Sound page is still evidence that the request activated it.
    for (auto type : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
      for (HWND taskbar = nullptr; (taskbar = FindWindowExW(nullptr, taskbar, type, nullptr));)
        if (auto token = reinterpret_cast<UINT_PTR>(GetPropW(taskbar, soundRequestProperty));
            token && MonitorFromWindow(taskbar, MONITOR_DEFAULTTONULL) == monitor &&
            (!shownAt || SoundEventMatchesRequest(token, shownAt)))
          PostMessageW(taskbar, soundShownMessage, token, reinterpret_cast<LPARAM>(monitor));
  }
  void Wake() {
    if (timer && !stopping) {
      timer.Interval(std::chrono::milliseconds(200));
      timer.Start();
    }
  }
  static LRESULT CALLBACK VolumeProc(HWND handle, UINT message, WPARAM w, LPARAM l,
                                     DWORD_PTR reference) {
    auto self = reinterpret_cast<Runtime *>(reference);
    if (soundDismissMessage && message == soundDismissMessage) {
      // A late launch can become visible after the next tray press already
      // took focus. It won't get a second WM_ACTIVATE on another click.
      // Never restart a running native exit or dismiss a different page.
      auto bar = reinterpret_cast<HWND>(w);
      if (!stopping && !self->deactivating && handle == self->presentedSound &&
          handle == self->window && WindowShown(handle) && bar && bar == GetForegroundWindow() &&
          MonitorFromWindow(bar, MONITOR_DEFAULTTONULL) == self->presentedMonitor &&
          self->appliedSettings.separateTrayButtons && self->appliedSettings.quickSoundAccess &&
          centerInstance && originalCenterDeactivated) {
        self->deactivating = true;
        self->CancelSoundDismiss();
        self->EndSoundExit();
        originalCenterDeactivated(centerInstance());
      }
      return 0;
    }
    if (self->soundDismissTimer && handle == self->pulseWindow) {
      if (message == WM_ACTIVATE && LOWORD(w) != WA_INACTIVE && !self->soundExit)
        self->CancelSoundDismiss();
      if (message == WM_TIMER && w == self->soundDismissTimer) {
        // A release may be queued in Explorer. Give it one tick to reach
        // ShellHost, regardless of how long the user held the button down.
        if (!stopping && !self->soundReleaseSeen) {
          if (!PrimaryDown()) {
            self->soundReleaseSeen = true;
            return 0;
          }
          if (self->OverSoundButton() && !(GetAsyncKeyState(VK_ESCAPE) & 0x8000))
            return 0;
        }
        self->CancelSoundDismiss();
        self->EndSoundExit();
        if (!stopping && GetForegroundWindow() != handle && WindowShown(handle) &&
            centerInstance && originalCenterDeactivated)
          originalCenterDeactivated(centerInstance());
        return 0;
      }
    }
    if (message == volumePulseMessage) {
      if (self->volumePulse)
        self->volumePulse->queued = false;
      if (!stopping)
        try {
          if (self->busy)
            self->volumeDuringRefresh = true;
          else {
            for (auto const &quick : self->quickPages)
              quick->ProcessVolumeNotifications();
            for (auto const &page : self->pages)
              if (self->IsCurrentPage(page->Page()))
                page->RefreshMasterNow();
          }
        } catch (...) {
          Wh_Log(L"MasterPulseError %08X", winrt::to_hresult());
        }
      return 0;
    }
    if (message == WM_NCDESTROY) {
      if (self->presentedSound == handle || self->presentedPanel == handle)
        self->ClearPresentation();
      if (self->pulseWindow == handle) {
        self->CancelSoundDismiss();
        if (self->volumePulse)
          self->volumePulse->active = false;
        self->pulseWindow = nullptr;
      }
      if (self->window == handle)
        self->window = nullptr;
      WindhawkUtils::RemoveWindowSubclassFromAnyThread(handle, VolumeProc);
    }
    return DefSubclassProc(handle, message, w, l);
  }
  void EnsureVolumePulse() {
    HWND next = window && IsWindow(window) ? window : ThreadWindow(GetCurrentThreadId());
    if (!next || GetWindowThreadProcessId(next, nullptr) != GetCurrentThreadId())
      return;
    window = next;
    if (pulseWindow == next && IsWindow(pulseWindow))
      return;
    CancelSoundDismiss();
    if (volumePulse)
      volumePulse->active = false;
    if (pulseWindow && IsWindow(pulseWindow))
      WindhawkUtils::RemoveWindowSubclassFromAnyThread(pulseWindow, VolumeProc);
    pulseWindow = nullptr;
    auto fresh = std::make_shared<VolumePulse>(next);
    if (!WindhawkUtils::SetWindowSubclassFromAnyThread(next, VolumeProc,
                                                       reinterpret_cast<DWORD_PTR>(this))) {
      fresh->active = false;
      Wh_Log(L"Could not subclass the Control Center window");
      return;
    }
    pulseWindow = next;
    volumePulse = std::move(fresh);
    for (auto const &quick : quickPages)
      quick->SetVolumePulse(volumePulse);
  }
  explicit Runtime(X::FrameworkElement const &anchor)
      : window(ThreadWindow(GetCurrentThreadId())), dispatcher(anchor.Dispatcher()) {
    timer = X::DispatcherTimer();
    timer.Interval(std::chrono::milliseconds(200));
    tick = timer.Tick([this](auto &&, auto &&) { Refresh(); });
    discoveryTimer = X::DispatcherTimer();
    discoveryTimer.Interval(std::chrono::milliseconds(1));
    discoveryTick = discoveryTimer.Tick([this](auto &&, auto &&) { DiscoverPending(); });
    DWORD process = GetCurrentProcessId(), thread = GetCurrentThreadId();
    auto watch = [process, thread](DWORD event) {
      return SetWinEventHook(event, event, nullptr, PanelVisibilityChanged, process, thread,
                             WINEVENT_OUTOFCONTEXT);
    };
    showHook = watch(EVENT_OBJECT_SHOW);
    uncloakHook = watch(EVENT_OBJECT_UNCLOAKED);
    hideHook = watch(EVENT_OBJECT_HIDE);
    cloakHook = watch(EVENT_OBJECT_CLOAKED);
    std::lock_guard lock(runtimesMutex);
    runtimes[thread] = this;
  }
  void OnFrameContent(X::DependencyObject const &sender) {
    identifiedPage = nullptr;
    auto frame = sender.try_as<C::ContentControl>();
    if (!frame)
      return;
    auto page = frame.Content().try_as<X::FrameworkElement>();
    ReportPresentation();
    if (!page || Class(page).find(L"ControlCenter.FullScreenPage") == std::wstring::npos)
      return;
    WatchPage(page);
    Wake();
    BeforeDisplay(page, true);
  }
  void WatchFrame(X::FrameworkElement const &frame) {
    if (auto current = l2frame.get(); current && current == frame)
      return;
    UnwatchFrame();
    if (!frame.try_as<C::ContentControl>())
      return;
    l2frame = winrt::make_weak(frame);
    frameToken = frame.RegisterPropertyChangedCallback(
        C::ContentControl::ContentProperty(),
        [this](X::DependencyObject const &sender, X::DependencyProperty const &) {
          try {
            OnFrameContent(sender);
          } catch (...) {
          }
        });
    frameVisibilityToken = frame.RegisterPropertyChangedCallback(
        X::UIElement::VisibilityProperty(),
        [this](X::DependencyObject const &, X::DependencyProperty const &) {
          try {
            ReportPresentation();
          } catch (...) {
            Wh_Log(L"Sound page visibility: %08X", winrt::to_hresult());
          }
        });
    OnFrameContent(frame);
  }
  void UnwatchFrame() {
    ClearPresentation();
    if (auto frame = l2frame.get())
      for (auto const &[property, token] :
           {std::pair{C::ContentControl::ContentProperty(), frameToken},
            std::pair{X::UIElement::VisibilityProperty(), frameVisibilityToken}})
        if (token)
          try {
            frame.UnregisterPropertyChangedCallback(property, token);
          } catch (...) {
          }
    l2frame = nullptr;
    frameToken = frameVisibilityToken = 0;
  }
  bool IsCurrentPage(X::FrameworkElement const &page) const {
    auto frame = l2frame.get().try_as<C::ContentControl>();
    return !frame || frame.Content() == page;
  }
  // VolumeMixerList is a UserControl. Its inner ListView otherwise realizes
  // all audio session templates before the first LayoutUpdated, even when
  // our mixer will be collapsed. Leave the header and model intact.
  void DeferMixer(X::FrameworkElement const &mixer) {
    if (busy || discovering)
      return;
    auto page = Parent(mixer);
    while (page && Class(page) != L"ControlCenter.FullScreenPage")
      page = Parent(page);
    if (!page || !IsCurrentPage(page))
      return;
    for (auto const &item : pages)
      if (item->Page() == page)
        return;
    // Even an expanded list gets a different ItemContainerStyle in Apply.
    // Let that style land before XAML realizes the native app images.
    auto control = mixer.try_as<C::UserControl>();
    auto content = control ? control.Content() : nullptr;
    if (!content || !Named(content, L"MixerGroupTitle"))
      return;
    auto list = Find(content, [](auto const &item) {
      return bool(item.template try_as<C::ListView>());
    });
    if (!list || list.Visibility() != X::Visibility::Visible)
      return;
    // On the first opening after enabling the mod, focus discovery comes
    // later than measurement. Only watch a page already owned by L2Frame.
    if (!l2frame.get()) {
      auto frame = Parent(page);
      while (frame && frame.Name() != L"L2Frame")
        frame = Parent(frame);
      auto host = frame.try_as<C::ContentControl>();
      if (!host || host.Content() != page)
        return;
      WatchPage(page);
      Wake();
    }
    for (auto &watch : pageWatches)
      if (watch.page.get() == page && !watch.deferredAt) {
        watch.deferredAt = GetTickCount64();
        watch.deferredMixer = std::make_unique<Journal>();
        watch.deferredMixer->Save(list, X::UIElement::VisibilityProperty());
        list.Visibility(X::Visibility::Collapsed);
        break;
      }
  }
  void PreparePage(X::FrameworkElement const &page) {
    for (auto const &item : pages)
      if (item->Page() == page) {
        item->BeforeRender();
        return;
      }
    if (Retired(page) || (!page.IsLoaded() && !Parent(page)) ||
        (!page.FindName(L"OutputGroupTitle") && !Named(page, L"OutputGroupTitle")))
      return;
    RetireOthers(page);
    // Hand the original visibility/binding to SoundPage's normal journal.
    // Both changes occur in the same layout callback, before the next measure.
    for (auto &watch : pageWatches)
      if (watch.page.get() == page)
        watch.deferredMixer.reset();
    auto pulse = volumePulse;
    auto patch = std::make_unique<SoundPage>(page, window, lastAudio, [pulse] {
      if (pulse)
        pulse->Post();
    });
    if (patch->Apply()) {
      if (auto watch = std::find_if(pageWatches.begin(), pageWatches.end(),
                                   [&](auto const &item) { return item.page.get() == page; });
          watch != pageWatches.end())
        watch->firstFrame.reset();
      patch->PrepareInitialLayout();
      patch->BeforeRender();
      pages.push_back(std::move(patch));
      Wh_Log(L"Sound page attached through ControlCenter symbols");
    }
  }
  void BeforeDisplay(X::FrameworkElement const &page, bool opening) noexcept {
    if (stopping || busy)
      return;
    busy = true;
    try {
      if (IsCurrentPage(page)) {
        if (opening || pulseWindow != window || !pulseWindow)
          EnsureVolumePulse();
        // Content, visibility and show events also report presentation. Don't
        // enumerate taskbars on every layout pass of an already visible page.
        if (opening || !presentedSound)
          ReportPresentation();
        PreparePage(page);
        if (soundExit && page.IsLoaded() && GetForegroundWindow() == window) {
          EndSoundExit();
          CancelSoundDismiss();
        }
      }
    } catch (...) {
      Wh_Log(L"Initial native layout: %08X", winrt::to_hresult());
    }
    busy = false;
    if (volumeDuringRefresh) {
      volumeDuringRefresh = false;
      if (volumePulse)
        volumePulse->Post();
    }
  }
  // The shell can retain old page objects. Only a new current Sound page
  // retires them and stops their handlers.
  std::vector<winrt::weak_ref<X::FrameworkElement>> retired;
  bool Retired(X::FrameworkElement const &page) {
    for (auto it = retired.begin(); it != retired.end();) {
      auto p = it->get();
      if (!p) {
        it = retired.erase(it);
        continue;
      }
      if (p == page)
        return true;
      ++it;
    }
    return false;
  }
  void RetireOthers(X::FrameworkElement const &page) {
    for (auto it = pageWatches.begin(); it != pageWatches.end();) {
      auto existing = it->page.get();
      if (existing && existing == page) {
        ++it;
        continue;
      }
      if (existing) {
        existing.Loading(it->loading);
        existing.Loaded(it->loaded);
        existing.LayoutUpdated(it->layout);
        retired.push_back(it->page);
      }
      it = pageWatches.erase(it);
    }
    for (auto it = pages.begin(); it != pages.end();) {
      if ((*it)->Page() == page) {
        ++it;
        continue;
      }
      if (auto old = (*it)->Page())
        retired.push_back(winrt::make_weak(old));
      (*it)->Abandon();
      it = pages.erase(it);
    }
  }
  // Same for Quick Settings, in case the shell also rebuilds ControlCenterView.
  winrt::weak_ref<X::FrameworkElement> newestQuick;
  void RetireQuick() {
    auto view = newestQuick.get();
    if (!view)
      return;
    newestQuick = nullptr;
    for (auto it = quickPages.begin(); it != quickPages.end();) {
      if ((*it)->View() == view) {
        ++it;
        continue;
      }
      (*it)->Restore();
      it = quickPages.erase(it);
    }
  }
  void WatchPage(X::FrameworkElement const &page) {
    // Discovery also visits pages that the shell is building off-screen.
    if (!IsCurrentPage(page) || Retired(page))
      return;
    for (auto it = pageWatches.begin(); it != pageWatches.end();)
      if (auto existing = it->page.get()) {
        if (existing == page)
          return;
        ++it;
      } else
        it = pageWatches.erase(it);
    auto weak = winrt::make_weak(page);
    PageWatch watch;
    watch.page = weak;
    // Content can be assigned before Loaded, and its stock layout can be
    // rendered during the native entrance. Hold that content until Apply()
    // has rebuilt it. The native surface and its animation remain active.
    if (page.FindName(L"OutputGroupTitle") || Named(page, L"OutputGroupTitle")) {
      watch.firstFrame = std::make_unique<Journal>();
      watch.firstFrame->Save(page, X::UIElement::OpacityProperty());
      page.Opacity(0);
      watch.hiddenAt = GetTickCount64();
    }
    watch.loading = page.Loading([this, weak](auto &&, auto &&) {
      if (auto page = weak.get())
        BeforeDisplay(page, true);
    });
    watch.loaded = page.Loaded([this, weak](auto &&, auto &&) {
      if (auto page = weak.get())
        BeforeDisplay(page, true);
    });
    watch.layout = page.LayoutUpdated([this, weak](auto &&, auto &&) {
      if (auto page = weak.get())
        BeforeDisplay(page, false);
    });
    pageWatches.push_back(std::move(watch));
  }

  void WatchView(X::FrameworkElement const &view) {
    for (auto it = viewWatches.begin(); it != viewWatches.end();) {
      if (auto existing = it->view.get()) {
        if (existing == view)
          return;
        ++it;
      } else
        it = viewWatches.erase(it);
    }
    auto weak = winrt::make_weak(view);
    auto retry = [this, weak](auto &&, auto &&) {
      if (stopping || discovering || l2frame.get())
        return;
      if (auto view = weak.get())
        Discover(view);
    };
    ViewWatch watch{weak};
    watch.loaded = view.Loaded(retry);
    watch.layout = view.LayoutUpdated(retry);
    viewWatches.push_back(std::move(watch));
  }
  void Track(X::FrameworkElement const &element) {
    auto type = Class(element);
    if (type == L"ControlCenter.ControlCenterView") {
      WatchView(element);
      bool known = false;
      for (auto const &q : quickPages)
        if (q->View() == element) {
          q->Dirty();
          known = true;
          break;
        }
      if (!known) {
        quickPages.push_back(std::make_unique<QuickPage>(element, window, volumePulse));
        newestQuick = winrt::make_weak(element);
        Wh_Log(L"Control Center view discovered through symbols");
      }
    }
    if (element.Name() == L"L2Frame")
      WatchFrame(element);
    if (type.find(L"ControlCenter.FullScreenPage") != std::wstring::npos) {
      WatchPage(element);
      if (element.IsLoaded())
        BeforeDisplay(element, false);
    }
  }
  // Focus bubbles through both the page and the view. If the watched frame
  // still belongs to this view, its Content callback already tracks navigation.
  // A new view, a replaced frame or late attachment still needs full discovery.
  void OnFocus(X::FrameworkElement const &element) {
    if (stopping || discovering)
      return;
    if (auto frame = l2frame.get().try_as<C::ContentControl>();
        frame && frame.IsLoaded() && quickPages.size() == 1) {
      auto view = quickPages.front()->View();
      if (view && view.IsLoaded() && (element == view || element == frame.Content())) {
        for (auto parent = Parent(frame); parent; parent = Parent(parent))
          if (parent == view) {
            Wake();
            if (auto page = frame.Content().try_as<X::FrameworkElement>();
                page && Class(page).find(L"ControlCenter.FullScreenPage") != std::wstring::npos) {
              WatchPage(page);
              BeforeDisplay(page, false);
            }
            return;
          }
      }
    }
    Discover(element);
  }
  bool Discover(X::FrameworkElement const &element) {
    if (!element || stopping || discovering)
      return false;
    discovering = true;
    bool found = false;
    try {
      auto root = element;
      if (auto xaml = element.XamlRoot()) {
        if (auto content = xaml.Content().try_as<X::FrameworkElement>())
          root = content;
      } else {
        for (int depth = 0; depth < 64; ++depth) {
          auto parent = Parent(root);
          if (!parent)
            break;
          root = parent;
        }
      }
      std::vector<X::FrameworkElement> targets;
      Find(root, [&](auto const &item) {
        auto type = Class(item);
        if (type == L"ControlCenter.ControlCenterView" || item.Name() == L"L2Frame" ||
            type.find(L"ControlCenter.FullScreenPage") != std::wstring::npos)
          targets.push_back(item);
        return false;
      });
      // Tree traversal finishes before patching anything in that tree.
      EnsureVolumePulse();
      for (auto const &target : targets) {
        Track(target);
        found = true;
      }
      Wake();
      Refresh();
    } catch (...) {
      Wh_Log(L"Control Center discovery: %08X", winrt::to_hresult());
    }
    discovering = false;
    return found;
  }
  // The dispatcher timer can run after Windows has already started showing
  // the two-row template. Attach to the completed tree on Loading so the
  // first LayoutUpdated can set the row count before composition.
  void PrimeQuick(X::FrameworkElement const &child) noexcept {
    if (stopping || discovering || busy)
      return;
    discovering = true;
    try {
      for (auto view = child; view; view = Parent(view)) {
        if (Class(view) != L"ControlCenter.ControlCenterView")
          continue;
        loadingCandidates.clear();
        if (std::none_of(quickPages.begin(), quickPages.end(),
                         [&](auto const &q) { return q->View() == view; })) {
          EnsureVolumePulse();
          Track(view);
          Wake();
        }
        break;
      }
    } catch (...) {
      Wh_Log(L"Quick Settings loading: %08X", winrt::to_hresult());
    }
    discovering = false;
  }
  void QueueDiscovery(X::FrameworkElement const &child) {
    if (stopping)
      return;
    // Connect runs inside InitializeComponent: keep only a weak reference to
    // its completed child, and never query or retain the half-constructed view.
    if (discoveryCandidates.size() < 64) {
      discoveryCandidates.push_back(winrt::make_weak(child));
      loadingCandidates.push_back(child.Loading(winrt::auto_revoke,
          [this](X::FrameworkElement const &sender, auto &&) { PrimeQuick(sender); }));
    }
    if (!discoveryAttempts) {
      discoveryAttempts = 1;
      discoveryTimer.Interval(std::chrono::milliseconds(1));
      discoveryTimer.Start();
    }
  }
  void DiscoverPending() {
    discoveryTimer.Stop();
    if (stopping) {
      discoveryCandidates.clear();
      discoveryAttempts = 0;
      return;
    }
    auto candidates = std::move(discoveryCandidates);
    discoveryCandidates.clear();
    bool found = false;
    for (auto const &weak : candidates)
      if (auto child = weak.get())
        if (Discover(child)) {
          found = true;
          break;
        }
    if (found || discoveryAttempts++ >= 8) {
      loadingCandidates.clear();
      discoveryCandidates.clear();
      discoveryAttempts = 0;
    } else {
      for (auto &weak : candidates)
        if (discoveryCandidates.size() < 64)
          discoveryCandidates.push_back(std::move(weak));
      discoveryTimer.Interval(std::chrono::milliseconds(16));
      discoveryTimer.Start();
    }
  }
  void Refresh() {
    if (stopping || busy)
      return;
    busy = true;
    try {
      EnsureVolumePulse();
      ReportPresentation();
      RetireQuick();
      ApplySettings();
      for (auto &watch : pageWatches) {
        if (watch.firstFrame && GetTickCount64() - watch.hiddenAt >= 400)
          watch.firstFrame.reset();
        if (watch.deferredMixer && GetTickCount64() - watch.deferredAt >= 400)
          watch.deferredMixer.reset();
      }
      // Loading and layout events can temporarily detach the page or its
      // output heading while the frame still owns it. Preserve its controls
      // and handlers. RetireOthers handles replacement of the frame content.
      for (auto const &page : pages)
        if (page->Loaded() && IsCurrentPage(page->Page()))
          page->Refresh();
      for (auto const &q : quickPages)
        q->Refresh();
    } catch (...) {
      Wh_Log(L"Native layout: %08X", winrt::to_hresult());
    }
    if (timer) {
      if (Hidden() && showHook && uncloakHook)
        timer.Stop();
      else {
        auto interval = std::chrono::milliseconds(Hidden() ? 2000 : 200);
        if (timer.Interval() != winrt::Windows::Foundation::TimeSpan(interval))
          timer.Interval(interval);
      }
    }
    busy = false;
    if (volumeDuringRefresh) {
      volumeDuringRefresh = false;
      if (volumePulse)
        volumePulse->Post();
    }
  }
  void ApplySettings() {
    auto next = SettingsSnapshot();
    if (appliedSettings == next)
      return;
    for (auto const &page : pages)
      page->ApplySettings(next);
    for (auto &quick : quickPages)
      if (!quick->ApplySettings(next)) {
        auto view = quick->View();
        quick->Restore();
        quick = std::make_unique<QuickPage>(view, window, volumePulse);
      }
    appliedSettings = std::move(next);
    Wh_Log(L"Applied settings to %zu Quick Settings views and %zu Sound pages",
           quickPages.size(), pages.size());
  }
  void Stop() {
    EndSoundExit();
    CancelSoundDismiss();
    StopExitWork();
    if (timer) {
      timer.Stop();
      timer.Tick(tick);
    }
    if (discoveryTimer) {
      discoveryTimer.Stop();
      discoveryTimer.Tick(discoveryTick);
    }
    discoveryCandidates.clear();
    loadingCandidates.clear();
    for (auto hook : {showHook, uncloakHook, hideHook, cloakHook})
      if (hook)
        UnhookWinEvent(hook);
    showHook = uncloakHook = hideHook = cloakHook = nullptr;
    if (volumePulse)
      volumePulse->active = false;
    if (pulseWindow && IsWindow(pulseWindow))
      WindhawkUtils::RemoveWindowSubclassFromAnyThread(pulseWindow, VolumeProc);
    pulseWindow = nullptr;
    UnwatchFrame();
    for (auto const &watch : viewWatches)
      if (auto view = watch.view.get()) {
        view.Loaded(watch.loaded);
        view.LayoutUpdated(watch.layout);
      }
    viewWatches.clear();
    for (auto const &watch : pageWatches)
      if (auto page = watch.page.get()) {
        page.Loading(watch.loading);
        page.Loaded(watch.loaded);
        page.LayoutUpdated(watch.layout);
      }
    pageWatches.clear();
    for (auto &q : quickPages)
      q->Restore();
    quickPages.clear();
    for (auto &page : pages)
      page->Restore();
    pages.clear();
    modelMembers.reset();
    timer = nullptr;
    discoveryTimer = nullptr;
    std::lock_guard lock(runtimesMutex);
    if (auto it = runtimes.find(GetCurrentThreadId()); it != runtimes.end() && it->second == this)
      runtimes.erase(it);
  }
};
// UI-thread state is explicitly stopped on unload; no XAML destruction during
// process/thread termination after the other threads have already disappeared.
[[clang::no_destroy]] inline thread_local std::unique_ptr<Runtime> runtime;
inline void CALLBACK PanelVisibilityChanged(HWINEVENTHOOK, DWORD event, HWND handle, LONG object,
                                            LONG child, DWORD, DWORD shownAt) {
  if (stopping || object != OBJID_WINDOW || child != CHILDID_SELF || !runtime || !handle)
    return;
  WCHAR name[96]{};
  GetClassNameW(handle, name, ARRAYSIZE(name));
  if (_wcsicmp(name, L"ControlCenterWindow"))
    return;
  if (event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_CLOAKED) {
    if (runtime->window == handle)
      runtime->deactivating = false;
    if (runtime->window == handle && !runtime->busy && !runtime->discovering)
      for (auto const &quick : runtime->quickPages)
        quick->Hidden();
    if (runtime->presentedSound == handle || runtime->presentedPanel == handle)
      runtime->ClearPresentation(true);
    return;
  }
  // This is only the visibility handle. EnsureVolumePulse owns pulseWindow.
  runtime->window = handle;
  try {
    runtime->ReportPresentation(shownAt);
  } catch (...) {
    Wh_Log(L"Sound page presentation: %08X", winrt::to_hresult());
  }
  runtime->Wake();
}
inline void RefreshHostSettings() {
  std::vector<HWND> windows;
  {
    std::lock_guard lock(runtimesMutex);
    for (auto const &[thread, state] : runtimes)
      if (auto handle = ThreadWindow(thread))
        windows.push_back(handle);
  }
  for (auto window : windows)
    Dispatch(window, [] {
      if (runtime)
        runtime->Wake();
    });
}
inline void StopBridge() {
  std::vector<std::pair<DWORD, Runtime *>> copy;
  {
    std::lock_guard lock(runtimesMutex);
    for (auto pair : runtimes)
      copy.push_back(pair);
  }
  auto stop = [] {
    if (runtime) {
      runtime->Stop();
      runtime.reset();
    }
  };
  for (auto [thread, state] : copy) {
    auto threadHandle = OpenThread(SYNCHRONIZE, FALSE, thread);
    bool exited = threadHandle && WaitForSingleObject(threadHandle, 0) == WAIT_OBJECT_0;
    if (threadHandle)
      CloseHandle(threadHandle);
    if (exited) {
      // Its UI callbacks cannot run; do not release XAML references off-thread.
      Wh_Log(L"Control Center UI thread %u has exited; retaining its XAML state", thread);
      continue;
    }
    // pulseWindow is owned and replaced by the UI thread, including during
    // WM_NCDESTROY. Resolve a live dispatch window without reading its state.
    HWND handle = ThreadWindow(thread);
    if (handle && GetWindowThreadProcessId(handle, nullptr) == thread && Dispatch(handle, stop))
      continue;
    // A dispatcher shutting down can complete without invoking the delegate.
    // Keep unreachable thread-affine state, but never pin this mod's DLL.
    auto dispatcher = state->dispatcher;
    if (!DispatchCleanup(dispatcher, stop))
      Wh_Log(L"Control Center UI thread %u is shutting down; retaining its XAML state", thread);
  }
}
} // namespace native
