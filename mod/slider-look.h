#pragma once
#include "common.h"
namespace native {
namespace slider_tooltip {
inline std::mutex ownersMutex;
inline std::map<void *, size_t> owners;
inline thread_local bool immediate = false;
using Enter = HRESULT(WINAPI *)(void *, void *, int);
using Delay = HRESULT(WINAPI *)(int, BYTE, winrt::Windows::Foundation::TimeSpan *);
inline Enter originalEnter = nullptr;
inline Delay originalDelay = nullptr;
inline bool Owns(void *owner) noexcept {
  if (!owner || stopping)
    return false;
  try {
    winrt::com_ptr<::IUnknown> identity;
    if (FAILED(static_cast<::IUnknown *>(owner)->QueryInterface(IID_IUnknown, identity.put_void())))
      return false;
    std::lock_guard lock(ownersMutex);
    return owners.contains(identity.get());
  } catch (...) {
    return false;
  }
}
inline HRESULT WINAPI OwnerEntered(void *owner, void *source, int mode) {
  struct Scope {
    bool previous = immediate;
    explicit Scope(bool enabled) { immediate = enabled; }
    ~Scope() { immediate = previous; }
  } scope(Owns(owner));
  return originalEnter(owner, source, mode);
}
inline HRESULT WINAPI InitialDelay(int mode, BYTE reshow,
                                  winrt::Windows::Foundation::TimeSpan *delay) {
  auto result = originalDelay(mode, reshow, delay);
  // Mouse=2. Touch/keyboard and other owners keep their original delay.
  if (SUCCEEDED(result) && delay && mode == 2 && immediate && !stopping)
    *delay = {};
  return result;
}
inline void HookDelay() {
  auto xaml = GetModuleHandleW(L"Windows.UI.Xaml.dll");
  if (!xaml)
    return;
  // Windows.UI.Xaml.dll
  WindhawkUtils::SYMBOL_HOOK hooks[] = {
      {{L"?OnOwnerEnterInternal@ToolTipService@DirectUI@@CAJPEAUIInspectable@@0W4AutomaticToolTipInputMode@2@@Z"},
       &originalEnter, OwnerEntered, true},
      {{L"?GetInitialShowDelay@ToolTipService@DirectUI@@CAJW4AutomaticToolTipInputMode@2@EPEAUTimeSpan@Foundation@Windows@@@Z"},
       &originalDelay, InitialDelay, true},
  };
  // Keep this cosmetic override offline. Even the small online cache is loaded
  // synchronously under an engine symbol-cache lock and can retry at startup.
  // Decorated names still support cached offsets; otherwise keep native timing.
  constexpr WH_HOOK_SYMBOLS_OPTIONS options{
      .optionsSize = sizeof(WH_HOOK_SYMBOLS_OPTIONS),
      .symbolServer = L"",
      .noUndecoratedSymbols = TRUE,
      .onlineCacheUrl = L"",
  };
  if (!WindhawkUtils::HookSymbols(xaml, hooks, ARRAYSIZE(hooks), &options) ||
      !originalEnter || !originalDelay)
    Wh_Log(L"Native slider hover delay override unavailable");
}
} // namespace slider_tooltip

// Keep the tooltip owned by the native thumb: its template, value binding and
// opening/closing animations remain under Windows control.
struct NativeSliderToolTip : std::enable_shared_from_this<NativeSliderToolTip> {
  winrt::weak_ref<C::Slider> slider;
  C::ToolTip tip{nullptr};
  winrt::weak_ref<X::FrameworkElement> thumbElement;
  winrt::com_ptr<::IUnknown> thumbIdentity;
  Journal properties;
  Journal background;
  X::FrameworkElement::Loaded_revoker loaded;
  X::FrameworkElement::LayoutUpdated_revoker layout;
  C::ToolTip::Opened_revoker opened;
  X::FrameworkElement::ActualThemeChanged_revoker themeChanged;
  bool stopped = false;
  explicit NativeSliderToolTip(C::Slider const &owner) : slider(winrt::make_weak(owner)) {}
  void Material() {
    if (stopped || !tip)
      return;
    // Resolve the original theme value again, including high-contrast brushes.
    background.Restore();
    auto source = tip.Background().try_as<M::AcrylicBrush>();
    if (!source)
      return;
    // Theme brushes can be shared across islands/popups. Each tooltip owns its
    // copy; change only the backdrop source and keep Windows' tint/fallback.
    M::AcrylicBrush brush;
    brush.TintColor(source.TintColor());
    brush.TintOpacity(source.TintOpacity());
    brush.TintLuminosityOpacity(source.TintLuminosityOpacity());
    brush.FallbackColor(source.FallbackColor());
    brush.AlwaysUseFallback(source.AlwaysUseFallback());
    brush.Opacity(source.Opacity());
    brush.BackgroundSource(M::AcrylicBackgroundSource::HostBackdrop);
    background.Save(tip, C::Control::BackgroundProperty());
    tip.Background(brush);
  }
  void Fit() {
    if (stopped || !tip)
      return;
    properties.Save(tip, C::Control::FontSizeProperty());
    properties.Save(tip, C::Control::PaddingProperty());
    properties.Save(tip, C::ToolTip::VerticalOffsetProperty());
    tip.FontSize(12);
    tip.Padding({6, 2, 6, 2});
    // A non-local offset is replaced by the larger mouse/touch default.
    // Keep a small gap above the thumb, below the larger system default.
    tip.VerticalOffset(4);
    // Slider supplies its own TextBlock with a local font size, so changing
    // ToolTip.FontSize alone does not resize the displayed value.
    if (auto text = tip.Content().try_as<C::TextBlock>()) {
      properties.Save(text, C::TextBlock::FontSizeProperty());
      text.FontSize(12);
    }
    Material();
  }
  void Detach() {
    opened.revoke();
    themeChanged.revoke();
    if (thumbIdentity) {
      {
        std::lock_guard lock(slider_tooltip::ownersMutex);
        auto it = slider_tooltip::owners.find(thumbIdentity.get());
        if (it != slider_tooltip::owners.end() && --it->second == 0)
          slider_tooltip::owners.erase(it);
      }
      thumbIdentity = nullptr;
    }
    background.Restore();
    properties.Restore();
    tip = nullptr;
    thumbElement = {};
  }
  void CheckTemplate() {
    if (stopped)
      return;
    auto owner = slider.get();
    if (!owner || !owner.IsLoaded())
      return;
    auto thumb = thumbElement.get();
    if (!thumb || !thumb.IsLoaded() || C::ToolTipService::GetToolTip(thumb) != tip)
      Refresh();
  }
  void Refresh() {
    if (stopped)
      return;
    auto owner = slider.get();
    if (!owner)
      return;
    auto thumb = Named(owner, L"HorizontalThumb");
    auto next = thumb ? C::ToolTipService::GetToolTip(thumb).try_as<C::ToolTip>() : nullptr;
    winrt::com_ptr<::IUnknown> nextIdentity;
    if (next)
      nextIdentity = thumb.as<::IUnknown>();
    if (tip != next || thumbIdentity != nextIdentity) {
      Detach();
      tip = next;
      if (tip) {
        thumbIdentity = std::move(nextIdentity);
        {
          std::lock_guard lock(slider_tooltip::ownersMutex);
          ++slider_tooltip::owners[thumbIdentity.get()];
        }
        auto weak = weak_from_this();
        opened = tip.Opened(winrt::auto_revoke, [weak](auto &&, auto &&) {
          try {
            if (auto self = weak.lock())
              self->Fit();
          } catch (...) {
            Wh_Log(L"Native slider tooltip: %08X", winrt::to_hresult());
          }
        });
        themeChanged = tip.ActualThemeChanged(winrt::auto_revoke, [weak](auto &&, auto &&) {
          try {
            if (auto self = weak.lock())
              self->Material();
          } catch (...) {
            Wh_Log(L"Native slider tooltip theme: %08X", winrt::to_hresult());
          }
        });
      }
    }
    thumbElement = winrt::make_weak(thumb);
    Fit();
  }
  void Stop() {
    if (stopped)
      return;
    stopped = true;
    layout.revoke();
    loaded.revoke();
    Detach();
    slider = {};
  }
  ~NativeSliderToolTip() { Stop(); }
};

// Keep this handle with the page's event revokers, independently of its
// property journal: Abandon discards property undo but must stop callbacks.
[[nodiscard]] inline std::shared_ptr<NativeSliderToolTip>
UseNativeSliderToolTip(C::Slider const &slider, Journal &journal) {
  journal.Save(slider, C::Slider::IsThumbToolTipEnabledProperty());
  slider.IsThumbToolTipEnabled(true);
  auto state = std::make_shared<NativeSliderToolTip>(slider);
  auto weak = std::weak_ptr(state);
  state->loaded = slider.Loaded(winrt::auto_revoke, [weak](auto &&, auto &&) {
    try {
      if (auto state = weak.lock())
        state->Refresh();
    } catch (...) {
      Wh_Log(L"Native slider tooltip: %08X", winrt::to_hresult());
    }
  });
  state->layout = slider.LayoutUpdated(winrt::auto_revoke, [weak](auto &&, auto &&) {
    try {
      if (auto state = weak.lock())
        state->CheckTemplate();
    } catch (...) {
      Wh_Log(L"Native slider tooltip template: %08X", winrt::to_hresult());
    }
  });
  slider.ApplyTemplate();
  state->Refresh();
  return state;
}

inline void ListenVolumeWheel(C::Slider const &slider, X::Input::PointerEventHandler const &callback,
                              std::vector<std::function<void()>> &revoke) {
  auto event = X::UIElement::PointerWheelChangedEvent();
  auto handler = winrt::box_value(callback);
  slider.AddHandler(event, handler, true);
  revoke.push_back([slider, event, handler] { slider.RemoveHandler(event, handler); });
}

// Thin slider look shared by the Sound page and Quick Settings:
// 1 DIP rail, 4 DIP value bar with rounded ends, thumb invisible until hover,
// drag or keyboard focus. The rail and the bar run from the thumb centre at 0
// to the thumb centre at 100, so the bar always ends under the (hidden) thumb
// and 100 fills the whole line; the caller widens the Slider by half a thumb
// on each side through the margin. Native template parts, states, Fill brushes
// and bindings are kept; everything is journaled.
struct SliderLook {
  Journal &journal;
  std::vector<std::function<void()>> &revoke;
  std::set<void *> &seen;
  bool onBase =
      true; // rail on the base acrylic (QS dark block, SV), not on the Sound content layer
  void Set(X::DependencyObject const &object, X::DependencyProperty const &property,
           IInspectable const &value) {
    journal.Save(object, property);
    object.SetValue(property, value);
  }
  template <class R> void Keep(R &&r) {
    auto revoker = std::make_shared<std::decay_t<R>>(std::forward<R>(r));
    revoke.push_back([revoker] { revoker->revoke(); });
  }
  // 32 DIP control with the rail centred: the native template is 44 DIP tall
  // with a 3 DIP top inset that otherwise offsets the rail from the icon.
  void Geometry(C::Slider const &slider) {
    Set(slider, X::FrameworkElement::MinHeightProperty(), winrt::box_value(0.));
    Set(slider, X::FrameworkElement::HeightProperty(), winrt::box_value(32.));
    Set(slider, C::Control::PaddingProperty(), winrt::box_value(X::Thickness{}));
    Set(slider, X::FrameworkElement::VerticalAlignmentProperty(),
        winrt::box_value(X::VerticalAlignment::Center));
    slider.ApplyTemplate();
    if (auto track = Named(slider, L"HorizontalTemplate").try_as<C::Grid>()) {
      Set(track, X::FrameworkElement::MinHeightProperty(), winrt::box_value(0.));
      Set(track, X::FrameworkElement::HeightProperty(), winrt::box_value(32.));
      Set(track, C::Grid::PaddingProperty(), winrt::box_value(X::Thickness{}));
      if (track.RowDefinitions().Size() == 3)
        for (uint32_t i : {0u, 2u})
          Set(track.RowDefinitions().GetAt(i), C::RowDefinition::HeightProperty(),
              winrt::box_value(X::GridLengthHelper::FromValueAndType(1, X::GridUnitType::Star)));
    }
  }
  // The rail in the colour of the block dividers. The native rail stays
  // (transparent): its PointerOver/Pressed/Disabled states animate its Fill,
  // which would override a local Fill. A 1 DIP rectangle in the same template
  // cell takes its place, below the value bar.
  void Rail(X::Shapes::Rectangle const &rail, double half) {
    auto grid = Parent(rail).try_as<C::Panel>();
    if (!grid)
      return;
    X::Shapes::Rectangle mine{nullptr};
    for (auto const &child : grid.Children())
      if (auto r = child.try_as<X::Shapes::Rectangle>(); r && r.Name() == L"NativeSoundRail") {
        mine = r;
        break;
      }
    if (!mine) {
      mine = X::Shapes::Rectangle();
      mine.Name(L"NativeSoundRail");
      mine.IsHitTestVisible(false);
      mine.Height(1);
      mine.VerticalAlignment(X::VerticalAlignment::Center);
      mine.RadiusX(.5);
      mine.RadiusY(.5);
      C::Grid::SetRow(mine, C::Grid::GetRow(rail));
      C::Grid::SetRowSpan(mine, C::Grid::GetRowSpan(rail));
      C::Grid::SetColumn(mine, C::Grid::GetColumn(rail));
      C::Grid::SetColumnSpan(mine, C::Grid::GetColumnSpan(rail));
      uint32_t index = 0;
      if (grid.Children().IndexOf(rail, index))
        grid.Children().InsertAt(index + 1, mine);
      else
        grid.Children().Append(mine);
      auto weakGrid = winrt::make_weak(grid);
      journal.undo.push_back([weakGrid, mine] {
        if (auto g = weakGrid.get()) {
          uint32_t i = 0;
          if (g.Children().IndexOf(mine, i))
            g.Children().RemoveAt(i);
        }
      });
      Set(rail, X::UIElement::OpacityProperty(), winrt::box_value(0.));
      auto weakRail = winrt::make_weak(rail);
      Keep(mine.ActualThemeChanged(
          winrt::auto_revoke,
          [weakRail, onBase = onBase](X::FrameworkElement const &sender, auto &&) {
            if (auto r = weakRail.get())
              if (auto shape = sender.try_as<X::Shapes::Shape>())
                PaintDivider(shape, r, onBase);
          }));
    }
    mine.Margin({half, 0, half, 0});
    PaintDivider(mine, rail, onBase);
  }
  // margin(half) gives the Slider margin for half the thumb width.
  bool Thin(C::Slider const &slider, std::function<X::Thickness(double)> const &margin) {
    auto rail = Named(slider, L"HorizontalTrackRect").try_as<X::Shapes::Rectangle>();
    auto bar = Named(slider, L"HorizontalDecreaseRect").try_as<X::Shapes::Rectangle>();
    auto thumb = Named(slider, L"HorizontalThumb").try_as<P::Thumb>();
    if (!rail || !bar || !thumb)
      return false;
    double half =
        std::max(0., (std::isfinite(thumb.Width()) && thumb.Width() > 0 ? thumb.Width()
                                                                        : thumb.ActualWidth()) /
                         2);
    Set(rail, X::FrameworkElement::HeightProperty(), winrt::box_value(1.));
    Set(rail, X::FrameworkElement::VerticalAlignmentProperty(),
        winrt::box_value(X::VerticalAlignment::Center));
    Set(rail, X::FrameworkElement::MarginProperty(),
        winrt::box_value(X::Thickness{half, 0, half, 0}));
    Set(rail, X::Shapes::Rectangle::RadiusXProperty(), winrt::box_value(.5));
    Set(rail, X::Shapes::Rectangle::RadiusYProperty(), winrt::box_value(.5));
    Set(bar, X::FrameworkElement::HeightProperty(), winrt::box_value(4.));
    Set(bar, X::FrameworkElement::VerticalAlignmentProperty(),
        winrt::box_value(X::VerticalAlignment::Center));
    Set(bar, X::FrameworkElement::MarginProperty(),
        winrt::box_value(X::Thickness{half, 0, -half, 0}));
    Set(bar, X::Shapes::Rectangle::RadiusXProperty(), winrt::box_value(2.));
    Set(bar, X::Shapes::Rectangle::RadiusYProperty(), winrt::box_value(2.));
    Rail(rail, half);
    Set(slider, X::FrameworkElement::MarginProperty(), winrt::box_value(margin(half)));
    if (!seen.insert(winrt::get_abi(slider)).second)
      return true;
    Set(thumb, X::UIElement::OpacityProperty(), winrt::box_value(0.));
    auto previous = thumb.OpacityTransition();
    X::ScalarTransition fade;
    fade.Duration(std::chrono::milliseconds(83));
    thumb.OpacityTransition(fade);
    journal.undo.push_back([thumb, previous] { thumb.OpacityTransition(previous); });
    struct Visible {
      bool over = false, drag = false, focus = false;
    };
    auto state = std::make_shared<Visible>();
    auto weakThumb = winrt::make_weak(thumb);
    auto apply = [state, weakThumb] {
      if (auto t = weakThumb.get())
        t.Opacity(state->over || state->drag || state->focus ? 1. : 0.);
    };
    auto entered = winrt::box_value(X::Input::PointerEventHandler([state, apply](auto &&, auto &&) {
      state->over = true;
      apply();
    }));
    auto exited = winrt::box_value(X::Input::PointerEventHandler([state, apply](auto &&, auto &&) {
      state->over = false;
      apply();
    }));
    slider.AddHandler(X::UIElement::PointerEnteredEvent(), entered, true);
    slider.AddHandler(X::UIElement::PointerExitedEvent(), exited, true);
    revoke.push_back([slider, entered, exited] {
      slider.RemoveHandler(X::UIElement::PointerEnteredEvent(), entered);
      slider.RemoveHandler(X::UIElement::PointerExitedEvent(), exited);
    });
    Keep(thumb.DragStarted(winrt::auto_revoke, [state, apply](auto &&, auto &&) {
      state->drag = true;
      apply();
    }));
    Keep(thumb.DragCompleted(winrt::auto_revoke, [state, apply](auto &&, auto &&) {
      state->drag = false;
      apply();
    }));
    // Pressing the track moves the value without a thumb drag: show it while pressed.
    auto pressed = winrt::box_value(X::Input::PointerEventHandler([state, apply](auto &&, auto &&) {
      state->drag = true;
      apply();
    }));
    auto released =
        winrt::box_value(X::Input::PointerEventHandler([state, apply](auto &&, auto &&) {
          state->drag = false;
          apply();
        }));
    slider.AddHandler(X::UIElement::PointerPressedEvent(), pressed, true);
    for (auto ev : {X::UIElement::PointerReleasedEvent(), X::UIElement::PointerCaptureLostEvent(),
                    X::UIElement::PointerCanceledEvent()})
      slider.AddHandler(ev, released, true);
    revoke.push_back([slider, pressed, released] {
      slider.RemoveHandler(X::UIElement::PointerPressedEvent(), pressed);
      for (auto ev : {X::UIElement::PointerReleasedEvent(), X::UIElement::PointerCaptureLostEvent(),
                      X::UIElement::PointerCanceledEvent()})
        slider.RemoveHandler(ev, released);
    });
    Keep(slider.GotFocus(winrt::auto_revoke,
                         [state, apply, weak = winrt::make_weak(slider)](auto &&, auto &&) {
                           if (auto s = weak.get())
                             state->focus = s.FocusState() == X::FocusState::Keyboard;
                           apply();
                         }));
    Keep(slider.LostFocus(winrt::auto_revoke, [state, apply](auto &&, auto &&) {
      state->focus = false;
      apply();
    }));
    return true;
  }
};
} // namespace native
