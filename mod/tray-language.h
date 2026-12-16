#pragma once
#include "tray-buttons.h"
#include <type_traits>

namespace native::tray {
inline bool OpenNativeSound();
inline bool IsControlCenterWindow(HWND window);
inline UINT languageClickMessage = RegisterWindowMessageW(L"Windhawk.Refined.LanguageClick.1");
inline UINT languageHoverMessage = RegisterWindowMessageW(L"Windhawk.Refined.LanguageHover.1");
inline UINT languageDismissMessage = RegisterWindowMessageW(L"Shell_InputSwitch_Dismiss");
inline UINT ringPressedMessage = RegisterWindowMessageW(L"HaloBattery.OneRing.Pressed.1");

// One Ring is a separate child window. Check the actual press and hit
// before treating it as a click outside the shell's tray flyouts.
inline void HandleRingPress(HWND bar, HWND ring) {
  POINT pt{};
  if (stopping || updatingButtons || !splitBars || !ring ||
      GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) >= 0 ||
      !GetCursorPos(&pt) || WindowFromPoint(pt) != ring ||
      FindWindowExW(bar, nullptr, L"HaloBattery.OneRing", nullptr) != ring)
    return;
  auto it = splitBars->find(bar);
  if (it == splitBars->end())
    return;
  it->second->ReleaseNativeHighlights(TrayPart::Outside);
  if (CurrentPanel(bar).window)
    it->second->RequestSelection(TrayPart::Outside);
  // The non-activating child can leave the overflow open behind its card.
  // Give focus back to its own bar like a normal tray press. Never invoke
  // the toggle here: the widget may already be dismissing it asynchronously.
  auto foreground = GetForegroundWindow();
  if (foreground && SplitTray::OverflowVisible(bar, foreground) && foreground == GetForegroundWindow())
    SetForegroundWindow(bar);
}

// The input switcher doesn't take focus from Control Center. Its full-screen
// dismiss surface also consumes the first press outside the language list.
// Let Windows process that press normally. Resolve only taskbar presses, on
// the taskbar thread, without replaying mouse input.
inline constexpr PCWSTR languageOverlayClass = L"Shell_InputSwitchDismissOverlay";
inline std::atomic<HWND> languageOverlay{nullptr};
struct LanguageClick {
  HWND taskbar = nullptr;
  HWND overlay = nullptr;
  POINT point{};
  ULONGLONG time = 0;
  UINT_PTR id = 0;
};
inline std::mutex languageMutex;
inline LanguageClick languageClick;
inline UINT_PTR languageSequence = 0;

// The dismiss surface and taskbar live on different Explorer threads. Keep
// at most one update in each taskbar queue and resolve the current button on
// its own XAML thread. No polling, and no mouse messages sent to other apps.
struct LanguageHover {
  bool inside = false, queued = false;
};
inline std::map<HWND, LanguageHover> languageHovers;

inline void QueueLanguageHover(HWND overlay = nullptr) {
  POINT point{};
  bool moving = overlay && GetCursorPos(&point);
  bool entering = false;
  {
    std::lock_guard lock(languageMutex);
    for (auto &[bar, state] : languageHovers) {
      RECT bounds{};
      bool inside = moving && GetWindowRect(bar, &bounds) && PtInRect(&bounds, point);
      if (!inside && !state.inside)
        continue;
      entering |= inside && !state.inside;
      state.inside = inside;
      if (!state.queued)
        state.queued = PostMessageW(bar, languageHoverMessage, 0, 0) != FALSE;
    }
  }
  if (entering) {
    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, overlay, 0};
    TrackMouseEvent(&track);
  }
}

inline void HandleLanguageHover(HWND bar) {
  bool inside;
  {
    std::lock_guard lock(languageMutex);
    auto it = languageHovers.find(bar);
    if (it == languageHovers.end() || !std::exchange(it->second.queued, false))
      return;
    inside = it->second.inside;
  }
  if (stopping || updatingButtons || !splitBars)
    return;
  auto it = splitBars->find(bar);
  if (it == splitBars->end())
    return;
  POINT point{};
  auto overlay = languageOverlay.load();
  auto part = TrayPart::None;
  if (inside && overlay && GetCursorPos(&point) &&
      GetAncestor(WindowFromPoint(point), GA_ROOT) == overlay)
    part = it->second->HitTest(point);
  it->second->SetLanguageHover(part);
}

inline void ActivateFromLanguage(HWND taskbar, SplitTray &tray, TrayPart part) {
  if (part == TrayPart::None)
    return;
  CancelSoundTap();
  if (part == TrayPart::Overflow) {
    pendingQuick = {};
    tray.OpenOverflow();
    return;
  }
  if (part == TrayPart::Notifications) {
    pendingQuick = {};
    LaunchTrayUri(L"ms-actioncenter:");
    return;
  }
  if (part == TrayPart::Sound && !SettingsSnapshot().quickSoundAccess)
    part = TrayPart::Quick;
  if (!ClickTrayPart(taskbar, part) && part == TrayPart::Sound && !OpenNativeSound())
    ActivateTrayPart(TrayPart::Quick);
}

// InputSwitch normally dismisses on button-up. Ask its own worker to start
// closing now, without sending a key or a second tap to the taskbar.
inline void DismissLanguageOnPress(HWND overlay) {
  if (!languageDismissMessage || !IsWindowVisible(overlay))
    return;
  for (HWND worker = nullptr;
       (worker = FindWindowExW(HWND_MESSAGE, worker, L"Input Switch Message Worker Window", nullptr));) {
    DWORD pid = 0;
    GetWindowThreadProcessId(worker, &pid);
    if (pid == GetCurrentProcessId()) {
      PostMessageW(worker, languageDismissMessage, 0, 0);
      return;
    }
  }
}

inline void HandleLanguageClick(HWND taskbar, UINT_PTR id) {
  LanguageClick click;
  {
    std::lock_guard lock(languageMutex);
    if (!id || languageClick.id != id || languageClick.taskbar != taskbar)
      return;
    click = std::exchange(languageClick, {});
  }
  if (stopping || updatingButtons || !splitBars || GetTickCount64() - click.time > 500)
    return;
  auto it = splitBars->find(taskbar);
  if (it == splitBars->end())
    return;
  auto part = it->second->HitTest(click.point);
  if (part == TrayPart::None)
    return;
  it->second->ReleaseNativeHighlights(part);
  if (part != TrayPart::Notifications &&
      GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) < 0) {
    CancelSoundTap();
    pendingQuick = {};
    if (!it->second->HoldLanguagePress(part, click.overlay))
      DismissLanguageOnPress(click.overlay);
    return;
  }
  ActivateFromLanguage(taskbar, *it->second, part);
}

inline LRESULT CALLBACK LanguageOverlayProc(HWND window, UINT msg, WPARAM w, LPARAM l, DWORD_PTR) {
  if (!stopping && window == languageOverlay) {
    if (msg == WM_MOUSEMOVE || msg == WM_POINTERUPDATE)
      QueueLanguageHover(window);
    else if (msg == WM_MOUSELEAVE || msg == WM_POINTERLEAVE || msg == WM_NCDESTROY ||
             (msg == WM_SHOWWINDOW && !w) ||
             (msg == WM_WINDOWPOSCHANGED && !IsWindowVisible(window)))
      QueueLanguageHover();
  }
  if (msg == WM_NCDESTROY) {
    auto expected = window;
    languageOverlay.compare_exchange_strong(expected, nullptr);
  }
  bool pointer = msg == WM_POINTERDOWN && IS_POINTER_FIRSTBUTTON_WPARAM(w);
  if (stopping || (!pointer && msg != WM_LBUTTONDOWN))
    return DefSubclassProc(window, msg, w, l);
  POINT point{static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l))};
  if (!pointer && !ClientToScreen(window, &point))
    return DefSubclassProc(window, msg, w, l);
  // One dismiss per overlay, even if a pointer message is promoted to mouse.
  auto expected = window;
  if (!languageOverlay.compare_exchange_strong(expected, nullptr))
    return DefSubclassProc(window, msg, w, l);
  QueueLanguageHover();
  WindhawkUtils::RemoveWindowSubclassFromAnyThread(window, LanguageOverlayProc);
  auto result = DefSubclassProc(window, msg, w, l);
  if (!stopping) {
    for (auto type : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
      for (HWND bar = nullptr; (bar = FindWindowExW(nullptr, bar, type, nullptr));) {
        DWORD pid = 0;
        RECT rect{};
        GetWindowThreadProcessId(bar, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(bar) || !GetWindowRect(bar, &rect) ||
            !PtInRect(&rect, point))
          continue;
        std::lock_guard lock(languageMutex);
        languageClick = {bar, window, point, GetTickCount64(), ++languageSequence};
        if (!PostMessageW(bar, languageClickMessage, languageClick.id, 0))
          languageClick = {};
        return result;
      }
  }
  return result;
}

inline bool IsLanguageOverlay(HWND window) {
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  WCHAR name[64]{};
  return pid == GetCurrentProcessId() && GetClassNameW(window, name, ARRAYSIZE(name)) &&
         !wcscmp(name, languageOverlayClass);
}

inline void DetachLanguageOverlay() {
  if (auto window = languageOverlay.exchange(nullptr); window && IsLanguageOverlay(window))
    WindhawkUtils::RemoveWindowSubclassFromAnyThread(window, LanguageOverlayProc);
  QueueLanguageHover();
  std::lock_guard lock(languageMutex);
  languageClick = {};
}

inline void CALLBACK LanguageShown(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child,
                                   DWORD, DWORD) {
  if (stopping || !window || object != OBJID_WINDOW || child != CHILDID_SELF ||
      window == languageOverlay || !IsLanguageOverlay(window) || !IsWindowVisible(window))
    return;
  DetachLanguageOverlay();
  languageOverlay = window;
  if (!WindhawkUtils::SetWindowSubclassFromAnyThread(window, LanguageOverlayProc, 0))
    languageOverlay = nullptr;
}

using LanguageRegion = std::unique_ptr<std::remove_pointer_t<HRGN>, decltype(&DeleteObject)>;

// All state belongs to the primary taskbar's out-of-context WinEvent callback.
// The system takes ownership of a region only when SetWindowRgn succeeds.
inline thread_local HWND clippedOverlay = nullptr;
inline thread_local HRGN languageOriginal = nullptr;
inline void RestoreLanguageOverlay() {
  HWND window = std::exchange(clippedOverlay, nullptr);
  LanguageRegion original(std::exchange(languageOriginal, nullptr), DeleteObject);
  if (window && IsLanguageOverlay(window) && SetWindowRgn(window, original.get(), FALSE))
    original.release();
}

inline void ExcludeTaskbars(HWND window) {
  RECT bounds{};
  if (!GetWindowRect(window, &bounds) || IsRectEmpty(&bounds))
    return;
  LanguageRegion original(CreateRectRgn(0, 0, 0, 0), DeleteObject);
  LanguageRegion clipped(CreateRectRgn(0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top),
                         DeleteObject);
  LanguageRegion cut(CreateRectRgn(0, 0, 0, 0), DeleteObject);
  if (!original || !clipped || !cut)
    return;
  if (GetWindowRgn(window, original.get()) == ERROR)
    original.reset();
  else if (CombineRgn(clipped.get(), original.get(), nullptr, RGN_COPY) == ERROR)
    return;

  bool changed = false;
  for (auto type : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
    for (HWND bar = nullptr; (bar = FindWindowExW(nullptr, bar, type, nullptr));) {
      RECT rect{}, hit{};
      DWORD pid = 0;
      GetWindowThreadProcessId(bar, &pid);
      if (pid != GetCurrentProcessId() || !IsWindowVisible(bar) || !GetWindowRect(bar, &rect) ||
          !IntersectRect(&hit, &bounds, &rect))
        continue;
      OffsetRect(&hit, -bounds.left, -bounds.top);
      if (!SetRectRgn(cut.get(), hit.left, hit.top, hit.right, hit.bottom))
        return;
      // The shell can cancel the first XAML tap on these controls while
      // dismissing InputSwitch. All other taskbar elements retain native input.
      if (splitBars && !updatingButtons) {
        if (auto it = splitBars->find(bar); it != splitBars->end()) {
          it->second->PrepareOverflow();
          for (auto target : {TrayPart::Combined, TrayPart::Notifications, TrayPart::Overflow}) {
            RECT keep{};
            if (!it->second->ScreenBounds(keep, target))
              continue;
            OffsetRect(&keep, -bounds.left, -bounds.top);
            LanguageRegion strip(CreateRectRgnIndirect(&keep), DeleteObject);
            if (!strip || CombineRgn(cut.get(), cut.get(), strip.get(), RGN_DIFF) == ERROR)
              return;
          }
        }
      }
      if (CombineRgn(clipped.get(), clipped.get(), cut.get(), RGN_DIFF) <= NULLREGION)
        return;
      changed = true;
    }
  if (changed && SetWindowRgn(window, clipped.get(), FALSE)) {
    clipped.release();
    languageOriginal = original.release();
    clippedOverlay = window;
  }
}

inline void CALLBACK RegionVisibility(HWINEVENTHOOK, DWORD event, HWND window, LONG object,
                                        LONG child, DWORD, DWORD) {
  if (stopping || !window || object != OBJID_WINDOW || child != CHILDID_SELF)
    return;
  if (event == EVENT_OBJECT_HIDE) {
    if (window == clippedOverlay)
      RestoreLanguageOverlay();
  } else if (window != clippedOverlay && IsLanguageOverlay(window) && IsWindowVisible(window)) {
    RestoreLanguageOverlay();
    try {
      ExcludeTaskbars(window);
    } catch (...) {
      Wh_Log(L"Input switcher region: %08X", winrt::to_hresult());
    }
    LanguageShown(nullptr, event, window, object, child, 0, 0);
  }
}

// Notification Center is hosted outside ShellHost. Ignore the other CoreWindows
// (including toast banners) and look only on the taskbar's monitor.
inline HWND CurrentNotificationCenter(HWND bar) {
  auto monitor = MonitorFromWindow(bar, MONITOR_DEFAULTTONULL);
  MONITORINFO info{sizeof(info)};
  if (!monitor || !GetMonitorInfoW(monitor, &info))
    return nullptr;
  for (HWND window = nullptr;
       (window = FindWindowExW(nullptr, window, L"Windows.UI.Core.CoreWindow", nullptr));) {
    RECT rect{};
    if (!WindowShown(window) || MonitorFromWindow(window, MONITOR_DEFAULTTONULL) != monitor ||
        !GetWindowRect(window, &rect) ||
        rect.bottom - rect.top < (info.rcWork.bottom - info.rcWork.top) * 3 / 4 ||
        (rect.right < info.rcWork.right && rect.left > info.rcWork.left))
      continue;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
      continue;
    wchar_t path[MAX_PATH];
    DWORD size = ARRAYSIZE(path);
    bool found = QueryFullProcessImageNameW(process, 0, path, &size) != FALSE;
    CloseHandle(process);
    auto name = found ? wcsrchr(path, L'\\') : nullptr;
    if (name && !_wcsicmp(name + 1, L"ShellExperienceHost.exe"))
      return window;
  }
  return nullptr;
}

struct LanguageTap : SoundTap {
  ULONGLONG deadline;
};
[[clang::no_destroy]] inline thread_local std::optional<LanguageTap> languageTap;
inline void CancelLanguageTap() {
  if (!languageTap)
    return;
  KillTimer(languageTap->taskbar, languageTap->token);
  languageTap.reset();
}
inline void FinishLanguageTap(HWND bar, HWND panel);
inline bool BeginLanguageTap(HWND bar, void *self, X::FrameworkElement const &icon,
                             IInspectable const &sender, X::Input::TappedRoutedEventArgs const &args) {
  if (!bar || !splitBars || !splitBars->contains(bar))
    return false;
  if (!pendingQuick.reopen.superseded)
    pendingQuick = {};
  auto panel = CurrentPanel(bar).window;
  auto foreground = GetForegroundWindow();
  if (!panel && IsControlCenterWindow(foreground) && WindowShown(foreground) &&
      MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL) == MonitorFromWindow(bar, MONITOR_DEFAULTTONULL))
    panel = foreground;
  bool notifications = !panel;
  if (notifications)
    panel = CurrentNotificationCenter(bar);
  if (!panel)
    return false;
  if (!notifications)
    RequestTraySelection(bar, TrayPart::Outside);
  // The language switcher uses WS_EX_NOACTIVATE. Settle focus on the taskbar
  // before the shell opens it, or a later focus change dismisses both panels.
  if (GetForegroundWindow() == panel)
    SetForegroundWindow(bar);
  // InputSwitch can open immediately once the taskbar has taken focus.
  // Sending the root URI as well would let that later activation steal
  // focus back during an in-flight transition to Sound.
  if (!WindowShown(panel) || (!notifications && GetForegroundWindow() == bar))
    return false;
  auto now = GetTickCount64();
  auto token = SoundRequestToken(now, ++nextSoundTap);
  languageTap.emplace(LanguageTap{{bar, MonitorFromWindow(bar, MONITOR_DEFAULTTONULL), token, self,
                                   icon, sender, args, args.Handled(), panel},
                                  now + 900});
  // A page-change message can arrive before DWM cloaks the window. Keep
  // the existing bounded visibility check alive until the actual hide.
  if (SetTimer(bar, token, 16, nullptr) &&
      (notifications ? LaunchTrayUri(L"ms-actioncenter:") : ActivateTrayPart(TrayPart::Quick)))
    return true;
  CancelLanguageTap();
  return false;
}

inline bool IsLanguageIcon(X::FrameworkElement const &icon) {
  return !!Find(icon, [](auto const &child) {
    return Class(child) == L"SystemTray.LanguageTextIconContent";
  });
}

inline void WatchLanguagePanel(HWND taskbar, C::StackPanel const &panel, Journal &changes) {
  // The language button doesn't take focus on press. Give focus to the
  // taskbar now, so Control Center hides while the mouse is still down.
  // The shell retains its own tap and opens InputSwitch on release.
  auto pressed = winrt::box_value(X::Input::PointerEventHandler(
      [taskbar](auto const &, X::Input::PointerRoutedEventArgs const &args) {
        try {
          if (stopping || updatingButtons ||
              args.Pointer().PointerDeviceType() != winrt::Windows::Devices::Input::PointerDeviceType::Mouse ||
              args.GetCurrentPoint(nullptr).Properties().PointerUpdateKind() !=
                  winrt::Windows::UI::Input::PointerUpdateKind::LeftButtonPressed)
            return;
          auto source = args.OriginalSource().try_as<X::FrameworkElement>();
          if (!source || !splitBars)
            return;
          CancelLanguageTap();
          auto it = splitBars->find(taskbar);
          if (it == splitBars->end())
            return;
          it->second->ReleaseNativeHighlights();
          if (it->second->Contains(source))
            return; // the split buttons handle their own press
          auto foreground = GetForegroundWindow();
          bool focused = IsControlCenterWindow(foreground) &&
                         MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL) ==
                             MonitorFromWindow(taskbar, MONITOR_DEFAULTTONULL);
          // During a fast switch the taskbar can already own focus while
          // the outgoing panel is still visible on the same monitor.
          bool reopening = pendingQuick.taskbar == taskbar && pendingQuick.reopen.Supersede(GetTickCount64());
          if (!reopening)
            pendingQuick = {};
          if (!focused && !reopening && !CurrentPanel(taskbar).window)
            return;
          for (auto node = source; node; node = Parent(node)) {
            auto type = Class(node);
            if (type != L"SystemTray.IconView" && type != L"SystemTray.ChevronIconView" &&
                type != L"SystemTray.OmniButton")
              continue;
            it->second->RequestSelection(TrayPart::Outside);
            if (focused && (reopening || (type == L"SystemTray.IconView" && IsLanguageIcon(node))))
              SetForegroundWindow(taskbar);
            break;
          }
        } catch (...) {
          Wh_Log(L"Input switcher press: %08X", winrt::to_hresult());
        }
      }));
  auto event = X::UIElement::PointerPressedEvent();
  changes.undo.push_back([panel, event, pressed] { panel.RemoveHandler(event, pressed); });
  panel.AddHandler(event, pressed, true);
  if (languageHoverMessage) {
    changes.undo.push_back([taskbar] {
      std::lock_guard lock(languageMutex);
      languageHovers.erase(taskbar);
    });
    std::lock_guard lock(languageMutex);
    languageHovers.try_emplace(taskbar);
  }
  // One process-local observer, owned and removed by the primary taskbar.
  if (!languageClickMessage || taskbar != FindWindowW(L"Shell_TrayWnd", nullptr))
    return;
  auto hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr, RegionVisibility,
                              GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
  if (!hook)
    return;
  try {
    changes.undo.push_back([hook] {
      UnhookWinEvent(hook);
      DetachLanguageOverlay();
      RestoreLanguageOverlay();
    });
  } catch (...) {
    UnhookWinEvent(hook);
    throw;
  }
  if (auto window = FindWindowW(languageOverlayClass, nullptr))
    RegionVisibility(hook, EVENT_OBJECT_SHOW, window, OBJID_WINDOW, CHILDID_SELF, 0, 0);
}
} // namespace native::tray
