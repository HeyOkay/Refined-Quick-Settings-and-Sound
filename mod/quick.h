#pragma once
#include "common.h"
#include "volume-icon.h"
#include "slider-look.h"
#include "exit.h"
#include "quick-volume.h"
#include "media-widget.h"
#include "ddc.h"
#include "row-binding.h"
#include "registry-watch.h"
#include <psapi.h>
#include <cstring>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.Xaml.Automation.Peers.h>
#include <winrt/Windows.UI.Xaml.Automation.Provider.h>
namespace native {
// Keep the native PaginatedGridView in charge of page height, count and offsets.
using SetQuickRows = void(WINAPI *)(void *, int);
using UpdateQuickExtent = void(WINAPI *)(void *);
inline SetQuickRows originalSetQuickRows = nullptr;
inline UpdateQuickExtent updateQuickExtent = nullptr;
inline std::optional<quick_rows::Layout> quickRowsLayout;
inline uintptr_t quickRowsImage = 0;
struct QuickRowsOverride {
  int nativeRows;
  int configuredRows;
};
inline std::mutex quickRowsMutex;
inline std::map<void *, QuickRowsOverride> quickRowsOverrides;
inline bool TrackQuickRows(void *self, int nativeRows, int configuredRows) {
  std::lock_guard lock(quickRowsMutex);
  return quickRowsOverrides.try_emplace(self, QuickRowsOverride{nativeRows, configuredRows}).second;
}
inline void RestoreQuickRows(void *self) {
  int nativeRows;
  {
    std::lock_guard lock(quickRowsMutex);
    auto saved = quickRowsOverrides.extract(self);
    if (!saved)
      return;
    nativeRows = saved.mapped().nativeRows;
  }
  originalSetQuickRows(self, nativeRows);
  updateQuickExtent(self);
}
inline void WINAPI KeepQuickRows(void *self, int rows) {
  int effectiveRows = rows;
  bool overrideRows = false;
  {
    std::lock_guard lock(quickRowsMutex);
    if (auto it = quickRowsOverrides.find(self); it != quickRowsOverrides.end()) {
      it->second.nativeRows = rows;
      overrideRows = !stopping;
      if (overrideRows)
        effectiveRows = it->second.configuredRows;
    }
  }
  originalSetQuickRows(self, effectiveRows);
  if (overrideRows)
    updateQuickExtent(self);
}
inline void HookQuickRows(HMODULE dll) {
  MODULEINFO module{};
  if (!K32GetModuleInformation(GetCurrentProcess(), dll, &module, sizeof(module)))
    return;
  auto base = reinterpret_cast<uintptr_t>(module.lpBaseOfDll);
  auto layout = quick_rows::Resolve(
      {static_cast<const uint8_t*>(module.lpBaseOfDll), module.SizeOfImage}, base);
  if (!layout) {
    Wh_Log(L"Quick Settings row override unavailable for this ControlCenter layout");
    return;
  }
  auto setter = reinterpret_cast<SetQuickRows>(base + layout->setter);
  if (!WindhawkUtils::SetFunctionHook(setter, KeepQuickRows, &originalSetQuickRows)) {
    originalSetQuickRows = nullptr;
    return;
  }
  updateQuickExtent = reinterpret_cast<UpdateQuickExtent>(base + layout->extent);
  quickRowsImage = base;
  quickRowsLayout = layout;
}
// Quick Settings main page (ControlCenter.ControlCenterView). L1Grid holds a
// light Border spanning TogglesGroup + SlidersGroup, then FooterGrid
// (LeftFooter: battery on laptops; RightFooter: the native All settings
// button). Changes:
// - the light Border covers the tiles only; sliders sit in the dark block;
// - Settings text on the left, Display settings and Night light on the right;
// - dark block rows one 38 DIP step apart (StepPx): Settings,
//   [brightness], volume; 32 DIP buttons, 20 DIP side insets, thin sliders;
// - the native battery footer moves into the Settings row;
// - the volume L2 button shows the mixer glyph without the chevron and still
//   runs the native LaunchAdvancedPageCommand;
// - the pager keeps its native place, without arrows, with plain dots.
// Native controls are restored on unload.
class QuickPage {
  X::FrameworkElement view_{nullptr};
  Journal journal_;
  Journal tileShapeJournal_;
  Journal batteryJournal_;
  Journal footerVisibilityJournal_;
  MediaWidgetVisibility mediaWidget_;
  ULONGLONG nextMediaSearch_ = 0;
  std::set<std::pair<void *, int>> batteryDone_;
  winrt::weak_ref<X::FrameworkElement> movedBatteryFooter_;
  bool changingBattery_ = false;
  bool shapingTiles_ = false;
  std::vector<std::function<void()>> revoke_;
  std::set<void *> thinSliders_;
  std::set<std::pair<void *, int>> done_;
  ULONGLONG lastEnsure_ = 0;
  bool dirty_ = true, restoring_ = false, arranging_ = false;
  bool pendingVolume_ = false, pendingBrightness_ = false;
  ULONGLONG openingLayoutUntil_ = 0;
  Journal openingHeight_;
  bool checkedOpeningHeight_ = false;
  int savedQuickHeight_ = 0;
  unsigned layoutRetries_ = 0;
  int pagerTheme_ = -1;
  double fittedGlyphSize_ = 0;
  X::Style normalPip_{nullptr}, selectedPip_{nullptr};
  winrt::weak_ref<X::FrameworkElement> tiledView_;
  C::Grid settingsRow_{nullptr};
  C::StackPanel shortcuts_{nullptr};
  std::vector<sound::QuickShortcut> visibleShortcuts_;
  std::map<sound::QuickShortcut, C::Button> shortcutButtons_;
  C::Button title_{nullptr};
  winrt::weak_ref<C::Button> nativeSettings_;
  HWND host_ = nullptr;
  std::unique_ptr<Ddc> ddc_;
  C::StackPanel header_{nullptr};
  C::Grid brightRow_{nullptr};
  Journal unavailableBrightness_;
  // The Windows and DDC controls stay separate: only the native control moves.
  C::Slider nativeBright_{nullptr};
  winrt::weak_ref<X::FrameworkElement> nativeBrightRow_;
  winrt::weak_ref<C::Panel> nativeBrightParent_;
  Journal nativeBrightnessJournal_;
  std::vector<std::function<void()>> nativeBrightnessRevoke_;
  C::Slider watchedBrightnessTip_{nullptr};
  std::shared_ptr<NativeSliderToolTip> brightnessTip_;
  Journal brightnessTipJournal_;
  std::set<void *> nativeBrightnessSeen_;
  bool placingBrightness_ = false;
  int ddcBrightness_ = -1;
  Ddc::Backend brightnessBackend_ = Ddc::Backend::None;
  int brightnessError_ = 0;
  winrt::weak_ref<X::FrameworkElement> hiddenBrightnessRow_;
  winrt::weak_ref<X::FrameworkElement> missingBrightnessSlider_;
  ULONGLONG missingBrightnessSince_ = 0;
  bool nativeBrightnessAvailable_ = false;
  C::Button night_{nullptr}, display_{nullptr};
  X::FrameworkElement brightnessGlyph_{nullptr};
  C::Slider bright_{nullptr};
  U::AnimatedIcon nightIcon_{nullptr};
  U::IAnimatedIconStatics statics_{nullptr};
  bool reapplying_ = false;
  std::wstring nightState_, nightTip_;
  int nightRegistry_ = -1;
  static constexpr auto nightRegistryPath =
      L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current"
      L"\\default$windows.data.bluelightreduction.bluelightreductionstate\\windows.data."
      L"bluelightreduction.bluelightreductionstate";
  RegistryChangeWatch nightRegistryWatch_{nightRegistryPath};
  U::PipsPager nightPager_{nullptr};
  int nightStartPage_ = 0;
  int nightSearchPage_ = 0;
  ULONGLONG nightSearchAfter_ = 0;
  U::AnimatedVisualPlayer brightPlayer_{nullptr};
  U::IAnimatedVisualSource2 brightSource_{nullptr};
  double brightFrom_ = 0, brightTo_ = 1;
  HMONITOR monitor_ = nullptr, requestedMonitor_ = nullptr;
  unsigned seenRevision_ = 0;
  ULONGLONG lastRead_ = 0, lastUser_ = 0;
  bool sync_ = false, visible_ = false;
  struct CachedBrightness {
    int value;
    Ddc::Backend backend;
  };
  static inline std::map<HMONITOR, CachedBrightness> brightCache;
  template <class R> void Keep(R &&r) {
    auto revoker = std::make_shared<std::decay_t<R>>(std::forward<R>(r));
    revoke_.push_back([revoker] { revoker->revoke(); });
  }
  void Set(X::DependencyObject const &object, X::DependencyProperty const &property,
           IInspectable const &value) {
    journal_.Save(object, property);
    object.SetValue(property, value);
  }
  bool First(IInspectable const &object, int tag) {
    return done_.insert({winrt::get_abi(object), tag}).second;
  }
  SliderLook Look() { return {journal_, revoke_, thinSliders_}; }
  // The volume row's own slider and mute button (QuickVolume).
  std::unique_ptr<QuickVolume> quickVolume_;
  std::shared_ptr<VolumePulse> volumePulse_;
  ModSettings settings_;
  C::Slider quickSlider_{nullptr};
  P::ButtonBase quickMute_{nullptr};
  C::Button quickMixerButton_{nullptr};
  IInspectable originalMixerIcon_{nullptr};
  std::shared_ptr<AnimatedVolume> quickIcon_;
  sound::WheelVolume volumeWheel_;
  int quickGlyph_ = -2;
  bool quickSync_ = false, quickAvailable_ = false;
  ULONGLONG quickUserAt_ = 0;
  // As ApplyMaster on the Sound page: while the slider is being moved (400 ms
  // after the last own step) the echo of our own writes does not move it back.
  void ApplyVolume(float value, bool muted, bool available, bool presenting = false) {
    if (!quickSlider_)
      return;
    quickAvailable_ = available;
    bool dragging = GetTickCount64() - quickUserAt_ < 400;
    if (available && !dragging) {
      quickSync_ = true;
      try {
        quickSlider_.Value(muted ? 0 : std::round(value * 100));
      } catch (...) {
      }
      quickSync_ = false;
    }
    if (quickSlider_.IsEnabled() != available)
      quickSlider_.IsEnabled(available);
    if (dragging) {
      value = float(quickSlider_.Value() / 100);
      muted = value <= 0;
    }
    QuickGlyph(value, muted, presenting);
  }
  void QuickGlyph(float value, bool muted, bool presenting = false) {
    if (quickIcon_) {
      auto host = quickIcon_->Isolated();
      if (quickMute_ && quickMute_.Content() != host) {
        quickMute_.Content(host);
        presenting = true;
      }
      quickIcon_->Update(value, muted, quickAvailable_, view_);
      if (presenting)
        quickIcon_->RestoreFrame();
    } else if (int glyph = sound::VolumeIcon(value, muted); quickMute_ && glyph != quickGlyph_) {
      quickMute_.Content(VolumeGlyph(view_, glyph));
      quickGlyph_ = glyph;
    }
  }
  void RefreshVolume(bool presenting = false) {
    if (!quickSlider_)
      return;
    float value = 0;
    bool muted = false;
    bool ok = quickVolume_ && quickVolume_->Read(value, muted);
    ApplyVolume(value, muted, ok, presenting);
  }
  // The media widget above Quick Settings: the shell hides it a few frames
  // after the Sound command runs, and the panel window's visible area follows
  // the content, so anything above the new top edge is cut. The widget fades in
  // 90 ms while RootContent (media + ControlCenterRegion) keeps its height,
  // then the height is released. A longer fade would need the command to wait.
  static void HoldMedia(X::FrameworkElement const &media, int ms,
                        X::FrameworkElement const &owner) {
    auto content = Parent(media);
    if (!content || content.ActualHeight() < 1)
      return;
    auto local = content.ReadLocalValue(X::FrameworkElement::MinHeightProperty());
    content.MinHeight(content.ActualHeight());
    auto weakContent = winrt::make_weak(content);
    auto restore = [weakContent, local] {
      if (auto c = weakContent.get())
        try {
          if (local == X::DependencyProperty::UnsetValue())
            c.ClearValue(X::FrameworkElement::MinHeightProperty());
          else
            c.SetValue(X::FrameworkElement::MinHeightProperty(), local);
        } catch (...) {
        }
    };
    AfterDelay(ms, restore, owner, restore);
  }
  static X::FrameworkElement FindMedia(X::FrameworkElement const &from) {
    if (!from)
      return nullptr;
    X::FrameworkElement top = from;
    for (auto e = Parent(from); e; e = Parent(e))
      top = e;
    return Named(top, L"MediaTransportControls");
  }
  void HideMediaWidget(bool opening) {
    if (!settings_.hideMediaWidget || mediaWidget_.Attached())
      return;
    auto now = GetTickCount64();
    if (!opening && now < nextMediaSearch_)
      return;
    nextMediaSearch_ = now + 500;
    mediaWidget_.Hide(FindMedia(view_));
  }
  // Brightness -> volume rail and volume rail -> panel edge are one StepPx each
  // at every scale. The native slider items have their own rounding, so the
  // steps are measured after layout and the brightness row height and the
  // grid's bottom margin corrected, at most 4 times per scale.
  C::GridView grid_{nullptr};
  C::Slider volume_{nullptr};
  double rowHeight_ = 39.2, bottomMargin_ = 11.4, alignedScale_ = 0;
  int alignPasses_ = 0;
  void AlignSteps() {
    // Measured only while Quick Settings itself is shown and the view is exactly
    // its height (on the Sound page the view is as tall as Sound). Corrections
    // are limited to +-6 DIP. Cheap exit first: this runs on every layout pass.
    if (alignPasses_ >= 4 && view_ && view_.XamlRoot() &&
        view_.XamlRoot().RasterizationScale() == alignedScale_)
      return;
    if (!grid_ || !volume_ || !view_ || !volume_.IsLoaded() || volume_.ActualHeight() < 1 ||
        !PanelVisible())
      return;
    auto l1 = Named(view_, L"L1Grid");
    if (!l1 || l1.Visibility() != X::Visibility::Visible ||
        std::abs(l1.ActualHeight() - view_.ActualHeight()) > 1)
      return;
    if (auto frame = Named(view_, L"L2Frame");
        frame && frame.Visibility() == X::Visibility::Visible)
      return;
    auto root = view_.XamlRoot();
    if (!root)
      return;
    double s = root.RasterizationScale();
    if (s != alignedScale_) {
      alignedScale_ = s;
      alignPasses_ = 0;
    }
    if (alignPasses_ >= 4)
      return;
    // The pixel row of the drawn 1 DIP rail (SliderLook), not the slider's
    // centre: at 125% the centre falls on half pixels.
    auto centre = [&](X::FrameworkElement const &e) {
      X::FrameworkElement rail = Named(e, L"NativeSoundRail");
      X::FrameworkElement target = rail ? rail : e;
      double y = target.TransformToVisual(view_).TransformPoint({0, 0}).Y;
      if (!rail)
        y += e.ActualHeight() / 2;
      return std::floor(y * s + .5);
    };
    double step = StepPx(s), edge = std::round(view_.ActualHeight() * s), vol = centre(volume_);
    bool changed = false;
    if (std::abs(edge - vol - step) >= 1) {
      bottomMargin_ = std::clamp(bottomMargin_ - (edge - vol - step) / s, 11.4 - 6, 11.4 + 6);
      auto m = grid_.Margin();
      m.Bottom = bottomMargin_;
      grid_.Margin(m);
      changed = true;
    }
    auto brightness = nativeBright_ ? nativeBright_ : bright_;
    if (brightness && brightRow_ && brightRow_.Visibility() == X::Visibility::Visible &&
        brightness.ActualHeight() > 0) {
      double b = centre(brightness);
      if (std::abs(vol - b - step) >= 1) {
        rowHeight_ = std::clamp(rowHeight_ + (step - (vol - b)) / s, 39.2 - 6, 39.2 + 6);
        brightRow_.Height(rowHeight_);
        changed = true;
      }
    }
    alignPasses_ = changed ? alignPasses_ + 1 : 4;
  }
  void OpenSettings() {
    try {
      if (auto b = nativeSettings_.get())
        if (auto command = b.Command()) {
          auto parameter = b.CommandParameter();
          if (!parameter)
            parameter = b.DataContext();
          if (command.CanExecute(parameter)) {
            command.Execute(parameter);
            return;
          }
        }
    } catch (...) {
      Wh_Log(L"QuickSettingsCommandError %08X", winrt::to_hresult());
    }
    ShellExecuteW(nullptr, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
  }
  void SmallButton(C::Control const &button) {
    Set(button, X::FrameworkElement::WidthProperty(), winrt::box_value(32.));
    Set(button, X::FrameworkElement::HeightProperty(), winrt::box_value(32.));
    Set(button, X::FrameworkElement::MinWidthProperty(), winrt::box_value(0.));
    Set(button, X::FrameworkElement::MinHeightProperty(), winrt::box_value(0.));
    Set(button, X::FrameworkElement::MarginProperty(), winrt::box_value(X::Thickness{4, 0, 4, 0}));
    Set(button, X::FrameworkElement::VerticalAlignmentProperty(),
        winrt::box_value(X::VerticalAlignment::Center));
  }
  C::Grid SettingsRow() {
    // 38 DIP steps: 5.6 + 38.4 lands on whole pixels at 125% (7 + 48 px).
    auto row = Grid(L"Auto,*,Auto");
    row.UseLayoutRounding(true);
    row.Height(38.4);
    row.Margin({0, 5.6, 0, 0});
    auto name = sound::Text(L"Settings", L"Настройки", L"Configuración", L"Einstellungen", L"Configurações", L"设置");
    // The hover frame hugs the text.
    title_ = C::Button();
    if (auto style = Resource(view_, L"IconButtonStyle").try_as<X::Style>())
      title_.Style(style);
    title_.Width(NAN);
    title_.Height(32);
    title_.MinWidth(0);
    title_.MinHeight(32);
    title_.Padding({8, 0, 8, 0});
    title_.Margin({-4, 0, 8, 0});
    title_.HorizontalAlignment(X::HorizontalAlignment::Left);
    title_.HorizontalContentAlignment(X::HorizontalAlignment::Left);
    title_.VerticalContentAlignment(X::VerticalAlignment::Center);
    // IconButtonStyle supplies a symbol font: take the text font from a native tile label.
    C::TextBlock text;
    text.Text(name);
    text.FontSize(14);
    text.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
    text.TextTrimming(X::TextTrimming::CharacterEllipsis);
    if (auto label = Named(view_, L"TitleText").try_as<C::TextBlock>())
      text.FontFamily(label.FontFamily());
    else if (auto font = Resource(view_, L"ContentControlThemeFontFamily").try_as<M::FontFamily>())
      text.FontFamily(font);
    title_.Content(text);
    X::Automation::AutomationProperties::SetName(title_, name);
    C::Grid::SetColumn(title_, 0);
    row.Children().Append(title_);
    Keep(title_.Click(winrt::auto_revoke, [this](auto &&, auto &&) { OpenSettings(); }));
    shortcuts_ = C::StackPanel();
    shortcuts_.Orientation(C::Orientation::Horizontal);
    // 9 physical pixels at the 125% design scale, between 32-DIP plates.
    shortcuts_.Spacing(7.2);
    C::Grid::SetColumn(shortcuts_, 2);
    row.Children().Append(shortcuts_);
    display_ = ShortcutButton(sound::QuickShortcut::Display);
    NightButton();
    shortcutButtons_.clear();
    visibleShortcuts_.clear();
    settingsRow_ = row;
    return row;
  }
  U::AnimatedIcon NativeIcon(PCWSTR source) {
    auto factory = NativeAnimatedFactory();
    IInspectable inner{nullptr};
    auto icon = factory.as<U::IAnimatedIconFactory>().CreateInstance(nullptr, inner);
    if (!statics_)
      statics_ = factory.as<U::IAnimatedIconStatics>();
    icon.Source(NativeSource(source));
    icon.Width(16);
    icon.Height(16);
    icon.MirroredWhenRightToLeft(false);
    icon.IsHitTestVisible(false);
    icon.HorizontalAlignment(X::HorizontalAlignment::Center);
    icon.VerticalAlignment(X::VerticalAlignment::Center);
    return icon;
  }
  void FitShortcutGlyphs() {
    double size = FittedGlyphSize(view_);
    if (fittedGlyphSize_ == size)
      return;
    fittedGlyphSize_ = size;
    auto fit = [size](C::Button const &button) {
      if (button)
        if (auto icon = button.Content().try_as<C::FontIcon>()) {
          icon.FontSize(size);
          icon.Width(size);
          icon.Height(size);
        }
    };
    fit(display_);
    for (auto const &[action, button] : shortcutButtons_)
      fit(button);
  }
  // Same 32 DIP hover plate as the mute and Sound buttons.
  C::Button IconButton(std::wstring const &name) {
    C::Button b;
    if (auto style = Resource(view_, L"IconButtonStyle").try_as<X::Style>())
      b.Style(style);
    b.Width(32);
    b.Height(32);
    b.MinWidth(0);
    b.MinHeight(0);
    b.Padding({0, 0, 0, 0});
    b.HorizontalAlignment(X::HorizontalAlignment::Center);
    b.VerticalAlignment(X::VerticalAlignment::Center);
    X::Automation::AutomationProperties::SetName(b, name);
    C::ToolTipService::SetToolTip(b, winrt::box_value(name));
    return b;
  }
  C::Button ShortcutButton(sound::QuickShortcut action, double iconSize = 0) {
    using S = sound::QuickShortcut;
    PCWSTR name = nullptr, uri = nullptr;
    wchar_t glyph = 0;
    switch (action) {
    case S::Display:
      name = sound::Text(L"Display settings", L"Параметры дисплея", L"Configuración de pantalla",
                         L"Anzeigeeinstellungen", L"Configurações de exibição", L"显示设置");
      uri = L"ms-settings:display";
      glyph = 0xe7f4;
      break;
    case S::Network:
      name = sound::Text(L"Network & internet", L"Сеть и Интернет", L"Red e Internet",
                         L"Netzwerk und Internet", L"Rede e Internet", L"网络和 Internet");
      uri = L"ms-settings:network-status";
      glyph = 0xe968;
      break;
    case S::Bluetooth:
      name = sound::Text(L"Bluetooth & devices", L"Bluetooth и устройства", L"Bluetooth y dispositivos",
                         L"Bluetooth und Geräte", L"Bluetooth e dispositivos", L"蓝牙和设备");
      uri = L"ms-settings:bluetooth";
      glyph = 0xe702;
      break;
    case S::Apps:
      name = sound::Text(L"Installed apps", L"Установленные приложения", L"Aplicaciones instaladas",
                         L"Installierte Apps", L"Aplicativos instalados", L"已安装的应用");
      uri = L"ms-settings:appsfeatures";
      glyph = 0xe71d;
      break;
    case S::Notifications:
      name = sound::Text(L"Notifications", L"Уведомления", L"Notificaciones",
                         L"Benachrichtigungen", L"Notificações", L"通知");
      uri = L"ms-settings:notifications";
      glyph = 0xea8f;
      break;
    case S::Graphics:
      name = sound::Text(L"Graphics", L"Графика", L"Gráficos", L"Grafik",
                         L"Elementos gráficos", L"图形");
      uri = L"ms-settings:display-advancedgraphics";
      glyph = 0xe950; // Component
      break;
    case S::NetworkSettings:
      name = sound::Text(L"Advanced network settings", L"Сетевые параметры",
                         L"Configuración de red avanzada", L"Erweiterte Netzwerkeinstellungen",
                         L"Configurações avançadas de rede", L"高级网络设置");
      uri = L"ms-settings:network-advancedsettings";
      glyph = 0xe839;
      break;
    case S::Power:
      name = sound::Text(L"Power", L"Питание", L"Energía", L"Strom",
                         L"Energia", L"电源");
      uri = L"ms-settings:powersleep";
      glyph = 0xe7e8;
      break;
    case S::Update:
      name = sound::Text(L"Windows Update", L"Центр обновления", L"Windows Update",
                         L"Windows Update", L"Windows Update", L"Windows 更新");
      uri = L"ms-settings:windowsupdate";
      glyph = 0xe777;
      break;
    default:
      return nullptr;
    }
    auto button = IconButton(name);
    button.Margin({4, 0, 4, 0});
    button.Content(SymbolGlyph(view_, glyph, iconSize > 0 ? iconSize : FittedGlyphSize(view_)));
    Keep(button.Click(winrt::auto_revoke, [uri](auto &&, auto &&) {
      ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
    }));
    return button;
  }
  void NightButton() {
    night_ = IconButton(sound::Text(L"Night light", L"Ночной свет", L"Luz nocturna", L"Nachtmodus", L"Luz noturna", L"夜间模式"));
    night_.Margin({4, 0, 4, 0});
    try {
      nightIcon_ = NativeIcon(L"ControlCenter.QA_Nightlight");
      night_.Content(nightIcon_);
    } catch (...) {
      Wh_Log(L"QuickNightIconError %08X", winrt::to_hresult());
      night_.Content(SymbolGlyph(view_, 0xe708));
    }
    // Status only: QA_Nightlight's PointerOver/Pressed frames show the other
    // status, so the icon stays on NormalOn/NormalOff; the button's own hover
    // plate shows the pointer. The button template still writes
    // PointerOver/Normal into the icon through its parents (as with QA_Volume,
    // see AnimatedVolume::Reapply), so a foreign state is replaced at once.
    if (nightIcon_ && statics_) {
      auto icon = nightIcon_;
      auto statics = statics_;
      auto token = nightIcon_.RegisterPropertyChangedCallback(
          statics.StateProperty(),
          [this](X::DependencyObject const &, X::DependencyProperty const &) {
            if (reapplying_ || nightState_.empty())
              return;
            try {
              auto now = std::wstring(statics_.GetState(nightIcon_));
              if (now == nightState_)
                return;
              reapplying_ = true;
              statics_.SetState(nightIcon_, nightState_);
              reapplying_ = false;
            } catch (...) {
              reapplying_ = false;
            }
          });
      revoke_.push_back([icon, statics, token] {
        icon.UnregisterPropertyChangedCallback(statics.StateProperty(), token);
      });
      // Every opening reloads the icon and its player can start on the default
      // frame while State keeps its value (no change, no callback): jump to the
      // current status ("" first, so no Off->On transition plays).
      Keep(nightIcon_.Loaded(winrt::auto_revoke, [this](auto &&, auto &&) {
        if (nightState_.empty() || !statics_ || !nightIcon_)
          return;
        reapplying_ = true;
        try {
          statics_.SetState(nightIcon_, L"");
          statics_.SetState(nightIcon_, nightState_);
        } catch (...) {
        }
        reapplying_ = false;
      }));
    }
    Keep(night_.Click(winrt::auto_revoke, [this](auto &&, auto &&) { ToggleNight(); }));
    nightRegistry_ = RegistryNight();
    NightState();
  }
  C::Grid BrightnessRow() {
    auto row = Grid(L"40,*,40");
    row.Height(39.2);
    row.Visibility(X::Visibility::Collapsed);
    try {
      BrightnessIcon();
      brightnessGlyph_ = brightPlayer_;
    } catch (...) {
      Wh_Log(L"QuickBrightnessPlayerError %08X", winrt::to_hresult());
      brightnessGlyph_ = SymbolGlyph(view_, 0xe706);
    }
    row.Children().Append(brightnessGlyph_);
    bright_ = C::Slider();
    if (auto style = Resource(view_, L"HeaderIconSliderStyle").try_as<X::Style>())
      bright_.Style(style);
    bright_.MinWidth(0);
    bright_.Minimum(0);
    bright_.Maximum(100);
    bright_.StepFrequency(1);
    bright_.SmallChange(2);
    bright_.LargeChange(10);
    // Use the system thumb tooltip, as on native Windows sliders.
    X::Automation::AutomationProperties::SetName(bright_, sound::Text(L"Brightness", L"Яркость", L"Brillo", L"Helligkeit", L"Brilho", L"亮度"));
    C::Grid::SetColumn(bright_, 1);
    row.Children().Append(bright_);
    revoke_.push_back([tip = UseNativeSliderToolTip(bright_, journal_)] { tip->Stop(); });
    Keep(bright_.ValueChanged(winrt::auto_revoke, [this](auto &&, auto const &args) {
      if (sync_ || !ddc_)
        return;
      int value = int(std::lround(args.NewValue()));
      lastUser_ = GetTickCount64();
      brightCache[monitor_] = {value, brightnessBackend_};
      ddc_->Write(monitor_, value, brightnessBackend_);
      ShowBrightness(value);
    }));
    Keep(bright_.PointerWheelChanged(
        winrt::auto_revoke, [this](auto &&, X::Input::PointerRoutedEventArgs const &args) {
          try {
            if (args.Handled())
              return;
            auto point = args.GetCurrentPoint(bright_);
            if (point.Properties().IsHorizontalMouseWheel())
              return;
            double delta = point.Properties().MouseWheelDelta() / 120.;
            if (!delta)
              return;
            bright_.Value(std::clamp(bright_.Value() + delta * bright_.SmallChange(),
                                     bright_.Minimum(), bright_.Maximum()));
            args.Handled(true);
          } catch (...) {
          }
        }));
    brightRow_ = row;
    return row;
  }
  // QA_Brightness has two markers, Brightness_at_0 and Brightness_at_100: the
  // icon is drawn for a level between them (the native slider's player). An
  // AnimatedVisualPlayer shows it at the slider's level; AnimatedIcon could only
  // snap to the two ends.
  void BrightnessIcon() {
    auto source = NativeSource(L"ControlCenter.QA_Brightness");
    brightSource_ = source;
    if (auto markers = source.Markers()) {
      if (markers.HasKey(L"Brightness_at_0"))
        brightFrom_ = markers.Lookup(L"Brightness_at_0");
      if (markers.HasKey(L"Brightness_at_100"))
        brightTo_ = markers.Lookup(L"Brightness_at_100");
    }
    winrt::Windows::Foundation::IActivationFactory factory{nullptr};
    try {
      factory = winrt::get_activation_factory<U::AnimatedVisualPlayer>();
    } catch (...) {
      auto mux = GetModuleHandleW(L"Microsoft.UI.Xaml.dll");
      if (!mux)
        throw;
      factory = NativeFactory(L"Microsoft.UI.Xaml.Controls.AnimatedVisualPlayer", mux);
    }
    // Composable class: IActivationFactory::ActivateInstance returns E_NOTIMPL.
    IInspectable inner{nullptr};
    brightPlayer_ = factory.as<U::IAnimatedVisualPlayerFactory>().CreateInstance(nullptr, inner);
    brightPlayer_.AutoPlay(false);
    brightPlayer_.Source(source.as<U::IAnimatedVisualSource>());
    brightPlayer_.Width(16);
    brightPlayer_.Height(16);
    brightPlayer_.IsHitTestVisible(false);
    brightPlayer_.HorizontalAlignment(X::HorizontalAlignment::Center);
    brightPlayer_.VerticalAlignment(X::VerticalAlignment::Center);
  }
  void ShowBrightness(int value) {
    if (!brightPlayer_)
      return;
    try {
      if (brightSource_) {
        bool light = view_.ActualTheme() == X::ElementTheme::Light;
        brightSource_.SetColorProperty(L"Foreground",
                                       light ? winrt::Windows::UI::Color{0xE4, 0, 0, 0}
                                             : winrt::Windows::UI::Color{0xFF, 0xFF, 0xFF, 0xFF});
      }
      brightPlayer_.SetProgress(brightFrom_ +
                                (brightTo_ - brightFrom_) * std::clamp(value, 0, 100) / 100.);
    } catch (...) {
    }
  }
  // Night light status, read (never written) from the shell's CloudStore state
  // (byte 18: 0x15 on, 0x13 off).
  int RegistryNight() {
    if (!nightRegistryWatch_.Changed())
      return nightRegistry_;
    BYTE data[256];
    DWORD size = sizeof(data);
    if (RegGetValueW(HKEY_CURRENT_USER, nightRegistryPath, L"Data", RRF_RT_REG_BINARY, nullptr, data, &size) !=
            ERROR_SUCCESS ||
        size < 19)
      return -1;
    return data[18] == 0x15 ? 1 : data[18] == 0x13 ? 0 : -1;
  }
  bool NightOn() { return nightRegistry_ == 1; }
  void NightState() {
    if (!night_)
      return;
    bool on = NightOn();
    auto state = std::wstring(on ? L"NormalOn" : L"NormalOff");
    if (nightIcon_ && statics_ && state != nightState_) {
      nightState_ = state;
      reapplying_ = true;
      try {
        statics_.SetState(nightIcon_, state);
      } catch (...) {
      }
      reapplying_ = false;
    }
    std::wstring name = nightRegistry_ < 0 ? sound::Text(L"Night light", L"Ночной свет", L"Luz nocturna", L"Nachtmodus", L"Luz noturna", L"夜间模式")
                    : on ? sound::Text(L"Night light: on", L"Ночной свет включен", L"Luz nocturna activada", L"Nachtmodus ein", L"Luz noturna ativada", L"夜间模式已打开")
                         : sound::Text(L"Night light: off", L"Ночной свет выключен", L"Luz nocturna desactivada", L"Nachtmodus aus", L"Luz noturna desativada", L"夜间模式已关闭");
    if (name != nightTip_) {
      nightTip_ = name;
      C::ToolTipService::SetToolTip(night_, winrt::box_value(name));
      X::Automation::AutomationProperties::SetName(night_, name);
    }
  }
  void PollNight() {
    int night = RegistryNight();
    if (night != nightRegistry_) {
      nightRegistry_ = night;
      NightState();
    }
  }
  static void *Identity(IInspectable const &o) {
    return o ? winrt::get_abi(o.as<winrt::Windows::Foundation::IUnknown>()) : nullptr;
  }
  // Tile containers are recycled as the pager changes pages.
  X::FrameworkElement NightTileNow() {
    void *mine = nightIcon_ ? Identity(nightIcon_) : nullptr;
    X::FrameworkElement found{nullptr};
    std::function<void(X::DependencyObject const &)> walk = [&](X::DependencyObject const &o) {
      if (found)
        return;
      if (auto a = o.try_as<U::AnimatedIcon>())
        if (Identity(a) != mine && Class(a.Source()) == L"ControlCenter.QA_Nightlight") {
          found = a.as<X::FrameworkElement>();
          return;
        }
      for (int i = 0; i < M::VisualTreeHelper::GetChildrenCount(o); i++)
        walk(M::VisualTreeHelper::GetChild(o, i));
    };
    walk(view_);
    if (!found)
      return nullptr;
    for (auto p = Parent(found); p && p != view_; p = Parent(p)) {
      // PaginatedToggleButton is a shell Control, not necessarily a XAML
      // ToggleButton. Its own automation peer implements Toggle/Invoke.
      if (Class(p) == L"ControlCenter.PaginatedToggleButton") {
        auto control = p.try_as<C::Control>();
        return control && control.IsEnabled() ? p : nullptr;
      }
      if (auto toggle = p.try_as<P::ToggleButton>())
        return toggle.IsEnabled() ? p : nullptr;
    }
    return nullptr;
  }
  bool ToggleNightTile() {
    try {
      if (auto tile = NightTileNow())
        if (auto peer =
                X::Automation::Peers::FrameworkElementAutomationPeer::CreatePeerForElement(tile)) {
          if (auto toggle = peer.GetPattern(X::Automation::Peers::PatternInterface::Toggle)
                                .try_as<X::Automation::Provider::IToggleProvider>()) {
            toggle.Toggle();
            return true;
          }
          if (auto invoke = peer.GetPattern(X::Automation::Peers::PatternInterface::Invoke)
                                .try_as<X::Automation::Provider::IInvokeProvider>()) {
            invoke.Invoke();
            return true;
          }
        }
    } catch (...) {
      Wh_Log(L"QuickNightToggleError %08X", winrt::to_hresult());
    }
    return false;
  }
  static void OpenNightSettings() {
    ShellExecuteW(nullptr, L"open", L"ms-settings:nightlight", nullptr, nullptr, SW_SHOWNORMAL);
  }
  void FinishNightSearch() {
    auto pager = std::exchange(nightPager_, nullptr);
    if (pager && pager.SelectedPageIndex() == nightSearchPage_)
      pager.SelectedPageIndex(nightStartPage_);
  }
  void NextNightPage() {
    nightSearchPage_ = (nightSearchPage_ + 1) % nightPager_.NumberOfPages();
    nightPager_.SelectedPageIndex(nightSearchPage_);
    // Let the shell realize the next page before looking for its tile.
    nightSearchAfter_ = GetTickCount64() + 200;
  }
  void ToggleNight() {
    if (nightPager_ || ToggleNightTile())
      return;
    try {
      auto pager = Named(view_, L"QuickActionsPager").try_as<U::PipsPager>();
      if (pager && pager.NumberOfPages() > 1 && pager.SelectedPageIndex() >= 0) {
        nightStartPage_ = nightSearchPage_ = pager.SelectedPageIndex();
        nightPager_ = pager;
        NextNightPage();
        return;
      }
    } catch (...) {
      nightPager_ = nullptr;
      Wh_Log(L"QuickNightPagerError %08X", winrt::to_hresult());
    }
    OpenNightSettings();
  }
  void ContinueNightSearch() {
    if (!nightPager_)
      return;
    if (!visible_ || nightPager_.SelectedPageIndex() != nightSearchPage_) {
      FinishNightSearch();
      return;
    }
    if (GetTickCount64() < nightSearchAfter_)
      return;
    if (ToggleNightTile()) {
      FinishNightSearch();
      return;
    }
    int pages = nightPager_.NumberOfPages();
    if (pages > 1 && (nightSearchPage_ + 1) % pages != nightStartPage_) {
      NextNightPage();
      return;
    }
    FinishNightSearch();
    OpenNightSettings();
  }
  X::FrameworkElement NativeBrightnessRow(X::FrameworkElement const &group) {
    auto icon = Named(group, L"BrightnessPlayer");
    if (!icon)
      return nullptr;
    for (auto parent = Parent(icon); parent && parent != group; parent = Parent(parent))
      if (parent.try_as<C::GridViewItem>())
        return parent;
    return nullptr;
  }
  C::Slider NativeBrightnessSlider(X::FrameworkElement const &row) {
    auto current = Find(row, [](auto const &element) {
      return !!element.template try_as<C::Slider>();
    }).try_as<C::Slider>();
    if (current)
      return current;
    return row && row == nativeBrightRow_.get() ? nativeBright_ : nullptr;
  }
  bool NativeBrightnessUsable(X::FrameworkElement const &row, C::Slider const &slider) {
    if (!row || !slider || !slider.IsEnabled() || slider.Maximum() <= slider.Minimum() ||
        slider.Visibility() != X::Visibility::Visible)
      return false;
    // The source branch decides availability. Hiding L1 while showing Sound
    // must not detach/rebind the control; neither may our zero-height wrapper.
    auto parent = slider == nativeBright_ ? nativeBrightParent_.get() : Parent(slider);
    for (auto element = parent; element; element = Parent(element)) {
      if (element.Visibility() != X::Visibility::Visible)
        return false;
      if (auto control = element.try_as<C::Control>(); control && !control.IsEnabled())
        return false;
      if (element == row)
        return true;
    }
    return false;
  }
  void WatchNativeBrightnessTip(C::Slider const &slider) {
    if (watchedBrightnessTip_ == slider)
      return;
    brightnessTip_.reset();
    brightnessTipJournal_.Restore();
    watchedBrightnessTip_ = slider;
    if (slider)
      brightnessTip_ = UseNativeSliderToolTip(slider, brightnessTipJournal_);
  }
  void RestoreNativeBrightness() {
    for (auto &revoke : nativeBrightnessRevoke_)
      try {
        revoke();
      } catch (...) {
        Wh_Log(L"Native brightness handler cleanup: %08X", winrt::to_hresult());
      }
    nativeBrightnessRevoke_.clear();
    nativeBrightnessJournal_.Restore();
    nativeBrightnessSeen_.clear();
    nativeBright_ = nullptr;
    nativeBrightRow_ = nullptr;
    nativeBrightParent_ = nullptr;
    alignPasses_ = 0;
  }
  bool MoveNativeBrightness(X::FrameworkElement const &row, C::Slider const &slider) {
    if (nativeBright_ == slider && nativeBrightRow_.get() == row && Parent(slider) == brightRow_)
      return true;
    RestoreNativeBrightness();
    auto parent = Parent(slider).try_as<C::Panel>();
    uint32_t index = 0;
    if (!brightRow_ || !parent || parent.IsItemsHost() ||
        !parent.Children().IndexOf(slider, index))
      return false;
    auto binding = slider.GetBindingExpression(P::RangeBase::ValueProperty());
    auto model = VolumeModel(slider);
    try {
      auto set = [&](auto const &property, auto const &value) {
        nativeBrightnessJournal_.Save(slider, property);
        slider.SetValue(property, winrt::box_value(value));
      };
      // Keep inherited DataContext live, including future replacements in the
      // source template. Value/Min/Max/IsEnabled bindings and handlers stay native.
      if (slider.ReadLocalValue(X::FrameworkElement::DataContextProperty()) ==
          X::DependencyProperty::UnsetValue()) {
        nativeBrightnessJournal_.Save(slider, X::FrameworkElement::DataContextProperty());
        D::Binding context;
        context.Source(parent);
        context.Path(X::PropertyPath(L"DataContext"));
        context.Mode(D::BindingMode::OneWay);
        slider.SetBinding(X::FrameworkElement::DataContextProperty(), context);
      }
      set(C::Grid::ColumnProperty(), 1);
      set(C::Grid::RowProperty(), 0);
      set(C::Grid::ColumnSpanProperty(), 1);
      set(C::Grid::RowSpanProperty(), 1);
      set(X::FrameworkElement::WidthProperty(), static_cast<double>(NAN));
      set(X::FrameworkElement::MinWidthProperty(), 0.);
      set(X::FrameworkElement::MaxWidthProperty(), static_cast<double>(INFINITY));
      set(X::FrameworkElement::MarginProperty(), X::Thickness{});
      set(X::FrameworkElement::HorizontalAlignmentProperty(), X::HorizontalAlignment::Stretch);
      auto source = winrt::make_weak(parent);
      auto destination = winrt::make_weak(brightRow_);
      nativeBrightnessJournal_.undo.push_back([source, destination, slider, index] {
        if (auto dest = destination.get()) {
          uint32_t current;
          if (dest.Children().IndexOf(slider, current))
            dest.Children().RemoveAt(current);
        }
        // Do not take the control back if Windows has already reparented it.
        if (auto original = source.get(); original && !Parent(slider)) {
          uint32_t current;
          if (!original.Children().IndexOf(slider, current))
            original.Children().InsertAt(std::min(index, original.Children().Size()), slider);
        }
      });
      nativeBright_ = slider;
      nativeBrightRow_ = winrt::make_weak(row);
      nativeBrightParent_ = source;
      parent.Children().RemoveAt(index);
      brightRow_.Children().Append(slider);
      // An unexpected ElementName/RelativeSource binding must fall back to the
      // untouched Windows row rather than silently control a different model.
      if (slider.GetBindingExpression(P::RangeBase::ValueProperty()) != binding ||
          VolumeModel(slider) != model)
        throw winrt::hresult_error(E_FAIL, L"Native brightness binding source changed");
      Wh_Log(L"Native brightness slider moved into the custom row; binding preserved");
      return true;
    } catch (...) {
      Wh_Log(L"Native brightness move: %08X", winrt::to_hresult());
      RestoreNativeBrightness();
      return false;
    }
  }
  void HideUnavailableBrightness(X::FrameworkElement const &row, bool hide) {
    auto hidden = hiddenBrightnessRow_.get();
    if (hidden && row == hidden && hide)
      return;
    unavailableBrightness_.Restore();
    hiddenBrightnessRow_ = nullptr;
    if (!hide)
      return;
    // Keep the native visibility binding and slider state live so a monitor
    // change can bring the native row back while Quick Settings is open.
    unavailableBrightness_.Save(row, X::FrameworkElement::MinHeightProperty());
    unavailableBrightness_.Save(row, X::FrameworkElement::MaxHeightProperty());
    unavailableBrightness_.Save(row, X::UIElement::IsHitTestVisibleProperty());
    unavailableBrightness_.Save(row, X::FrameworkElement::MarginProperty());
    unavailableBrightness_.Save(row, X::UIElement::OpacityProperty());
    hiddenBrightnessRow_ = winrt::make_weak(row);
    row.MinHeight(0);
    row.MaxHeight(0);
    row.Margin({0, 0, 0, 0});
    row.Opacity(0);
    row.IsHitTestVisible(false);
  }
  bool BrightnessTemplateMissing(X::FrameworkElement const &row, C::Slider const &slider) {
    if (!row || slider || row.Visibility() != X::Visibility::Visible) {
      missingBrightnessSlider_ = nullptr;
      return false;
    }
    if (hiddenBrightnessRow_.get() == row)
      return true;
    if (!PanelVisible()) {
      missingBrightnessSlider_ = nullptr;
      return false;
    }
    // The shell can load the icon before the slider. Leave this row alone for
    // one layout interval, then hide it unless the real control has arrived.
    auto now = GetTickCount64();
    if (missingBrightnessSlider_.get() != row) {
      missingBrightnessSlider_ = winrt::make_weak(row);
      missingBrightnessSince_ = now;
    }
    return now - missingBrightnessSince_ >= 250;
  }
  void PlaceDisplayActions(X::FrameworkElement const &group, bool opening) {
    if (!settingsRow_ || !night_ || !display_ || std::exchange(placingBrightness_, true))
      return;
    struct Reset {
      bool &flag;
      ~Reset() { flag = false; }
    } reset{placingBrightness_};
    auto nativeRow = NativeBrightnessRow(group);
    if (!settings_.brightnessEnabled && nativeRow && First(nativeRow, 76))
      Set(nativeRow, X::UIElement::VisibilityProperty(), winrt::box_value(X::Visibility::Collapsed));
    auto nativeSlider = NativeBrightnessSlider(nativeRow);
    WatchNativeBrightnessTip(nativeSlider);
    bool nativeVisible = settings_.brightnessEnabled && NativeBrightnessUsable(nativeRow, nativeSlider);
    // Resolve the cache and any completed monitor read before deciding which
    // row owns the buttons. Never lay them out in both rows on the first pass.
    Brightness(opening, nativeVisible);
    if (nativeBright_ && (!nativeVisible || nativeBright_ != nativeSlider ||
                         nativeBrightRow_.get() != nativeRow))
      RestoreNativeBrightness();
    bool moved = nativeVisible && MoveNativeBrightness(nativeRow, nativeSlider);
    bool missingSlider = settings_.brightnessEnabled &&
                         BrightnessTemplateMissing(nativeRow, nativeSlider);
    HideUnavailableBrightness(nativeRow, settings_.brightnessEnabled && nativeRow &&
                                            nativeRow.Visibility() == X::Visibility::Visible &&
                                            (moved || (!nativeVisible && (nativeSlider || missingSlider))));
    bool show = settings_.brightnessEnabled && (moved || (!nativeVisible && ddcBrightness_ >= 0));
    if (brightRow_) {
      auto visibility = show ? X::Visibility::Visible : X::Visibility::Collapsed;
      if (brightRow_.Visibility() != visibility) {
        brightRow_.Visibility(visibility);
        alignPasses_ = 0;
      }
      bright_.Visibility(moved ? X::Visibility::Collapsed : X::Visibility::Visible);
      // DDC can finish between two layout passes. Style the row as soon as
      // it becomes visible, including the native control on a laptop.
      pendingBrightness_ = show && !StyleBrightness();
    }
    // A native row kept in place can already provide its own Display button.
    bool nativeDisplay = !moved && nativeVisible && Find(nativeRow, [](auto const &e) {
      auto button = e.template try_as<C::Button>();
      return button && button.Visibility() == X::Visibility::Visible &&
             String(button.CommandParameter()) == L"ms-settings:display";
    });
    auto shortcuts = sound::QuickShortcuts(settings_.quickShortcuts, show || nativeDisplay);
    bool changed = shortcuts != visibleShortcuts_;
    if (changed) {
      shortcuts_.Children().Clear();
      shortcuts_.Margin(shortcuts.empty() ? X::Thickness{} : X::Thickness{4, 0, 4, 0});
    }
    if (brightRow_) {
      auto place = [&](C::Button const &button, int column) {
        uint32_t index = 0;
        bool attached = brightRow_.Children().IndexOf(button, index);
        if (show && !attached) {
          button.Margin({4, 0, 4, 0});
          C::Grid::SetColumn(button, column);
          brightRow_.Children().Append(button);
        } else if (!show && attached) {
          brightRow_.Children().RemoveAt(index);
        }
      };
      place(display_, 2);
      place(night_, 0);
    }
    if (changed) {
      for (auto action : shortcuts) {
        auto it = shortcutButtons_.find(action);
        if (it == shortcutButtons_.end())
          it = shortcutButtons_.emplace(action, ShortcutButton(action)).first;
        if (it->second) {
          it->second.Margin({0, 0, 0, 0});
          shortcuts_.Children().Append(it->second);
        }
      }
      visibleShortcuts_ = std::move(shortcuts);
    }
    if (brightnessGlyph_)
      brightnessGlyph_.Visibility(show ? X::Visibility::Collapsed : X::Visibility::Visible);
  }
  void BrightnessName() {
    if (!bright_)
      return;
    auto name = brightnessBackend_ == Ddc::Backend::HdrSdrWhiteLevel
                    ? sound::Text(L"SDR content brightness (HDR)", L"Яркость SDR-содержимого (HDR)",
                                  L"Brillo del contenido SDR (HDR)", L"SDR-Inhaltshelligkeit (HDR)",
                                  L"Brilho do conteúdo SDR (HDR)", L"SDR 内容亮度（HDR）")
                    : sound::Text(L"Brightness", L"Яркость", L"Brillo", L"Helligkeit", L"Brilho", L"亮度");
    if (X::Automation::AutomationProperties::GetName(bright_) != name)
      X::Automation::AutomationProperties::SetName(bright_, name);
  }
  bool PanelVisible() { return WindowShown(host_); }
  void ApplyBright(int value, bool nativeAvailable) {
    ddcBrightness_ = value;
    if (!bright_)
      return;
    if (value >= 0 && std::lround(bright_.Value()) != value) {
      sync_ = true;
      bright_.Value(value);
      sync_ = false;
    }
    if (value >= 0 && !nativeAvailable)
      ShowBrightness(value);
  }
  // Panel monitor: cached value at once, a DDC/CI read on opening and every 3 s
  // while open (not while the user is changing it).
  void Brightness(bool opening, bool nativeAvailable) {
    if (!brightRow_ || !settings_.brightnessEnabled)
      return;
    auto now = GetTickCount64();
    auto monitor = MonitorFromWindow(host_, MONITOR_DEFAULTTONEAREST);
    bool availabilityChanged = nativeBrightnessAvailable_ != nativeAvailable;
    nativeBrightnessAvailable_ = nativeAvailable;
    if (monitor != monitor_ || availabilityChanged) {
      monitor_ = monitor;
      if (monitor != requestedMonitor_ || availabilityChanged)
        lastRead_ = 0;
      auto cached = brightCache.find(monitor);
      brightnessBackend_ = cached != brightCache.end() ? cached->second.backend : Ddc::Backend::None;
      BrightnessName();
      ApplyBright(cached != brightCache.end() ? cached->second.value : -1, nativeAvailable);
    }
    if (!ddc_)
      return;
    if (!nativeAvailable && (!lastRead_ || now - lastRead_ > (opening ? 250 : 3000)) &&
        now - lastUser_ > 1500 &&
        (opening || visible_)) {
      lastRead_ = now;
      requestedMonitor_ = monitor_;
      ddc_->Read(monitor_);
    }
    auto r = ddc_->Latest();
    if (r.revision != seenRevision_) {
      seenRevision_ = r.revision;
      if (r.monitor == monitor_) {
        bool modeChanged = brightnessBackend_ != r.backend;
        brightnessBackend_ = r.backend;
        BrightnessName();
        int value = r.supported ? r.value : -1;
        brightCache[monitor_] = {value, r.backend};
        if (r.error && r.error != brightnessError_)
          Wh_Log(L"Monitor brightness backend %d: error %d", int(r.backend), r.error);
        brightnessError_ = r.error;
        if (now - lastUser_ > 1500 || !r.supported || r.error || modeChanged)
          ApplyBright(value, nativeAvailable);
      }
    }
  }

  double BatteryTrailingMargin() const {
    // Native plate inset (2) + this margin (1.2) + shortcut inset (4)
    // gives a 7.2-DIP gap: 9 physical pixels at 125%.
    return visibleShortcuts_.empty() ? 6. : 1.2;
  }
  bool BatteryFirst(IInspectable const &object, int tag) {
    return batteryDone_.insert({winrt::get_abi(object), tag}).second;
  }
  void BatterySet(X::DependencyObject const &object, X::DependencyProperty const &property,
                  IInspectable const &value) {
    batteryJournal_.Save(object, property);
    object.SetValue(property, value);
  }
  bool BatteryFooterOnly(X::FrameworkElement const &left) {
    bool battery = false, foreign = false;
    Find(left, [&](auto const &element) {
      auto button = element.template try_as<P::ButtonBase>();
      if (!button || element.Visibility() == X::Visibility::Collapsed)
        return false;
      auto id = String(ModelValue(button.DataContext(), L"Id"));
      auto command = String(button.CommandParameter());
      bool batteryIcon = bool(Find(button, [](auto const &part) {
        auto icon = part.template try_as<U::AnimatedIcon>();
        return icon && Class(icon.Source()) == L"ControlCenter.QA_PowerBattery";
      }));
      if (sound::BatteryFooterAction(id, command, batteryIcon))
        battery = true;
      else
        foreign = true;
      return false;
    });
    return battery && !foreign;
  }
  void RestoreBatteryFooter() {
    if (changingBattery_)
      return;
    changingBattery_ = true;
    movedBatteryFooter_ = {};
    batteryJournal_.Restore();
    batteryDone_.clear();
    changingBattery_ = false;
  }
  void WatchBatteryFooter(X::FrameworkElement const &left) {
    auto validate = [this] {
      if (restoring_ || changingBattery_)
        return;
      if (auto moved = movedBatteryFooter_.get(); moved && !BatteryFooterOnly(moved)) {
        RestoreBatteryFooter();
        dirty_ = true;
      }
    };
    Find(left, [&](auto const &element) {
      auto token = element.RegisterPropertyChangedCallback(
          X::FrameworkElement::DataContextProperty(), [validate](auto &&, auto &&) { validate(); });
      batteryJournal_.undo.push_back([element, token] {
        element.UnregisterPropertyChangedCallback(X::FrameworkElement::DataContextProperty(), token);
      });
      if (auto items = element.template try_as<C::ItemsControl>()) {
        auto collection = items.Items();
        auto changed = collection.VectorChanged([validate](auto &&, auto &&) { validate(); });
        batteryJournal_.undo.push_back([collection, changed] { collection.VectorChanged(changed); });
      }
      return false;
    });
  }
  // Move the shell's actual footer ItemsControl, not a copy of its battery icon.
  // Keep its item templates, commands, bindings and future collection changes.
  bool MoveBatteryFooter(X::FrameworkElement const &left, X::FrameworkElement const &footer) {
    if (!left || !settingsRow_ || !BatteryFooterOnly(left)) {
      if (settingsRow_ && First(view_, 72))
        Wh_Log(L"Quick battery: LeftFooter was not found");
      return false;
    }
    // A template root can be owned by a ContentPresenter rather than directly
    // by a Panel. Move its enclosing slot; never remove generated ItemsPanel
    // children, whose collection is controlled by the ItemsControl.
    for (auto node = left; node; node = Parent(node))
      if (node == settingsRow_)
        return true;
    auto moving = left;
    C::Panel parent{nullptr};
    uint32_t index = 0;
    for (auto node = left; node && node != footer; node = Parent(node)) {
      auto candidate = Parent(node).try_as<C::Panel>();
      if (candidate && !candidate.IsItemsHost() && candidate.Children().IndexOf(node, index)) {
        moving = node;
        parent = candidate;
        break;
      }
    }
    if (!parent) {
      if (First(left, 73))
        Wh_Log(L"Quick battery: no detachable slot, left=%s parent=%s footer=%s",
               Class(left).c_str(), Class(Parent(left)).c_str(), Class(footer).c_str());
      return false;
    }
    auto element = moving;
    // Preserve the former inheritance source, including subsequent DataContext
    // replacements. Never overwrite an explicit native DataContext/binding.
    if (element.ReadLocalValue(X::FrameworkElement::DataContextProperty()) ==
        X::DependencyProperty::UnsetValue()) {
      batteryJournal_.Save(element, X::FrameworkElement::DataContextProperty());
      D::Binding binding;
      binding.Source(parent);
      binding.Path(X::PropertyPath(L"DataContext"));
      binding.Mode(D::BindingMode::OneWay);
      element.SetBinding(X::FrameworkElement::DataContextProperty(), binding);
    }
    BatterySet(element, C::Grid::ColumnProperty(), winrt::box_value(1));
    BatterySet(element, C::Grid::RowProperty(), winrt::box_value(0));
    BatterySet(element, C::Grid::ColumnSpanProperty(), winrt::box_value(1));
    BatterySet(element, C::Grid::RowSpanProperty(), winrt::box_value(1));
    BatterySet(element, X::FrameworkElement::WidthProperty(), winrt::box_value(static_cast<double>(NAN)));
    BatterySet(element, X::FrameworkElement::MinWidthProperty(), winrt::box_value(0.));
    BatterySet(element, X::FrameworkElement::MinHeightProperty(), winrt::box_value(0.));
    BatterySet(element, X::FrameworkElement::MarginProperty(),
        winrt::box_value(X::Thickness{0, 0, BatteryTrailingMargin(), 0}));
    BatterySet(element, X::FrameworkElement::HorizontalAlignmentProperty(),
        winrt::box_value(X::HorizontalAlignment::Right));
    BatterySet(element, X::FrameworkElement::VerticalAlignmentProperty(),
        winrt::box_value(X::VerticalAlignment::Center));
    auto oldParent = winrt::make_weak(parent);
    auto newParent = winrt::make_weak(settingsRow_);
    // Registered before the mutation, so a failed Append is reversible as well.
    batteryJournal_.undo.push_back([oldParent, newParent, element, index] {
      if (auto dest = newParent.get()) {
        uint32_t current = 0;
        if (dest.Children().IndexOf(element, current))
          dest.Children().RemoveAt(current);
      }
      if (auto source = oldParent.get(); source && !Parent(element)) {
        uint32_t current = 0;
        if (!source.Children().IndexOf(element, current))
          source.Children().InsertAt(std::min(index, source.Children().Size()), element);
      }
    });
    parent.Children().RemoveAt(index);
    settingsRow_.Children().Append(element);
    movedBatteryFooter_ = winrt::make_weak(left);
    WatchBatteryFooter(left);
    Wh_Log(L"Quick battery: moved %s from %s into All settings",
           Class(element).c_str(), Class(parent).c_str());
    return true;
  }
  void PositionBattery(X::FrameworkElement const &left) {
    if (!settingsRow_ || !left || !left.IsLoaded() ||
        settingsRow_.ColumnDefinitions().Size() != 3)
      return;
    auto slot = left;
    for (auto parent = Parent(slot); parent && parent != settingsRow_; parent = Parent(slot))
      slot = parent;
    if (Parent(slot) != settingsRow_)
      return;
    double wanted = 0;
    Find(left, [&](auto const &node) {
      if (auto button = node.template try_as<C::Button>(); button && button.IsLoaded())
        wanted = std::max(wanted, double(button.DesiredSize().Width));
      return false;
    });
    if (wanted <= 0)
      return;
    auto root = settingsRow_.XamlRoot();
    double scale = root ? root.RasterizationScale() : 1.;
    double available = std::round(settingsRow_.ColumnDefinitions().GetAt(1).ActualWidth() * scale) -
                       std::round(BatteryTrailingMargin() * scale);
    // Enlarge the battery's layout slot into the free space on its left.
    // The native content, symmetric padding and Settings geometry stay intact.
    double shift = std::max(0., std::ceil(wanted * scale - 1e-6) - available) / scale;
    X::Thickness margin{-shift, 0, BatteryTrailingMargin(), 0};
    if (slot.Margin() != margin)
      BatterySet(slot, X::FrameworkElement::MarginProperty(), winrt::box_value(margin));
  }
  void CompactBattery(X::FrameworkElement const &left) {
    // Match the gear: 36-DIP button, with a 2-DIP template inset on every
    // side, giving both native hover plates the same 32-DIP height.
    Find(left, [&](auto const &element) {
      if (auto button = element.template try_as<C::Button>()) {
        if (BatteryFirst(button, 70)) {
          BatterySet(button, X::FrameworkElement::HeightProperty(), winrt::box_value(36.));
          BatterySet(button, X::FrameworkElement::MinHeightProperty(), winrt::box_value(0.));
          BatterySet(button, X::FrameworkElement::MinWidthProperty(), winrt::box_value(0.));
          BatterySet(button, X::FrameworkElement::WidthProperty(), winrt::box_value(static_cast<double>(NAN)));
          BatterySet(button, X::FrameworkElement::MaxWidthProperty(), winrt::box_value(static_cast<double>(INFINITY)));
          BatterySet(button, X::FrameworkElement::MarginProperty(), winrt::box_value(X::Thickness{}));
          BatterySet(button, C::Control::PaddingProperty(), winrt::box_value(X::Thickness{8, 0, 8, 0}));
          BatterySet(button, C::Control::HorizontalContentAlignmentProperty(),
              winrt::box_value(X::HorizontalAlignment::Center));
          BatterySet(button, C::Control::VerticalContentAlignmentProperty(),
              winrt::box_value(X::VerticalAlignment::Center));
          BatterySet(button, X::FrameworkElement::VerticalAlignmentProperty(),
              winrt::box_value(X::VerticalAlignment::Center));
        }
        // Normalize native footer slots; measure the gap from the hover
        // plate, including its 2-DIP inset, to the next button plate.
        for (auto slot = Parent(button); slot && slot != settingsRow_; slot = Parent(slot)) {
          bool outer = Parent(slot) == settingsRow_;
          if (BatteryFirst(slot, 75)) {
            BatterySet(slot, X::FrameworkElement::MarginProperty(),
                winrt::box_value(X::Thickness{0, 0, outer ? BatteryTrailingMargin() : 0., 0}));
            BatterySet(slot, X::FrameworkElement::MinHeightProperty(), winrt::box_value(0.));
            BatterySet(slot, X::FrameworkElement::WidthProperty(), winrt::box_value(static_cast<double>(NAN)));
            BatterySet(slot, X::FrameworkElement::MinWidthProperty(), winrt::box_value(0.));
            BatterySet(slot, X::FrameworkElement::MaxWidthProperty(), winrt::box_value(static_cast<double>(INFINITY)));
            BatterySet(slot, X::FrameworkElement::VerticalAlignmentProperty(),
                winrt::box_value(X::VerticalAlignment::Center));
          }
          if (outer && std::abs(slot.Margin().Right - BatteryTrailingMargin()) > .001)
            BatterySet(slot, X::FrameworkElement::MarginProperty(),
                winrt::box_value(X::Thickness{0, 0, BatteryTrailingMargin(), 0}));
        }
        if (auto presenter = Named(button, L"ContentPresenter"); presenter && BatteryFirst(presenter, 71))
          BatterySet(presenter, X::FrameworkElement::MarginProperty(), winrt::box_value(X::Thickness{2, 2, 2, 2}));
        // Keep the native icon/font/bindings, but centre both icon branches and
        // the percentage on the gear axis (the new percentage has a -1 top inset).
        if (auto content = button.Content().template try_as<X::FrameworkElement>()) {
          if (BatteryFirst(content, 76))
            BatterySet(content, X::FrameworkElement::VerticalAlignmentProperty(),
                winrt::box_value(X::VerticalAlignment::Center));
          Find(content, [&](auto const &part) {
            if (part.template try_as<C::TextBlock>() && BatteryFirst(part, 77)) {
              auto margin = part.Margin();
              margin.Top = margin.Bottom = 0;
              BatterySet(part, X::FrameworkElement::MarginProperty(), winrt::box_value(margin));
              BatterySet(part, X::FrameworkElement::VerticalAlignmentProperty(),
                  winrt::box_value(X::VerticalAlignment::Center));
            }
            return false;
          });
        }
      }
      return false; // Visit all native buttons without stopping the traversal.
    });
    PositionBattery(left);
  }
  void Footer(X::FrameworkElement const &l1) {
    if (!l1)
      return;
    if (l1.Visibility() != X::Visibility::Visible) {
      auto frame = Named(view_, L"L2Frame").try_as<C::ContentControl>();
      auto page = frame ? frame.Content().try_as<X::FrameworkElement>() : nullptr;
      // Sound owns its own footer. Restoring the shared QS footer underneath
      // it adds 48 DIP to the first QS return measurement, then removes them
      // on the next layout. Keep the compact layout during Sound/transitions.
      // Named parts can be virtualized, so also consult the page's namescope.
      if (!page || !page.IsLoaded() || page.FindName(L"OutputGroupTitle") ||
          Named(page, L"OutputGroupTitle"))
        return;
      // Other native L2 pages (for example Wi-Fi) still use their footer actions.
      RestoreBatteryFooter();
      footerVisibilityJournal_.Restore();
      return;
    }
    // FooterGrid can be a sibling of L1Grid, rather than its descendant.
    // Exclude L2 owners explicitly instead of assuming the parent hierarchy.
    auto footer = Find(view_, [this](auto const &element) {
      if (element.Name() != L"FooterGrid")
        return false;
      for (auto owner = Parent(element); owner && owner != view_; owner = Parent(owner))
        if (owner.Name() == L"L2Frame" ||
            Class(owner).find(L"ControlCenter.FullScreenPage") != std::wstring::npos)
          return false;
      return true;
    });
    if (!footer) {
      if (First(view_, 74)) Wh_Log(L"Quick battery: FooterGrid was not found");
      return;
    }
    if (!nativeSettings_.get()) {
      auto right = Named(footer, L"RightFooter");
      if (auto icon = Find(right ? right : footer, [](auto const &e) {
            auto a = e.template try_as<U::AnimatedIcon>();
            return a && Class(a.Source()) == L"ControlCenter.QA_All_Settings";
          }))
        for (auto p = Parent(icon); p && p != footer; p = Parent(p))
          if (auto button = p.try_as<C::Button>()) {
            nativeSettings_ = winrt::make_weak(button);
            break;
          }
    }
    auto left = movedBatteryFooter_.get();
    if (left && !BatteryFooterOnly(left)) {
      RestoreBatteryFooter();
      left = nullptr;
    }
    if (!left)
      left = Named(footer, L"LeftFooter");
    bool moved = MoveBatteryFooter(left, footer);
    if (moved)
      CompactBattery(left);
    // A group ItemsControl can contain another empty ItemsControl. Its item
    // count is not evidence of a visible action, and used to leave a spare
    // gear/footer on battery-less desktops after the stricter battery filter.
    if (left && !left.IsLoaded()) {
      RetryLayout();
      return;
    }
    bool used = left && Find(left, [](auto const &element) {
      return element.template try_as<P::ButtonBase>() &&
             element.Visibility() == X::Visibility::Visible;
    });
    // Our Settings title has a working URI fallback even if the native gear
    // template is unfamiliar. Only actual, unmoved left-side actions need space.
    auto want = !moved && used ? X::Visibility::Visible : X::Visibility::Collapsed;
    if (footer.Visibility() != want) {
      footerVisibilityJournal_.Save(footer, X::UIElement::VisibilityProperty());
      footer.Visibility(want);
    }
  }
  // The light Border spans the tiles and the sliders rows: end it above the sliders.
  void DarkBlock(C::Grid const &l1, X::FrameworkElement const &sliders) {
    if (!sliders)
      return;
    int row = C::Grid::GetRow(sliders);
    for (auto const &child : l1.Children())
      if (auto border = child.try_as<C::Border>(); border && border.Name().empty()) {
        int top = C::Grid::GetRow(border), span = C::Grid::GetRowSpan(border);
        if (top < row && top + span > row)
          Set(border, C::Grid::RowSpanProperty(), winrt::box_value(row - top));
        // Its edge divides the tiles from the dark block: the divider colour for
        // the slider rails and the Sound page's SV/VM divider.
        if (top < row) {
          quickDivider = winrt::make_weak(border);
        }
      }
  }
  void Pager() {
    auto pager = Named(view_, L"QuickActionsPager").try_as<U::PipsPager>();
    if (!pager)
      return;
    if (First(pager, 1)) {
      normalPip_ = pager.NormalPipStyle();
      selectedPip_ = pager.SelectedPipStyle();
      Set(pager, U::PipsPager::PreviousButtonVisibilityProperty(),
          winrt::box_value(U::PipsPagerButtonVisibility::Collapsed));
      Set(pager, U::PipsPager::NextButtonVisibilityProperty(),
          winrt::box_value(U::PipsPagerButtonVisibility::Collapsed));
    }
    double pipScale = pager.XamlRoot() ? pager.XamlRoot().RasterizationScale() : 1.;
    int theme = (pager.ActualTheme() == X::ElementTheme::Light ? 1 : 0) |
                (int(std::lround(pipScale * 100)) << 1);
    if (theme == pagerTheme_)
      return;
    pagerTheme_ = theme;
    theme &= 1;
    // Dots in the text colour, inactive at 35%, 10 DIP apart. Position stays
    // native: centred between the tiles and the panel edge.
    winrt::Windows::UI::Color color = theme ? winrt::Windows::UI::Color{0xE4, 0, 0, 0}
                                            : winrt::Windows::UI::Color{0xFF, 0xF6, 0xF6, 0xF6};
    auto pip = [&](X::Style const &base, double opacity, double size) {
      X::Style style(winrt::xaml_typename<C::Button>());
      if (base)
        style.BasedOn(base);
      M::SolidColorBrush brush(color);
      brush.Opacity(opacity);
      style.Setters().Append(X::Setter(C::Control::ForegroundProperty(), brush));
      style.Setters().Append(
          X::Setter(X::FrameworkElement::HeightProperty(), winrt::box_value(10.)));
      style.Setters().Append(
          X::Setter(X::FrameworkElement::MinHeightProperty(), winrt::box_value(0.)));
      style.Setters().Append(X::Setter(C::Control::FontSizeProperty(), winrt::box_value(size)));
      return style;
    };
    // Both dots on one vertical axis: their pixel sizes must have the same
    // parity (at 100%, 4 and 5 px cannot be centred together; 4 and 6 can).
    double normalPx = std::max(2., std::round(4 * pipScale)), selectedPx = std::round(5 * pipScale);
    if (int(selectedPx - normalPx) % 2)
      selectedPx += 1;
    Set(pager, U::PipsPager::NormalPipStyleProperty(), pip(normalPip_, .35, normalPx / pipScale));
    Set(pager, U::PipsPager::SelectedPipStyleProperty(),
        pip(selectedPip_, 1., selectedPx / pipScale));
  }
  void TileShape(C::Grid const &l1) {
    if (shapingTiles_)
      return;
    if (!settings_.pillQuickTiles) {
      tileShapeJournal_.Restore();
      return;
    }
    shapingTiles_ = true;
    struct Reset {
      bool &flag;
      ~Reset() { flag = false; }
    } reset{shapingTiles_};
    auto toggles = Named(l1, L"TogglesGroup");
    if (!toggles)
      return;
    std::vector<C::GridViewItem> tiles;
    Find(toggles, [&](auto const &element) {
      if (auto tile = element.template try_as<C::GridViewItem>())
        tiles.push_back(tile);
      return false;
    });
    auto set = [&](X::DependencyObject const &object, X::DependencyProperty const &property,
                   X::CornerRadius const &radius) {
      if (winrt::unbox_value<X::CornerRadius>(object.GetValue(property)) == radius)
        return;
      tileShapeJournal_.Save(object, property);
      object.SetValue(property, winrt::box_value(radius));
    };
    for (auto const &tile : tiles) {
      struct Plate {
        C::Control control;
        winrt::Windows::Foundation::Rect bounds;
      };
      std::vector<Plate> plates;
      // These are the actual shell tile controls. A custom PaginatedToggleButton
      // need not expose ButtonBase; its template can also start with zero radii.
      Find(tile, [&](auto const &element) {
        auto type = Class(element);
        if (type != L"ControlCenter.PaginatedToggleButton" &&
            type != L"QuickActions.AccessibleToggleButton" &&
            element.Name() != L"ToggleButton" && element.Name() != L"SplitL2Button")
          return false;
        auto control = element.template try_as<C::Control>();
        if (!control || control.ActualHeight() < 16 || control.ActualWidth() < 16)
          return false;
        auto bounds = control.TransformToVisual(tile).TransformBounds(
            {0, 0, float(control.ActualWidth()), float(control.ActualHeight())});
        if (std::isfinite(bounds.X) && std::isfinite(bounds.Y) &&
            std::isfinite(bounds.Width) && std::isfinite(bounds.Height))
          plates.push_back({control, bounds});
        return false;
      });
      if (plates.empty())
        continue;
      float left = INFINITY, right = -INFINITY;
      for (auto const &plate : plates) {
        left = std::min(left, plate.bounds.X);
        right = std::max(right, plate.bounds.X + plate.bounds.Width);
      }
      for (auto const &plate : plates) {
        auto const &bounds = plate.bounds;
        double half = bounds.Height / 2.;
        bool outerLeft = std::abs(bounds.X - left) <= 1.,
             outerRight = std::abs(bounds.X + bounds.Width - right) <= 1.;
        X::CornerRadius radius{outerLeft ? half : 0., outerRight ? half : 0.,
                               outerRight ? half : 0., outerLeft ? half : 0.};
        set(plate.control, C::Control::CornerRadiusProperty(), radius);
        // The shell paints state backgrounds on ContentPresenter, including
        // templates which do not bind its radius to Control.CornerRadius.
        Find(plate.control, [&](auto const &element) {
          if (element == plate.control || element.ActualHeight() < bounds.Height - 2 ||
              element.ActualWidth() < bounds.Width - 2)
            return false;
          if (auto presenter = element.template try_as<C::ContentPresenter>())
            set(presenter, C::ContentPresenter::CornerRadiusProperty(), radius);
          else if (auto border = element.template try_as<C::Border>())
            set(border, C::Border::CornerRadiusProperty(), radius);
          else if (auto grid = element.template try_as<C::Grid>())
            set(grid, C::Grid::CornerRadiusProperty(), radius);
          return false;
        });
      }
    }
  }
  void TileRows(C::Grid const &l1) {
    if (!originalSetQuickRows || !quickRowsLayout)
      return;
    auto paginated = Find(Named(l1, L"TogglesGroup"), [](auto const &e) {
      return Class(e) == L"ControlCenter.PaginatedGridView";
    });
    if (!paginated || paginated == tiledView_.get())
      return;
    auto binding = quick_rows::BindGrid(paginated, quickRowsImage, *quickRowsLayout);
    if (!binding)
      return;
    auto self = binding->instance;
    int rows = binding->rows;
    auto grid = Named(paginated, L"RootGridView").try_as<C::GridView>();
    if (!grid)
      return;
    // Until this grid is tracked, native calls leave the row count untouched.
    if (!TrackQuickRows(self, rows, settings_.quickActionRows))
      return;
    try {
      journal_.undo.push_back([binding = std::move(*binding)] {
        RestoreQuickRows(binding.instance);
      });
    } catch (...) {
      RestoreQuickRows(self);
      throw;
    }
    tiledView_ = winrt::make_weak(paginated);
    if (auto pager = Named(view_, L"QuickActionsPager").try_as<U::PipsPager>();
        pager && rows != settings_.quickActionRows && pager.SelectedPageIndex() > 0)
      pager.SelectedPageIndex(0);
    // The mod's own write must bypass KeepQuickRows.
    originalSetQuickRows(self, settings_.quickActionRows);
    updateQuickExtent(self);
    Wh_Log(L"Quick Settings pagination set to %d rows, %u tiles", settings_.quickActionRows,
           grid.Items().Size());
  }
  // Keep the Windows mute command. The transparent native slider preserves
  // the row's layout while QuickVolume drives our slider and speaker icon.
  void VolumeIcon(C::Button const &l2) {
    auto row = Parent(l2).try_as<C::Panel>();
    if (!row)
      return;
    P::ToggleButton mute{nullptr};
    C::Slider slider{nullptr};
    for (auto const &child : row.Children()) {
      if (auto t = child.try_as<P::ToggleButton>())
        mute = t;
      if (auto v = child.try_as<C::Slider>(); v && v != quickSlider_)
        slider = v;
    }
    if (!mute || !slider || !First(mute, 5))
      return;
    if (settings_.altQuickVolume)
      try {
        quickIcon_ = std::make_shared<AnimatedVolume>();
      } catch (...) {
        Wh_Log(L"QuickVolumeIconError %08X", winrt::to_hresult());
      }
    auto hide = [this](X::UIElement const &e) {
      Set(e, X::UIElement::OpacityProperty(), winrt::box_value(0.));
      Set(e, X::UIElement::IsHitTestVisibleProperty(), winrt::box_value(false));
      Set(e, C::Control::IsTabStopProperty(), winrt::box_value(false));
      Set(e, X::Automation::AutomationProperties::AccessibilityViewProperty(),
          winrt::box_value(X::Automation::Peers::AccessibilityView::Raw));
    };
    auto insertAfter = [this, row](X::UIElement const &native, X::UIElement const &own) {
      uint32_t index = 0;
      row.Children().IndexOf(native, index);
      row.Children().InsertAt(index + 1, own);
      auto weakRow = winrt::make_weak(row);
      journal_.undo.push_back([weakRow, own] {
        if (auto r = weakRow.get()) {
          uint32_t i = 0;
          if (r.Children().IndexOf(own, i))
            r.Children().RemoveAt(i);
        }
      });
    };
    // Both glyphs share the Windows toggle and its original command.
    journal_.Save(mute, C::ContentControl::ContentProperty());
    quickMute_ = mute;
    quickGlyph_ = -2;
    if (quickIcon_)
      mute.Content(quickIcon_->Isolated());
    Keep(mute.Loaded(winrt::auto_revoke, [this](auto &&, auto &&) {
      try {
        if (!restoring_ && quickIcon_)
          RefreshVolume(true);
      } catch (...) {
        Wh_Log(L"Quick volume reload: %08X", winrt::to_hresult());
      }
    }));
    // Slider: as master_ on the Sound page; geometry and thin look follow in Sliders().
    C::Slider mine;
    if (auto style = Resource(view_, L"HeaderIconSliderStyle").try_as<X::Style>())
      mine.Style(style);
    mine.Name(L"NativeQuickVolume");
    mine.MinWidth(0);
    mine.MinHeight(0);
    mine.Height(32);
    mine.Minimum(0);
    mine.Maximum(100);
    mine.StepFrequency(1);
    mine.SmallChange(slider.SmallChange() > 0 ? slider.SmallChange() : 2);
    mine.LargeChange(10);
    mine.Margin(slider.Margin());
    mine.HorizontalAlignment(X::HorizontalAlignment::Stretch);
    mine.VerticalAlignment(X::VerticalAlignment::Center);
    C::Grid::SetColumn(mine, C::Grid::GetColumn(slider));
    C::Grid::SetRow(mine, C::Grid::GetRow(slider));
    C::Grid::SetColumnSpan(mine, C::Grid::GetColumnSpan(slider));
    {
      auto n = std::wstring(X::Automation::AutomationProperties::GetName(slider));
      X::Automation::AutomationProperties::SetName(
          mine, n.empty() ? sound::Text(L"Volume", L"Громкость", L"Volumen", L"Lautstärke", L"Volume", L"音量") : n.c_str());
    }
    mine.Value(slider.Value());
    hide(slider);
    insertAfter(slider, mine);
    quickSlider_ = mine;
    volume_ = mine;
    // Core Audio.
    quickVolume_ = std::make_unique<QuickVolume>();
    try {
      quickVolume_->Open(volumePulse_,
                         [this](float value, bool muted) { ApplyVolume(value, muted, true); },
                         [this] { RefreshVolume(); });
    } catch (...) {
    }
    RefreshVolume();
    Keep(mine.ValueChanged(winrt::auto_revoke,
                           [this](auto &&, P::RangeBaseValueChangedEventArgs const &args) {
                             if (quickSync_ || !quickVolume_)
                               return;
                             quickUserAt_ = GetTickCount64();
                             auto value = float(args.NewValue() / 100);
                             try {
                               quickVolume_->SetValue(value);
                             } catch (...) {
                               Wh_Log(L"QuickVolumeSetError %08X", winrt::to_hresult());
                             }
                             QuickGlyph(value, value <= 0);
                           }));
    revoke_.push_back([tip = UseNativeSliderToolTip(mine, journal_)] { tip->Stop(); });
    ListenVolumeWheel(
        mine, [this](auto &&, X::Input::PointerRoutedEventArgs const &args) {
          try {
            auto s = quickSlider_;
            if (!s || !s.IsEnabled())
              return;
            auto point = args.GetCurrentPoint(s);
            if (point.Properties().IsHorizontalMouseWheel())
              return;
            int delta = point.Properties().MouseWheelDelta();
            if (!delta)
              return;
            if (args.Handled()) {
              return;
            }
            args.Handled(true);
            s.Value(volumeWheel_.Next(s.Value(), s.Minimum(), s.Maximum(), delta,
                                      settings_.volumeWheelStep));
          } catch (...) {
            Wh_Log(L"QuickVolumeWheelError %08X", winrt::to_hresult());
          }
        }, revoke_);
    Keep(mute.Click(winrt::auto_revoke, [this](auto &&, auto &&) {
      quickUserAt_ = 0;
    }));
  }
  bool StyleSlider(C::Slider const &slider, SliderLook look) {
    if (!slider)
      return false;
    if (look.seen.count(winrt::get_abi(slider)))
      return true;
    // A control may exist before its template. Never invalidate layout in a
    // retry until the parts are available, or repeatedly resize a half-built rail.
    slider.ApplyTemplate();
    auto thumb = Named(slider, L"HorizontalThumb").try_as<P::Thumb>();
    if (!thumb || (!(thumb.Width() > 0) && !(thumb.ActualWidth() > 0)))
      return false;
    if (!look.Thin(slider, [](double half) { return X::Thickness{8 - half, 0, 8 - half, 0}; }))
      return false;
    look.Geometry(slider);
    alignPasses_ = 0;
    return true;
  }
  bool StyleBrightness() {
    if (nativeBright_)
      return StyleSlider(nativeBright_,
                         {nativeBrightnessJournal_, nativeBrightnessRevoke_, nativeBrightnessSeen_});
    return StyleSlider(bright_, Look());
  }
  void Sliders(X::FrameworkElement const &group) {
    if (!group)
      return;
    auto grid = Named(group, L"RootGridView").try_as<C::GridView>();
    if (!grid)
      return;
    if (First(grid, 2)) {
      // Top 2.4: the Settings plate 11.2 DIP below the divider, as the
      // Volume mixer heading on Sound. The bottom margin and the brightness row
      // height are corrected by AlignSteps for whole-pixel steps.
      Set(grid, X::FrameworkElement::MarginProperty(),
          winrt::box_value(X::Thickness{12, 2.4, 16, 11.4}));
      grid_ = grid;
      Set(grid, C::ListViewBase::HeaderTransitionsProperty(), M::Animation::TransitionCollection());
      // The grid starts at 12 DIP so the Settings plate (from 12) is not
      // clipped by it; header and native items move back by 4.
      header_ = C::StackPanel();
      header_.Margin({4, 0, 0, 0});
      header_.Children().Append(SettingsRow());
      if (settings_.brightnessEnabled)
        header_.Children().Append(BrightnessRow());
      Set(grid, C::ListViewBase::HeaderProperty(), header_);
    }
    // The header presenter left-aligns its content by default.
    if (header_ && header_.IsLoaded())
      for (auto p = Parent(header_); p && p != grid; p = Parent(p))
        if (auto presenter = p.try_as<C::ContentControl>()) {
          if (First(presenter, 3))
            Set(presenter, C::Control::HorizontalContentAlignmentProperty(),
                winrt::box_value(X::HorizontalAlignment::Stretch));
          break;
        }
    pendingVolume_ = !StyleVolumeRow(grid);
  }
  bool StyleVolumeRow(C::GridView const &grid) {
    // Changing ItemContainerStyle discards the shell's realized volume row
    // during a hot enable. Inset the actual containers and keep the template.
    auto count = grid.Items().Size();
    for (uint32_t i = 0; i < count; ++i) {
      auto item = grid.ContainerFromIndex(i).try_as<C::GridViewItem>();
      if (item && item != hiddenBrightnessRow_.get() && First(item, 10))
        Set(item, X::FrameworkElement::MarginProperty(), winrt::box_value(X::Thickness{4, -4, 0, -4}));
    }
    auto l2 = Named(grid, L"VolumeL2Button").try_as<C::Button>();
    if (!l2)
      return false;
    if (First(l2, 4)) {
      SmallButton(l2);
      quickMixerButton_ = l2;
      originalMixerIcon_ = l2.Content();
      journal_.Save(l2, C::ContentControl::ContentProperty());
      if (settings_.altQuickMixer)
        l2.Content(Icon(L"sliders-horizontal"));
      auto name = winrt::box_value(sound::Text(L"Sound", L"Звук", L"Sonido", L"Sound", L"Som", L"声音"));
      Set(l2, X::Automation::AutomationProperties::NameProperty(), name);
      Set(l2, C::ToolTipService::ToolTipProperty(), name);
      if (auto row = Parent(l2).try_as<C::Panel>())
        for (auto const &child : row.Children())
          if (auto toggle = child.try_as<P::ToggleButton>())
            SmallButton(toggle);
      // Hiding Quick Settings on the way to Sound (ExitWithSnapshot).
      if (auto original = l2.Command()) {
        auto weakView = winrt::make_weak(view_);
        Set(l2, P::ButtonBase::CommandProperty(),
            winrt::make<DelayedCommand>(original, [weakView, original](IInspectable const &p) {
              auto view = weakView.get();
              X::FrameworkElement l1{nullptr};
              if (view)
                l1 = Named(view, L"L1Grid");
              if (!l1) {
                original.Execute(p);
                return;
              }
              auto media = FindMedia(view);
              // The media widget above fades in parallel; see HoldMedia.
              bool fading = media && media.Visibility() == X::Visibility::Visible &&
                            media.ActualHeight() > 1 && media.Opacity() > 0 &&
                            winrt::Windows::UI::ViewManagement::UISettings().AnimationsEnabled();
              if (fading) {
                FadeOutNow(media, 90);
                HoldMedia(media, 90, view);
              }
              revealAt = GetTickCount64();
              Leave(l1, l1, original, p, view);
            }));
      }
    }
    VolumeIcon(l2);
    // Track starts 12 DIP after the 32 DIP button, as on Sound: 40 DIP column + 8.
    auto row = Parent(l2).try_as<C::Panel>();
    if (!row)
      return false;
    bool ready = true;
    C::Slider visible{nullptr};
    for (auto const &child : row.Children())
      if (auto slider = child.try_as<C::Slider>()) {
        if (!visible || slider == quickSlider_)
          visible = slider;
        if (!StyleSlider(slider, Look()))
          ready = false;
      }
    volume_ = visible;
    return ready && visible;
  }
  void FinishSliderLayout() {
    // Unknown shell templates fall back to normal maintenance after startup.
    if ((!pendingVolume_ && !pendingBrightness_) || GetTickCount64() > openingLayoutUntil_)
      return;
    arranging_ = true;
    try {
      if (pendingBrightness_)
        pendingBrightness_ = !StyleBrightness();
      if (pendingVolume_ && grid_)
        pendingVolume_ = !StyleVolumeRow(grid_);
    } catch (...) {
      pendingBrightness_ = pendingVolume_ = false;
      Wh_Log(L"Quick slider layout: %08X", winrt::to_hresult());
    }
    arranging_ = false;
  }
  // The frame grows smoothly on the way to Sound without changing the shell's
  // timings, heights or animations: when ControlCenterRegion gets Sound's
  // height, its visual is clipped to the old height at the bottom and the
  // rounded clip opens upwards in 220 ms (composition, the VM curve). Only after
  // the Sound button was pressed (1.5 s), so VM expansion is unaffected. The
  // shrink back cannot be done this way: a clip cannot show more than the layout.
  static inline ULONGLONG revealAt = 0;
  winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry revealGeometry_{nullptr};
  unsigned revealGeneration_ = 0;
  winrt::Windows::UI::Composition::CompositionRectangleGeometry edgeGeometry_{nullptr};
  winrt::weak_ref<X::FrameworkElement> edgeOwner_, revealRegion_;
  void FrameReveal() {
    X::FrameworkElement region{nullptr};
    for (auto e = Parent(view_); e; e = Parent(e))
      if (e.Name() == L"ControlCenterRegion") {
        region = e;
        break;
      }
    if (!region || !First(region, 11))
      return;
    auto weak = winrt::make_weak(region);
    auto alive = std::make_shared<bool>(true);
    Keep(region.SizeChanged(winrt::auto_revoke, [this, weak,
                                                 alive](auto &&, X::SizeChangedEventArgs const &a) {
      try {
        auto r = weak.get();
        if (!r)
          return;
        double h0 = a.PreviousSize().Height, h1 = a.NewSize().Height;
        float w = a.NewSize().Width;
        namespace Comp = winrt::Windows::UI::Composition;
        using winrt::Windows::Foundation::Numerics::float2;
        auto v = X::Hosting::ElementCompositionPreview::GetElementVisual(r);
        auto c = v.Compositor();
        // The panel's ThemeShadow follows the layout bounds, not the clip. It stays,
        // and the parent of its owner gets a plain clip whose top edge follows the
        // frame's top edge (same curve), wide and deep enough for the shadow on the
        // sides and below, so only the shadow above the growing edge is cut.
        auto shadowParent = [&]() -> X::FrameworkElement {
          for (X::FrameworkElement e = r; e; e = Parent(e))
            if (e.Shadow())
              return Parent(e);
          return Parent(r);
        };
        auto regionTop = [&](X::FrameworkElement const &p) -> float {
          try {
            return float(r.TransformToVisual(p).TransformPoint({0, 0}).Y);
          } catch (...) {
            return 0.f;
          }
        };
        if (revealGeometry_) {
          // With VM collapsed the height changes twice (the shell's L2 minimum
          // first, then the mod's smaller height): any size change keeps the visible
          // bottom and retargets the reveal.
          revealGeometry_.StopAnimation(L"Offset");
          revealGeometry_.StopAnimation(L"Size");
          auto o = revealGeometry_.Offset();
          auto z = revealGeometry_.Size();
          float top = std::max(0.f, o.y + float(h1 - h0));
          revealGeometry_.Offset({0, top});
          revealGeometry_.Size({w, std::max(0.f, std::min(z.y, float(h1) - top))});
          if (edgeGeometry_)
            if (auto p = edgeOwner_.get()) {
              edgeGeometry_.StopAnimation(L"Offset");
              edgeGeometry_.Offset({-64.f, regionTop(p) + top});
            }
        } else {
          if (!revealAt || GetTickCount64() - revealAt > 1500 || h0 <= 0 || h1 - h0 < 1 ||
              !winrt::Windows::UI::ViewManagement::UISettings().AnimationsEnabled())
            return;
          revealAt = 0;
          revealGeometry_ = c.CreateRoundedRectangleGeometry();
          float radius = 8;
          if (auto g = r.try_as<C::Grid>())
            if (g.CornerRadius().TopLeft > 0)
              radius = float(g.CornerRadius().TopLeft);
          revealGeometry_.CornerRadius({radius, radius});
          revealGeometry_.Offset({0, float(h1 - h0)});
          revealGeometry_.Size({w, float(h0)});
          v.Clip(c.CreateGeometricClip(revealGeometry_));
          if (auto p = shadowParent()) {
            auto pv = X::Hosting::ElementCompositionPreview::GetElementVisual(p);
            edgeGeometry_ = c.CreateRectangleGeometry();
            edgeGeometry_.Offset({-64.f, regionTop(p) + float(h1 - h0)});
            edgeGeometry_.Size({float(p.ActualWidth()) + 128.f, float(p.ActualHeight()) + 4000.f});
            pv.Clip(c.CreateGeometricClip(edgeGeometry_));
            edgeOwner_ = winrt::make_weak(p);
          }
        }
        auto ease = c.CreateCubicBezierEasingFunction(float2{.1f, .9f}, float2{.2f, 1.f});
        auto duration = std::chrono::milliseconds(220);
        auto offset = c.CreateVector2KeyFrameAnimation();
        offset.InsertKeyFrame(1, float2{0, 0}, ease);
        offset.Duration(duration);
        auto size = c.CreateVector2KeyFrameAnimation();
        size.InsertKeyFrame(1, float2{w, float(h1)}, ease);
        size.Duration(duration);
        revealGeometry_.StartAnimation(L"Offset", offset);
        revealGeometry_.StartAnimation(L"Size", size);
        if (edgeGeometry_)
          if (auto p = edgeOwner_.get()) {
            auto edge = c.CreateVector2KeyFrameAnimation();
            edge.InsertKeyFrame(1, float2{-64.f, regionTop(p)}, ease);
            edge.Duration(duration);
            edgeGeometry_.StartAnimation(L"Offset", edge);
          }
        auto geometry = revealGeometry_;
        auto generation = ++revealGeneration_;
        AfterDelay(int(duration.count()), [this, geometry, alive, generation] {
          if (!*alive || revealGeometry_ != geometry || revealGeneration_ != generation)
            return;
          EndReveal();
        }, view_);
      } catch (...) {
        Wh_Log(L"FrameRevealError %08X", winrt::to_hresult());
      }
    }));
    revealRegion_ = weak;
    revoke_.push_back([this, alive] {
      *alive = false;
      EndReveal();
    });
  }
  void EndReveal() {
    ++revealGeneration_;
    revealGeometry_ = nullptr;
    edgeGeometry_ = nullptr;
    if (auto r = revealRegion_.get())
      try {
        X::Hosting::ElementCompositionPreview::GetElementVisual(r).Clip(nullptr);
      } catch (...) {
      }
    if (auto p = edgeOwner_.get())
      try {
        X::Hosting::ElementCompositionPreview::GetElementVisual(p).Clip(nullptr);
      } catch (...) {
      }
    edgeOwner_ = nullptr;
  }
  // On a fresh ShellHost the L1 placeholder is laid out before either of the
  // two groups contains a GridView. Readiness is an edge, not a count of how
  // many layout notifications the empty placeholder happened to receive.
  bool TemplateArrived() {
    if (grid_ || GetTickCount64() > openingLayoutUntil_)
      return false;
    return !!Named(Named(view_, L"SlidersGroup"), L"RootGridView");
  }
  std::wstring QuickHeightKey() const {
    auto root = view_.XamlRoot();
    int scale = root ? int(std::lround(100 * root.RasterizationScale())) : 0;
    return L"nativeQuickHeight_" + std::to_wstring(settings_.quickActionRows) +
           (settings_.brightnessEnabled ? L"_B_" : L"_V_") + std::to_wstring(scale);
  }
  bool RowsReady() const {
    return header_ && header_.IsLoaded() && volume_ && volume_.IsLoaded() &&
           !pendingVolume_ && !pendingBrightness_ &&
           (!ddc_ || nativeBright_ || seenRevision_ || ddcBrightness_ >= 0);
  }
  void ReserveQuickHeight(C::Grid const &l1) {
    if (std::exchange(checkedOpeningHeight_, true) || grid_ ||
        l1.Visibility() != X::Visibility::Visible)
      return;
    // Let Windows choose the size on a first install, a display change or a
    // different tile configuration. Never include a media widget or L2 page.
    auto root = view_.XamlRoot();
    MONITORINFO info{sizeof(info)};
    if (!root || !GetMonitorInfoW(MonitorFromWindow(host_, MONITOR_DEFAULTTONEAREST), &info))
      return;
    double height = Wh_GetIntValue(QuickHeightKey().c_str(), 0) / 100.;
    double available = (info.rcWork.bottom - info.rcWork.top) / root.RasterizationScale() - 24;
    if (height <= l1.MinHeight() || height > std::min(available, l1.MaxHeight()))
      return;
    openingHeight_.Save(l1, X::FrameworkElement::MinHeightProperty());
    l1.MinHeight(height);
  }
  void RememberQuickHeight(C::Grid const &l1) {
    if (!visible_ || !openingHeight_.undo.empty() || alignPasses_ < 4 || !RowsReady())
      return;
    if (l1.Visibility() != X::Visibility::Visible ||
        std::abs(l1.ActualHeight() - view_.ActualHeight()) > 1)
      return;
    int height = int(std::lround(l1.ActualHeight() * 100));
    if (height > 0 && height != savedQuickHeight_) {
      savedQuickHeight_ = height;
      Wh_SetIntValue(QuickHeightKey().c_str(), height);
    }
  }
  void RetryLayout() {
    // Loading can precede realization. Retry on the next pre-render pass,
    // bounded so an unknown shell template cannot cause a layout loop.
    if (layoutRetries_ < 3) {
      ++layoutRetries_;
      dirty_ = true;
    }
  }
  void Ensure(bool opening = false) {
    if (restoring_ || !view_ || std::exchange(arranging_, true))
      return;
    // Updating the native page extent can synchronously raise LayoutUpdated.
    // Let this pass finish attaching both slider rows before measuring them.
    struct Reset {
      bool &flag;
      ~Reset() { flag = false; }
    } reset{arranging_};
    bool dirty = std::exchange(dirty_, false);
    lastEnsure_ = GetTickCount64();
    if (opening || !openingLayoutUntil_)
      openingLayoutUntil_ = lastEnsure_ + 1000;
    try {
      auto l1 = Named(view_, L"L1Grid").try_as<C::Grid>();
      if (!l1) {
        RetryLayout();
        return;
      }
      HideMediaWidget(opening);
      if (!dirty && header_ && l1.Visibility() != X::Visibility::Visible) {
        Footer(l1);
        return;
      }
      RefreshVolume(opening);
      // Reopening an intact view does not require traversing every tile,
      // creating geometry or reapplying styles. The normal maintenance pass
      // still handles recycled controls and changes while the panel is open.
      if (opening && !dirty && grid_ && grid_.IsLoaded() && header_ && header_.IsLoaded() &&
          grid_.Header() == header_ && quickMixerButton_ && quickMixerButton_.IsLoaded() &&
          fittedGlyphSize_ == FittedGlyphSize(view_)) {
        if (auto group = Named(l1, L"SlidersGroup"))
          PlaceDisplayActions(group, true);
        return;
      }
      // Back from Sound: L1Grid visible again; the transparency set for the
      // hiding picture (ExitWithSnapshot) and the mute glyph state are refreshed.
      if (First(l1, 9)) {
        auto weak = winrt::make_weak(l1);
        auto token = l1.RegisterPropertyChangedCallback(
            X::UIElement::VisibilityProperty(), [this, weak](auto &&, auto &&) {
              try {
                auto g = weak.get();
                if (!g || g.Visibility() != X::Visibility::Visible)
                  return;
                // The native entrance animation measures immediately. Settle
                // footer visibility before revealing QS, not on the 200-ms tick.
                Footer(g);
                RefreshVolume(true);
                if (g.Opacity() == 0)
                  g.Opacity(1);
                if (auto media = FindMedia(view_)) {
                  if (media.Opacity() == 0)
                    media.Opacity(1);
                  ShowAgain(media);
                }
                for (auto const &child : g.Children())
                  if (child.Opacity() == 0)
                    child.Opacity(1);
                ShowAgain(g);
              } catch (...) {
              }
            });
        revoke_.push_back([weak, token] {
          if (auto g = weak.get())
            try {
              g.UnregisterPropertyChangedCallback(X::UIElement::VisibilityProperty(), token);
            } catch (...) {
            }
        });
      }
      auto group = Named(l1, L"SlidersGroup");
      DarkBlock(l1, group);
      TileRows(l1);
      TileShape(l1);
      Pager();
      Sliders(group);
      ReserveQuickHeight(l1);
      if (group)
        PlaceDisplayActions(group, opening);
      FitShortcutGlyphs();
      Footer(l1);
      FrameReveal();
      RememberQuickHeight(l1);
      if (grid_ && (!header_ || !header_.IsLoaded() ||
                    (originalSetQuickRows && quickRowsLayout && !tiledView_.get())))
        RetryLayout();
      else if (!dirty_)
        layoutRetries_ = 0;
    } catch (...) {
      Wh_Log(L"Quick Settings layout: %08X", winrt::to_hresult());
    }
  }

public:
  QuickPage(X::FrameworkElement const &view, HWND host, std::shared_ptr<VolumePulse> pulse)
      : view_(view), host_(host), volumePulse_(std::move(pulse)), settings_(SettingsSnapshot()) {
    BeginExitWork(view_);
    if (settings_.brightnessEnabled) {
      try {
        ddc_ = std::make_unique<Ddc>();
        SetVolumePulse(volumePulse_);
        // Start monitor I/O alongside construction of the tiles and sliders.
        // A realized native brightness control takes precedence.
        auto row = NativeBrightnessRow(Named(view_, L"SlidersGroup"));
        if (!NativeBrightnessUsable(row, NativeBrightnessSlider(row)) && host_) {
          requestedMonitor_ = MonitorFromWindow(host_, MONITOR_DEFAULTTONEAREST);
          lastRead_ = GetTickCount64();
          ddc_->Read(requestedMonitor_);
        }
      } catch (...) {
        Wh_Log(L"QuickDdcError %08X", winrt::to_hresult());
      }
    }
    // Before the first frame of every opening: new templates appear while the
    // panel is laid out (Track marks the page dirty); LayoutUpdated precedes render.
    // Not applied here: the constructor runs inside the tree-change callback.
    // Opening: re-read the monitor brightness once the panel becomes visible.
    // New templates are not announced without tree reports: Ensure also runs
    // every 250 ms of layout activity (opening, paging, page changes).
    Keep(view_.LayoutUpdated(winrt::auto_revoke, [this](auto &&, auto &&) {
      if (restoring_ || arranging_ || placingBrightness_)
        return;
      bool shown = PanelVisible();
      bool opening = shown && !visible_;
      visible_ = shown;
      try {
        if (dirty_ || opening || GetTickCount64() - lastEnsure_ > 250 ||
            fittedGlyphSize_ != FittedGlyphSize(view_) || TemplateArrived())
          Ensure(opening);
        else if (shown)
          // Finish only the missing row on its first layout, before composition.
          FinishSliderLayout();
        if (openingHeight_.undo.empty()) {
          AlignSteps();
        } else if (RowsReady() || GetTickCount64() >= openingLayoutUntil_) {
          openingHeight_.Restore();
          alignPasses_ = 0;
        }
      } catch (...) {
      }
      if (opening) {
        try {
          PollNight();
        } catch (...) {
        }
      }
    }));
  }
  X::FrameworkElement View() const { return view_; }
  void Hidden() {
    visible_ = false;
    openingHeight_.Restore();
  }
  void SetVolumePulse(std::shared_ptr<VolumePulse> pulse) {
    volumePulse_ = std::move(pulse);
    if (volumePulse_)
      host_ = volumePulse_->window;
    if (ddc_)
      ddc_->SetNotify([pulse = volumePulse_] {
        if (pulse)
          pulse->Post();
      });
    if (quickVolume_)
      quickVolume_->SetPulse(volumePulse_);
  }
  void ProcessVolumeNotifications() {
    if (quickVolume_)
      quickVolume_->ProcessPending();
    if (!restoring_ && ddc_ && brightRow_ && ddc_->Latest().revision != seenRevision_)
      if (auto group = Named(view_, L"SlidersGroup"))
        PlaceDisplayActions(group, false);
  }
  void Dirty() { dirty_ = true; }
  bool ApplySettings(ModSettings const &next) {
    if (settings_.brightnessEnabled != next.brightnessEnabled ||
        settings_.quickActionRows != next.quickActionRows ||
        settings_.quickShortcuts != next.quickShortcuts)
      return false;
    auto previous = std::exchange(settings_, next);
    if (previous.hideMediaWidget != next.hideMediaWidget) {
      if (next.hideMediaWidget)
        HideMediaWidget(true);
      else
        mediaWidget_.Restore();
    }
    if (previous.pillQuickTiles != next.pillQuickTiles) {
      if (!next.pillQuickTiles)
        tileShapeJournal_.Restore();
      dirty_ = true;
      if (auto l1 = Named(view_, L"L1Grid").try_as<C::Grid>())
        TileShape(l1);
    }
    if (quickMixerButton_ && previous.altQuickMixer != next.altQuickMixer)
      quickMixerButton_.Content(next.altQuickMixer ? IInspectable(Icon(L"sliders-horizontal"))
                                                 : originalMixerIcon_);
    if (quickMute_ && previous.altQuickVolume != next.altQuickVolume) {
      quickIcon_.reset();
      quickGlyph_ = -2;
      if (next.altQuickVolume)
        try {
          quickIcon_ = std::make_shared<AnimatedVolume>();
          quickMute_.Content(quickIcon_->Isolated());
        } catch (...) {
          quickIcon_.reset();
          Wh_Log(L"QuickVolumeIconError %08X", winrt::to_hresult());
        }
      RefreshVolume();
    }
    return true;
  }
  void Refresh() {
    ProcessVolumeNotifications();
    bool opening = !visible_;
    visible_ = PanelVisible();
    if (dirty_ || visible_)
      Ensure(opening && visible_);
    try {
      if (!openingHeight_.undo.empty() && GetTickCount64() >= openingLayoutUntil_)
        openingHeight_.Restore();
      ContinueNightSearch();
      PollNight();
    } catch (...) {
    }
  }
  void Restore() {
    if (restoring_)
      return;
    restoring_ = true;
    CancelExitWork(view_);
    try {
      FinishNightSearch();
    } catch (...) {
      Wh_Log(L"QuickNightPagerRestoreError %08X", winrt::to_hresult());
    }
    if (quickVolume_) {
      quickVolume_->Close();
      quickVolume_.reset();
    }
    quickSlider_ = nullptr;
    quickMute_ = nullptr;
    quickIcon_ = nullptr;
    ddc_.reset();
    for (auto &r : revoke_)
      try {
        r();
      } catch (...) {
      }
    revoke_.clear();
    WatchNativeBrightnessTip(nullptr);
    RestoreNativeBrightness();
    RestoreBatteryFooter();
    openingHeight_.Restore();
    mediaWidget_.Restore();
    footerVisibilityJournal_.Restore();
    tileShapeJournal_.Restore();
    unavailableBrightness_.Restore();
    journal_.Restore();
    view_ = nullptr;
  }
  ~QuickPage() { Restore(); }
};
} // namespace native
