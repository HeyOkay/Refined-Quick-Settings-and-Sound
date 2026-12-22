#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace native::tray {
// Stable IDs for Windhawk storage, independent of display names and locale.
// Keep the battery's position even on a taskbar where it is currently absent.
enum class TrayPart { None, Bluetooth, Network, Sound, Battery, Quick, Combined, Notifications, Overflow, Outside };
enum class PanelPage { Closed, Quick, Bluetooth, Network, Sound, Other };
enum class PanelAction { Open, Dismiss, SwitchToQuick, WaitForQuickHide };

// Several taskbars can share an Explorer UI thread. Only a pointer tap may
// disambiguate by position when the XAML root isn't available.
template <class Windows, class Local, class MatchesRoot, class UnderPointer>
auto TaskbarForIcon(Windows const &windows, Local local, MatchesRoot matches, UnderPointer hovered) {
  typename Windows::value_type only{}, underPointer{};
  bool multiple = false;
  for (auto window : windows) {
    if (!local(window))
      continue;
    if (matches(window))
      return window;
    if (hovered(window))
      underPointer = window;
    if (only)
      multiple = true;
    only = window;
  }
  return multiple ? underPointer : only;
}

inline PanelPage DevicePage(std::wstring_view innerType, std::wstring_view title) {
  // The same wrapper also hosts Cast and Project. Prefer its non-localized
  // template value, with the old title check for shells without metadata.
  if (!innerType.empty())
    return innerType == L"Bluetooth" ? PanelPage::Bluetooth : PanelPage::Other;
  return title == L"Bluetooth" || title == L"蓝牙" || title == L"藍牙"
             ? PanelPage::Bluetooth : PanelPage::Other;
}

// The shell opens Quick Settings asynchronously after dismissing an L2.
// A newer tray press can land in the gap between the two windows.
struct QuickReopen {
  uint64_t deadline = 0;
  bool superseded = false;

  bool Active(uint64_t now) const { return deadline && now < deadline; }
  void Start(uint64_t now) { deadline = now + 450; superseded = false; }
  bool Supersede(uint64_t now) { return superseded = Active(now); }
  bool Arrived(PanelPage page, uint64_t now) {
    if (page == PanelPage::Closed)
      return false;
    bool dismiss = page == PanelPage::Quick && superseded && Active(now);
    *this = {};
    return dismiss;
  }
};

// Resolve a pixel against the same rounded edges used by the taskbar island.
// Adjacent buttons share an edge even at fractional display scales.
inline bool InTrayButton(double x, double y, double left, double top,
                         double width, double height, double scale) {
  return scale > 0 && x >= std::round(left * scale) && x < std::round((left + width) * scale) &&
         y >= std::round(top * scale) && y < std::round((top + height) * scale);
}

// Coordinates relative to the owning taskbar. Publish one value, never a
// pointer or a partially updated rectangle across processes.
inline uint64_t SoundBounds(long left, long top, long right, long bottom) {
  if (left < 0 || top < 0 || right <= left || bottom <= top || right > 65535 || bottom > 65535)
    return 0;
  return uint64_t(left) | (uint64_t(top) << 16) | (uint64_t(right) << 32) | (uint64_t(bottom) << 48);
}
inline bool InSoundBounds(uint64_t bounds, long x, long y) {
  return x >= long(bounds & 0xffff) && x < long((bounds >> 32) & 0xffff) &&
         y >= long((bounds >> 16) & 0xffff) && y < long(bounds >> 48);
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

inline PanelAction ActionFor(TrayPart part, PanelPage page, bool reopening = false) {
  if (reopening && part == TrayPart::Quick && page == PanelPage::Quick)
    return PanelAction::WaitForQuickHide;
  if (part == TrayPart::Quick && page != PanelPage::Closed && page != PanelPage::Quick)
    return PanelAction::SwitchToQuick;
  if (part != TrayPart::None && part == ActiveButton(page))
    return PanelAction::Dismiss;
  return PanelAction::Open;
}

// ShellHost can report the root or the outgoing page while opening a
// subpage. Filter only the checked visual, never the page used for taps.
struct TraySelection {
  TrayPart requested = TrayPart::None;
  uint64_t until = 0;

  // Return whether the outgoing checked visual should start fading now.
  // A repeat press keeps its current hover and dismissal behavior.
  bool Request(TrayPart part, uint64_t now, TrayPart checked = TrayPart::None) {
    requested = part == TrayPart::Battery ? TrayPart::None : part;
    until = now + 1200;
    return checked != TrayPart::None && part != checked;
  }
  bool Defer(PanelPage page, uint64_t now, bool hidden = true) {
    // A missing page during navigation isn't a dismissal. Keep ignoring
    // late pages until the Control Center window itself is hidden.
    if (requested == TrayPart::Outside && page == PanelPage::Closed) {
      if (!hidden && now < until)
        return true;
      requested = TrayPart::None;
    }
    if (requested == TrayPart::None || page == PanelPage::Closed)
      return false;
    if (now < until && ActiveButton(page) != requested)
      return true;
    requested = TrayPart::None;
    return false;
  }
};

// Closing an L2 flyout can briefly expose Quick Settings. Only the page
// selected when the press began can turn that press into a dismissal.
struct TrayPress {
  PanelPage dismiss = PanelPage::Closed;
  bool dismissed = false;
  bool directSound = false;
  bool reopening = false;

  void Begin(TrayPart button, PanelPage page, bool soundShortcut = false,
             PanelPage closing = PanelPage::Closed) {
    // The flyout can remain visible throughout the next pointer-down.
    // A close already in progress cannot consume another activation.
    bool repeat = ActionFor(button, page) == PanelAction::Dismiss;
    reopening = repeat && page == closing;
    dismiss = repeat && !reopening ? page : PanelPage::Closed;
    dismissed = false;
    directSound = button == TrayPart::Sound && soundShortcut;
  }
  bool ReleaseSound(bool drop, bool dragged, bool sameButton) const {
    return directSound && drop && !dragged && sameButton;
  }
  void Changed(PanelPage page) {
    if (dismiss != PanelPage::Closed && page != dismiss)
      dismissed = true;
  }
};

// A direct launch publishes the root before the mixer is ready. Track only
// a shortcut we actually sent. Never infer an opening from a hover or timer.
struct SoundLaunch {
  uint64_t openingUntil = 0, reopenUntil = 0;
  void Sent(uint64_t now) { openingUntil = now + 1200; }
  PanelPage Press(PanelPage page, uint64_t now) {
    bool opening = page == PanelPage::Quick && now < openingUntil;
    *this = {};
    return opening ? PanelPage::Sound : page;
  }
  void AfterHide(uint64_t now) { reopenUntil = now + 450; }
  bool Changed(PanelPage page, bool hidden, uint64_t now) {
    if (page == PanelPage::Sound || hidden)
      openingUntil = 0;
    bool reopen = hidden && page == PanelPage::Closed && now < reopenUntil;
    if (hidden || (page != PanelPage::Closed && page != PanelPage::Sound && page != PanelPage::Quick))
      reopenUntil = 0;
    return reopen;
  }
};

using ButtonOrder = std::array<TrayPart, 5>;
inline constexpr ButtonOrder defaultOrder{TrayPart::Sound, TrayPart::Bluetooth, TrayPart::Network,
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
