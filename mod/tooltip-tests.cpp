#define WH_EDITING
#define WH_MOD
#define WH_MOD_ID L"native-tooltip-lifetime-test"
#include <windhawk_api.h>
#include "slider-look.h"
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <cstdio>
#include <stdexcept>

namespace native {
void Check(bool value, char const *message) {
  if (!value)
    throw std::runtime_error(message);
}
void LifetimeTests() {
  // Retain a real Windows Slider throughout cleanup, as the shell can retain
  // an old Sound page. These controls are never attached to a visible window.
  C::Slider retained;
  retained.IsThumbToolTipEnabled(false);
  {
    Journal journal;
    std::vector<std::function<void()>> revoke;
    std::weak_ptr<NativeSliderToolTip> weak;
    {
      auto state = UseNativeSliderToolTip(retained, journal);
      weak = state;
      revoke.push_back([state] { state->Stop(); });
    }
    Check(!weak.expired(), "page cleanup must own the live tooltip handle");
    // Same sequence as SoundPage::Abandon: revoke events, discard undo.
    for (auto &cleanup : revoke)
      cleanup();
    revoke.clear();
    journal.undo.clear();
    journal.saved.clear();
    Check(weak.expired(), "abandoned Slider still retains tooltip callbacks");
    Check(retained.IsThumbToolTipEnabled(), "Abandon restored the page's properties");
    Check(slider_tooltip::owners.empty(), "abandoned thumb remains registered");
    std::puts("PASS: retained Slider releases tooltip state on Abandon without page restoration");
  }
  retained.IsThumbToolTipEnabled(false);
  {
    Journal journal;
    auto state = UseNativeSliderToolTip(retained, journal);
    state->Stop();
    state->Stop();
    state->Refresh();
    state->CheckTemplate();
    state->Fit();
    state->Material();
    Check(!state->loaded && !state->layout && !state->opened && !state->themeChanged,
          "late callbacks reattached stopped tooltip events");
    Check(slider_tooltip::owners.empty(), "late callbacks registered a stopped tooltip");
    journal.Restore();
    Check(!retained.IsThumbToolTipEnabled(), "normal Restore lost the original slider property");
    std::puts("PASS: Stop is idempotent and late callbacks cannot reattach; normal Restore remains intact");
  }
  {
    Journal journal;
    std::weak_ptr<NativeSliderToolTip> weak;
    {
      auto state = UseNativeSliderToolTip(retained, journal);
      weak = state;
    }
    journal.undo.clear();
    journal.saved.clear();
    Check(weak.expired(), "dropping a partially prepared page leaks its tooltip state");
    Check(slider_tooltip::owners.empty(), "RAII cleanup left a registered thumb");
    std::puts("PASS: releasing the owner cleans callbacks even without an explicit Stop");
  }
}
}
int main() {
  try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    auto xaml = winrt::Windows::UI::Xaml::Hosting::WindowsXamlManager::InitializeForCurrentThread();
    native::LifetimeTests();
    std::fflush(stdout);
    xaml.Close();
    return 0;
  } catch (winrt::hresult_error const &error) {
    std::printf("FAIL: Windows XAML test error 0x%08X\n", unsigned(error.code().value));
  } catch (std::exception const &error) {
    std::printf("FAIL: %s\n", error.what());
  }
  std::fflush(stdout);
  return 1;
}
