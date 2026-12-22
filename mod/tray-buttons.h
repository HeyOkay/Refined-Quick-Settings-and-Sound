#pragma once
#include "common.h"
#include "tray-drag.h"
#include "tray-tip-handoff.h"

namespace native::tray {
inline bool EnsurePulse(HWND window);
inline void ReleaseSplitIcons(X::FrameworkElement const &button);
inline void WatchLanguagePanel(HWND taskbar, C::StackPanel const &panel, Journal &changes);
inline void DismissLanguageOnPress(HWND overlay);

inline TrayPart TrayPartOf(X::FrameworkElement const &icon) {
  for (auto node = icon; node; node = Parent(node)) {
    auto name = node.Name();
    if (name == L"ControlCenterButton")
      return TrayPart::Combined;
    if (name == L"RefinedTrayNetwork")
      return TrayPart::Network;
    if (name == L"RefinedTraySound")
      return TrayPart::Sound;
    if (name == L"RefinedTrayBattery")
      return TrayPart::Battery;
  }
  return TrayPart::None;
}

inline bool LaunchTrayUri(PCWSTR uri) {
  SHELLEXECUTEINFOW info{sizeof(info)};
  info.fMask = SEE_MASK_FLAG_NO_UI;
  info.lpVerb = L"open";
  info.lpFile = uri;
  info.nShow = SW_SHOWNORMAL;
  return ShellExecuteExW(&info);
}

// ShellExecute doesn't expose STARTF_FORCEOFFFEEDBACK. Only use the direct
// route when Windows registers ShellHost for ms-controlcenter. Never execute
// a command read from the registry.
inline bool OpenTrayFlyout(PCWSTR uri) {
  wchar_t directory[MAX_PATH];
  auto length = GetSystemDirectoryW(directory, ARRAYSIZE(directory));
  if (!length || length >= ARRAYSIZE(directory))
    return false;
  auto host = std::wstring(directory, length) + L"\\ShellHost.exe";
  wchar_t handler[MAX_PATH + 32];
  DWORD bytes = sizeof(handler);
  if (RegGetValueW(HKEY_CLASSES_ROOT, L"ms-controlcenter\\shell\\open\\command", nullptr,
                   RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, handler, &bytes) != ERROR_SUCCESS ||
      _wcsicmp(handler, (host + L" url=%1").c_str()) != 0)
    return false;

  auto command = L"\"" + host + L"\" url=" + uri;
  STARTUPINFOW startup{sizeof(startup)};
  startup.dwFlags = STARTF_FORCEOFFFEEDBACK;
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(host.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                      &startup, &process))
    return false;
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}

inline bool ActivateTrayPart(TrayPart part) {
  if (stopping)
    return false;
  switch (part) {
  case TrayPart::Bluetooth:
    return OpenTrayFlyout(L"ms-controlcenter:bluetooth") ||
           LaunchTrayUri(L"ms-controlcenter:bluetooth") ||
           LaunchTrayUri(L"ms-actioncenter:controlcenter/bluetooth");
  case TrayPart::Network:
    return OpenTrayFlyout(L"ms-controlcenter:wifi") || LaunchTrayUri(L"ms-availablenetworks:");
  case TrayPart::Battery:
    return LaunchTrayUri(L"ms-settings:powersleep");
  case TrayPart::Quick:
    return OpenTrayFlyout(L"ms-controlcenter:") || LaunchTrayUri(L"ms-controlcenter:") ||
           LaunchTrayUri(L"ms-actioncenter:controlcenter");
  default:
    return false;
  }
}

inline TrayPanel CurrentPanel(HWND taskbar) {
  auto monitor = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONULL);
  if (!monitor)
    return {};
  for (HWND window = nullptr;
       (window = FindWindowExW(nullptr, window, L"ControlCenterWindow", nullptr));) {
    auto kind = reinterpret_cast<UINT_PTR>(GetPropW(window, trayPageProperty));
    if (kind && kind <= static_cast<UINT_PTR>(PanelPage::Other) && WindowShown(window) &&
        MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == monitor)
      return {window, static_cast<PanelPage>(kind)};
  }
  return {};
}

// The shell treats the root URI as a toggle even when an L2 page is open.
// In that case wait for the real hide event before requesting the root.
// A different tray action cancels the request. Never block the taskbar.
struct PendingQuick {
  HWND taskbar = nullptr, panel = nullptr;
  ULONGLONG until = 0;
  QuickReopen reopen;
};
inline thread_local PendingQuick pendingQuick;
inline void CancelPendingQuick() { pendingQuick = {}; }
inline void RequestTraySelection(HWND taskbar, TrayPart part);

inline bool ClickTrayPart(HWND taskbar, TrayPart part, bool reopening = false) {
  CancelPendingQuick();
  if (stopping)
    return false;
  auto current = CurrentPanel(taskbar);
  auto action = ActionFor(part, current.page, reopening);
  // Includes keyboard activation and presses forwarded from the input switcher.
  RequestTraySelection(taskbar, part);
  if (action == PanelAction::Open)
    return ActivateTrayPart(part);
  if (action == PanelAction::WaitForQuickHide) {
    // During a cold opening the outgoing root can outlive two full clicks.
    // Toggling it again before the hide event loses the last activation.
    pendingQuick = {taskbar, current.window, GetTickCount64() + 450, {}};
    return true;
  }
  if (action == PanelAction::SwitchToQuick)
    pendingQuick = {taskbar, current.window, GetTickCount64() + 1200, {}};
  if (ActivateTrayPart(TrayPart::Quick))
    return true;
  pendingQuick = {};
  return false;
}

// The shell already owns the live IconViewModels, including their tooltips,
// commands and layered glyphs. Feed each one through its own instance of the
// shell's data template. Never mutate the shell's collection or move its views.
struct TrayModels {
  IInspectable network{nullptr}, volume{nullptr}, battery{nullptr};
  C::ToolTip tooltip{nullptr};
  double glyph = 16;

  bool Read(C::ItemsControl const &group) {
    auto items = group.Items();
    if (items.Size() < 2 || items.Size() > 3 || !group.ItemTemplate() || !group.Style())
      return false;
    for (auto const &model : items) {
      auto icon = tray::Find(group, [&](auto const &element) {
        return element.DataContext() == model && Class(element) == L"SystemTray.IconView";
      });
      if (!icon)
        return false;
      if (!tooltip)
        tooltip = C::ToolTipService::GetToolTip(icon).try_as<C::ToolTip>();
      if (auto leaf = tray::Find(icon, VolumeLeaf)) {
        if (volume)
          return false;
        volume = model;
        double size = LeafSize(leaf);
        if (size >= 10 && size <= 32)
          glyph = size;
      } else if (tray::Find(icon, [](auto const &node) {
                   return Class(node) == L"SystemTray.BatteryIconContent";
                 })) {
        if (battery)
          return false;
        battery = model;
      } else if (tray::Find(icon, [](auto const &node) {
                   auto code = LeafCode(node);
                   return NetworkLeaf(node) || Class(node) == L"SystemTray.NetworkIconContent" ||
                          code == 0xe701 || (code >= 0xe870 && code <= 0xe874) ||
                          (code >= 0xec3c && code <= 0xec3f);
                 })) {
        if (network)
          return false;
        network = model;
      } else {
        return false;
      }
    }
    return network && volume;
  }
};

// TextIconContent and its ContainerGrid also anchor the native tooltip.
// Scale only the centered drawing layers so the anchor stays full height.
inline void FitTrayGlyphLayers(X::FrameworkElement const &glyph, double scale, Journal *undo = nullptr) {
  tray::Find(glyph, [&](X::FrameworkElement const &layer) {
    if (Class(layer) != L"SystemTray.AdaptiveTextBlock")
      return false;
    if (undo) {
      undo->Save(layer, X::UIElement::RenderTransformOriginProperty());
      undo->Save(layer, X::UIElement::RenderTransformProperty());
    }
    M::ScaleTransform fit;
    fit.ScaleX(scale);
    fit.ScaleY(scale);
    layer.RenderTransformOrigin({.5f, .5f});
    layer.RenderTransform(fit);
    return false;
  });
}

class SplitTray {
  C::ItemsControl original_{nullptr};
  C::StackPanel panel_{nullptr};
  C::ItemsPanelTemplate singleItem_{nullptr};
  std::shared_ptr<ButtonStrip> strip_ = std::make_shared<ButtonStrip>();
  Journal changes_;
  double slot_ = 32;
  bool vertical_ = false;
  double scale_ = 1.;
  winrt::weak_ref<C::Control> notificationButton_, overflowButton_, languageButton_;
  TrayPart nativeHover_ = TrayPart::None;
  Journal overflowHandlers_;
  winrt::weak_ref<X::FrameworkElement> overflowRoot_;
  struct HeldButton {
    HWND bar;
    HWND overlay;
    UINT_PTR timer;
    TrayPart part;
    C::Control button;
    Journal visual;
    bool firstFrame = true;

    ~HeldButton() {
      if (timer)
        KillTimer(bar, timer);
      visual.Restore();
      try {
        if (button && button.IsLoaded() && button.IsEnabled())
          X::VisualStateManager::GoToState(button, TrayPointerOver(bar, button) ? L"PointerOver" : L"Normal", true);
      } catch (...) {
      }
    }
  };
  std::unique_ptr<HeldButton> held_;
  std::shared_ptr<bool> changed_ = std::make_shared<bool>(false);

  C::ItemsControl Button(TrayPart part, PCWSTR name) {
    auto item = X::Markup::XamlReader::Load(
        LR"(<tray:OmniButton xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" xmlns:tray="using:SystemTray"/>)")
                    .as<C::ItemsControl>();
    item.Name(name);
    item.Style(original_.Style());
    item.Padding(original_.Padding());
    item.HorizontalContentAlignment(X::HorizontalAlignment::Stretch);
    item.VerticalContentAlignment(X::VerticalAlignment::Stretch);
    item.IsTabStop(false);
    if (vertical_)
      item.MinHeight(slot_);
    else
      item.MinWidth(slot_);
    item.ItemsPanel(singleItem_);
    strip_->Add(part, item);
    return item;
  }

  // Keep the native tap, context menu and tooltip on the full-size IconView.
  void Native(TrayPart part, PCWSTR name, IInspectable const &model) {
    auto button = Button(part, name);
    button.ItemTemplate(original_.ItemTemplate());
    button.Items().Append(model);
    if (part != TrayPart::Sound || sound::FittedGlyphSize(scale_) == 16.)
      return;
    auto token = button.Loaded([](IInspectable const &sender, auto const &) {
      try {
        auto host = sender.as<X::FrameworkElement>();
        auto glyph = tray::Find(host, [](auto const &e) {
          return Class(e) == L"SystemTray.TextIconContent";
        });
        if (glyph && !stopping)
          FitTrayGlyphLayers(glyph, FittedGlyphSize(host) / 16.);
      } catch (...) {
        Wh_Log(L"Tray glyph fit: %08X", winrt::to_hresult());
      }
    });
    changes_.undo.push_back([button, token] { button.Loaded(token); });
  }

  void ShortcutTip(C::Button const &button, PCWSTR label, C::ToolTip const &sample) {
    // Copy the taskbar's placement, never its live content or the IconView's
    // narrower bounds. Let ToolTipService handle hover timing and dismissal.
    C::ToolTip tip;
    tip.Content(winrt::box_value(label));
    if (sample) {
      tip.Placement(sample.Placement());
      tip.HorizontalOffset(sample.HorizontalOffset());
      tip.VerticalOffset(sample.VerticalOffset());
      if (auto style = sample.Style())
        tip.Style(style);
      tip.FontFamily(sample.FontFamily());
      tip.FontSize(sample.FontSize());
      tip.FontWeight(sample.FontWeight());
      tip.Padding(sample.Padding());
    } else if (vertical_) {
      tip.Placement(P::PlacementMode::Left);
      tip.HorizontalOffset(12);
    } else {
      tip.Placement(P::PlacementMode::Top);
      tip.VerticalOffset(12);
    }
    // Use the full hit target just like the native taskbar buttons.
    auto token = button.SizeChanged([tip](auto const &, X::SizeChangedEventArgs const &args) {
      try {
        auto size = args.NewSize();
        tip.PlacementRect(winrt::Windows::Foundation::Rect{0, 0, size.Width, size.Height});
      } catch (...) {
        Wh_Log(L"Tray tooltip bounds: %08X", winrt::to_hresult());
      }
    });
    changes_.undo.push_back([button, token] { button.SizeChanged(token); });
    C::ToolTipService::SetToolTip(button, tip);
  }

  void Shortcut(TrayPart part, PCWSTR name, PCWSTR label, X::FrameworkElement const &glyph,
                C::ToolTip const &sample) {
    auto host = Button(part, name);
    host.ItemTemplate(nullptr);
    host.ItemTemplateSelector(nullptr);
    // Use a real focusable button for keyboard and UI Automation. Only the
    // outer OmniButton draws the native hover and press visuals.
    C::Button button;
    button.Template(X::Markup::XamlReader::Load(
        LR"(<ControlTemplate xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" TargetType="Button"><Grid Background="Transparent"><ContentPresenter Content="{TemplateBinding Content}" HorizontalAlignment="Center" VerticalAlignment="Center"/></Grid></ControlTemplate>)")
                        .as<C::ControlTemplate>());
    button.MinHeight(0);
    button.MinWidth(0);
    button.Padding({});
    button.HorizontalAlignment(X::HorizontalAlignment::Stretch);
    button.VerticalAlignment(X::VerticalAlignment::Stretch);
    X::Automation::AutomationProperties::SetName(button, label);
    ShortcutTip(button, label, sample);
    glyph.IsHitTestVisible(false);
    button.Content(glyph);
    // The inner Button handles the press before OmniButton sees it.
    // Forward its state, including capture loss and keyboard activation.
    auto pressed = P::ButtonBase::IsPressedProperty();
    auto watch = button.RegisterPropertyChangedCallback(
        pressed, [weak = winrt::make_weak(host)](auto const &sender, auto const &) {
          try {
            if (auto outer = weak.get(); outer && !stopping) {
              auto inner = sender.template as<C::Button>();
              bool down = inner.IsPressed();
              // OmniButton shades the background. Native IconView separately
              // dims its content, which these two shortcuts supply themselves.
              inner.Opacity(down ? .81 : 1.);
              X::VisualStateManager::GoToState(outer, down ? L"Pressed" : L"Normal", true);
            }
          } catch (...) {
            Wh_Log(L"Tray shortcut press: %08X", winrt::to_hresult());
          }
        });
    changes_.undo.push_back([button, pressed, watch] { button.UnregisterPropertyChangedCallback(pressed, watch); });
    auto token = button.Click([part, weak = std::weak_ptr(strip_)](auto const &, auto const &) {
      try {
        auto strip = weak.lock();
        if (!strip || stopping || strip->SuppressClick())
          return;
        ClickTrayPart(strip->Taskbar(), part, strip->ReopeningQuick());
      } catch (...) {
        Wh_Log(L"Tray shortcut activation: %08X", winrt::to_hresult());
      }
    });
    changes_.undo.push_back([button, token] { button.Click(token); });
    host.Items().Append(button);
  }

public:
  // Release only the native checked background. Windows still owns the
  // open state, hover, capture, and the command on button-up.
  void ReleaseLanguageHighlight(bool confirmedOtherButton) {
    auto language = languageButton_.get();
    if (!language || !language.IsLoaded()) {
      if (auto stack = Named(panel_, L"NonActivatableStack")) {
        auto glyph = tray::Find(stack, [](auto const &e) {
          return Class(e) == L"SystemTray.LanguageTextIconContent";
        });
        for (auto e = glyph; e; e = Parent(e))
          if (Class(e) == L"SystemTray.IconView") {
            language = e.try_as<C::Control>();
            if (language)
              languageButton_ = winrt::make_weak(language);
            break;
          }
      }
    }
    if (language && language.IsLoaded() && language.IsEnabled() &&
        (confirmedOtherButton || !TrayPointerOver(strip_->Taskbar(), language)))
      X::VisualStateManager::GoToState(language, L"Normal", true);
  }
  void ReleaseNativeHighlights(TrayPart pressed = TrayPart::None) {
    auto release = [bar = strip_->Taskbar()](C::Control const &button) {
      if (button && button.IsLoaded() && button.IsEnabled() && !TrayPointerOver(bar, button))
        X::VisualStateManager::GoToState(button, L"Normal", true);
    };
    if (pressed != TrayPart::Notifications)
      release(notificationButton_.get());
    if (pressed != TrayPart::Overflow)
      release(overflowButton_.get());
    ReleaseLanguageHighlight(pressed != TrayPart::None);
  }
  void RequestSelection(TrayPart part) { strip_->Request(part); }
  void PageChanged(HWND panel = nullptr, bool hidden = false) {
    auto bar = strip_->Taskbar();
    auto current = CurrentPanel(bar);
    if (pendingQuick.taskbar == bar) {
      auto now = GetTickCount64();
      if (pendingQuick.reopen.deadline) {
        if (pendingQuick.reopen.Arrived(current.page, now)) {
          if (current.window == GetForegroundWindow())
            SetForegroundWindow(bar);
          else
            ActivateTrayPart(TrayPart::Quick);
        }
        if (!pendingQuick.reopen.Active(now))
          pendingQuick = {};
      } else if (pendingQuick.panel == panel && hidden) {
        if (current.page == PanelPage::Closed && now <= pendingQuick.until &&
            !(GetAsyncKeyState(VK_ESCAPE) & 0x8000) && ActivateTrayPart(TrayPart::Quick))
          pendingQuick.reopen.Start(now);
        else
          pendingQuick = {};
      }
    }
    strip_->SetActive(current.page, hidden && !WindowShown(panel));
  }
  void ReloadOrder() { strip_->Reload(); }
  // Explorer can rebuild the icon stack independently of the split buttons.
  // Only reserve a chevron for which the shell provides a native action.
  static auto OverflowAction(C::Control const &button) {
    auto peer = X::Automation::Peers::FrameworkElementAutomationPeer::CreatePeerForElement(button);
    return peer.try_as<X::Automation::Provider::IInvokeProvider>();
  }
  static bool OverflowVisible(HWND bar, HWND only = nullptr) {
    for (HWND window = nullptr;
         (window = FindWindowExW(nullptr, window, L"TopLevelWindowForOverflowXamlIsland", nullptr));) {
      if (only && window != only)
        continue;
      DWORD pid = 0;
      GetWindowThreadProcessId(window, &pid);
      if (pid == GetCurrentProcessId() && WindowShown(window) &&
          MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == MonitorFromWindow(bar, MONITOR_DEFAULTTONULL))
        return true;
    }
    return false;
  }
  // The chevron normally handles Tapped on the control. Observe its template
  // child before the event bubbles up, without replacing the shell's action.
  void WatchOverflow(C::Control const &button) {
    auto root = Named(button, L"ContainerGrid");
    if (!root || root == overflowRoot_.get())
      return;
    overflowHandlers_.Restore();
    auto bar = strip_->Taskbar();
    auto wasOpen = std::make_shared<bool>(false);
    auto down = root.PointerPressed([bar, wasOpen](auto const &, X::Input::PointerRoutedEventArgs const &args) {
      try {
        *wasOpen = args.Pointer().PointerDeviceType() == winrt::Windows::Devices::Input::PointerDeviceType::Mouse &&
                   args.GetCurrentPoint(nullptr).Properties().IsLeftButtonPressed() && OverflowVisible(bar);
      } catch (...) {
        *wasOpen = false;
      }
    });
    overflowHandlers_.undo.push_back([root, down] { root.PointerPressed(down); });
    auto tap = root.Tapped([bar, wasOpen](auto const &, X::Input::TappedRoutedEventArgs const &args) {
      try {
        if (std::exchange(*wasOpen, false) && !stopping &&
            args.PointerDeviceType() == winrt::Windows::Devices::Input::PointerDeviceType::Mouse &&
            !OverflowVisible(bar))
          args.Handled(true);
      } catch (...) {
        Wh_Log(L"Tray overflow tap: %08X", winrt::to_hresult());
      }
    });
    overflowHandlers_.undo.push_back([root, tap] { root.Tapped(tap); });
    overflowRoot_ = winrt::make_weak(root);
  }
  void PrepareOverflow() {
    overflowButton_ = nullptr;
    try {
      auto stack = Named(panel_, L"NotifyIconStack");
      if (!stack || !stack.IsLoaded() || stack.Visibility() != X::Visibility::Visible)
        return;
      auto element = tray::Find(stack, [](auto const &e) {
        return Class(e) == L"SystemTray.ChevronIconView";
      });
      if (auto button = element.try_as<C::Control>();
          button && button.IsLoaded() && button.IsEnabled() && button.IsHitTestVisible() &&
          OverflowAction(button)) {
        overflowButton_ = winrt::make_weak(button);
        WatchOverflow(button);
      }
    } catch (...) {
      // Leave native input untouched on taskbars without this provider.
    }
  }
  void OpenOverflow() const {
    auto button = overflowButton_.get();
    if (!button || !button.IsLoaded() || !button.IsEnabled() || OverflowVisible(strip_->Taskbar()))
      return;
    if (auto action = OverflowAction(button))
      action.Invoke();
  }
  // The input switcher's dismiss surface consumed the original press.
  // Keep the button pressed until release even as that surface closes.
  bool HoldLanguagePress(TrayPart part, HWND overlay) {
    held_.reset();
    auto button = part == TrayPart::Overflow ? overflowButton_.get() : strip_->ControlFor(part);
    if (!button || !button.IsEnabled() || !button.IsLoaded())
      return false;
    auto bar = strip_->Taskbar();
    auto held = std::unique_ptr<HeldButton>(new HeldButton{bar, overlay, 0, part, button, {}});
    auto id = SoundRequestToken(GetTickCount64(), ++nextSoundTap);
    if (!(held->timer = SetTimer(bar, id, 15, nullptr)))
      return false;
    if (part == TrayPart::Bluetooth || part == TrayPart::Quick)
      if (auto content = Named(button, L"ContentPresenter")) {
        held->visual.Save(content, X::UIElement::OpacityProperty());
        content.Opacity(.81);
      }
    X::VisualStateManager::GoToState(button, L"Pressed", true);
    held_ = std::move(held);
    return true;
  }
  bool Holding(UINT_PTR id) const { return held_ && held_->timer == id; }
  TrayPart PollLanguagePress() {
    auto held = std::move(held_);
    POINT pt{};
    if (stopping || !held || (GetAsyncKeyState(VK_ESCAPE) & 0x8000) ||
        !held->button.IsLoaded() || !held->button.IsEnabled() || !GetCursorPos(&pt) ||
        HitTest(pt) != held->part)
      return TrayPart::None;
    if (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) < 0) {
      // InputSwitch dismissal can stall the taskbar dispatcher until the
      // overlay hides. Give XAML a frame to commit Normal and Pressed first.
      if (std::exchange(held->firstFrame, false))
        DismissLanguageOnPress(held->overlay);
      held_ = std::move(held);
      return TrayPart::None;
    }
    // The original dismiss surface can stay on top until the release is
    // processed. Never activate through a different window.
    auto target = GetAncestor(WindowFromPoint(pt), GA_ROOT);
    return target == held->bar || target == held->overlay ? held->part : TrayPart::None;
  }
  TrayPart HitTest(POINT screen) const {
    auto part = strip_->HitTest(screen);
    if (part != TrayPart::None)
      return part;
    for (auto target : {TrayPart::Notifications, TrayPart::Overflow}) {
      RECT rect{};
      if (ScreenBounds(rect, target) && PtInRect(&rect, screen))
        return target;
    }
    return TrayPart::None;
  }
  bool ScreenBounds(RECT &rect, TrayPart target) const {
    X::FrameworkElement grid{nullptr};
    if (target == TrayPart::Overflow)
      grid = overflowButton_.get();
    else if (target == TrayPart::Notifications)
      grid = notificationButton_.get();
    else
      grid = strip_->Grid();
    if (!grid || !grid.IsLoaded() || grid.Visibility() != X::Visibility::Visible)
      return false;
    auto root = grid.XamlRoot();
    POINT origin{};
    if (!root || !ClientToScreen(strip_->Taskbar(), &origin))
      return false;
    auto p = grid.TransformToVisual(nullptr).TransformPoint({0, 0});
    auto scale = root.RasterizationScale();
    rect = {origin.x + std::lround(p.X * scale), origin.y + std::lround(p.Y * scale),
            origin.x + std::lround((p.X + grid.ActualWidth()) * scale),
            origin.y + std::lround((p.Y + grid.ActualHeight()) * scale)};
    return !IsRectEmpty(&rect);
  }
  void SetLanguageHover(TrayPart part) {
    bool native = part == TrayPart::Notifications || part == TrayPart::Overflow;
    strip_->SetLanguageHover(native ? TrayPart::None : part);
    auto next = native ? part : TrayPart::None;
    if (next == nativeHover_)
      return;
    auto prev = std::exchange(nativeHover_, next);
    for (auto target : {prev, next}) {
      if (target == TrayPart::None)
        continue;
      auto button = target == TrayPart::Overflow ? overflowButton_.get() : notificationButton_.get();
      if (button && button.IsLoaded() && button.IsEnabled())
        X::VisualStateManager::GoToState(button, target == next ? L"PointerOver" : L"Normal", true);
    }
  }
  bool Contains(X::FrameworkElement const &element) const {
    for (auto e = element; e; e = Parent(e))
      if (e == strip_->Grid())
        return true;
    return false;
  }
  bool SuppressClick(X::FrameworkElement const &icon) const {
    return strip_->SuppressClick() && Contains(icon);
  }

  bool Current() const {
    return original_ && !*changed_ && original_.IsLoaded() && Parent(original_) == panel_ &&
           original_.XamlRoot() && original_.XamlRoot().RasterizationScale() == scale_;
  }

  bool Attach(HWND taskbar, C::ItemsControl const &group) {
    if (!group || !group.IsLoaded() || group.Visibility() != X::Visibility::Visible)
      return false;
    auto panel = Parent(group).try_as<C::StackPanel>();
    if (!panel || panel.Name() != L"SystemTrayFrameGrid")
      return false;
    uint32_t index = 0;
    if (!panel.Children().IndexOf(group, index))
      return false;
    TrayModels models;
    if (!models.Read(group))
      return false;
    original_ = group;
    scale_ = group.XamlRoot().RasterizationScale();
    panel_ = panel;
    // Both the clock and the bell are children of the same native OmniButton.
    for (auto const &child : panel.Children())
      if (auto control = child.try_as<C::Control>(); control && control.Name() == L"NotificationCenterButton") {
        notificationButton_ = winrt::make_weak(control);
        if (auto group = TrayStates(control)) {
          auto token = group.CurrentStateChanged(
              [taskbar, weak = notificationButton_](auto const &, X::VisualStateChangedEventArgs const &args) {
                try {
                  auto state = args.NewState();
                  if (stopping || !state || state.Name() != L"Normal")
                    return;
                  if (auto button = weak.get(); button && button.IsEnabled() && TrayPointerOver(taskbar, button))
                    X::VisualStateManager::GoToState(button, L"PointerOver", true);
                } catch (...) {
                  Wh_Log(L"Notification hover: %08X", winrt::to_hresult());
                }
              });
          changes_.undo.push_back([group, token] { group.CurrentStateChanged(token); });
        }
        break;
      }
    vertical_ = panel.Orientation() == C::Orientation::Vertical;
    if (auto stack = Named(panel, L"NotifyIconStack")) {
      auto width = vertical_ ? stack.ActualHeight() : stack.ActualWidth();
      if (width >= 20 && width <= 48)
        slot_ = width;
    }
    // The shared group's StackPanel adds 4 DIP on either side. A one-item
    // Grid stretches the hit target to the entire native hover background.
    singleItem_ = X::Markup::XamlReader::Load(
        LR"(<ItemsPanelTemplate xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"><Grid Background="Transparent"/></ItemsPanelTemplate>)")
                      .as<C::ItemsPanelTemplate>();
    auto bluetooth = SymbolGlyph(group, 0xe702, (std::min)(FittedGlyphSize(group), models.glyph));
    // E702's left branch extends further than the right loops.
    M::TranslateTransform center;
    center.X(std::round(bluetooth.FontSize() * scale_ / 20.) / scale_);
    bluetooth.RenderTransform(center);
    Shortcut(TrayPart::Bluetooth, L"RefinedTrayBluetooth", L"Bluetooth", bluetooth, models.tooltip);
    Native(TrayPart::Network, L"RefinedTrayNetwork", models.network);
    Native(TrayPart::Sound, L"RefinedTraySound", models.volume);
    if (models.battery)
      Native(TrayPart::Battery, L"RefinedTrayBattery", models.battery);
    Shortcut(TrayPart::Quick, L"RefinedTrayQuick",
             sound::Text(L"Quick settings", L"Быстрые настройки", L"Configuración rápida",
                         L"Schnelleinstellungen", L"Configurações rápidas", L"快速设置"),
             Icon(L"quick-settings", models.glyph, 1.5), models.tooltip);
    strip_->Attach(taskbar, vertical_);
    panel.Children().InsertAt(index, strip_->Grid());
    PrepareOverflow();
    auto items = group.Items();
    auto token = items.VectorChanged([taskbar, changed = changed_](auto const &, auto const &) {
      if (!stopping && !*changed)
        *changed = PostMessageW(taskbar, trayButtonsMessage, 0, 0) != FALSE;
    });
    changes_.undo.push_back([items, token] { items.VectorChanged(token); });
    changes_.Save(group, X::UIElement::VisibilityProperty());
    group.Visibility(X::Visibility::Collapsed);
    WatchLanguagePanel(taskbar, panel, changes_);
    TrayTipHandoff::Attach(taskbar, panel, changes_);
    PageChanged();
    return true;
  }

  ~SplitTray() {
    held_.reset();
    overflowHandlers_.Restore();
    if (nativeHover_ != TrayPart::None)
      try { SetLanguageHover(TrayPart::None); } catch (...) {}
    if (pendingQuick.taskbar == strip_->Taskbar())
      pendingQuick = {};
    changes_.Restore();
    try {
      uint32_t i = 0;
      if (panel_ && panel_.Children().IndexOf(strip_->Grid(), i)) {
        ReleaseSplitIcons(strip_->Grid());
        panel_.Children().RemoveAt(i);
      }
    } catch (...) {
      Wh_Log(L"Remove separate tray buttons: %08X", winrt::to_hresult());
    }
  }
};

// XAML objects must be released by the taskbar thread that created them.
using SplitBars = std::map<HWND, std::unique_ptr<SplitTray>>;
[[clang::no_destroy]] inline thread_local std::optional<SplitBars> splitBars;
inline thread_local bool updatingButtons = false;

inline void RequestTraySelection(HWND taskbar, TrayPart part) {
  if (!splitBars || updatingButtons)
    return;
  if (auto it = splitBars->find(taskbar); it != splitBars->end())
    it->second->RequestSelection(part);
}

inline void SyncButtons(HWND taskbar, bool enabled) noexcept {
  if (stopping || updatingButtons || !taskbar)
    return;
  updatingButtons = true;
  try {
    if (splitBars) {
      auto current = splitBars->find(taskbar);
      if (current != splitBars->end()) {
        if (!enabled || !current->second->Current())
          splitBars->erase(current);
        else
          current->second->ReloadOrder();
      }
    }
    if (enabled && (!splitBars || !splitBars->contains(taskbar))) {
      auto root = Root(taskbar);
      auto group = root ? Named(root.Content(), L"ControlCenterButton").try_as<C::ItemsControl>()
                        : nullptr;
      if (group && EnsurePulse(taskbar)) {
        auto split = std::make_unique<SplitTray>();
        if (split->Attach(taskbar, group)) {
          if (!splitBars)
            splitBars.emplace();
          splitBars->emplace(taskbar, std::move(split));
        }
      }
    }
  } catch (...) {
    Wh_Log(L"Separate tray buttons unavailable: %08X", winrt::to_hresult());
  }
  updatingButtons = false;
}
} // namespace native::tray
