#define WH_EDITING
#define WH_MOD
#define WH_MOD_ID L"native-tooltip-lifetime-test"
#include <windhawk_api.h>
#include "slider-look.h"
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace native {
void Check(bool value, char const *message) {
  if (!value)
    throw std::runtime_error(message);
}
void CheckRegistriesEmpty(char const *message) {
  std::lock_guard lock(slider_tooltip::ownersMutex);
  Check(slider_tooltip::owners.empty() && slider_tooltip::enteredHandlers.empty(), message);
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
    CheckRegistriesEmpty("abandoned thumb or native delegate remains registered");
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
    CheckRegistriesEmpty("late callbacks registered a stopped tooltip or delegate");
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
    CheckRegistriesEmpty("RAII cleanup left a registered thumb or native delegate");
    std::puts("PASS: releasing the owner cleans callbacks even without an explicit Stop");
  }
}

using DeviceType = winrt::Windows::Devices::Input::PointerDeviceType;
struct TestPointer : winrt::implements<TestPointer, X::Input::IPointer> {
  DeviceType device;
  explicit TestPointer(DeviceType value) : device(value) {}
  uint32_t PointerId() { return 1; }
  DeviceType PointerDeviceType() { return device; }
  bool IsInContact() { return false; }
  bool IsInRange() { return true; }
};
// Used only by our eligibility predicate. The real Windows native delegate
// must never be invoked with this synthetic event object.
struct TestPointerArgs : winrt::implements<TestPointerArgs, X::Input::IPointerRoutedEventArgs> {
  X::Input::Pointer pointer{nullptr};
  int reads = 0;
  explicit TestPointerArgs(DeviceType value)
      : pointer(winrt::make<TestPointer>(value).as<X::Input::Pointer>()) {}
  X::Input::Pointer Pointer() { ++reads; return pointer; }
  winrt::Windows::System::VirtualKeyModifiers KeyModifiers() { return {}; }
  bool Handled() { return false; }
  void Handled(bool) {}
  winrt::Windows::UI::Input::PointerPoint GetCurrentPoint(X::UIElement const &) {
    throw winrt::hresult_error(E_NOTIMPL);
  }
  winrt::Windows::Foundation::Collections::IVector<winrt::Windows::UI::Input::PointerPoint>
  GetIntermediatePoints(X::UIElement const &) { throw winrt::hresult_error(E_NOTIMPL); }
};
struct TestGlobals {
  slider_tooltip::AddEntered add = slider_tooltip::originalAdd;
  slider_tooltip::InvokeEntered invoke = slider_tooltip::originalInvoke;
  slider_tooltip::Parameters parameters = slider_tooltip::originalParameters;
  bool stoppingBefore = stopping;
  ~TestGlobals() {
    slider_tooltip::originalAdd = add;
    slider_tooltip::originalInvoke = invoke;
    slider_tooltip::originalParameters = parameters;
    stopping = stoppingBefore;
    slider_tooltip::immediate = false;
    std::lock_guard lock(slider_tooltip::ownersMutex);
    slider_tooltip::owners.clear();
    slider_tooltip::enteredHandlers.clear();
  }
};
// Change one public ABI cell only in this isolated test process. Restoring it
// is mandatory even if a registration/binding assertion throws.
struct TestVTableSlot {
  void **slot;
  void *original;
  static void Exchange(void **slot, void *value) {
    DWORD protection;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_EXECUTE_READWRITE, &protection))
      winrt::throw_last_error();
    InterlockedExchangePointer(slot, value);
    DWORD ignored;
    if (!VirtualProtect(slot, sizeof(*slot), protection, &ignored))
      winrt::throw_last_error();
  }
  TestVTableSlot(void **address, void *replacement) : slot(address), original(*address) {
    Exchange(slot, replacement);
  }
  ~TestVTableSlot() {
    try { Exchange(slot, original); } catch (...) { std::abort(); }
  }
};
inline slider_tooltip::AddEntered realAdd = nullptr;
inline int registrations = 0;
HRESULT WINAPI CountNativeRegistration(void *self, void *handler, winrt::event_token *token) {
  ++registrations;
  return realAdd(self, handler, token);
}
HRESULT WINAPI RejectRegistration(void *, void *, winrt::event_token *) { return E_FAIL; }
BOOL WINAPI RejectParameters(UINT, UINT, PVOID, UINT) { return FALSE; }
UINT ReadHover() {
  UINT value = 0xabcdef;
  Check(slider_tooltip::ParametersInfo(SPI_GETMOUSEHOVERTIME, 0, &value, 0), "hover query failed");
  return value;
}
inline std::vector<UINT> observations;
inline std::function<void()> nestedInvoke;
inline bool insideNested = false;
HRESULT WINAPI ProbeInvoke(void *, void *, void *) {
  observations.push_back(ReadHover());
  if (nestedInvoke && !insideNested) {
    insideNested = true;
    nestedInvoke();
    insideNested = false;
    observations.push_back(ReadHover());
  }
  return S_OK;
}
void NoPdbTests() {
  TestGlobals globals;
  slider_tooltip::originalParameters = SystemParametersInfoW;
  UINT baseline = 0;
  Check(SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &baseline, 0), "system baseline query failed");
  Check(baseline != 0, "test needs a nonzero native hover baseline");
  P::Thumb thumb;
  C::ToolTip tooltip;
  tooltip.Content(winrt::box_value(L"50"));
  C::ToolTipService::SetToolTip(thumb, tooltip);
  auto ui = thumb.as<X::IUIElement>();
  auto slot = *reinterpret_cast<void ***>(winrt::get_abi(ui)) + 63;
  realAdd = reinterpret_cast<slider_tooltip::AddEntered>(*slot);
  Check(slider_tooltip::WindowsTarget(reinterpret_cast<void *>(realAdd)), "native Thumb ABI is not owned by Windows XAML");
  slider_tooltip::originalAdd = CountNativeRegistration;
  X::Input::PointerEventHandler nativeHandler{nullptr};
  {
    TestVTableSlot patch(slot, reinterpret_cast<void *>(slider_tooltip::AddPointerEntered));
    auto before = registrations;
    nativeHandler = slider_tooltip::CaptureRegisteredEntered(thumb);
    Check(nativeHandler && registrations == before + 1, "native tooltip did not register through the public Thumb ABI");
    Check(C::ToolTipService::GetToolTip(thumb) == tooltip &&
          thumb.ReadLocalValue(C::ToolTipService::ToolTipProperty()) == tooltip,
          "native delegate capture changed the local tooltip value");
    Check(slider_tooltip::WindowsTarget((*reinterpret_cast<void ***>(winrt::get_abi(nativeHandler)))[3]),
          "capture returned a DLL-owned replacement delegate");
  }
  Check(*slot == reinterpret_cast<void *>(realAdd), "native ABI cell was not restored");
  std::puts("PASS: native Thumb registration is captured through the public ABI without replacing its Windows delegate");
  {
    C::Grid source;
    source.Tag(tooltip);
    D::Binding binding;
    binding.Source(source);
    binding.Path(X::PropertyPath(L"Tag"));
    binding.Mode(D::BindingMode::OneWay);
    auto property = C::ToolTipService::ToolTipProperty();
    thumb.SetBinding(property, binding);
    auto expression = thumb.GetBindingExpression(property);
    Check(expression && expression.ParentBinding() == binding, "fixture tooltip binding was not installed");
    {
      TestVTableSlot patch(slot, reinterpret_cast<void *>(slider_tooltip::AddPointerEntered));
      auto captured = slider_tooltip::CaptureRegisteredEntered(thumb);
      auto restored = thumb.GetBindingExpression(property);
      Check(captured && restored && restored.ParentBinding() == binding &&
            C::ToolTipService::GetToolTip(thumb) == tooltip,
            "capture restored only the current value instead of the original binding");
      nativeHandler = captured;
    }
    thumb.ClearValue(property);
  }
  CheckRegistriesEmpty("capture unexpectedly left a registered owned thumb/delegate");
  std::puts("PASS: native tooltip capture restores the exact attached binding and its current value");
  {
    C::ToolTipService::SetToolTip(thumb, tooltip);
    X::Input::PointerEventHandler cleanupHandler{nullptr};
    {
      TestVTableSlot patch(slot, reinterpret_cast<void *>(slider_tooltip::AddPointerEntered));
      cleanupHandler = slider_tooltip::CaptureRegisteredEntered(thumb);
    }
    Check(bool(cleanupHandler), "cleanup fixture did not capture a native handler");
    auto nativeInvoke = (*reinterpret_cast<void ***>(winrt::get_abi(cleanupHandler)))[3];
    auto registrationCount = registrations;
    auto handlerIdentity = winrt::get_abi(cleanupHandler);
    auto ownerIdentity = thumb.as<::IUnknown>();
    C::Slider retainedSlider;
    auto first = std::make_shared<NativeSliderToolTip>(retainedSlider);
    auto second = std::make_shared<NativeSliderToolTip>(retainedSlider);
    for (auto const &state : {first, second}) {
      state->tip = tooltip;
      state->thumbIdentity = ownerIdentity;
      state->nativeEntered = cleanupHandler;
      state->thumbElement = winrt::make_weak<X::FrameworkElement>(thumb);
    }
    {
      std::lock_guard lock(slider_tooltip::ownersMutex);
      slider_tooltip::owners[ownerIdentity.get()] += 2;
      slider_tooltip::enteredHandlers[handlerIdentity] += 2;
    }
    first->Stop();
    first->Stop();
    {
      std::lock_guard lock(slider_tooltip::ownersMutex);
      Check(slider_tooltip::owners.at(ownerIdentity.get()) == 1 &&
            slider_tooltip::enteredHandlers.at(handlerIdentity) == 1,
            "one helper stopped another helper's shared native registration");
    }
    Check(!first->nativeEntered && !first->thumbIdentity && second->nativeEntered,
          "Stop did not release its own native handler/owner references");
    second->Stop();
    second->Stop();
    CheckRegistriesEmpty("final native tooltip helper left an owner/delegate registered");
    Check(!second->nativeEntered && !second->thumbIdentity &&
          C::ToolTipService::GetToolTip(thumb) == tooltip,
          "cleanup changed the attached native tooltip or retained handler state");
    // A delegate is an IUnknown-based callable, not a projected IInspectable;
    // do not use make_weak on it. Keep the genuine captured native delegate
    // alive while asserting cleanup leaves both native ABI entries unchanged.
    Check(registrations == registrationCount &&
          *slot == reinterpret_cast<void *>(realAdd) &&
          (*reinterpret_cast<void ***>(winrt::get_abi(cleanupHandler)))[3] == nativeInvoke &&
          slider_tooltip::WindowsTarget(nativeInvoke),
          "helper cleanup changed native subscriptions or replaced a Windows delegate ABI");
    C::ToolTipService::SetToolTip(thumb, nullptr);
    cleanupHandler = nullptr;
  }
  CheckRegistriesEmpty("shared native cleanup fixture leaked a registry entry");
  std::puts("PASS: shared native handlers detach with refcounts 2-to-1-to-0 while Windows keeps its own delegate");
  {
    Check(ReadHover() == baseline, "unscoped hover query changed");
    {
      slider_tooltip::ImmediateScope own(true);
      Check(ReadHover() == 0, "owned hover query retained its delay");
      {
        slider_tooltip::ImmediateScope foreign(false);
        Check(ReadHover() == baseline, "nested foreign scope inherited the owned override");
      }
      Check(ReadHover() == 0, "nested scope did not restore the outer owned state");
      UINT nativeWidth = 0, width = 0;
      Check(SystemParametersInfoW(SPI_GETMOUSEHOVERWIDTH, 0, &nativeWidth, 0) &&
            slider_tooltip::ParametersInfo(SPI_GETMOUSEHOVERWIDTH, 0, &width, 0) && width == nativeWidth,
            "owned scope modified an unrelated system parameter");
      stopping = true;
      Check(ReadHover() == baseline, "stopping did not disable the override");
      stopping = false;
      slider_tooltip::originalParameters = RejectParameters;
      UINT untouched = 91;
      Check(!slider_tooltip::ParametersInfo(SPI_GETMOUSEHOVERTIME, 0, &untouched, 0) && untouched == 91,
            "failed system queries must not be rewritten as successful zero values");
      slider_tooltip::originalParameters = SystemParametersInfoW;
    }
    UINT after = 0;
    Check(ReadHover() == baseline && SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &after, 0) && after == baseline,
          "scoped interception changed the global Windows hover setting");
  }
  std::puts("PASS: hover interception is scoped, nest-safe, failure-safe and never changes Windows settings");
  {
    auto identity = thumb.as<::IUnknown>();
    auto handler = winrt::get_abi(nativeHandler);
    {
      std::lock_guard lock(slider_tooltip::ownersMutex);
      ++slider_tooltip::owners[identity.get()];
      ++slider_tooltip::enteredHandlers[handler];
    }
    // The test stub never invokes the real Windows delegate with fake args.
    slider_tooltip::originalInvoke = ProbeInvoke;
    auto mouse = winrt::make_self<TestPointerArgs>(DeviceType::Mouse);
    auto touch = winrt::make_self<TestPointerArgs>(DeviceType::Touch);
    auto pen = winrt::make_self<TestPointerArgs>(DeviceType::Pen);
    auto sender = winrt::get_abi(thumb.as<X::IUIElement>());
    auto invoke = [&](void *which, void *source, auto const &event) {
      observations.clear();
      auto args = event.template as<X::Input::IPointerRoutedEventArgs>();
      Check(SUCCEEDED(slider_tooltip::InvokeNativeEntered(which, source, winrt::get_abi(args))), "native Invoke forwarding failed");
    };
    invoke(handler, sender, mouse);
    Check(observations == std::vector<UINT>{0} && !slider_tooltip::immediate, "owned mouse handler did not isolate its override");
    invoke(handler, sender, touch);
    Check(observations == std::vector<UINT>{baseline}, "touch unexpectedly received the mouse override");
    invoke(handler, sender, pen);
    Check(observations == std::vector<UINT>{baseline}, "pen unexpectedly received the mouse override");
    P::Thumb foreign;
    auto foreignSender = winrt::get_abi(foreign.as<X::IUIElement>());
    int beforeReads = mouse->reads;
    invoke(handler, foreignSender, mouse);
    Check(observations == std::vector<UINT>{baseline} && mouse->reads == beforeReads,
          "registered handler affected a foreign owner or inspected its arguments");
    X::Input::PointerEventHandler foreignHandler([](auto &&, auto &&) {});
    beforeReads = mouse->reads;
    invoke(winrt::get_abi(foreignHandler), sender, mouse);
    Check(observations == std::vector<UINT>{baseline} && mouse->reads == beforeReads,
          "unregistered handler inherited owned scope or inspected arguments");
    nestedInvoke = [&] {
      auto args = mouse.as<X::Input::IPointerRoutedEventArgs>();
      Check(SUCCEEDED(slider_tooltip::InvokeNativeEntered(winrt::get_abi(foreignHandler), foreignSender,
              winrt::get_abi(args))), "nested foreign forwarding failed");
    };
    invoke(handler, sender, mouse);
    nestedInvoke = {};
    Check(observations == std::vector<UINT>{0, baseline, 0} && !slider_tooltip::immediate,
          "nested foreign native Invoke did not replace and restore owned scope");
    stopping = true;
    invoke(handler, sender, mouse);
    stopping = false;
    Check(observations == std::vector<UINT>{baseline}, "stopped tooltip still received the override");
    {
      std::lock_guard lock(slider_tooltip::ownersMutex);
      slider_tooltip::owners.erase(identity.get());
      slider_tooltip::enteredHandlers.erase(handler);
    }
  }
  CheckRegistriesEmpty("native Invoke tests left a registered owner/delegate");
  std::puts("PASS: native Invoke eligibility preserves mouse-only ownership and nested foreign scopes");
  {
    auto identity = thumb.as<::IUnknown>();
    slider_tooltip::Capture pending{identity.get()};
    auto previous = slider_tooltip::capture;
    slider_tooltip::capture = &pending;
    slider_tooltip::originalAdd = RejectRegistration;
    winrt::event_token token{};
    auto result = slider_tooltip::AddPointerEntered(winrt::get_abi(ui), winrt::get_abi(nativeHandler), &token);
    slider_tooltip::capture = previous;
    slider_tooltip::originalAdd = CountNativeRegistration;
    Check(FAILED(result) && !pending.handler, "failed registration pinned a native delegate");
  }
  CheckRegistriesEmpty("failed registration leaked owner/delegate state");
  std::puts("PASS: failed native event registration cannot pin or whitelist a delegate");
}
}
int main() {
  try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    auto xaml = winrt::Windows::UI::Xaml::Hosting::WindowsXamlManager::InitializeForCurrentThread();
    native::LifetimeTests();
    native::NoPdbTests();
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
