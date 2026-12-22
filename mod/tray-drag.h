#pragma once
#include "tray-order.h"

namespace native::tray {
inline UINT trayButtonsMessage = RegisterWindowMessageW(L"Windhawk.Refined.TrayButtons.1");
inline constexpr PCWSTR buttonOrderKey = L"trayButtonOrder";
struct TrayPanel {
  HWND window = nullptr;
  PanelPage page = PanelPage::Closed;
};
inline TrayPanel CurrentPanel(HWND taskbar);
inline bool SoundShortcutAvailable();
inline void CancelPendingQuick();

// OmniButton resets to Normal when a flyout closes, even if the pointer
// hasn't moved. Only restore hover when the taskbar actually owns the hit.
inline bool TrayPointerOver(HWND bar, X::FrameworkElement const &button) {
  POINT pt{};
  if (!button.IsLoaded() || !GetCursorPos(&pt) ||
      GetAncestor(WindowFromPoint(pt), GA_ROOT) != bar || !ScreenToClient(bar, &pt))
    return false;
  auto root = button.XamlRoot();
  if (!root)
    return false;
  auto p = button.TransformToVisual(nullptr).TransformPoint({0, 0});
  return InTrayButton(pt.x, pt.y, p.X, p.Y, button.ActualWidth(), button.ActualHeight(),
                      root.RasterizationScale());
}

inline X::VisualStateGroup TrayStates(C::Control const &button) {
  if (M::VisualTreeHelper::GetChildrenCount(button))
    if (auto root = M::VisualTreeHelper::GetChild(button, 0).try_as<X::FrameworkElement>())
      for (auto const &group : X::VisualStateManager::GetVisualStateGroups(root))
        if (group.Name() == L"CommonStates")
          return group;
  return nullptr;
}

// Keep each live OmniButton in the same XAML tree throughout a drag. During
// preview only translations change. A successful drop updates the grid once.
class ButtonStrip : public std::enable_shared_from_this<ButtonStrip> {
  struct Cell {
    TrayPart part;
    C::ItemsControl button;
    M::TranslateTransform shift;
    ButtonSlide slide;
    double origin = 0, size = 0;
    X::VisualStateGroup states{nullptr};
  };
  C::Grid grid_;
  std::vector<Cell> cells_;
  ButtonOrder order_ = defaultOrder;
  ButtonDrag drag_;
  TrayPart lifted_ = TrayPart::None;
  HWND taskbar_ = nullptr;
  bool vertical_ = false, animate_ = true;
  double extent_ = 0;
  uint32_t pointer_ = 0;
  ULONGLONG suppressUntil_ = 0;
  ULONGLONG releasedAt_ = 0;
  TrayPress press_;
  PanelPage closing_ = PanelPage::Closed;
  SoundLaunch soundLaunch_;
  void LaunchSound();
  void ReleaseSoundClick(TrayPress const &press);
  bool restorePress_ = false;
  winrt::event_token frame_{};
  Journal handlers_;
  PanelPage page_ = PanelPage::Closed;
  TrayPart selected_ = TrayPart::None;
  TraySelection selection_;
  X::DispatcherTimer settle_;
  TrayPart languageHover_ = TrayPart::None;
  Journal stateHandlers_;

  // OmniButton already defines checked variants for normal, hover and press.
  // Keep the shell's pointer feedback while selecting just the active page.
  void SyncState(TrayPart part, C::ItemsControl const &button, X::VisualStateGroup const &group) {
    auto state = group.CurrentState();
    if (!state || stopping)
      return;
    auto name = state.Name();
    bool active = selected_ == part;
    bool nativeActive = active && (part == TrayPart::Sound || part == TrayPart::Network);
    PCWSTR target = nullptr;
    if (name == L"Normal" || name == L"Checked" || name == L"PointerOver" || name == L"CheckedPointerOver") {
      // InputSwitch may have supplied the hover without a corresponding
      // XAML PointerExited. Never turn a stale CheckedPointerOver into hover.
      bool over = !drag_.active && button.IsEnabled() &&
                  (languageHover_ == part || TrayPointerOver(taskbar_, button));
      // IconView resets to Normal on repeat presses. A nested state change
      // can be overwritten by the same transition. Finish it before rendering.
      if (nativeActive && name == L"Normal" && over && drag_.source >= 0 &&
          press_.dismiss == page_) {
        restorePress_ = true;
        return;
      }
      target = active ? (over ? L"CheckedPointerOver" : L"Checked")
                      : (over ? L"PointerOver" : L"Normal");
    } else if (name == L"Pressed" || name == L"CheckedPressed")
      target = active && !nativeActive ? L"CheckedPressed" : L"Pressed";
    if (target && name != target) {
      bool restore = nativeActive && name == L"Normal";
      X::VisualStateManager::GoToState(button, target, !restore);
    }
  }
  void Select(TrayPart part) {
    if (selected_ == part)
      return;
    auto old = std::exchange(selected_, part);
    for (auto const &cell : cells_)
      if (cell.states && (cell.part == old || cell.part == part))
        SyncState(cell.part, cell.button, cell.states);
  }
  void BindStates() {
    stateHandlers_.Restore();
    for (auto &cell : cells_) {
      auto button = cell.button;
      cell.states = TrayStates(button);
      if (auto group = cell.states) {
        auto token = group.CurrentStateChanged(
            [weak = weak_from_this(), part = cell.part](auto const &, auto const &) {
              try {
                if (auto self = weak.lock())
                  for (auto const &cell : self->cells_)
                    if (cell.part == part && cell.states)
                      self->SyncState(part, cell.button, cell.states);
              } catch (...) {
                Wh_Log(L"Tray button state: %08X", winrt::to_hresult());
              }
            });
        stateHandlers_.undo.push_back([group, token] { group.CurrentStateChanged(token); });
        SyncState(cell.part, button, group);
      }
    }
  }

  void Arrange(ButtonOrder order) {
    order_ = order;
    auto rank = [&](TrayPart p) { return std::find(order.begin(), order.end(), p); };
    std::sort(cells_.begin(), cells_.end(),
              [&](auto const &a, auto const &b) { return rank(a.part) < rank(b.part); });
    int index = 0;
    for (auto const &cell : cells_) {
      if (vertical_)
        C::Grid::SetRow(cell.button, index++);
      else
        C::Grid::SetColumn(cell.button, index++);
    }
  }

  bool Measure(bool reset) {
    extent_ = 0;
    for (auto &cell : cells_) {
      cell.origin = extent_;
      cell.size = vertical_ ? cell.button.ActualHeight() : cell.button.ActualWidth();
      if (!(cell.size > 0))
        return false;
      if (reset)
        cell.slide.Reset(extent_);
      extent_ += cell.size;
    }
    return true;
  }

  int Slot(double axis) const {
    for (size_t i = 0; i < cells_.size(); ++i)
      if (axis < cells_[i].origin + cells_[i].size)
        return static_cast<int>(i);
    return static_cast<int>(cells_.size()) - 1;
  }

  void StopFrames() noexcept {
    auto token = std::exchange(frame_, {});
    if (token.value)
      try {
        M::CompositionTarget::Rendering(token);
      } catch (...) {
      }
  }
  void Reset() noexcept {
    if (drag_.active || press_.directSound)
      suppressUntil_ = GetTickCount64() + 250;
    drag_ = {};
    press_ = {};
    closing_ = PanelPage::Closed;
    soundLaunch_ = {};
    restorePress_ = false;
    selection_ = {};
    lifted_ = TrayPart::None;
    StopFrames();
    for (auto &cell : cells_)
      try {
        cell.shift.X(0);
        cell.shift.Y(0);
        C::Canvas::SetZIndex(cell.button, 0);
      } catch (...) {
      }
  }

  void Paint() {
    // Match HaloBattery: short follow, slightly slower neighbors, then settle.
    const double now = std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now().time_since_epoch()).count();
    double width = drag_.active ? cells_[drag_.source].size : 0.;
    bool moving = false;
    for (int i = 0; i < static_cast<int>(cells_.size()); ++i) {
      auto &cell = cells_[i];
      bool lifted = lifted_ == cell.part;
      double ms = lifted ? (drag_.active ? 54. : 130.) : 165.;
      double to = drag_.Preview(i, cell.origin, width, extent_);
      moving |= cell.slide.Move(now, to, animate_ ? ms : 0.);
      double delta = cell.slide.position - cell.origin;
      if (vertical_)
        cell.shift.Y(delta);
      else
        cell.shift.X(delta);
    }
    if (!moving && drag_.source < 0) {
      for (auto &cell : cells_)
        if (cell.part == lifted_)
          C::Canvas::SetZIndex(cell.button, 0);
      lifted_ = TrayPart::None;
      StopFrames();
    }
  }

  void Finish(bool drop) {
    auto drag = std::exchange(drag_, {});
    bool pending = std::exchange(restorePress_, false);
    if (!drop || drag.active)
      selection_ = {};
    auto press = std::exchange(press_, {});
    if (drop && !drag.active && !press.dismissed &&
        (press.directSound || press.dismiss == PanelPage::Quick))
      closing_ = press.dismiss;
    if (press.directSound || (press.dismissed && drop))
      suppressUntil_ = GetTickCount64() + 250;
    if (pending && !drag.active && drag.source >= 0) {
      auto const &cell = cells_[drag.source];
      if (cell.states)
        SyncState(cell.part, cell.button, cell.states);
    }
    if (drag.active) {
      suppressUntil_ = GetTickCount64() + 250;
      if (drop && drag.source != drag.target) {
        auto order = MoveButton(order_, cells_[drag.source].part, cells_[drag.target].part);
        if (Wh_SetIntValue(buttonOrderKey, EncodeOrder(order))) {
          Arrange(order);
          Measure(false);
          for (HWND window : Taskbars())
            if (window != taskbar_)
              PostMessageW(window, trayButtonsMessage, 0, 0);
        } else {
          Wh_Log(L"Unable to save tray button order");
        }
      }
    }
    Paint();
  }

  void Render() {
    if (stopping || !grid_.IsLoaded()) {
      Reset();
      return;
    }
    if (drag_.source >= 0) {
      // Input state can change before XAML dispatches PointerReleased. Allow
      // the routed event to commit, even if a frame runs first. Only use
      // asynchronous button state to recover from a missing release.
      int key = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
      auto now = GetTickCount64();
      if (GetAsyncKeyState(key) < 0)
        releasedAt_ = 0;
      else if (!releasedAt_)
        releasedAt_ = now;
      if (GetAsyncKeyState(VK_ESCAPE) < 0 || (releasedAt_ && now - releasedAt_ >= 120)) {
        Finish(false);
        return;
      }
      if (std::exchange(restorePress_, false) && !releasedAt_ && !drag_.active) {
        auto const &cell = cells_[drag_.source];
        if (cell.part == selected_ && TrayPointerOver(taskbar_, cell.button))
          X::VisualStateManager::GoToState(cell.button, L"Pressed", false);
      }
    }
    Paint();
  }

  void Start(int slot, double axis, uint32_t pointer) {
    auto part = cells_[slot].part;
    // A newer press wins even if the old window hides before button-up.
    CancelPendingQuick();
    // XAML can turn the second tap into DoubleTapped. Use the paired mouse
    // events for Sound, and sample the real window before it loses focus.
    bool sound = part == TrayPart::Sound && SettingsSnapshot().quickSoundAccess &&
                 SoundShortcutAvailable();
    auto page = sound || part == TrayPart::Quick ? CurrentPanel(taskbar_).page : page_;
    if (sound)
      page = soundLaunch_.Press(page, GetTickCount64());
    press_.Begin(part, page, sound, std::exchange(closing_, PanelPage::Closed));
    // The old panel starts closing on down, before Tapped runs on up.
    Request(cells_[slot].part);
    drag_ = {slot, slot, axis};
    pointer_ = pointer;
    releasedAt_ = 0;
    animate_ = winrt::Windows::UI::ViewManagement::UISettings().AnimationsEnabled();
    if (!frame_.value)
      frame_ = M::CompositionTarget::Rendering([weak = weak_from_this()](auto &&, auto &&) {
        if (auto self = weak.lock())
          try {
            self->Render();
          } catch (...) {
            self->Reset();
          }
      });
  }

  void Pointer(X::RoutedEvent const &event, X::Input::PointerRoutedEventArgs const &args) {
    if (stopping || args.Pointer().PointerDeviceType() != winrt::Windows::Devices::Input::PointerDeviceType::Mouse)
      return;
    bool down = event == X::UIElement::PointerPressedEvent();
    if (!down && (drag_.source < 0 || args.Pointer().PointerId() != pointer_))
      return;
    auto point = args.GetCurrentPoint(grid_);
    auto pos = point.Position();
    double axis = vertical_ ? pos.Y : pos.X;
    double cross = vertical_ ? pos.X : pos.Y;
    if (down) {
      if (drag_.source >= 0)
        Finish(false);
      suppressUntil_ = 0;
      if (point.Properties().PointerUpdateKind() != winrt::Windows::UI::Input::PointerUpdateKind::LeftButtonPressed)
        return;
      if (Measure(!frame_.value) && axis >= 0 && axis < extent_)
        Start(Slot(axis), axis, args.Pointer().PointerId());
      return;
    }
    if (event == X::UIElement::PointerCanceledEvent() || GetAsyncKeyState(VK_ESCAPE) < 0 ||
        axis < 0 || axis >= extent_ || cross < 0 ||
        cross >= (vertical_ ? grid_.ActualWidth() : grid_.ActualHeight())) {
      Finish(false);
      return;
    }
    bool wasActive = drag_.active;
    drag_.Move(axis, Slot(axis));
    if (!wasActive && drag_.active) {
      lifted_ = cells_[drag_.source].part;
      for (auto &cell : cells_)
        C::Canvas::SetZIndex(cell.button, cell.part == lifted_ ? 1 : 0);
      // A child Button may already own capture. Its routed events bubble up
      // to us as well, so no takeover is required if this call returns false.
      if (point.Properties().IsLeftButtonPressed())
        grid_.CapturePointer(args.Pointer());
    }
    if (drag_.active)
      args.Handled(true);
    if (event == X::UIElement::PointerReleasedEvent()) {
      bool drop = !point.Properties().IsLeftButtonPressed();
      bool sound = press_.ReleaseSound(drop, drag_.active, Slot(axis) == drag_.source);
      auto press = press_;
      Finish(drop);
      if (sound) {
        args.Handled(true);
        ReleaseSoundClick(press);
      }
    } else if (drag_.active)
      Paint();
  }

public:
  ~ButtonStrip() { StopFrames(); }
  HWND Taskbar() const { return taskbar_; }
  TrayPart HitTest(POINT screen) const {
    auto root = grid_.XamlRoot();
    if (!root || !grid_.IsLoaded() || !ScreenToClient(taskbar_, &screen))
      return TrayPart::None;
    auto scale = root.RasterizationScale();
    for (auto const &cell : cells_) {
      auto const &button = cell.button;
      if (!button.IsEnabled() || button.Visibility() != X::Visibility::Visible)
        continue;
      auto pos = button.TransformToVisual(nullptr).TransformPoint({0, 0});
      if (InTrayButton(screen.x, screen.y, pos.X, pos.Y, button.ActualWidth(),
                       button.ActualHeight(), scale))
        return cell.part;
    }
    return TrayPart::None;
  }
  C::Control ControlFor(TrayPart part) const {
    for (auto const &cell : cells_)
      if (cell.part == part)
        return cell.button;
    return nullptr;
  }
  void Request(TrayPart part) {
    if (part != TrayPart::Sound)
      soundLaunch_ = {};
    // A timer started for an intermediate page belongs to the old request.
    bool settling = settle_.IsEnabled();
    bool release = selection_.Request(part, GetTickCount64(), selected_);
    if (!release && !settling && part != TrayPart::Outside)
      return;
    // Start the native fade on pointer-down. Keep page_ intact for tap
    // routing, and recover the real selection if the switch is cancelled.
    settle_.Stop();
    settle_.Interval(std::chrono::milliseconds(900));
    settle_.Start();
    if (part == TrayPart::Outside)
      SetLanguageHover(TrayPart::None);
    Select(TrayPart::None);
  }
  void SetActive(PanelPage page, bool hidden) {
    if (soundLaunch_.Changed(page, hidden, GetTickCount64()) &&
        GetForegroundWindow() == taskbar_ && GetAsyncKeyState(VK_ESCAPE) >= 0)
      LaunchSound();
    if (hidden || page != closing_)
      closing_ = PanelPage::Closed;
    if (page_ == page && selection_.requested != TrayPart::Outside)
      return;
    page_ = page;
    press_.Changed(page);
    if (selection_.Defer(page, GetTickCount64(), hidden)) {
      if (selection_.requested == TrayPart::Outside)
        return;
      settle_.Stop();
      settle_.Interval(std::chrono::milliseconds(160));
      Select(TrayPart::None);
      settle_.Start();
    } else {
      settle_.Stop();
      Select(ActiveButton(page));
    }
  }
  // The input switcher covers the taskbar, so XAML receives no PointerEntered
  // or PointerExited. Use the same OmniButton states as a real mouse hover.
  void SetLanguageHover(TrayPart part) {
    if (languageHover_ == part)
      return;
    auto old = std::exchange(languageHover_, part);
    for (auto const &cell : cells_) {
      if ((cell.part != old && cell.part != part) || !cell.states || !cell.button.IsEnabled())
        continue;
      bool over = cell.part == part;
      auto target = cell.part == selected_ ? (over ? L"CheckedPointerOver" : L"Checked")
                                           : (over ? L"PointerOver" : L"Normal");
      X::VisualStateManager::GoToState(cell.button, target, true);
    }
  }
  bool SuppressClick() const {
    return drag_.active || press_.directSound || press_.dismissed || GetTickCount64() < suppressUntil_;
  }
  bool ReopeningQuick() const { return press_.reopening && !press_.directSound; }
  C::Grid Grid() const { return grid_; }

  void Add(TrayPart part, C::ItemsControl const &button) {
    Cell cell{part, button, M::TranslateTransform{}, {}};
    cell.button.RenderTransform(cell.shift);
    cells_.push_back(std::move(cell));
  }

  void Reload() {
    auto order = DecodeOrder(Wh_GetIntValue(buttonOrderKey, 0));
    if (order != order_) {
      Reset();
      Arrange(order);
    }
  }

  void Attach(HWND taskbar, bool vertical) {
    taskbar_ = taskbar;
    vertical_ = vertical;
    // The requested page wins immediately. Reconcile a different page only
    // if it persists (e.g. the shell fell back to the main panel).
    auto settled = settle_.Tick([weak = weak_from_this()](auto const &, auto const &) {
      if (auto self = weak.lock())
        try {
          self->settle_.Stop();
          self->selection_ = {};
          if (!stopping)
            self->Select(ActiveButton(self->page_));
        } catch (...) {
          Wh_Log(L"Tray selection: %08X", winrt::to_hresult());
        }
    });
    handlers_.undo.push_back([timer = settle_, settled] {
      timer.Stop();
      timer.Tick(settled);
    });
    grid_.Name(L"RefinedTrayButtons");
    for (size_t i = 0; i < cells_.size(); ++i) {
      if (vertical) {
        C::RowDefinition row;
        row.Height(X::GridLengthHelper::Auto());
        grid_.RowDefinitions().Append(row);
      } else {
        C::ColumnDefinition column;
        column.Width(X::GridLengthHelper::Auto());
        grid_.ColumnDefinitions().Append(column);
      }
    }
    Arrange(DecodeOrder(Wh_GetIntValue(buttonOrderKey, 0)));
    for (auto const &cell : cells_)
      grid_.Children().Append(cell.button);

    auto loaded = grid_.Loaded([weak = weak_from_this()](auto const &, auto const &) {
      try {
        if (auto self = weak.lock(); self && !stopping)
          self->BindStates();
      } catch (...) {
        Wh_Log(L"Bind tray states: %08X", winrt::to_hresult());
      }
    });
    handlers_.undo.push_back([grid = grid_, loaded] { grid.Loaded(loaded); });

    // ShellHost loses activation before Explorer receives the press. Publish
    // the actual hovered button, including its current position after a drag.
    for (auto const &cell : cells_) {
      if (cell.part != TrayPart::Sound)
        continue;
      auto button = cell.button;
      auto enter = button.PointerEntered([taskbar](auto const &sender, auto const &args) {
        RemovePropW(taskbar, traySoundBounds);
        try {
          if (stopping || args.Pointer().PointerDeviceType() != winrt::Windows::Devices::Input::PointerDeviceType::Mouse)
            return;
          auto element = sender.template as<X::FrameworkElement>();
          auto pos = element.TransformToVisual(nullptr).TransformPoint({0, 0});
          auto scale = element.XamlRoot().RasterizationScale();
          auto bounds = SoundBounds(std::lround(pos.X * scale), std::lround(pos.Y * scale),
                                    std::lround((pos.X + element.ActualWidth()) * scale),
                                    std::lround((pos.Y + element.ActualHeight()) * scale));
          if (bounds)
            SetPropW(taskbar, traySoundBounds, reinterpret_cast<HANDLE>(bounds));
        } catch (...) {
          // A disappearing button uses the shell's regular dismissal.
        }
      });
      handlers_.undo.push_back([button, enter, taskbar] {
        RemovePropW(taskbar, traySoundBounds);
        button.PointerEntered(enter);
      });
      auto exit = button.PointerExited([taskbar](auto const &, auto const &) {
        RemovePropW(taskbar, traySoundBounds);
      });
      handlers_.undo.push_back([button, exit] { button.PointerExited(exit); });
    }

    for (auto event : {X::UIElement::PointerPressedEvent(), X::UIElement::PointerMovedEvent(),
                       X::UIElement::PointerReleasedEvent(), X::UIElement::PointerCanceledEvent()}) {
      auto handler = winrt::box_value(X::Input::PointerEventHandler(
          [weak = weak_from_this(), event](auto const &, auto const &args) {
            if (auto self = weak.lock())
              try {
                self->Pointer(event, args);
              } catch (...) {
                self->Reset();
                Wh_Log(L"Tray reorder: %08X", winrt::to_hresult());
              }
          }));
      handlers_.undo.push_back([grid = grid_, event, handler] { grid.RemoveHandler(event, handler); });
      grid_.AddHandler(event, handler, true);
    }
  }
};
} // namespace native::tray
