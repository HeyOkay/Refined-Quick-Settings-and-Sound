#define WH_EDITING
#define WH_MOD
#define WH_MOD_ID L"native-model-test"
#include <windhawk_api.h>
#include "quick.h"
#include "settings.h"
#include "tray-order.h"
#include <cstdio>
namespace F = winrt::Windows::Foundation;
struct Store {
  F::PropertyType kind;
  double number = 37;
  F::PropertyType written = F::PropertyType::Empty;
};
struct Property : winrt::implements<Property, native::D::ICustomProperty> {
  std::shared_ptr<Store> store;
  explicit Property(std::shared_ptr<Store> value) : store(std::move(value)) {}
  auto Type() { return winrt::xaml_typename<double>(); }
  winrt::hstring Name() { return L"Volume"; }
  bool CanRead() { return true; }
  bool CanWrite() { return true; }
  native::IInspectable GetValue(native::IInspectable const &) {
    switch (store->kind) {
    case F::PropertyType::Int32:
      return winrt::box_value(int32_t(store->number));
    case F::PropertyType::UInt32:
      return winrt::box_value(uint32_t(store->number));
    case F::PropertyType::Single:
      return winrt::box_value(float(store->number));
    default:
      return winrt::box_value(store->number);
    }
  }
  void SetValue(native::IInspectable const &, native::IInspectable const &value) {
    auto number = value.as<F::IPropertyValue>();
    store->written = number.Type();
    switch (number.Type()) {
    case F::PropertyType::Int32:
      store->number = number.GetInt32();
      break;
    case F::PropertyType::UInt32:
      store->number = number.GetUInt32();
      break;
    case F::PropertyType::Single:
      store->number = number.GetSingle();
      break;
    case F::PropertyType::Double:
      store->number = number.GetDouble();
      break;
    default:
      throw winrt::hresult_invalid_argument();
    }
  }
  native::IInspectable GetIndexedValue(native::IInspectable const &, native::IInspectable const &) {
    return nullptr;
  }
  void SetIndexedValue(native::IInspectable const &, native::IInspectable const &,
                       native::IInspectable const &) {}
};
struct Model : winrt::implements<Model, native::D::ICustomPropertyProvider> {
  std::shared_ptr<Store> store;
  explicit Model(std::shared_ptr<Store> value) : store(std::move(value)) {}
  native::D::ICustomProperty GetCustomProperty(winrt::hstring const &name) {
    return name == L"Volume" ? winrt::make<Property>(store) : nullptr;
  }
  native::D::ICustomProperty GetIndexedProperty(winrt::hstring const &,
                                                native::X::Interop::TypeName const &) {
    return nullptr;
  }
  winrt::hstring GetStringRepresentation() { return L"Native volume test"; }
  native::X::Interop::TypeName Type() {
    return {L"NativeVolumeTest", native::X::Interop::TypeKind::Custom};
  }
};
int main() {
  try {
    {
      using namespace native::tray;
      // 1 and 2 share a UI thread. Window 3 belongs to another thread.
      auto owner = [](std::array<int, 3> bars, int root, int pointer = 0) {
        return TaskbarForIcon(bars, [](int bar) { return bar != 3; },
                              [=](int bar) { return bar == root; },
                              [=](int bar) { return bar == pointer; });
      };
      if (owner({1, 2, 3}, 2) != 2 || owner({2, 3, 1}, 1) != 1 ||
          owner({1, 2, 3}, 2, 1) != 2 || owner({3, 2, 1}, 3) != 0 ||
          owner({1, 2, 3}, 0) != 0 || owner({1, 2, 3}, 0, 2) != 2 ||
          TaskbarForIcon(std::array{1, 3}, [](int bar) { return bar == 1; },
                         [](int) { return false; }, [](int) { return false; }) != 1)
        return 90;
      std::puts("PASS: taskbar owner follows the loaded root, ignores Z-order and rejects ambiguous loads");
      for (auto title : {L"", L"藍牙", L"任意の表示名"}) {
        auto page = DevicePage(L"Bluetooth", title);
        if (ActiveButton(page) != TrayPart::Bluetooth ||
            ActionFor(TrayPart::Bluetooth, page) != PanelAction::Dismiss)
          return 91;
      }
      if (DevicePage(L"Cast", L"Bluetooth") != PanelPage::Other ||
          DevicePage(L"Project", L"") != PanelPage::Other ||
          DevicePage(L"AudioSharing", L"藍牙") != PanelPage::Other ||
          DevicePage(L"", L"Bluetooth") != PanelPage::Bluetooth ||
          DevicePage(L"", L"蓝牙") != PanelPage::Bluetooth ||
          DevicePage(L"", L"藍牙") != PanelPage::Bluetooth ||
          DevicePage(L"", L"") != PanelPage::Other)
        return 92;
      std::puts("PASS: Bluetooth uses the device page type across languages and excludes other wrappers");
      if (EncodeOrder(defaultOrder) != 31245 || DecodeOrder(0) != defaultOrder ||
          EncodeOrder(DecodeOrder(12345)) != 12345)
        return 30;
      auto order = defaultOrder;
      std::sort(order.begin(), order.end());
      int tested = 0;
      do {
        if (DecodeOrder(EncodeOrder(order)) != order)
          return 31;
        for (auto part : order)
          for (auto target : order) {
            auto result = MoveButton(order, part, target);
            if (!std::is_permutation(order.begin(), order.end(), result.begin()) ||
                std::find(result.begin(), result.end(), part) - result.begin() !=
                    std::find(order.begin(), order.end(), target) - order.begin())
              return 32;
            ++tested;
          }
      } while (std::next_permutation(order.begin(), order.end()));
      if (tested != 3000 || DecodeOrder(12245) != defaultOrder || DecodeOrder(-1) != defaultOrder ||
          DecodeOrder(123456) != defaultOrder ||
          EncodeOrder(MoveButton(defaultOrder, TrayPart::Quick, TrayPart::Network)) != 31524)
        return 33;
      ButtonDrag drag{1, 1, 48};
      drag.Move(51.9, 1);
      if (drag.active)
        return 34;
      drag.Move(52, 1);
      if (!drag.active || drag.Preview(1, 32, 32, 160) != 36)
        return 35;
      drag.Move(157, 3);
      if (drag.Preview(1, 32, 32, 160) != 128 || drag.Preview(3, 128, 32, 160) != 96)
        return 36;
      drag.Move(8, 0);
      if (drag.Preview(0, 0, 32, 160) != 32 || drag.Preview(1, 32, 32, 160) != 0)
        return 37;
      ButtonSlide slide;
      slide.Move(0, 32, 100);
      slide.Move(50, 0, 100);
      if (slide.position != 28 || slide.Move(150, 0, 100) || slide.position != 0 ||
          slide.Move(151, 32, 0) || slide.position != 32)
        return 38;
      std::puts("PASS: 3000 tray moves, stored order validation, drag threshold, clamping and reversal");
      for (auto [page, own] : {std::pair{PanelPage::Network, TrayPart::Network},
                               std::pair{PanelPage::Bluetooth, TrayPart::Bluetooth},
                               std::pair{PanelPage::Sound, TrayPart::Sound},
                               std::pair{PanelPage::Quick, TrayPart::Quick}}) {
        if (ActiveButton(page) != own || ActionFor(own, page) != PanelAction::Dismiss)
          return 39;
        TraySelection selection;
        selection.Request(own, 100);
        if (selection.Defer(PanelPage::Closed, 110))
          return 63;
        for (auto intermediate : {PanelPage::Quick, PanelPage::Other, PanelPage::Sound,
                                  PanelPage::Network, PanelPage::Bluetooth})
          if (ActiveButton(intermediate) != own && !selection.Defer(intermediate, 145))
            return 64;
        if (selection.Defer(page, 225) || selection.Defer(PanelPage::Network, 230) ||
            selection.Defer(PanelPage::Quick, 240))
          return 65;
        for (auto button : defaultOrder) {
          if (selection.Request(button, 300, own) != (button != own) ||
              selection.Request(button, 301, TrayPart::None))
            return 72;
          if (ActionFor(button, PanelPage::Closed) != PanelAction::Open)
            return 40;
          if (button != own && ActionFor(button, page) !=
                                   (button == TrayPart::Quick ? PanelAction::SwitchToQuick
                                                             : PanelAction::Open))
            return 41;
        }
      }
      if (ActiveButton(PanelPage::Closed) != TrayPart::None ||
          ActionFor(TrayPart::Quick, PanelPage::Other) != PanelAction::SwitchToQuick)
        return 42;
      std::puts("PASS: active tray button follows the page, repeated clicks dismiss, QS switches from L2");
      std::puts("PASS: another tray button clears selection on press, same-button presses preserve it");
      TraySelection selection;
      selection.Request(TrayPart::Sound, 100);
      selection.Request(TrayPart::Network, 130);
      if (!selection.Defer(PanelPage::Sound, 170) || selection.Defer(PanelPage::Network, 185))
        return 66;
      selection.Request(TrayPart::Bluetooth, 200);
      if (selection.Defer(PanelPage::Quick, 1400))
        return 67;
      selection.Request(TrayPart::Battery, 1500);
      if (selection.Defer(PanelPage::Quick, 1510))
        return 68;
      std::puts("PASS: tray selection skips temporary pages, honors a newer request and expires");
      for (auto page : {PanelPage::Sound, PanelPage::Network, PanelPage::Bluetooth, PanelPage::Quick}) {
        selection.Request(ActiveButton(page), 100);
        if (selection.Defer(page, 120))
          return 69;
        if (!selection.Request(TrayPart::Outside, 200, ActiveButton(page)))
          return 73;
        if (!selection.Defer(page, 210) || !selection.Defer(PanelPage::Other, 250) ||
            !selection.Defer(PanelPage::Quick, 390) || selection.Defer(PanelPage::Closed, 410) ||
            selection.Defer(PanelPage::Quick, 420))
          return 70;
        selection.Request(TrayPart::Outside, 500);
        selection.Request(ActiveButton(page), 520);
        if (selection.Defer(page, 540))
          return 71;
      }
      std::puts("PASS: language dismisses all four tray pages without selecting the transient root");
      selection.Request(TrayPart::Sound, 100);
      if (!selection.Defer(PanelPage::Quick, 225))
        return 74;
      selection.Request(TrayPart::Outside, 260);
      if (!selection.Defer(PanelPage::Closed, 282, false) ||
          !selection.Defer(PanelPage::Sound, 340, false) ||
          selection.Defer(PanelPage::Closed, 520, true) ||
          selection.Defer(PanelPage::Sound, 580, false))
        return 75;
      std::puts("PASS: an interrupted Sound opening stays unselected until the window actually hides");
      QuickReopen reopen;
      reopen.Start(100);
      if (!reopen.Supersede(148) || reopen.Arrived(PanelPage::Closed, 151) ||
          !reopen.Arrived(PanelPage::Quick, 172) || reopen.Arrived(PanelPage::Quick, 174))
        return 76;
      reopen.Start(300);
      if (reopen.Arrived(PanelPage::Quick, 325) || reopen.Supersede(330))
        return 77;
      reopen.Start(400);
      if (!reopen.Supersede(410) || reopen.Arrived(PanelPage::Sound, 431) ||
          reopen.Arrived(PanelPage::Quick, 453))
        return 78;
      reopen.Start(600);
      if (reopen.Supersede(1100) || reopen.Arrived(PanelPage::Quick, 1150))
        return 79;
      std::puts("PASS: a new tray press supersedes only an in-flight Quick Settings reopen");
      for (auto page : {PanelPage::Network, PanelPage::Bluetooth, PanelPage::Sound,
                        PanelPage::Other, PanelPage::Quick, PanelPage::Closed}) {
        for (auto button : defaultOrder) {
          TrayPress press;
          press.Begin(button, page);
          press.Changed(page);
          if (press.dismissed)
            return 60;
          press.Changed(PanelPage::Quick);
          press.Changed(PanelPage::Closed);
          if (press.dismissed != (page != PanelPage::Other && ActiveButton(page) == button))
            return 61;
          press.Begin(button, PanelPage::Closed);
          if (press.dismissed)
            return 62;
        }
      }
      std::puts("PASS: held tray clicks respect the page at press, including transient QS during dismissal");
      TrayPress click;
      for (auto page : {PanelPage::Closed, PanelPage::Sound, PanelPage::Closed}) {
        click.Begin(TrayPart::Sound, page, true);
        click.Changed(PanelPage::Quick);
        click.Changed(PanelPage::Closed);
        if (!click.ReleaseSound(true, false, true) || (click.dismiss == PanelPage::Sound) !=
            (page == PanelPage::Sound) || click.ReleaseSound(false, false, true) ||
            click.ReleaseSound(true, true, true) || click.ReleaseSound(true, false, false))
          return 80;
      }
      click.Begin(TrayPart::Sound, PanelPage::Closed, false);
      if (click.ReleaseSound(true, false, true))
        return 81;
      click.Begin(TrayPart::Network, PanelPage::Closed, true);
      if (click.ReleaseSound(true, false, true))
        return 82;
      std::puts("PASS: Sound releases preserve rapid open-close-open and ignore drag, cancel and other targets");
      for (auto page : {PanelPage::Sound, PanelPage::Quick}) {
        click.Begin(ActiveButton(page), page, true, page);
        click.Changed(PanelPage::Closed);
        if (click.dismiss != PanelPage::Closed || click.dismissed)
          return 83;
      }
      std::puts("PASS: a new click during Sound or QS exit survives the previous hide");
      click.Begin(TrayPart::Quick, PanelPage::Quick, false, PanelPage::Quick);
      if (ActionFor(TrayPart::Quick, PanelPage::Quick, click.reopening) != PanelAction::WaitForQuickHide ||
          ActionFor(TrayPart::Quick, PanelPage::Closed, click.reopening) != PanelAction::Open ||
          ActionFor(TrayPart::Quick, PanelPage::Quick) != PanelAction::Dismiss ||
          ActionFor(TrayPart::Quick, PanelPage::Sound) != PanelAction::SwitchToQuick ||
          ActionFor(TrayPart::Bluetooth, PanelPage::Quick, true) != PanelAction::Open)
        return 106;
      std::puts("PASS: a third QS click waits only while the previous root is closing");
      SoundLaunch launch;
      launch.Sent(100);
      if (launch.Press(PanelPage::Quick, 220) != PanelPage::Sound ||
          launch.Press(PanelPage::Quick, 250) != PanelPage::Quick)
        return 84;
      launch.Sent(300);
      if (launch.Press(PanelPage::Closed, 340) != PanelPage::Closed)
        return 85;
      launch.AfterHide(400);
      if (launch.Changed(PanelPage::Quick, false, 455) ||
          !launch.Changed(PanelPage::Closed, true, 460) ||
          launch.Changed(PanelPage::Closed, true, 470))
        return 86;
      launch.AfterHide(550);
      launch.Press(PanelPage::Sound, 560);
      if (launch.Changed(PanelPage::Closed, true, 570))
        return 87;
      std::puts("PASS: incoming Sound, interrupted close and superseded reopen each have one action");
      for (double dpi : {1., 1.25, 1.5, 1.75, 2.}) {
        double x = 1754.4, y = 0;
        auto edge = std::round((x + 32) * dpi);
        if (!InTrayButton(edge - 1, 0, x, y, 32, 48, dpi) ||
            InTrayButton(edge, 0, x, y, 32, 48, dpi) ||
            !InTrayButton(edge, 0, x + 32, y, 32, 48, dpi) ||
            InTrayButton(std::round(x * dpi) - 1, 0, x, y, 32, 48, dpi) ||
            InTrayButton(edge, 48 * dpi, x + 32, y, 32, 48, dpi) ||
            InTrayButton(0, 0, 0, 0, 0, 48, dpi))
          return 43;
      }
      std::puts("PASS: taskbar hit targets exclude neighbors and share rounded boundaries at 100-200%");
      for (auto dpi : {1., 1.25, 1.5, 1.75, 2.}) {
        const auto bounds = SoundBounds(std::lround(1754.4 * dpi), 0,
                                        std::lround(1786.4 * dpi), std::lround(48 * dpi));
        for (long x = std::lround(1754.4 * dpi) - 1; x <= std::lround(1786.4 * dpi); ++x)
          for (long y : {-1L, 0L, std::lround(48 * dpi) - 1, std::lround(48 * dpi)})
            if (InSoundBounds(bounds, x, y) != InTrayButton(x, y, 1754.4, 0, 32, 48, dpi))
              return 70;
      }
      if (InSoundBounds(0, 0, 0) || SoundBounds(-1, 0, 10, 10) || SoundBounds(0, 0, 65536, 10) ||
          SoundBounds(1, 1, 1, 2) || !InSoundBounds(SoundBounds(0, 40000, 50, 40020), 30, 40008))
        return 71;
      std::puts("PASS: shared Sound bounds follow reordered buttons and reject malformed rectangles");
    }
    using Right = sound::SystemVolumeRight;
    auto defaults = sound::ParseSoundOptions(L"", L"", L"", L"");
    auto customized = sound::ParseSoundOptions(L"auto", L"deviceSettings", L"deviceSettings", L"disabled");
    auto percentages = sound::ParseSoundOptions(L"auto", L"percentage", L"percentage", L"enabled");
    auto system = sound::ParseSoundOptions(L"disabled", L"other", L"soundSettings", L"enabled");
    sound::Snapshot input;
    if (!defaults.microphoneAuto || defaults.microphoneDeviceSettings || !defaults.spatialSound ||
        defaults.systemVolumeRight != Right::SoundSettings || defaults.SettingsInHeader() ||
        !customized.microphoneAuto || !customized.microphoneDeviceSettings || customized.spatialSound ||
        customized.systemVolumeRight != Right::DeviceSettings || !customized.SettingsInHeader() ||
        percentages.microphoneDeviceSettings || percentages.systemVolumeRight != Right::Percentage ||
        !percentages.SettingsInHeader() || system.microphoneAuto ||
        system.microphoneDeviceSettings || system.SettingsInHeader() ||
        sound::ShowMicrophoneRow(customized, input)) {
      std::puts("FAIL: Volume rows must use the selected trailing controls and show one Sound settings button");
      return 13;
    }
    input.inputId = L"{0.0.1.00000000}.{aaaaaaaa-0000-1111-2222-bbbbbbbbbbbb}";
    if (sound::ShowMicrophoneRow(customized, input)) {
      std::puts("FAIL: A microphone without a usable level control gets a slider");
      return 13;
    }
    input.inputVolumeAvailable = true;
    if (!sound::ShowMicrophoneRow(customized, input) ||
        !sound::ShowMicrophoneRow(defaults, input) || sound::ShowMicrophoneRow(system, input) ||
        !sound::AudioDevicePropertiesUri(L"").empty() ||
        sound::AudioDevicePropertiesUri(input.inputId) !=
            L"ms-settings:sound-properties?endpointId={0.0.1.00000000}.{aaaaaaaa-0000-1111-2222-bbbbbbbbbbbb}") {
      std::puts("FAIL: The input row and its link must target the available selected microphone");
      return 13;
    }
    std::puts("PASS: Sound options preserve defaults, gate the microphone row and link to the selected endpoint");
    input.inputVolume = .64f;
    input.inputMuted = true;
    if (sound::EndpointVolumePercent(input.inputVolume, input.inputMuted) != 0 ||
        input.inputVolume != .64f) {
      std::puts("FAIL: a muted endpoint must display zero and retain its stored level");
      return 14;
    }
    input.inputMuted = false;
    if (sound::EndpointVolumePercent(input.inputVolume, input.inputMuted) != 64) {
      std::puts("FAIL: unmuting must show the stored endpoint level");
      return 14;
    }
    std::puts("PASS: muting displays zero and unmuting restores the displayed endpoint level");
    if (!sound::CanResetVolume(0) || !sound::CanResetVolume(57) ||
        sound::CanResetVolume(100) || sound::CanResetVolume(NAN) ||
        sound::CanResetVolume(0, true) || !sound::CanResetVolume(57, true)) {
      std::puts("FAIL: A visible numeric volume below 100 must reset, including zero when shown");
      return 14;
    }
    std::puts("PASS: A visible numeric volume can be reset from zero or a partial level");
    {
      // Preserve explicit choices from 0.9.13 even when the new defaults differ.
      std::map<std::wstring, int> numbers{{L"taskbar.openSoundFromVolumeIcon", 1},
                                         {L"taskbar.middleClickMute", 0},
                                         {L"taskbar.separateButtons", 0},
                                         {L"quickSettings.hideMediaWidget", 0},
                                         {L"sound.volumeWheelStep", 2},
                                         {L"quickSoundAccess", 0},
                                         {L"volumeWheelStep", 7}};
      std::map<std::wstring, std::wstring> strings{
          {L"quickSettings.brightnessMode", L"auto"}, {L"brightnessMode", L"disabled"},
          {L"quickSettings.tileRows", L"2"}, {L"quickSettings.tileShape", L"default"},
          {L"sound.selectorShape", L"default"}, {L"sound.microphoneVolumeMode", L"disabled"},
          {L"sound.spatialSoundMenu", L"enabled"}, {L"sound.systemVolumeRight", L"soundSettings"},
          {L"quickSettings.additionalShortcuts.shortcut1", L"apps"},
          {L"quickSettings.shortcut1", L"none"}, {L"hiddenApplications[0]", L"Old.exe"}};
      auto readInt = [&](PCWSTR key) { return numbers[key]; };
      auto readString = [&](PCWSTR key) { return strings[key]; };
      auto settings = native::ReadPanelSettings(readInt, readString);
      using Shortcut = sound::QuickShortcut;
      if (!settings.quickSoundAccess || settings.trayMiddleClickMute || settings.separateTrayButtons ||
          settings.volumeWheelStep != 2 ||
          !settings.brightnessEnabled || settings.hideMediaWidget || settings.quickActionRows != 2 ||
          settings.pillQuickTiles ||
          settings.pillSoundPickers || settings.sound.microphoneAuto || !settings.sound.spatialSound ||
          settings.sound.systemVolumeRight != Right::SoundSettings ||
          settings.quickShortcuts != sound::QuickShortcutSlots{} || !settings.hidden.empty()) {
        std::puts("FAIL: Explicit settings were overridden by new defaults or legacy keys");
        return 16;
      }
      numbers[L"taskbar.openSoundFromVolumeIcon"] = 0;
      numbers[L"taskbar.middleClickMute"] = 1;
      numbers[L"taskbar.separateButtons"] = 1;
      numbers[L"sound.volumeWheelStep"] = 11;
      numbers[L"quickSettings.hideMediaWidget"] = 1;
      strings[L"quickSettings.brightnessMode"] = L"disabled";
      strings[L"quickSettings.tileRows"] = L"4";
      strings[L"quickSettings.tileShape"] = L"pills";
      strings[L"sound.selectorShape"] = L"pills";
      strings[L"sound.microphoneVolumeMode"] = L"auto";
      strings[L"sound.spatialSoundMenu"] = L"disabled";
      strings[L"sound.systemVolumeRight"] = L"percentage";
      strings[L"quickSettings.additionalShortcuts.shortcut2"] = L"notifications";
      strings[L"quickSettings.additionalShortcuts.shortcut3"] = L"display";
      strings[L"quickSettings.additionalShortcuts.shortcut4"] = L"graphics";
      strings[L"quickSettings.additionalShortcuts.shortcut5"] = L"update";
      strings[L"sound.hiddenApplications[0]"] = L"New.exe";
      strings[L"sound.hiddenApplications[32]"] = L"Final.exe";
      strings[L"sound.hiddenApplications[65]"] = L"BeyondGap.exe";
      settings = native::ReadPanelSettings(readInt, readString);
      if (settings.quickSoundAccess || !settings.trayMiddleClickMute || !settings.separateTrayButtons ||
          settings.volumeWheelStep != 11 ||
          settings.brightnessEnabled || !settings.hideMediaWidget || settings.quickActionRows != 4 ||
          !settings.pillQuickTiles ||
          !settings.pillSoundPickers || !settings.sound.microphoneAuto || settings.sound.spatialSound ||
          settings.sound.systemVolumeRight != Right::Percentage ||
          settings.quickShortcuts != sound::QuickShortcutSlots{
              Shortcut::Notifications, Shortcut::None, Shortcut::Graphics, Shortcut::Update} ||
          settings.hidden != std::vector<std::wstring>{L"new.exe", L"final.exe"}) {
        std::puts("FAIL: Grouped preferences or sparse hidden-app rows were not applied");
        return 16;
      }
      for (int i = 0; i < 33; ++i) {
        auto index = std::to_wstring(i);
        strings[L"sound.hiddenApplications[" + index + L"]"] = L"App" + index + L".exe";
      }
      settings = native::ReadPanelSettings(readInt, readString);
      if (settings.hidden.size() != 33 || settings.hidden.back() != L"app32.exe") {
        std::puts("FAIL: a full hidden-app list was truncated at 32 entries");
        return 16;
      }
      std::puts("PASS: grouped preferences ignore old keys and preserve long and sparse hidden-app lists");
    }
    {
      using Probe = sound::InputVolumeProbe;
      sound::InputVolumeRetry retry;
      size_t attempt = 0;
      for (int delay : {1, 2, 4, 8, 8}) {
        if (retry.Delay(Probe::Failed).count() != delay) {
          std::printf("FAIL: microphone retry %zu had the wrong delay\n", ++attempt);
          return 15;
        }
        ++attempt;
      }
      if (retry.Delay(Probe::Idle).count() != 0 || retry.Delay(Probe::Failed).count() != 1 ||
          retry.Delay(Probe::Poll).count() != 1 || retry.Delay(Probe::Failed).count() != 1 ||
          !sound::UnsupportedInputVolume(E_NOTIMPL) || !sound::UnsupportedInputVolume(E_NOINTERFACE) ||
          !sound::UnsupportedInputVolume(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)) ||
          sound::UnsupportedInputVolume(HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED))) {
        std::puts("FAIL: microphone retry must reset on recovery and distinguish unsupported endpoints");
        return 15;
      }
      std::puts("PASS: microphone failures back off and stop polling after recovery or unsupported results");
    }
    if (sound::FittedGlyphSize(1.) != 16 || sound::FittedGlyphSize(1.1) != 16 ||
        sound::FittedGlyphSize(1.249) != 16 || sound::FittedGlyphSize(1.25) != 13.6 ||
        sound::FittedGlyphSize(1.5) != 13.6 || sound::FittedGlyphSize(2.) != 13.6) {
      std::puts("FAIL: fitted glyph size must change only at 125 percent scale");
      return 18;
    }
    // Measured silhouettes on the 125% taskbar. Allow half a device pixel
    // for centering an odd-width path inside an even-width slot.
    for (auto [state, center] : std::array<std::pair<PCWSTR, double>, 5>{{
             {L"Volume_00", 14.5}, {L"Volume_01", 16.5}, {L"Volume_33", 18.5},
             {L"Volume_66", 20.}, {L"Mute", 19.5}}}) {
      auto x = center + sound::SpeakerOffset(state, 1.25) * 1.25;
      if (std::abs(x - 20.) > .51 || !std::isfinite(sound::SpeakerOffset(state, 0))) {
        std::puts("FAIL: animated speaker centering");
        return 18;
      }
      for (double scale : {1., 1.25, 1.5, 1.75, 2.}) {
        double pixels = sound::SpeakerOffset(state, scale) * scale;
        if (std::abs(pixels - std::round(pixels)) > 1e-6 ||
            sound::SpeakerOffset(L"Disabled", scale) != 0.) {
          std::puts("FAIL: speaker alignment at fractional DPI");
          return 18;
        }
      }
    }
    std::puts("PASS: fitted glyphs retain native size below 125 percent scale and center animated speakers in both panels and tray");

    if (!sound::BatteryFooterAction(L"Microsoft.QuickAction.PowerBattery", L"", false) ||
        !sound::BatteryFooterAction(L"", L"ms-settings:batterysaver", false) ||
        !sound::BatteryFooterAction(L"", L"", true) ||
        sound::BatteryFooterAction(L"Microsoft.QuickAction.WiFi", L"", true) ||
        sound::BatteryFooterAction(L"", L"ms-settings:network-wifi", false) ||
        sound::BatteryFooterAction(L"", L"", false)) {
      std::puts("FAIL: only battery footer commands may move into Quick Settings");
      return 17;
    }
    std::puts("PASS: battery footer rejects Wi-Fi, unknown and empty commands");
    for (double scale : {1., 1.25, 1.5, 2.}) {
      for (double top : {0., .4, 12.5, 27.2}) {
        double baseline = 14.7, target = 15.2;
        auto correction = sound::BaselineCorrection(top, baseline, target, scale);
        auto actual = (top + baseline + correction) * scale;
        if (std::abs(actual - std::round(actual)) > 1e-8 ||
            std::abs(actual - (top + target) * scale) > .500001) {
          std::puts("FAIL: text baseline is not snapped to the physical pixel grid");
          return 16;
        }
      }
    }
    std::puts("PASS: text baselines snap absolute positions at fractional display scales");
    auto soundRequest = native::SoundRequestToken(0xfffffff0, 1);
    if (soundRequest == native::SoundRequestToken(0xfffffff0, 2) ||
        native::SoundEventMatchesRequest(soundRequest, 0xffffffef) ||
        !native::SoundEventMatchesRequest(soundRequest, 0xfffffff0) ||
        !native::SoundEventMatchesRequest(soundRequest, 1)) {
      std::puts("FAIL: Sound request ignores earlier shell events across tick wraparound");
      return 9;
    }
    std::puts("PASS: Sound request tokens distinguish taps and reject stale shell events");
    native::originalSetQuickRows = [](void *grid, int rows) { *static_cast<int *>(grid) = rows; };
    native::updateQuickExtent = [](void *) {};
    native::modSettings.quickActionRows = 1;
    int nativeGrid = 0;
    native::KeepQuickRows(&nativeGrid, 2);
    if (nativeGrid != 2) {
      std::puts("FAIL: Quick Settings rows were overridden before the grid was tracked");
      return 10;
    }
    int secondGrid = 2;
    if (!native::TrackQuickRows(&nativeGrid, nativeGrid, 1) ||
        !native::TrackQuickRows(&secondGrid, secondGrid, 3)) {
      std::puts("FAIL: Quick Settings grids did not acquire separate overrides");
      return 10;
    }
    native::KeepQuickRows(&nativeGrid, 2);
    native::KeepQuickRows(&secondGrid, 2);
    if (nativeGrid != 1 || secondGrid != 3) {
      std::puts("FAIL: Quick Settings grids did not apply their selected row counts");
      return 10;
    }
    native::KeepQuickRows(&secondGrid, 1);
    native::RestoreQuickRows(&nativeGrid);
    native::RestoreQuickRows(&secondGrid);
    if (nativeGrid != 2 || secondGrid != 1) {
      std::puts("FAIL: Quick Settings grids did not restore the latest native row counts");
      return 10;
    }
    native::KeepQuickRows(&secondGrid, 2);
    if (secondGrid != 2) {
      std::puts("FAIL: Quick Settings still overrides rows after restoration");
      return 10;
    }
    std::puts("PASS: Quick Settings preserves and restores the native row count per grid");
    using Shortcut = sound::QuickShortcut;
    auto buttons = sound::QuickShortcuts(
        {Shortcut::None, Shortcut::Power, Shortcut::Display, Shortcut::Power}, false);
    auto withoutDisplay = sound::QuickShortcuts(
        {Shortcut::Network, Shortcut::NetworkSettings, Shortcut::None, Shortcut::Bluetooth}, true);
    auto empty = sound::QuickShortcuts(
        {Shortcut::Display, sound::ParseQuickShortcut(L"display"), sound::ParseQuickShortcut(L"night")}, true);
    auto added = sound::QuickShortcuts(
        {sound::ParseQuickShortcut(L"notifications"), sound::ParseQuickShortcut(L"graphics"),
         sound::ParseQuickShortcut(L"networkSettings"), sound::ParseQuickShortcut(L"update")}, false);
    if (sound::QuickShortcuts({}, false) != std::vector{Shortcut::Display} ||
        !sound::QuickShortcuts({}, true).empty() ||
        buttons != std::vector{Shortcut::Display, Shortcut::Power} ||
        withoutDisplay != std::vector{Shortcut::Network, Shortcut::NetworkSettings,
                                      Shortcut::Bluetooth} ||
        !empty.empty() ||
        added != std::vector{Shortcut::Display, Shortcut::Notifications, Shortcut::Graphics,
                             Shortcut::NetworkSettings, Shortcut::Update} ||
        sound::ParseQuickShortcut(L"display") != Shortcut::None ||
        sound::ParseQuickShortcut(L"power") != Shortcut::Power ||
        sound::ParseQuickShortcut(L"apps") != Shortcut::Apps ||
        sound::ParseQuickShortcut(L"unknown") != Shortcut::None) {
      std::puts("FAIL: Quick Settings shortcut order and visibility");
      return 5;
    }
    std::puts("PASS: Display is automatic and four extra shortcuts skip gaps and duplicates");
    sound::WheelVolume wheel;
    if (sound::VolumeWheelStep(0) != 2 || sound::VolumeWheelStep(7) != 7 ||
        wheel.Next(50, 0, 100, 120, 2) != 52 ||
        wheel.Next(99, 0, 100, 240, 7) != 100 ||
        wheel.Next(50, 0, 100, 30, 2) != 50 ||
        wheel.Next(50, 0, 100, 30, 2) != 51 ||
        wheel.Next(51, 0, 100, -120, 2) != 49) {
      std::puts("FAIL: Volume wheel defaults, bounds and partial detents");
      return 6;
    }
    std::vector<std::wstring> names;
    sound::AddHiddenApp(names, L"  Foo, Inc. ");
    sound::AddHiddenApp(names, L" ");
    sound::AddHiddenApp(names, L"STEAM.exe");
    if (names != std::vector<std::wstring>{L"foo, inc.", L"steam.exe"}) {
      std::puts("FAIL: Hidden app rows must keep punctuation and skip blanks");
      return 7;
    }
    std::puts("PASS: Volume wheel and hidden app setting behavior");
    using IconSwitch = bool native::ModSettings::*;
    const std::pair<std::wstring_view, IconSwitch> iconSwitches[] = {
        {L"alternativeIcons.mixer.quick", &native::ModSettings::altQuickMixer},
        {L"alternativeIcons.mixer.sound", &native::ModSettings::altSoundMixer},
        {L"alternativeIcons.volume.taskbar", &native::ModSettings::altTrayVolume},
        {L"alternativeIcons.volume.quick", &native::ModSettings::altQuickVolume},
        {L"alternativeIcons.volume.sound", &native::ModSettings::altSoundVolume},
        {L"alternativeIcons.volume.apps", &native::ModSettings::altAppUnmute},
        {L"alternativeIcons.ethernet.taskbar", &native::ModSettings::altTrayEthernet},
        {L"alternativeIcons.gear.sound", &native::ModSettings::altSoundGear},
    };
    native::ModSettings icons;
    auto iconDefault = [](std::wstring_view key) {
      return key != L"alternativeIcons.ethernet.taskbar";
    };
    native::ReadAlternativeIcons(icons, iconDefault);
    if (icons != native::ModSettings{}) {
      std::puts("FAIL: Only Ethernet should use the Windows icon by default");
      return 8;
    }
    for (auto const &[key, member] : iconSwitches) {
      native::ModSettings expected;
      expected.*member = !(expected.*member);
      native::ReadAlternativeIcons(icons, [key, iconDefault](PCWSTR name) {
        return iconDefault(name) != (std::wstring_view(name) == key);
      });
      if (icons != expected) {
        std::puts("FAIL: An alternative icon switch did not control its own location");
        return 8;
      }
    }
    std::puts("PASS: Integer icon switches preserve defaults and toggle locations independently");
    auto initial = native::ReadPanelSettings([](std::wstring_view key) {
      if (key == L"sound.volumeWheelStep")
        return 2;
      return key == L"alternativeIcons.ethernet.taskbar" ? 0 : 1;
    }, [](PCWSTR) { return std::wstring{}; });
    if (initial != native::ModSettings{} || !initial.separateTrayButtons || !initial.trayMiddleClickMute ||
        !initial.hideMediaWidget || initial.quickActionRows != 3 || !initial.pillQuickTiles ||
        !initial.pillSoundPickers || !initial.sound.microphoneAuto || initial.altTrayEthernet) {
      std::puts("FAIL: First-run panel, tray and icon defaults disagree");
      return 89;
    }
    std::puts("PASS: First-run panel, tray and icon defaults agree");
    if (sound::VolumeIcon(.5f, true) != -1 || sound::VolumeIcon(0.f, false) != 0 ||
        sound::VolumeIcon(.1f, false) != 1 || sound::VolumeIcon(.5f, false) != 2 ||
        sound::VolumeIcon(1.f, false) != 3) {
      std::puts("FAIL: Speaker glyph states distinguish zero volume from mute");
      return 9;
    }
    std::puts("PASS: Speaker glyph states distinguish zero volume from mute");
    auto state = [](float value, bool muted = false) {
      return std::wstring_view(sound::VolumeState(value, muted));
    };
    if (state(.46f) != L"Volume_33" || state(.46f, true) != L"Mute" ||
        state(0) != L"Volume_00" || state(.33f) != L"Volume_01" ||
        state(.66f) != L"Volume_33" || state(.67f) != L"Volume_66") {
      std::puts("FAIL: Incorrect shared speaker state");
      return 9;
    }
    std::puts("PASS: QS, Sound and tray share speaker states, including 46 percent and mute");
    winrt::init_apartment();
    for (auto kind : {F::PropertyType::Int32, F::PropertyType::UInt32, F::PropertyType::Single,
                      F::PropertyType::Double}) {
      auto store = std::make_shared<Store>(Store{kind});
      auto model = winrt::make<Model>(store);
      if (!native::SetNumber(model, L"Volume", 0) || store->number != 0 || store->written != kind)
        return 1;
      if (!native::SetNumber(model, L"Volume", 37) || store->number != 37 || store->written != kind)
        return 2;
    }
    std::puts("PASS: native model writes preserve Int32/UInt32/Single/Double types; zero and "
              "restore; no slider binding overwritten");
    return 0;
  } catch (winrt::hresult_error const &error) {
    std::printf("FAIL: %08X\n", unsigned(error.code().value));
    return 3;
  }
}
