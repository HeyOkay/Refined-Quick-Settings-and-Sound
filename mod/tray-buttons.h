#pragma once
#include "common.h"
#include "tray-drag.h"

namespace native::tray {
inline void ReleaseSplitIcons(X::FrameworkElement const &button);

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

inline bool ActivateTrayPart(TrayPart part) {
  if (stopping)
    return false;
  switch (part) {
  case TrayPart::Bluetooth:
    return LaunchTrayUri(L"ms-controlcenter:bluetooth") ||
           LaunchTrayUri(L"ms-actioncenter:controlcenter/bluetooth");
  case TrayPart::Network:
    return LaunchTrayUri(L"ms-availablenetworks:");
  case TrayPart::Battery:
    return LaunchTrayUri(L"ms-settings:powersleep");
  case TrayPart::Quick:
    return LaunchTrayUri(L"ms-controlcenter:") || LaunchTrayUri(L"ms-actioncenter:controlcenter");
  default:
    return false;
  }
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

class SplitTray {
  C::ItemsControl original_{nullptr};
  C::StackPanel panel_{nullptr};
  C::ItemsPanelTemplate singleItem_{nullptr};
  std::shared_ptr<ButtonStrip> strip_ = std::make_shared<ButtonStrip>();
  Journal changes_;
  double slot_ = 32;
  bool vertical_ = false;
  double scale_ = 1.;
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

  // The full-size IconView goes through the same native tap and context
  // menu handlers as the original. Do not bind a second click handler.
  void Native(TrayPart part, PCWSTR name, IInspectable const &model) {
    auto button = Button(part, name);
    button.ItemTemplate(original_.ItemTemplate());
    button.Items().Append(model);
    if (part == TrayPart::Battery || sound::FittedGlyphSize(scale_) == 16.)
      return;
    // Scale the entire native multilayer glyph together. Custom Ethernet
    // and animated volume are siblings outside this native template.
    auto token = button.Loaded([](IInspectable const &sender, auto const &) {
      try {
        auto host = sender.as<X::FrameworkElement>();
        auto glyph = tray::Find(host, [](auto const &e) {
          return Class(e) == L"SystemTray.TextIconContent";
        });
        if (glyph && !stopping) {
          M::ScaleTransform fit;
          fit.ScaleX(FittedGlyphSize(host) / 16.);
          fit.ScaleY(fit.ScaleX());
          glyph.RenderTransformOrigin({.5f, .5f});
          glyph.RenderTransform(fit);
        }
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
    // Anchor to the button instead of the pointer. The native icon's tooltip
    // is inset by 3 DIP from the outer edge of the full-height hit target.
    auto token = button.SizeChanged([tip](auto const &, X::SizeChangedEventArgs const &args) {
      try {
        auto size = args.NewSize();
        bool horizontal = tip.Placement() == P::PlacementMode::Top ||
                          tip.Placement() == P::PlacementMode::Bottom;
        const float inset = horizontal && size.Height > 6 ? 3.f : 0.f;
        tip.PlacementRect(winrt::Windows::Foundation::Rect{
            0, inset, size.Width, size.Height - 2 * inset});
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
    auto token = button.Click([part, weak = std::weak_ptr(strip_)](auto const &, auto const &) {
      try {
        if (auto strip = weak.lock(); strip && !strip->SuppressClick())
          ActivateTrayPart(part);
      } catch (...) {
        Wh_Log(L"Tray shortcut activation: %08X", winrt::to_hresult());
      }
    });
    changes_.undo.push_back([button, token] { button.Click(token); });
    host.Items().Append(button);
  }

public:
  void ReloadOrder() { strip_->Reload(); }
  bool SuppressClick(X::FrameworkElement const &icon) const {
    if (strip_->SuppressClick())
      for (auto e = icon; e; e = Parent(e))
        if (e == strip_->Grid())
          return true;
    return false;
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
    auto items = group.Items();
    auto token = items.VectorChanged([taskbar, changed = changed_](auto const &, auto const &) {
      if (!stopping && !*changed)
        *changed = PostMessageW(taskbar, trayButtonsMessage, 0, 0) != FALSE;
    });
    changes_.undo.push_back([items, token] { items.VectorChanged(token); });
    changes_.Save(group, X::UIElement::VisibilityProperty());
    group.Visibility(X::Visibility::Collapsed);
    return true;
  }

  ~SplitTray() {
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
      if (group) {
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
