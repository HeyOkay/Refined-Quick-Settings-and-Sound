#pragma once
#include "common.h"

namespace native {
// The native media widget lives above ControlCenterView. Watch only its
// visibility, so starting a new session doesn't require a tree-wide listener.
class MediaWidgetVisibility {
  X::FrameworkElement widget_{nullptr};
  Journal journal_;

public:
  bool Attached() const { return widget_ && widget_.IsLoaded(); }

  void Restore() {
    journal_.Restore();
    widget_ = nullptr;
  }

  void Hide(X::FrameworkElement const &widget) {
    if (widget == widget_)
      return;
    Restore();
    if (!widget)
      return;
    auto property = X::UIElement::VisibilityProperty();
    journal_.Save(widget, property);
    auto token = widget.RegisterPropertyChangedCallback(
        property, [](X::DependencyObject const &sender, auto const &) {
          try {
            if (auto item = sender.try_as<X::UIElement>();
                !stopping && item && item.Visibility() != X::Visibility::Collapsed)
              item.Visibility(X::Visibility::Collapsed);
          } catch (...) {
            Wh_Log(L"Media widget visibility: %08X", winrt::to_hresult());
          }
        });
    // The journal runs backwards. Remove the listener before restoring the
    // shell's binding or clearing our local value.
    journal_.undo.push_back([widget, property, token] {
      widget.UnregisterPropertyChangedCallback(property, token);
    });
    widget.Visibility(X::Visibility::Collapsed);
    widget_ = widget;
  }
};
} // namespace native

