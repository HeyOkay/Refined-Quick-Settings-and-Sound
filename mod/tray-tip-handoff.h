#pragma once
#include "common.h"
#include "tray-drag.h"

namespace native::tray {
// An active Win32 tracking tip on the child widget is outside the XAML tree.
// Cold hovers and independent XAML hover sequences stay with the shell.
class TrayTipHandoff : public std::enable_shared_from_this<TrayTipHandoff> {
  static constexpr ULONGLONG handoffMs = 400;
  static constexpr ULONGLONG checkMs = 50;
  static constexpr ULONGLONG graceMs = 250;
  HWND bar_;
  X::DispatcherTimer timer_;
  winrt::event_token tick_{};
  winrt::weak_ref<X::FrameworkElement> anchor_;
  winrt::weak_ref<C::ToolTip> tip_;
  ULONGLONG due_ = 0, expires_ = 0, lastWarmTip_ = 0;
  bool opened_ = false, setTarget_ = false;

  HWND Widget() const {
    return FindWindowExW(bar_, nullptr, L"HaloBattery.OneRing", nullptr);
  }

  static bool HasWidgetTip(HWND widget) {
    DWORD thread = widget ? GetWindowThreadProcessId(widget, nullptr) : 0;
    if (!thread)
      return false;
    // HaloBattery can own its tracking tip via a hidden OneRing window
    // on the widget's UI thread, distinct from the visible child of the bar.
    bool found = false;
    EnumThreadWindows(thread, [](HWND tip, LPARAM param) -> BOOL {
      if (!IsWindowVisible(tip))
        return TRUE;
      wchar_t name[64]{};
      if (!GetClassNameW(tip, name, ARRAYSIZE(name)) || lstrcmpiW(name, L"tooltips_class32"))
        return TRUE;
      HWND owner = GetWindow(tip, GW_OWNER);
      if (!owner || GetWindowThreadProcessId(owner, nullptr) != GetWindowThreadProcessId(tip, nullptr) ||
          !GetClassNameW(owner, name, ARRAYSIZE(name)) || wcscmp(name, L"HaloBattery.OneRing"))
        return TRUE;
      BYTE alpha = 0;
      if (!GetLayeredWindowAttributes(tip, nullptr, &alpha, nullptr) || !alpha)
        return TRUE;
      *reinterpret_cast<bool *>(param) = true;
      return FALSE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
  }

  void Clear(bool returning = false) {
    timer_.Stop();
    auto tip = tip_.get();
    auto anchor = anchor_.get();
    bool close = opened_ || returning;
    bool reset = setTarget_;
    due_ = expires_ = 0;
    opened_ = setTarget_ = false;
    tip_ = {};
    anchor_ = {};
    if (tip && close && tip.IsOpen())
      tip.IsOpen(false);
    if (tip && reset && anchor && tip.PlacementTarget() == anchor)
      tip.ClearValue(C::ToolTip::PlacementTargetProperty());
  }

  void Schedule(ULONGLONG ms) {
    timer_.Stop();
    timer_.Interval(std::chrono::milliseconds(ms));
    timer_.Start();
  }

  void Check() {
    auto tip = tip_.get();
    auto anchor = anchor_.get();
    POINT pt{};
    auto now = GetTickCount64();
    if (stopping || !tip || !anchor || !anchor.IsLoaded() || !GetCursorPos(&pt) || now >= expires_ ||
        GetKeyState(VK_LBUTTON) < 0 || GetKeyState(VK_RBUTTON) < 0)
      return Clear();
    HWND hit = WindowFromPoint(pt);
    if (!TrayPointerOver(bar_, anchor))
      return Clear(hit && hit == Widget());
    // Do not quantize the first frame to the hover watchdog's polling period.
    if (due_) {
      if (now < due_)
        return Schedule(due_ - now);
      Schedule(checkMs);
    }
    if (tip.IsOpen()) {
      due_ = 0;
      // IsOpen(true) doesn't arm ToolTipService's short delay for the next
      // button. Keep this chain warm only while our tip is actually visible.
      if (opened_)
        lastWarmTip_ = now;
    } else if (opened_) {
      return Clear();
    } else if (due_ && now >= due_) {
      due_ = 0;
      HWND widget = Widget();
      if (widget && !HasWidgetTip(widget) && tip.Content()) {
        if (!tip.PlacementTarget()) {
          if (tip.ReadLocalValue(C::ToolTip::PlacementTargetProperty()) != X::DependencyProperty::UnsetValue())
            return Clear();
          tip.PlacementTarget(anchor);
          setTarget_ = true;
        }
        opened_ = true;
        tip.IsOpen(true);
        if (tip.IsOpen())
          lastWarmTip_ = now;
      }
    }
  }

  void Hover(X::Input::PointerRoutedEventArgs const &args) {
    if (stopping || args.Pointer().IsInContact() ||
        args.Pointer().PointerDeviceType() != winrt::Windows::Devices::Input::PointerDeviceType::Mouse)
      return Clear();
    auto node = args.OriginalSource().try_as<X::DependencyObject>();
    while (node) {
      if (auto anchor = node.try_as<X::FrameworkElement>()) {
        if (auto tip = C::ToolTipService::GetToolTip(anchor).try_as<C::ToolTip>()) {
          if (tip == tip_.get())
            return;
          Clear();
          HWND widget = Widget();
          if (!widget)
            return;
          auto now = GetTickCount64();
          if (HasWidgetTip(widget))
            lastWarmTip_ = now;
          if (lastWarmTip_ && now - lastWarmTip_ < graceMs)
            due_ = now + handoffMs;
          anchor_ = winrt::make_weak(anchor);
          tip_ = winrt::make_weak(tip);
          expires_ = now + 7000;
          Schedule(due_ ? handoffMs : checkMs);
          return;
        }
      }
      node = M::VisualTreeHelper::GetParent(node);
    }
    Clear();
  }

public:
  explicit TrayTipHandoff(HWND bar) : bar_(bar) {}
  static void Attach(HWND bar, C::StackPanel const &panel, Journal &changes) {
    auto self = std::make_shared<TrayTipHandoff>(bar);
    auto weak = self->weak_from_this();
    self->tick_ = self->timer_.Tick([weak](auto const &, auto const &) {
      if (auto p = weak.lock())
        try {
          p->Check();
        } catch (...) {
          Wh_Log(L"Tray tip check: %08X", winrt::to_hresult());
          try { p->Clear(); } catch (...) {}
        }
    });
    changes.undo.push_back([self] {
      self->timer_.Tick(self->tick_);
      self->Clear();
    });
    for (auto event : {X::UIElement::PointerMovedEvent(), X::UIElement::PointerPressedEvent(),
                       X::UIElement::PointerCanceledEvent()}) {
      auto handler = winrt::box_value(X::Input::PointerEventHandler(
          [weak, event](auto const &, X::Input::PointerRoutedEventArgs const &args) {
            if (auto p = weak.lock())
              try {
                if (event == X::UIElement::PointerMovedEvent())
                  p->Hover(args);
                else {
                  p->lastWarmTip_ = 0;
                  p->Clear();
                }
              } catch (...) {
                Wh_Log(L"Tray tip handoff: %08X", winrt::to_hresult());
              }
          }));
      changes.undo.push_back([panel, event, handler] { panel.RemoveHandler(event, handler); });
      panel.AddHandler(event, handler, true);
    }
  }
};
} // namespace native::tray
