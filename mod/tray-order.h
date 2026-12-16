#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace native::tray {
// Stable IDs for Windhawk storage, independent of display names and locale.
// Keep the battery's position even on a taskbar where it is currently absent.
enum class TrayPart { None, Bluetooth, Network, Sound, Battery, Quick, Combined, Notifications, Overflow };
enum class PanelPage { Closed, Quick, Bluetooth, Network, Sound, Other };
enum class PanelAction { Open, Dismiss, SwitchToQuick };

// Resolve a pixel against the same rounded edges used by the taskbar island.
// Adjacent buttons share an edge even at fractional display scales.
inline bool InTrayButton(double x, double y, double left, double top,
                         double width, double height, double scale) {
  return scale > 0 && x >= std::round(left * scale) && x < std::round((left + width) * scale) &&
         y >= std::round(top * scale) && y < std::round((top + height) * scale);
}

inline TrayPart ActiveButton(PanelPage page) {
  switch (page) {
  case PanelPage::Bluetooth: return TrayPart::Bluetooth;
  case PanelPage::Network: return TrayPart::Network;
  case PanelPage::Sound: return TrayPart::Sound;
  case PanelPage::Other:
  case PanelPage::Quick: return TrayPart::Quick;
  default: return TrayPart::None;
  }
}

inline PanelAction ActionFor(TrayPart part, PanelPage page) {
  if (part == TrayPart::Quick && page != PanelPage::Closed && page != PanelPage::Quick)
    return PanelAction::SwitchToQuick;
  if (part != TrayPart::None && part == ActiveButton(page))
    return PanelAction::Dismiss;
  return PanelAction::Open;
}

// Closing an L2 flyout can briefly expose Quick Settings. Only the page
// selected when the press began can turn that press into a dismissal.
struct TrayPress {
  PanelPage dismiss = PanelPage::Closed;
  bool dismissed = false;

  void Begin(TrayPart button, PanelPage page) {
    dismiss = ActionFor(button, page) == PanelAction::Dismiss ? page : PanelPage::Closed;
    dismissed = false;
  }
  void Changed(PanelPage page) {
    if (dismiss != PanelPage::Closed && page != dismiss)
      dismissed = true;
  }
};

using ButtonOrder = std::array<TrayPart, 5>;
inline constexpr ButtonOrder defaultOrder{TrayPart::Bluetooth, TrayPart::Network, TrayPart::Sound,
                                         TrayPart::Battery, TrayPart::Quick};

inline int EncodeOrder(ButtonOrder const &order) {
  int value = 0;
  for (auto part : order)
    value = value * 10 + static_cast<int>(part);
  return value;
}
inline ButtonOrder DecodeOrder(int value) {
  ButtonOrder order{};
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    auto part = static_cast<TrayPart>(value % 10);
    if (part < TrayPart::Bluetooth || part > TrayPart::Quick ||
        std::find(order.begin(), order.end(), part) != order.end())
      return defaultOrder;
    *it = part;
    value /= 10;
  }
  return value == 0 ? order : defaultOrder;
}
inline ButtonOrder MoveButton(ButtonOrder order, TrayPart source, TrayPart target) {
  auto a = std::find(order.begin(), order.end(), source);
  auto b = std::find(order.begin(), order.end(), target);
  if (a != order.end() && b != order.end()) {
    if (a < b)
      std::rotate(a, a + 1, b + 1);
    else if (a > b)
      std::rotate(b, a, a + 1);
  }
  return order;
}

// Work in DIPs rather than fixed slots: the battery can include a percentage.
struct ButtonSlide {
  double position = 0, from = 0, target = 0, since = 0, duration = 0;

  void Reset(double at) { position = from = target = at; }
  bool Move(double now, double next, double ms) {
    if (ms <= 0) {
      Reset(next);
      return false;
    }
    if (position != target) {
      double t = std::clamp(1. - (now - since) / duration, 0., 1.);
      position = target + (from - target) * t * t * t;
    }
    if (target != next || duration != ms) {
      from = position;
      since = now;
      duration = ms;
      target = next;
    }
    return position != target;
  }
};

struct ButtonDrag {
  int source = -1, target = -1;
  double start = 0, offset = 0;
  bool active = false;
  void Move(double axis, int slot) {
    offset = axis - start;
    if (std::abs(offset) >= 4.)
      active = true;
    if (active)
      target = slot;
  }
  double Preview(int index, double origin, double width, double extent) const {
    if (!active)
      return origin;
    if (index == source)
      return std::clamp(origin + offset, 0., (std::max)(0., extent - width));
    if (index > source && index <= target)
      return origin - width;
    if (index < source && index >= target)
      return origin + width;
    return origin;
  }
};
} // namespace native::tray
