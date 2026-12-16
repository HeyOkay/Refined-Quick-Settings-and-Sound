#pragma once
#include "volume-icon.h"
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <optional>
namespace native::tray {
inline std::atomic<bool> stopping{false}, moduleHooked{false};

// Globals that own threads, COM objects or XAML references are never destroyed
// by the C++ runtime: Shutdown releases them explicitly, and destructors run at
// process exit after other modules are gone.
[[clang::no_destroy]] inline std::optional<sound::Audio> audio; // emplaced in Initialize, reset in Shutdown
// Display on / resume: the volume icons are rebuilt (their Lottie picture can
// come back on its Mute frame), on each taskbar's own thread via the pulse.
[[clang::no_destroy]] inline std::optional<sound::PowerWake> powerWake;
inline std::atomic<unsigned> redrawGeneration{0}; // each record redraws once per wake
inline HINSTANCE moduleInstance = nullptr;
struct Job {
  std::function<void()> call;
};
inline std::mutex jobsMutex, recordsMutex;
inline std::map<UINT_PTR, std::shared_ptr<Job>> jobs;
inline std::atomic<UINT_PTR> nextJob{0};
inline UINT dispatchMessage = RegisterWindowMessageW(L"Windhawk.SoundPanel.ThreadDispatch.1");
inline LRESULT CALLBACK DispatchHook(int code, WPARAM w, LPARAM l) {
  if (code >= 0) {
    auto message = reinterpret_cast<CWPSTRUCT *>(l);
    if (message->message == dispatchMessage) {
      std::shared_ptr<Job> job;
      {
        std::lock_guard lock(jobsMutex);
        auto it = jobs.find(message->wParam);
        if (it != jobs.end())
          job = it->second;
      }
      if (job)
        try {
          job->call();
        } catch (winrt::hresult_error const &ex) {
          Wh_Log(L"Tray UI error 0x%08X", ex.code().value);
        }
    }
  }
  return CallNextHookEx(nullptr, code, w, l);
}
inline void Dispatch(HWND target, std::function<void()> action) {
  DWORD thread = GetWindowThreadProcessId(target, nullptr);
  if (!thread)
    return;
  if (thread == GetCurrentThreadId()) {
    action();
    return;
  }
  auto hook = SetWindowsHookExW(WH_CALLWNDPROC, DispatchHook, moduleInstance, thread);
  if (!hook) {
    Wh_Log(L"Tray dispatch hook failed: %u", GetLastError());
    return;
  }
  auto job = std::make_shared<Job>();
  job->call = std::move(action);
  auto cookie = ++nextJob;
  {
    std::lock_guard lock(jobsMutex);
    jobs.emplace(cookie, job);
  }
  // Synchronous dispatch is deliberate: no DLL callback may outlive unload.
  SendMessageW(target, dispatchMessage, cookie, 0);
  {
    std::lock_guard lock(jobsMutex);
    jobs.erase(cookie);
  }
  UnhookWindowsHookEx(hook);
}
inline std::vector<HWND> Taskbars() {
  std::vector<HWND> result;
  EnumWindows(
      [](HWND window, LPARAM data) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid != GetCurrentProcessId())
          return TRUE;
        WCHAR name[64]{};
        GetClassNameW(window, name, 64);
        if (!_wcsicmp(name, L"Shell_TrayWnd") || !_wcsicmp(name, L"Shell_SecondaryTrayWnd"))
          reinterpret_cast<std::vector<HWND> *>(data)->push_back(window);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&result));
  return result;
}
inline void *siteVtable = nullptr, *secondarySiteVtable = nullptr;
using GetHost = void *(WINAPI *)(void *, void **);
inline GetHost getHost = nullptr, getSecondaryHost = nullptr;
using Decref = void(WINAPI *)(void *);
inline Decref decref = nullptr;
inline void *frameHeight = nullptr;
inline bool Readable(void const *pointer, size_t bytes) {
  MEMORY_BASIC_INFORMATION info{};
  if (!pointer || !VirtualQuery(pointer, &info, sizeof(info)) || info.State != MEM_COMMIT ||
      info.Protect & (PAGE_GUARD | PAGE_NOACCESS))
    return false;
  auto address = reinterpret_cast<uintptr_t>(pointer),
       end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
  return bytes <= end - address;
}
inline X::XamlRoot Root(HWND taskbar) {
  if (!decref || !frameHeight)
    return nullptr;
  WCHAR name[64]{};
  if (!GetClassNameW(taskbar, name, ARRAYSIZE(name)))
    return nullptr;
  bool secondary = !_wcsicmp(name, L"Shell_SecondaryTrayWnd");
  auto hostGetter = secondary ? getSecondaryHost : getHost;
  auto expectedSite = secondary ? secondarySiteVtable : siteVtable;
  if (!hostGetter || !expectedSite)
    return nullptr;
  // Secondary taskbars use CSecondaryTaskBand in WorkerW, not the primary
  // taskbar's TaskbandHWND/CTaskBand (taskbar-multirow root discovery).
  auto bandWindow = secondary ? FindWindowExW(taskbar, nullptr, L"WorkerW", nullptr)
                              : reinterpret_cast<HWND>(GetPropW(taskbar, L"TaskbandHWND"));
  if (!bandWindow)
    return nullptr;
  auto band = reinterpret_cast<void **>(GetWindowLongPtrW(bandWindow, 0));
  if (!band)
    return nullptr;
  void **site = nullptr;
  for (int i = 0; i < 20; i++) {
    if (!Readable(band + i, sizeof(void *)))
      break;
    if (band[i] == expectedSite) {
      site = band + i;
      break;
    }
  }
  if (!site)
    return nullptr;
  // Offset of the taskbar element's IUnknown inside TaskbarHost, read from
  // the start of TaskbarHost::FrameHeight (same patterns as taskbar-multirow).
  size_t offset = 0;
#if defined(_M_X64)
  // sub rsp, imm8 / add rcx, offset
  auto code = static_cast<BYTE const *>(frameHeight);
  if (Readable(code, 8) && code[0] == 0x48 && code[1] == 0x83 && code[2] == 0xec &&
      code[4] == 0x48 && code[5] == 0x83 && code[6] == 0xc1 && code[7] <= 0x7f)
    offset = code[7];
#elif defined(_M_ARM64)
  // pacibsp / stp fp, lr, [sp, #-0x10]! / mov fp, sp / ldr x8, [x0, #offset]!
  auto code = static_cast<DWORD const *>(frameHeight);
  if (Readable(code, 4 * sizeof(DWORD)) && code[0] == 0xD503237F &&
      (code[1] & 0xFFC07FFF) == 0xA9807BFD && code[2] == 0x910003FD &&
      (code[3] & 0xFFF00FE0) == 0xF8400C00)
    offset = (code[3] >> 12) & 0xFF;
#endif
  if (!offset) {
    Wh_Log(L"Unsupported TaskbarHost layout; existing icons are styled when recreated");
    return nullptr;
  }
  void *shared[2]{};
  hostGetter(site, shared);
  X::XamlRoot root{nullptr};
  if (shared[0]) {
    auto address = reinterpret_cast<IUnknown **>(static_cast<BYTE *>(shared[0]) + offset);
    if (Readable(address, sizeof(void *)) && *address)
      try {
        X::FrameworkElement value{nullptr};
        (*address)->QueryInterface(winrt::guid_of<X::FrameworkElement>(), winrt::put_abi(value));
        if (value)
          root = value.XamlRoot();
      } catch (...) {
      }
  }
  if (shared[1])
    decref(shared[1]);
  return root;
}
struct SoundTap {
  HWND taskbar;
  HMONITOR monitor;
  UINT_PTR token;
  void *self;
  X::FrameworkElement icon;
  IInspectable sender;
  X::Input::TappedRoutedEventArgs args;
  bool handled;
  HWND foreground;
};
[[clang::no_destroy]] inline thread_local std::optional<SoundTap> soundTap;
inline std::atomic<UINT_PTR> nextSoundTap{0};
inline void CancelSoundTap() {
  if (!soundTap)
    return;
  KillTimer(soundTap->taskbar, soundTap->token);
  RemovePropW(soundTap->taskbar, soundRequestProperty);
  soundTap.reset();
}
struct Record {
  struct LeafWatch {
    winrt::weak_ref<X::FrameworkElement> node;
    std::vector<std::function<void()>> revoke;
  };
  DWORD thread = 0;
  HWND taskbar = nullptr;
  winrt::Windows::UI::Core::CoreDispatcher dispatcher{nullptr};
  winrt::weak_ref<X::FrameworkElement> icon, native;
  winrt::weak_ref<C::Panel> parent;
  X::FrameworkElement visual{nullptr};
  X::DispatcherTimer timer{nullptr};
  winrt::event_token loaded{}, tick{}, layout{};
  IInspectable middleGesture{nullptr};
  bool suppressMiddleTap = false;
  ULONGLONG middleReleasedAt = 0;
  Journal glyphJournal;
  Journal networkFit;
  X::FrameworkElement fittedNetwork{nullptr};
  std::shared_ptr<AnimatedVolume> animated;
  unsigned redrawn = 0;
  std::vector<std::function<void()>> glyphRevoke;
  bool separateSpeaker = false;
  int hiddenCount = -1;
  unsigned attempts = 0;
  bool attached = false, refreshing = false, glyphScanPending = true, leafWatchesFailed = false;
  std::map<void *, LeafWatch> watchedLeaves;
  int kind = 0, netState = 0;
  bool networkSeen = false; // kind: 1 volume, 2 wired network
};
[[clang::no_destroy]] inline std::optional<std::vector<std::shared_ptr<Record>>> recordStorage;
// Accessed under recordsMutex. Only live records survive shutdown when their
// UI thread cannot be reached; empty containers release their buffers explicitly.
inline auto &Records() {
  if (!recordStorage)
    recordStorage.emplace();
  return *recordStorage;
}
struct MenuEntry {
  DWORD thread;
  winrt::Windows::UI::Core::CoreDispatcher dispatcher;
  winrt::weak_ref<C::MenuFlyout> menu;
  winrt::weak_ref<C::MenuFlyoutItem> item;
  winrt::weak_ref<C::MenuFlyoutSeparator> separator;
  winrt::event_token click;
};
[[clang::no_destroy]] inline std::optional<std::vector<MenuEntry>> menuStorage;
inline auto &MenuEntries() {
  if (!menuStorage)
    menuStorage.emplace();
  return *menuStorage;
}
inline bool VolumeLeaf(X::DependencyObject const &node) {
  winrt::hstring value;
  if (auto text = node.try_as<C::TextBlock>())
    value = text.Text();
  else if (auto icon = node.try_as<C::FontIcon>())
    value = icon.Glyph();
  if (value.size() != 1)
    return false;
  switch (value[0]) {
  case 0xe74f:
  case 0xe992:
  case 0xe993:
  case 0xe994:
  case 0xe995:
  case 0xea85:
  case 0xebc5:
    return true;
  }
  return false;
}
// Wired network icon of the same ControlCenterButton group. Windows draws it
// with Segoe Fluent Icons E839 (connected) and F8CC (the same glyph with a
// cut-out corner for a badge); for no internet or no connection it shows the
// globe F384, for any network type. The mod shows Lucide ethernet-port with
// matching badges: the globe becomes ethernet-port with the cross badge only
// while a wired hardware adapter has its cable connected, otherwise it stays
// native. Wi-Fi and every other glyph stay native.
inline wchar_t LeafCode(X::DependencyObject const &node) {
  winrt::hstring value;
  if (auto text = node.try_as<C::TextBlock>())
    value = text.Text();
  else if (auto icon = node.try_as<C::FontIcon>())
    value = icon.Glyph();
  return value.size() == 1 ? value[0] : 0;
}
inline int NetworkLeaf(X::DependencyObject const &node) {
  switch (LeafCode(node)) {
  case 0xe839:
  case 0xf8cc:
    return 1;
  case 0xeb55:
    return 2;
  case 0xeb56:
    return 3;
  case 0xf384:
    return 4;
  }
  return 0;
}
// A wired hardware adapter with its medium connected (not Hyper-V/WSL/VPN virtual ones).
// Cached between network changes: NotifyIpInterfaceChange clears the cache,
// so the interface table is read only after a change, not on every tick.
inline std::atomic<int> wiredCache{-1};
inline HANDLE ipNotification = nullptr;
inline void VolumeChanged();
inline void CALLBACK IpInterfaceChanged(PVOID, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE) {
  wiredCache = -1;
  VolumeChanged(); // Marshal network/globe eligibility updates to each tray UI thread.
}
inline bool ReadWiredConnected() {
  PMIB_IF_TABLE2 table = nullptr;
  if (GetIfTable2(&table) != NO_ERROR || !table)
    return false;
  bool found = false;
  for (ULONG i = 0; i < table->NumEntries && !found; i++) {
    auto const &row = table->Table[i];
    found = row.Type == IF_TYPE_ETHERNET_CSMACD &&
            row.InterfaceAndOperStatusFlags.HardwareInterface &&
            !row.InterfaceAndOperStatusFlags.FilterInterface &&
            row.MediaConnectState == MediaConnectStateConnected;
  }
  FreeMibTable(table);
  return found;
}
inline bool WiredConnected() {
  int cached = wiredCache;
  if (cached >= 0 && ipNotification)
    return cached == 1;
  bool value = ReadWiredConnected();
  wiredCache = value ? 1 : 0;
  return value;
}
inline M::Brush LeafBrush(X::FrameworkElement const &leaf) {
  if (auto text = leaf.try_as<C::TextBlock>())
    return text.Foreground();
  if (auto icon = leaf.try_as<C::IconElement>())
    return icon.Foreground();
  return nullptr;
}
inline double LeafSize(X::FrameworkElement const &leaf) {
  double size = 0;
  if (auto text = leaf.try_as<C::TextBlock>())
    size = text.FontSize();
  else if (auto icon = leaf.try_as<C::FontIcon>())
    size = icon.FontSize();
  return size > 0 && size < 64 ? size : 16;
}
inline X::FrameworkElement NetworkVisual(int state, double size) {
  PCWSTR outline = state == 2   ? sound::ethernetPortCutX
                   : state == 3 ? sound::ethernetPortCutWarn
                                : sound::ethernetPort;
  PCWSTR badge = state == 2   ? sound::ethernetBadgeX
                 : state == 3 ? sound::ethernetBadgeWarn
                              : nullptr;
  std::wstring markup =
      L"<Viewbox xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' Width='" +
      std::to_wstring(size) + L"' Height='" + std::to_wstring(size) +
      L"' HorizontalAlignment='Center' VerticalAlignment='Center' IsHitTestVisible='False'><Canvas "
      L"Width='24' Height='24'><Path StrokeThickness='1.5' StrokeStartLineCap='Round' "
      L"StrokeEndLineCap='Round' StrokeLineJoin='Round' Data='" +
      std::wstring(outline) + L"'/>";
  if (badge)
    markup += L"<Path Data='" + std::wstring(badge) + L"'/>";
  markup += L"</Canvas></Viewbox>";
  return X::Markup::XamlReader::Load(markup).as<X::FrameworkElement>();
}
// The glyph's own brush (theme, high contrast), copied on every pass.
inline void PaintNetwork(X::FrameworkElement const &visual, M::Brush const &brush) {
  auto box = visual.try_as<C::Viewbox>();
  if (!box || !brush)
    return;
  auto canvas = box.Child().try_as<C::Canvas>();
  if (!canvas)
    return;
  auto children = canvas.Children();
  if (children.Size() > 0)
    if (auto path = children.GetAt(0).try_as<X::Shapes::Path>(); path && path.Stroke() != brush)
      path.Stroke(brush);
  if (children.Size() > 1)
    if (auto path = children.GetAt(1).try_as<X::Shapes::Path>(); path && path.Fill() != brush)
      path.Fill(brush);
}
template <class F>
inline X::FrameworkElement Find(X::DependencyObject const &node, F const &predicate) {
  if (auto element = node.try_as<X::FrameworkElement>(); element && predicate(element))
    return element;
  for (int i = 0; i < M::VisualTreeHelper::GetChildrenCount(node); i++)
    if (auto match = Find(M::VisualTreeHelper::GetChild(node, i), predicate))
      return match;
  return nullptr;
}
inline void Refresh(std::shared_ptr<Record> const &record);
inline void WatchLeaves(std::shared_ptr<Record> const &record, X::FrameworkElement const &icon) {
  std::weak_ptr<Record> weak = record;
  std::set<void *> present;
  // Weak leaves do not keep discarded native templates alive. Drop expired
  // identities before discovery, so a recycled address can be watched afresh.
  std::erase_if(record->watchedLeaves, [](auto const &entry) { return !entry.second.node.get(); });
  Find(icon, [&](auto const &node) {
    auto text = node.template try_as<C::TextBlock>();
    auto font = node.template try_as<C::FontIcon>();
    if (!text && !font)
      return false;
    auto identity = winrt::get_abi(node);
    present.insert(identity);
    auto weakNode = winrt::make_weak(node);
    auto [entry, fresh] = record->watchedLeaves.try_emplace(identity, Record::LeafWatch{weakNode, {}});
    if (!fresh)
      return false;
    auto &revokers = entry->second.revoke;
    auto changed = [weak](auto &&, auto &&) {
      if (auto r = weak.lock(); r && !stopping) {
        try {
          Refresh(r);
        } catch (...) {
          Wh_Log(L"Tray glyph update: %08X", winrt::to_hresult());
        }
        // A native glyph change can precede realization of transition branches.
        r->glyphScanPending = true;
      }
    };
    auto watch = [&](X::DependencyProperty const &property) {
      auto token = node.RegisterPropertyChangedCallback(property, changed);
      try {
        revokers.push_back([weakNode, property, token] {
          if (auto leaf = weakNode.get())
            leaf.UnregisterPropertyChangedCallback(property, token);
        });
      } catch (...) {
        node.UnregisterPropertyChangedCallback(property, token);
        throw;
      }
    };
    try {
      watch(text ? C::TextBlock::TextProperty() : C::FontIcon::GlyphProperty());
      watch(text ? C::TextBlock::ForegroundProperty() : C::IconElement::ForegroundProperty());
      watch(text ? C::TextBlock::FontSizeProperty() : C::FontIcon::FontSizeProperty());
      auto unloaded = node.Unloaded([weak](auto &&, auto &&) {
        if (auto r = weak.lock())
          r->glyphScanPending = true;
      });
      try {
        revokers.push_back([weakNode, unloaded] {
          if (auto leaf = weakNode.get())
            leaf.Unloaded(unloaded);
        });
      } catch (...) {
        node.Unloaded(unloaded);
        throw;
      }
    } catch (...) {
      record->leafWatchesFailed = true; // Keep discovery polling as a fallback.
      Wh_Log(L"Tray glyph watch unavailable: %08X", winrt::to_hresult());
    }
    return false;
  });
  // An unloaded leaf can remain alive in Windows' template cache. Remove our
  // delegates while it is still reachable, then forget its weak bookkeeping.
  for (auto it = record->watchedLeaves.begin(); it != record->watchedLeaves.end();) {
    if (present.contains(it->first)) {
      ++it;
      continue;
    }
    for (auto &revoke : it->second.revoke)
      revoke();
    it = record->watchedLeaves.erase(it);
  }
}
} // namespace native::tray
#include "tray-buttons.h"
#include "tray-language.h"
namespace native::tray {
inline bool InControlCenter(X::FrameworkElement const &element) {
  return TrayPartOf(element) != TrayPart::None;
}
inline void AttachMiddleMute(std::shared_ptr<Record> const &record, X::FrameworkElement const &icon) {
  std::weak_ptr<Record> weak = record;
  auto handler = winrt::box_value(X::Input::PointerEventHandler(
      [weak](IInspectable const &sender, X::Input::PointerRoutedEventArgs const &args) {
        try {
          auto record = weak.lock();
          if (!record || stopping || !SettingsSnapshot().trayMiddleClickMute)
            return;
          auto element = sender.as<X::FrameworkElement>();
          auto point = args.GetCurrentPoint(element);
          using Kind = winrt::Windows::UI::Input::PointerUpdateKind;
          auto kind = point.Properties().PointerUpdateKind();
          if (kind == Kind::LeftButtonPressed || kind == Kind::RightButtonPressed) {
            record->suppressMiddleTap = false;
          } else if (kind == Kind::MiddleButtonPressed &&
                     Find(element, [](auto const &node) { return VolumeLeaf(node); })) {
            record->suppressMiddleTap = true;
            record->middleReleasedAt = 0;
            args.Handled(true);
            if (audio && audio->Get().masterAvailable)
              audio->Send({sound::Action::ToggleEndpointMute});
          } else if (kind == Kind::MiddleButtonReleased && record->suppressMiddleTap) {
            record->middleReleasedAt = GetTickCount64();
            args.Handled(true);
          }
        } catch (...) {
          Wh_Log(L"TrayMiddleMuteError %08X", winrt::to_hresult());
        }
      }));
  icon.AddHandler(X::UIElement::PointerPressedEvent(), handler, true);
  try {
    icon.AddHandler(X::UIElement::PointerReleasedEvent(), handler, true);
  } catch (...) {
    icon.RemoveHandler(X::UIElement::PointerPressedEvent(), handler);
    throw;
  }
  record->middleGesture = handler;
}
inline bool ConsumeMiddleTap(X::FrameworkElement const &icon) {
  std::lock_guard lock(recordsMutex);
  for (auto const &record : Records())
    if (record->thread == GetCurrentThreadId() && record->suppressMiddleTap &&
        record->icon.get() == icon) {
      record->suppressMiddleTap = false;
      // If XAML didn't emit a tap for the middle release, discard the old
      // gesture before a later activation (for example from the keyboard).
      return !record->middleReleasedAt || GetTickCount64() - record->middleReleasedAt < 500;
    }
  return false;
}
inline void AppendTrayMenuEntry(C::MenuFlyout const &menu, bool soundMenu) {
  PCWSTR name = soundMenu ? L"RefinedSoundControlPanel" : L"RefinedDeviceManager";
  auto items = menu.Items();
  for (auto const &entry : items)
    if (entry.Name() == name)
      return;
  C::MenuFlyoutItem item;
  item.Name(name);
  item.Text(soundMenu
                ? sound::Text(L"More sound settings", L"Дополнительные параметры звука",
                             L"Más opciones de configuración de sonido", L"Weitere Soundeinstellungen",
                             L"Mais configurações de som", L"更多声音设置")
                : sound::Text(L"Device Manager", L"Диспетчер устройств",
                             L"Administrador de dispositivos", L"Geräte-Manager",
                             L"Gerenciador de Dispositivos", L"设备管理器"));
  C::FontIcon icon;
  icon.FontFamily(M::FontFamily(L"Segoe Fluent Icons"));
  icon.Glyph(soundMenu ? L"\ue767" : L"\ue772");
  item.Icon(icon);
  C::MenuFlyoutSeparator separator{nullptr};
  if (items.Size() && !items.GetAt(items.Size() - 1).try_as<C::MenuFlyoutSeparator>())
    separator = C::MenuFlyoutSeparator();
  MenuEntry entry{GetCurrentThreadId(), item.Dispatcher(), winrt::make_weak(menu),
                  winrt::make_weak(item), winrt::make_weak(separator), {}};
  entry.click = item.Click([soundMenu](auto &&, auto &&) {
    ShellExecuteW(nullptr, L"open", soundMenu ? L"control.exe" : L"devmgmt.msc",
                  soundMenu ? L"mmsys.cpl" : nullptr, nullptr, SW_SHOWNORMAL);
  });
  try {
    std::lock_guard lock(recordsMutex);
    std::erase_if(MenuEntries(), [&](auto const &e) {
      return e.thread == entry.thread && !e.item.get() && !e.separator.get();
    });
    MenuEntries().push_back(entry);
  } catch (...) {
    item.Click(entry.click);
    throw;
  }
  try {
    if (separator)
      items.Append(separator);
    items.Append(item);
  } catch (...) {
    uint32_t index;
    if (separator && items.IndexOf(separator, index))
      items.RemoveAt(index);
    throw;
  }
}
inline std::wstring TrayString(PCWSTR key) {
  WCHAR file[MAX_PATH]{};
  auto module = GetModuleHandleW(L"SystemTray.dll");
  if (!module || !GetModuleFileNameW(module, file, ARRAYSIZE(file)) ||
      !PathRemoveFileSpecW(file))
    return {};
  auto uri = std::wstring(L"@{") + file +
             L"\\resources.pri?ms-resource://MicrosoftWindows.Client.Core/SystemTray/Resources/" +
             key + L"}";
  WCHAR value[256]{};
  if (FAILED(SHLoadIndirectString(uri.c_str(), value, ARRAYSIZE(value), nullptr)))
    return {};
  return value;
}
inline bool TrayMenuHas(C::MenuFlyout const &menu, PCWSTR key) {
  auto text = TrayString(key);
  if (!text.empty())
    for (auto const &entry : menu.Items())
      if (auto item = entry.try_as<C::MenuFlyoutItem>(); item && item.Text() == text)
        return true;
  return false;
}
inline void ExtendTrayMenu(void *self) {
  if (stopping)
    return;
  try {
    IInspectable flyout{nullptr};
    winrt::copy_from_abi(flyout, self);
    auto menu = flyout.try_as<C::MenuFlyout>();
    if (!menu || !menu.Items().Size())
      return;
    auto windows = Taskbars();
    if (std::none_of(windows.begin(), windows.end(), [](auto window) {
          return GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId();
        }))
      return;
    // ShowAt is shared by other tray flyouts. Match the native command labels.
    if (TrayMenuHas(menu, L"VolumeContextMenuVolumeMixer") &&
        TrayMenuHas(menu, L"VolumeContextMenuSoundSettings"))
      AppendTrayMenuEntry(menu, true);
    else if (TrayMenuHas(menu, L"NetworkContextMenuSettings") ||
             TrayMenuHas(menu, L"BatteryContextMenuPowerSettings"))
      AppendTrayMenuEntry(menu, false);
  } catch (...) {
    Wh_Log(L"TrayMenuError %08X", winrt::to_hresult());
  }
}
using ShowFlyout = HRESULT(WINAPI *)(void *, void *);
using ShowFlyoutWithOptions = HRESULT(WINAPI *)(void *, void *, void *);
inline ShowFlyout originalShowFlyout = nullptr;
inline ShowFlyoutWithOptions originalShowFlyoutWithOptions = nullptr;
inline std::atomic<bool> trayMenuHookStarted{false};
inline HRESULT WINAPI ShowTrayFlyout(void *self, void *target) {
  ExtendTrayMenu(self);
  return originalShowFlyout(self, target);
}
inline HRESULT WINAPI ShowTrayFlyoutWithOptions(void *self, void *target, void *options) {
  ExtendTrayMenu(self);
  return originalShowFlyoutWithOptions(self, target, options);
}
inline void HookTrayMenus() {
  if (stopping || trayMenuHookStarted.exchange(true))
    return;
  try {
    C::MenuFlyout flyout;
    auto base = flyout.as<P::IFlyoutBase>();
    auto withOptions = flyout.as<P::IFlyoutBase5>();
    // Slots from the stable Windows.UI.Xaml WinRT ABI (including IInspectable).
    auto table = *reinterpret_cast<void ***>(winrt::get_abi(base));
    auto table5 = *reinterpret_cast<void ***>(winrt::get_abi(withOptions));
    bool basic = WindhawkUtils::SetFunctionHook(reinterpret_cast<ShowFlyout>(table[14]),
                                               ShowTrayFlyout, &originalShowFlyout);
    bool options = WindhawkUtils::SetFunctionHook(
        reinterpret_cast<ShowFlyoutWithOptions>(table5[12]), ShowTrayFlyoutWithOptions,
        &originalShowFlyoutWithOptions);
    if (!(basic || options) || !Wh_ApplyHookOperations())
      Wh_Log(L"Tray menu hook unavailable");
  } catch (...) {
    // The taskbar window can exist before its thread is ready to create XAML.
    // Allow the next icon constructor to retry.
    trayMenuHookStarted = false;
    Wh_Log(L"TrayMenuHookError %08X", winrt::to_hresult());
  }
}
inline void CopySlot(X::FrameworkElement const &to, X::FrameworkElement const &from) {
  to.HorizontalAlignment(from.HorizontalAlignment());
  to.VerticalAlignment(from.VerticalAlignment());
  to.Margin(from.Margin());
  C::Grid::SetColumn(to, C::Grid::GetColumn(from));
  C::Grid::SetRow(to, C::Grid::GetRow(from));
  C::Grid::SetColumnSpan(to, C::Grid::GetColumnSpan(from));
  C::Grid::SetRowSpan(to, C::Grid::GetRowSpan(from));
  C::Canvas::SetZIndex(to, C::Canvas::GetZIndex(from));
  to.IsHitTestVisible(false);
}
inline void RestoreGlyphs(std::shared_ptr<Record> const &record) {
  for (auto &revoke : record->glyphRevoke)
    try {
      revoke();
    } catch (...) {
      Wh_Log(L"Glyph callback removal: %08X", winrt::to_hresult());
    }
  record->glyphRevoke.clear();
  record->glyphJournal.Restore();
}
inline void RemoveVisual(std::shared_ptr<Record> const &record) {
  if (auto parent = record->parent.get(); parent && record->visual) {
    uint32_t index;
    if (parent.Children().IndexOf(record->visual, index))
      parent.Children().RemoveAt(index);
  }
  record->visual = nullptr;
}
// Opacity only, journaled, kept at 0 against template/transition writes (as volume).
inline void HideLeaves(std::shared_ptr<Record> const &record,
                       std::vector<X::FrameworkElement> const &leaves) {
  for (auto const &node : leaves) {
    auto property = X::UIElement::OpacityProperty();
    auto key = std::make_pair(winrt::get_abi(node), winrt::get_abi(property));
    bool fresh = !record->glyphJournal.saved.contains(key);
    record->glyphJournal.Save(node, property);
    if (node.Opacity() != 0)
      node.Opacity(0);
    if (fresh)
      try {
        auto guard = std::make_shared<bool>(false);
        auto weak = winrt::make_weak(node);
        auto token =
            node.RegisterPropertyChangedCallback(property, [weak, guard](auto &&, auto &&) {
              if (stopping || *guard)
                return;
              if (auto glyph = weak.get(); glyph && glyph.Opacity() != 0) {
                *guard = true;
                try {
                  glyph.Opacity(0);
                } catch (...) {
                }
                *guard = false;
              }
            });
        record->glyphRevoke.push_back(
            [node, property, token] { node.UnregisterPropertyChangedCallback(property, token); });
      } catch (...) {
        Wh_Log(L"Network glyph opacity watch unavailable; timer retained: %08X",
               winrt::to_hresult());
      }
  }
}
inline void RefreshNetwork(std::shared_ptr<Record> const &record, X::FrameworkElement const &icon) {
  auto parent = record->parent.get();
  if (!parent)
    return;
  std::vector<X::FrameworkElement> leaves;
  int state = 0;
  Find(icon, [&](auto const &node) {
    if (int s = NetworkLeaf(node)) {
      leaves.push_back(node);
      if (!state)
        state = s;
    }
    return false;
  });
  bool globeWithoutCable = state == 4 && !WiredConnected();
  if (!state || globeWithoutCable) {
    // The icon shows something else now (Wi-Fi, globe without cable): native
    // again; the next passes look for a supported glyph from scratch.
    RemoveVisual(record);
    RestoreGlyphs(record);
    record->attached = false;
    record->kind = 0;
    record->netState = 0;
    record->native = nullptr;
    record->parent = nullptr;
    record->attempts = 0;
    return;
  }
  auto brush = LeafBrush(leaves.front());
  if (state != record->netState || !record->visual) {
    // The new picture is attached before the old one goes and before any
    // native glyph is hidden: a failure leaves the native icon visible.
    auto visual = NetworkVisual(state == 4 ? 2 : state, LeafSize(leaves.front()));
    visual.Name(L"NativeSoundTrayNetwork");
    if (auto grid = parent.try_as<C::Grid>()) {
      C::Grid::SetColumnSpan(visual, std::max(1u, grid.ColumnDefinitions().Size()));
      C::Grid::SetRowSpan(visual, std::max(1u, grid.RowDefinitions().Size()));
    }
    PaintNetwork(visual, brush);
    parent.Children().Append(visual);
    RemoveVisual(record);
    record->visual = visual;
    record->netState = state;
  } else {
    double size = LeafSize(leaves.front());
    if (record->visual.Width() != size)
      record->visual.Width(size);
    if (record->visual.Height() != size)
      record->visual.Height(size);
    PaintNetwork(record->visual, brush);
  }
  HideLeaves(record, leaves);
}
// The same IconView can switch between Ethernet and Wi-Fi without reloading.
// Restore the native transform as soon as the wired glyph goes away.
inline void FitWiredGlyph(Record &record, X::FrameworkElement const &icon) {
  X::FrameworkElement glyph{nullptr};
  if (icon.IsLoaded() && FittedGlyphSize(icon) != 16. &&
      Find(icon, [](auto const &node) { return NetworkLeaf(node) != 0; }))
    glyph = Find(icon, [](auto const &node) { return Class(node) == L"SystemTray.TextIconContent"; });
  if (glyph == record.fittedNetwork)
    return;
  record.networkFit.Restore();
  record.fittedNetwork = nullptr;
  if (!glyph)
    return;
  FitTrayGlyphLayers(glyph, FittedGlyphSize(icon) / 16., &record.networkFit);
  record.fittedNetwork = glyph;
}

inline void Refresh(std::shared_ptr<Record> const &record) {
  if (stopping || std::exchange(record->refreshing, true))
    return;
  struct RefreshGuard {
    bool &flag;
    ~RefreshGuard() { flag = false; }
  } guard{record->refreshing};
  record->glyphScanPending = false;
  auto icon = record->icon.get();
  if (!icon) {
    if (record->timer)
      record->timer.Stop();
    return;
  }
  WatchLeaves(record, icon);
  auto part = TrayPartOf(icon);
  if (part == TrayPart::Network)
    FitWiredGlyph(*record, icon);
  if (record->timer) {
    if (record->watchedLeaves.empty() || record->leafWatchesFailed)
      record->timer.Start();
    else
      record->timer.Stop();
  }
  auto settings = SettingsSnapshot();
  if (!settings.trayMiddleClickMute)
    record->suppressMiddleTap = false;
  if (settings.trayMiddleClickMute && !record->middleGesture && part != TrayPart::None &&
      Find(icon, [](auto const &node) { return VolumeLeaf(node); }))
    try {
      AttachMiddleMute(record, icon);
    } catch (...) {
      Wh_Log(L"TrayVolumeActionsError %08X", winrt::to_hresult());
    }
  if (record->attached) {
    auto native = record->native.get();
    if (!native || !native.IsLoaded() ||
        (record->kind == 1 && !settings.altTrayVolume) ||
        (record->kind == 2 && !settings.altTrayEthernet)) {
      if (auto parent = record->parent.get(); parent && record->visual) {
        uint32_t index;
        if (parent.Children().IndexOf(record->visual, index))
          parent.Children().RemoveAt(index);
      }
      RestoreGlyphs(record);
      record->visual = nullptr;
      record->animated.reset();
      record->native = nullptr;
      record->parent = nullptr;
      record->attached = false;
      record->kind = 0;
      record->netState = 0;
    }
  }
  if (!record->attached) {
    if (part == TrayPart::None) {
      if (record->timer)
        record->timer.Stop();
      return;
    }
    // Use the outermost Grid within this IconView. The replacement must
    // remain outside every native glyph/template branch that we suppress.
    int kind = 1;
    X::FrameworkElement leaf{nullptr};
    if (settings.altTrayVolume)
      leaf = Find(icon, [](auto const &node) { return VolumeLeaf(node); });
    if (!leaf && settings.altTrayEthernet) {
      int wired = -1;
      leaf = Find(icon, [&wired](auto const &node) {
        int s = NetworkLeaf(node);
        if (s == 4) {
          if (wired < 0)
            wired = WiredConnected();
          return wired == 1;
        }
        return s != 0;
      });
      kind = 2;
    }
    X::FrameworkElement glyph{nullptr};
    C::Grid parent{nullptr};
    for (auto slot = leaf; slot && slot != icon;
         slot = M::VisualTreeHelper::GetParent(slot).try_as<X::FrameworkElement>()) {
      auto owner = M::VisualTreeHelper::GetParent(slot);
      if (auto grid = owner.try_as<C::Grid>()) {
        glyph = slot;
        parent = grid;
      }
    }
    if (!glyph) {
      // Icons without a supported glyph keep a slow poll (2 s): Windows
      // switches the same icon between Wi-Fi, the globe and Ethernet.
      ++record->attempts;
      if (record->attempts >= 8 && record->timer &&
          record->timer.Interval() != winrt::Windows::Foundation::TimeSpan(std::chrono::seconds(2)))
        record->timer.Interval(std::chrono::seconds(2));
      return;
    }
    record->native = winrt::make_weak(glyph);
    record->parent = winrt::make_weak(parent.as<C::Panel>());
    record->attached = true;
    record->kind = kind;
    if (kind == 2)
      record->networkSeen = true;
    // Audio/network pulses and Text/Glyph callbacks drive updates. Poll only
    // while a template has no observable glyph leaves yet.
    if (record->timer)
      record->timer.Interval(kind == 2 ? std::chrono::seconds(1) : std::chrono::seconds(2));
  }
  if (record->kind == 2) {
    RefreshNetwork(record, icon);
    return;
  }
  if (!audio)
    return;
  auto state = audio->Get();
  auto native = record->native.get();
  auto parent = record->parent.get();
  if (!native || !parent)
    return;
  if (!state.masterAvailable) {
    if (record->visual) {
      uint32_t index;
      if (parent.Children().IndexOf(record->visual, index))
        parent.Children().RemoveAt(index);
    }
    RestoreGlyphs(record);
    record->visual = nullptr;
    record->animated.reset();
    return;
  }
  if (!record->animated) {
    // Construct and attach the real system AnimatedIcon before suppressing
    // any native leaf. Failure leaves the original taskbar icon visible.
    auto animated = std::make_shared<AnimatedVolume>();
    auto replacement = animated->Isolated();
    replacement.Name(L"NativeSoundTrayGlyph");
    if (auto grid = parent.try_as<C::Grid>()) {
      C::Grid::SetColumnSpan(replacement, std::max(1u, grid.ColumnDefinitions().Size()));
      C::Grid::SetRowSpan(replacement, std::max(1u, grid.RowDefinitions().Size()));
    }
    parent.Children().Append(replacement);
    record->visual = replacement;
    record->animated = std::move(animated);
    record->separateSpeaker = part == TrayPart::Sound;
  }
  record->animated->Update(state.master, state.muted, true, record->separateSpeaker ? icon : nullptr);
  // Never hide the old image before its replacement is attached. No clipping
  // or layout changes: only glyph-leaf opacity, including transition copies.
  try {
    int hidden = 0;
    std::vector<X::FrameworkElement> leaves;
    Find(icon, [&](auto const &node) {
      if (VolumeLeaf(node))
        leaves.push_back(node);
      return false;
    });
    for (auto const &node : leaves) {
      auto property = X::UIElement::OpacityProperty();
      auto key = std::make_pair(winrt::get_abi(node), winrt::get_abi(property));
      bool fresh = !record->glyphJournal.saved.contains(key);
      record->glyphJournal.Save(node, property);
      node.Opacity(0);
      hidden++;
      if (fresh)
        try {
          auto guard = std::make_shared<bool>(false);
          auto weak = winrt::make_weak(node);
          auto token =
              node.RegisterPropertyChangedCallback(property, [weak, guard](auto &&, auto &&) {
                if (stopping || *guard)
                  return;
                if (auto glyph = weak.get(); glyph && glyph.Opacity() != 0) {
                  *guard = true;
                  try {
                    glyph.Opacity(0);
                  } catch (...) {
                  }
                  *guard = false;
                }
              });
          record->glyphRevoke.push_back(
              [node, property, token] { node.UnregisterPropertyChangedCallback(property, token); });
        } catch (...) {
          Wh_Log(L"Native glyph opacity watch unavailable; timer retained: %08X",
                 winrt::to_hresult());
        }
    }
    if (hidden != record->hiddenCount) {
      record->hiddenCount = hidden;
    }
  } catch (...) {
    Wh_Log(L"TrayLastError %08X", winrt::to_hresult());
    RestoreGlyphs(record);
    if (record->visual) {
      uint32_t index;
      if (parent.Children().IndexOf(record->visual, index))
        parent.Children().RemoveAt(index);
      record->visual = nullptr;
    }
    throw;
  }
}
inline std::mutex pulsesMutex;
inline std::map<HWND, std::shared_ptr<VolumePulse>> pulses;
inline void RetrySoundTap();
inline LRESULT CALLBACK VolumeProc(HWND window, UINT message, WPARAM w, LPARAM l, DWORD_PTR) {
  if (ringPressedMessage && message == ringPressedMessage) {
    try {
      HandleRingPress(window, reinterpret_cast<HWND>(w));
    } catch (...) {
      Wh_Log(L"Tray widget press: %08X", winrt::to_hresult());
    }
    return 0;
  }
  if (message == WM_TIMER && !updatingButtons && splitBars) {
    auto it = splitBars->find(window);
    if (it != splitBars->end() && it->second->Holding(w)) {
      try {
        auto part = it->second->PollLanguagePress();
        if (!stopping && part != TrayPart::None)
          ActivateFromLanguage(window, *it->second, part);
      } catch (...) {
        Wh_Log(L"Tray button release: %08X", winrt::to_hresult());
      }
      return 0;
    }
  }
  if (languageHoverMessage && message == languageHoverMessage) {
    try {
      HandleLanguageHover(window);
    } catch (...) {
      Wh_Log(L"Input switcher hover: %08X", winrt::to_hresult());
    }
    return 0;
  }
  if (message == WM_TIMER && languageTap && languageTap->taskbar == window && languageTap->token == w) {
    if (!stopping && !updatingButtons && GetTickCount64() < languageTap->deadline &&
        !(GetAsyncKeyState(VK_ESCAPE) & 0x8000)) {
      auto panel = languageTap->foreground;
      if (!WindowShown(panel))
        try {
          FinishLanguageTap(window, panel);
        } catch (...) {
          Wh_Log(L"Input switcher after dismissal: %08X", winrt::to_hresult());
        }
    } else {
      CancelLanguageTap();
    }
    return 0;
  }
  if (languageClickMessage && message == languageClickMessage) {
    try {
      HandleLanguageClick(window, w);
    } catch (...) {
      Wh_Log(L"Tray button from input switcher: %08X", winrt::to_hresult());
    }
    return 0;
  }
  if (trayPageMessage && message == trayPageMessage) {
    if (!stopping && !updatingButtons && splitBars)
      try {
        if (auto it = splitBars->find(window); it != splitBars->end())
          it->second->PageChanged(reinterpret_cast<HWND>(w), l != 0);
        if (l && languageTap)
          FinishLanguageTap(window, reinterpret_cast<HWND>(w));
      } catch (...) {
        Wh_Log(L"Tray panel selection: %08X", winrt::to_hresult());
      }
    return 0;
  }
  if (message == soundShownMessage) {
    if (soundTap && soundTap->taskbar == window && soundTap->token == w &&
        reinterpret_cast<LPARAM>(soundTap->monitor) == l)
      CancelSoundTap();
    return 0;
  }
  if (message == WM_TIMER && soundTap && soundTap->taskbar == window && soundTap->token == w) {
    try {
      RetrySoundTap();
    } catch (...) {
      Wh_Log(L"Native Sound fallback: %08X", winrt::to_hresult());
    }
    return 0;
  }
  if (message == WM_DPICHANGED && splitBars && splitBars->contains(window))
    PostMessageW(window, trayButtonsMessage, 0, 0);
  if (trayButtonsMessage && message == trayButtonsMessage) {
    SyncButtons(window, SettingsSnapshot().separateTrayButtons);
    return 0;
  }
  if (message == volumePulseMessage) {
    {
      std::lock_guard lock(pulsesMutex);
      if (auto it = pulses.find(window); it != pulses.end())
        it->second->queued = false;
    }
    if (!stopping) {
      std::vector<std::shared_ptr<Record>> local;
      {
        std::lock_guard lock(recordsMutex);
        for (auto const &record : Records())
          if (record->taskbar == window)
            local.push_back(record);
      }
      unsigned generation = redrawGeneration;
      for (auto const &record : local)
        try {
          if (record->redrawn != generation) {
            record->redrawn = generation;
            if (record->animated)
              record->animated->Redraw();
          }
          Refresh(record);
        } catch (...) {
          Wh_Log(L"TrayAnimationError %08X", winrt::to_hresult());
        }
    }
    return 0;
  }
  if (message == WM_NCDESTROY) {
    if (splitBars && !updatingButtons)
      splitBars->erase(window);
    if (soundTap && soundTap->taskbar == window)
      CancelSoundTap();
    if (languageTap && languageTap->taskbar == window)
      CancelLanguageTap();
    {
      std::lock_guard lock(pulsesMutex);
      if (auto it = pulses.find(window); it != pulses.end()) {
        it->second->active = false;
        pulses.erase(it);
      }
    }
    WindhawkUtils::RemoveWindowSubclassFromAnyThread(window, VolumeProc);
  }
  return DefSubclassProc(window, message, w, l);
}
inline bool EnsurePulse(HWND window) {
  {
    std::lock_guard lock(pulsesMutex);
    if (pulses.contains(window))
      return true;
  }
  if (WindhawkUtils::SetWindowSubclassFromAnyThread(window, VolumeProc, 0)) {
    std::lock_guard lock(pulsesMutex);
    pulses.emplace(window, std::make_shared<VolumePulse>(window));
    return true;
  }
  return false;
}
inline void VolumeChanged() {
  std::vector<std::shared_ptr<VolumePulse>> copy;
  {
    std::lock_guard lock(pulsesMutex);
    for (auto const &[window, pulse] : pulses)
      copy.push_back(pulse);
  }
  for (auto const &pulse : copy)
    pulse->Post();
}
inline void RefreshSettings() {
  if (stopping)
    return;
  for (auto taskbar : Taskbars())
    Dispatch(taskbar, [taskbar] {
      SyncButtons(taskbar, SettingsSnapshot().separateTrayButtons);
      std::vector<std::shared_ptr<Record>> local;
      {
        std::lock_guard lock(recordsMutex);
        for (auto const &record : Records())
          if (record->taskbar == taskbar)
            local.push_back(record);
      }
      for (auto const &record : local)
        try {
          Refresh(record);
        } catch (...) {
          Wh_Log(L"Tray settings refresh: %08X", winrt::to_hresult());
        }
    });
}
inline void Observe(X::FrameworkElement const &element, HWND taskbar) {
  if (!element || stopping)
    return;
  EnsurePulse(taskbar);
  {
    std::lock_guard lock(recordsMutex);
    for (auto const &r : Records())
      if (r->thread == GetCurrentThreadId() && r->icon.get() == element)
        return;
  }
  auto record = std::make_shared<Record>();
  record->thread = GetCurrentThreadId();
  record->taskbar = taskbar;
  record->dispatcher = element.Dispatcher();
  record->icon = winrt::make_weak(element);
  std::weak_ptr<Record> weak = record;
  record->loaded = element.Loaded([weak](auto &&, auto &&) {
    if (auto r = weak.lock())
      try {
        r->attempts = 0;
        Refresh(r);
        if (!updatingButtons && SettingsSnapshot().separateTrayButtons &&
            TrayPartOf(r->icon.get()) == TrayPart::Combined)
          PostMessageW(r->taskbar, trayButtonsMessage, 0, 0);
        if ((r->watchedLeaves.empty() || r->leafWatchesFailed) &&
            (r->attached || InControlCenter(r->icon.get())))
          r->timer.Start();
      } catch (...) {
        Wh_Log(L"Volume icon attach failed");
      }
  });
  record->layout = element.LayoutUpdated([weak](auto &&, auto &&) {
    if (auto r = weak.lock(); r && !stopping && r->glyphScanPending)
      try {
        Refresh(r);
      } catch (...) {
        Wh_Log(L"Tray template update: %08X", winrt::to_hresult());
      }
  });
  record->timer = X::DispatcherTimer();
  record->timer.Interval(std::chrono::milliseconds(300));
  record->tick = record->timer.Tick([weak](auto &&, auto &&) {
    if (auto r = weak.lock())
      try {
        Refresh(r);
      } catch (...) {
        Wh_Log(L"TrayAnimationError %08X", winrt::to_hresult());
        r->timer.Stop();
        Wh_Log(L"Volume icon refresh failed");
      }
  });
  {
    std::lock_guard lock(recordsMutex);
    Records().push_back(record);
  }
  Refresh(record);
  if ((record->watchedLeaves.empty() || record->leafWatchesFailed) &&
      (record->attached || InControlCenter(element)))
    record->timer.Start();
}
inline void Walk(X::DependencyObject const &node, HWND taskbar) {
  if (auto element = node.try_as<X::FrameworkElement>())
    if (VolumeLeaf(element) || NetworkLeaf(element)) {
      auto icon = element;
      for (auto ancestor = element; ancestor;
           ancestor = M::VisualTreeHelper::GetParent(ancestor).try_as<X::FrameworkElement>()) {
        if (std::wstring_view(winrt::get_class_name(ancestor)).find(L"SystemTray.IconView") !=
            std::wstring_view::npos) {
          icon = ancestor;
          break;
        }
      }
      if (InControlCenter(icon))
        Observe(icon, taskbar);
      return;
    }
  for (int i = 0; i < M::VisualTreeHelper::GetChildrenCount(node); i++)
    Walk(M::VisualTreeHelper::GetChild(node, i), taskbar);
}
using Construct = void *(WINAPI *)(void *);
inline Construct originalConstructor = nullptr;
inline void *WINAPI Constructed(void *self) {
  auto result = originalConstructor(self);
  if (stopping)
    return result;
  // Explorer can create the tray after Wh_ModAfterInit has already run.
  HookTrayMenus();
  // C++/WinRT implementation's projected interface occupies the second slot.
  try {
    auto address = reinterpret_cast<IUnknown **>(self) + 1;
    if (Readable(address, sizeof(void *)) && *address) {
      X::FrameworkElement element{nullptr};
      (*address)->QueryInterface(winrt::guid_of<X::FrameworkElement>(), winrt::put_abi(element));
      if (element) {
        HWND taskbar = nullptr;
        for (auto window : Taskbars())
          if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) {
            taskbar = window;
            break;
          }
        if (taskbar)
          Observe(element, taskbar);
      }
    }
  } catch (...) {
    Wh_Log(L"New tray icon observation failed");
  }
  return result;
}
inline bool SoundShortcutAvailable() {
  // The shell registers Win+Ctrl+V, including the absence of Alt and Shift.
  // Let the original tap run if the user's keys would change that chord.
  return GetAsyncKeyState(VK_MENU) >= 0 && GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState('V') >= 0;
}
inline bool OpenNativeSound() {
  if (!SoundShortcutAvailable())
    return false;
  auto down = [](int code) { return (GetAsyncKeyState(code) & 0x8000) != 0; };
  INPUT input[6]{};
  UINT count = 0;
  bool winHeld = down(VK_LWIN) || down(VK_RWIN), ctrlHeld = down(VK_CONTROL);
  auto key = [&](WORD code, bool up) {
    input[count].type = INPUT_KEYBOARD;
    input[count].ki.wVk = code;
    input[count++].ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
  };
  if (!winHeld)
    key(VK_LWIN, false);
  if (!ctrlHeld)
    key(VK_CONTROL, false);
  key('V', false);
  key('V', true);
  if (!ctrlHeld)
    key(VK_CONTROL, true);
  if (!winHeld)
    key(VK_LWIN, true);
  auto sent = SendInput(count, input, sizeof(INPUT));
  Wh_Log(L"Native Sound shortcut: %u/%u events", sent, count);
  return sent == count;
}
inline void ButtonStrip::LaunchSound() {
  if (!stopping && OpenNativeSound())
    soundLaunch_.Sent(GetTickCount64());
}
inline void ButtonStrip::ReleaseSoundClick(TrayPress const &press) {
  if (stopping)
    return;
  CancelLanguageTap();
  CancelSoundTap();
  pendingQuick = {};
  auto current = CurrentPanel(taskbar_);
  if (press.reopening && current.page == PanelPage::Sound) {
    // A very short click can finish before the outgoing HWND is cloaked.
    // Deliver it on the hide event, unless another press supersedes it.
    soundLaunch_.AfterHide(GetTickCount64());
    return;
  }
  if (press.dismiss == PanelPage::Sound || current.page == PanelPage::Sound) {
    // A repeat press normally deactivates the flyout on pointer-down. Never
    // toggle the root URI here: it can reopen QS after the flyout hides.
    if (current.page == PanelPage::Sound)
      closing_ = PanelPage::Sound;
    if (current.window && current.window == GetForegroundWindow())
      SetForegroundWindow(taskbar_);
    if (soundDismissMessage && current.window && GetForegroundWindow() == taskbar_)
      PostMessageW(current.window, soundDismissMessage, reinterpret_cast<WPARAM>(taskbar_), 0);
    return;
  }
  LaunchSound();
}
// The native handler takes TappedRoutedEventArgs by value. In the MSVC ABI the
// caller passes the address of a temporary and the callee destroys it; the
// mod's compiler would treat a by-value parameter differently, so the hook takes
// that address and the native handler (or this hook, when it handles the tap)
// releases the object.
using NativeTapped = void(WINAPI *)(void *, IInspectable const &, void *);
inline NativeTapped originalTapped = nullptr;
inline bool SoundPageShown(HMONITOR monitor) {
  for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, nullptr, nullptr));)
    if (GetPropW(window, soundPageProperty) == monitor && WindowShown(window) &&
        MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == monitor)
      return true;
  return false;
}
inline HWND IconTaskbar(X::FrameworkElement const &icon, bool mouse) {
  auto root = icon.XamlRoot();
  POINT cursor{};
  bool haveCursor = mouse && GetCursorPos(&cursor);
  HWND only = nullptr, underCursor = nullptr;
  bool multiple = false;
  for (auto taskbar : Taskbars()) {
    if (GetWindowThreadProcessId(taskbar, nullptr) != GetCurrentThreadId())
      continue;
    if (root && Root(taskbar) == root)
      return taskbar;
    RECT bounds{};
    if (haveCursor && GetWindowRect(taskbar, &bounds) && PtInRect(&bounds, cursor))
      underCursor = taskbar;
    multiple |= only != nullptr;
    only = taskbar;
  }
  return multiple ? underCursor : only;
}
inline bool AwaitSoundPage(SoundTap tap) {
  if (!soundShownMessage || !EnsurePulse(tap.taskbar) ||
      !SetPropW(tap.taskbar, soundRequestProperty, reinterpret_cast<HANDLE>(tap.token)))
    return false;
  soundTap.emplace(std::move(tap));
  if (!SetTimer(soundTap->taskbar, soundTap->token, 1200, nullptr)) {
    CancelSoundTap();
    return false;
  }
  return true;
}
inline bool IsControlCenterWindow(HWND window) {
  WCHAR name[48]{};
  return GetClassNameW(window, name, ARRAYSIZE(name)) && !_wcsicmp(name, L"ControlCenterWindow");
}
inline void RetrySoundTap() {
  auto tap = std::move(*soundTap);
  CancelSoundTap();
  auto foreground = GetForegroundWindow();
  if (stopping || !SettingsSnapshot().quickSoundAccess || !tap.icon.IsLoaded() ||
      MonitorFromWindow(tap.taskbar, MONITOR_DEFAULTTONULL) != tap.monitor ||
      SoundPageShown(tap.monitor) ||
      (foreground != tap.foreground && foreground != tap.taskbar &&
       !IsControlCenterWindow(foreground)))
    return;
  tap.args.Handled(tap.handled);
  // The projected icon keeps the native object alive until the replay. The
  // original callee releases the reference in this ABI argument slot.
  auto slot = winrt::detach_abi(tap.args);
  Wh_Log(L"No Sound page confirmed on the target monitor; replaying the tray tap");
  originalTapped(tap.self, tap.sender, &slot);
}
inline void WINAPI Tapped(void *self, IInspectable const &sender, void *argsSlot) {
  auto &args = *static_cast<X::Input::TappedRoutedEventArgs *>(argsSlot);
  CancelLanguageTap();
  CancelSoundTap();
  auto settings = SettingsSnapshot();
  if (!stopping && (settings.quickSoundAccess || settings.trayMiddleClickMute ||
                    settings.separateTrayButtons))
    try {
      // Intercept the shell's own handler, before it activates Quick Settings.
      // A later UIElement.Tapped subscription cannot cancel an action already
      // performed by this handler.
      auto address = reinterpret_cast<IUnknown **>(self) + 1;
      if (Readable(address, sizeof(void *)) && *address) {
        X::FrameworkElement icon{nullptr};
        (*address)->QueryInterface(winrt::guid_of<X::FrameworkElement>(), winrt::put_abi(icon));
        if (icon && settings.separateTrayButtons) {
          if (splitBars && args.PointerDeviceType() == winrt::Windows::Devices::Input::PointerDeviceType::Mouse)
            for (auto const &[window, bar] : *splitBars)
              if (bar->SuppressClick(icon)) {
                args.Handled(true);
                args = nullptr;
                return;
              }
          auto part = TrayPartOf(icon);
          if (part == TrayPart::None && IsLanguageIcon(icon) &&
              BeginLanguageTap(IconTaskbar(icon, args.PointerDeviceType() ==
                                         winrt::Windows::Devices::Input::PointerDeviceType::Mouse),
                                      self, icon, sender, args)) {
            args.Handled(true);
            args = nullptr;
            return;
          }
          if ((part == TrayPart::Network || part == TrayPart::Battery) &&
              ClickTrayPart(IconTaskbar(icon, args.PointerDeviceType() ==
                                         winrt::Windows::Devices::Input::PointerDeviceType::Mouse), part)) {
            args.Handled(true);
            args = nullptr;
            return;
          }
        }
        if (icon && InControlCenter(icon) &&
            Find(icon, [](auto const &child) { return VolumeLeaf(child); })) {
          bool mouse =
              args.PointerDeviceType() == winrt::Windows::Devices::Input::PointerDeviceType::Mouse;
          // Tapped is independent of the handled flag on the pointer events.
          if (settings.trayMiddleClickMute && mouse && ConsumeMiddleTap(icon)) {
            args.Handled(true);
            Wh_Log(L"Tray middle click: suppressed the panel tap");
            args = nullptr; // the callee's share of the by-value argument
            return;
          }
          if (settings.quickSoundAccess)
            if (auto taskbar = IconTaskbar(icon, mouse)) {
              if (settings.separateTrayButtons && ClickTrayPart(taskbar, TrayPart::Sound)) {
                args.Handled(true);
                args = nullptr;
                return;
              }
              auto monitor = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONULL);
              auto token = SoundRequestToken(GetTickCount64(), ++nextSoundTap);
              if (monitor && (SoundPageShown(monitor) ||
                              AwaitSoundPage({taskbar, monitor, token, self, icon, sender,
                                              args, args.Handled(), GetForegroundWindow()})) &&
                  OpenNativeSound()) {
                args.Handled(true);
                args = nullptr; // the callee's share of the by-value argument
                try {
                  Observe(icon, taskbar);
                } catch (...) {
                  Wh_Log(L"Lazy volume icon styling failed; click was still handled");
                }
                return;
              }
            }
        }
      }
    } catch (winrt::hresult_error const &error) {
      Wh_Log(L"Native volume handler: 0x%08X", error.code().value);
    }
  CancelSoundTap();
  originalTapped(self, sender, argsSlot);
}
inline void FinishLanguageTap(HWND bar, HWND panel) {
  if (!languageTap || languageTap->taskbar != bar || languageTap->foreground != panel)
    return;
  if (WindowShown(panel))
    return;
  auto tap = std::move(*languageTap);
  languageTap.reset();
  KillTimer(bar, tap.token);
  if (stopping || !tap.icon.IsLoaded() || CurrentPanel(bar).window || GetAsyncKeyState(VK_ESCAPE) < 0 ||
      !SettingsSnapshot().separateTrayButtons)
    return;
  tap.args.Handled(tap.handled);
  auto slot = winrt::detach_abi(tap.args);
  originalTapped(tap.self, tap.sender, &slot);
}
inline bool HookTray(HMODULE module) {
  // Undecorated names verified against the same RVAs in both cached SystemTray PDBs.
  // SystemTray.dll
  WindhawkUtils::SYMBOL_HOOK hooks[] = {
      {{L"public: __cdecl winrt::SystemTray::implementation::IconView::IconView(void)"},
       &originalConstructor,
       Constructed},
      {{L"private: void __cdecl winrt::SystemTray::implementation::IconView::OnTappedHandler("
        L"struct winrt::Windows::Foundation::IInspectable const &,"
        L"struct winrt::Windows::UI::Xaml::Input::TappedRoutedEventArgs)"},
       &originalTapped,
       Tapped}};
  auto result = WindhawkUtils::HookSymbols(module, hooks, ARRAYSIZE(hooks));
  return result;
}
using Load = decltype(&LoadLibraryExW);
inline Load originalLoad = nullptr;
inline HMODULE WINAPI Loaded(LPCWSTR path, HANDLE file, DWORD flags) {
  auto module = originalLoad(path, file, flags);
  if (module && !stopping && module == GetModuleHandleW(L"SystemTray.dll") &&
      !moduleHooked.exchange(true))
    if (HookTray(module))
      Wh_ApplyHookOperations();
  return module;
}
inline bool Initialize(HINSTANCE instance) {
  moduleInstance = instance;
  stopping = false;
  audio.emplace();
  powerWake.emplace([] {
    ++redrawGeneration;
    VolumeChanged();
  });
  wiredCache = -1;
  if (NotifyIpInterfaceChange(AF_UNSPEC, IpInterfaceChanged, nullptr, FALSE, &ipNotification) !=
      NO_ERROR)
    ipNotification = nullptr;
  auto taskbar = GetModuleHandleW(L"Taskbar.dll");
  if (!taskbar)
    taskbar = LoadLibraryExW(L"taskbar.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!taskbar) {
    Wh_Log(L"Taskbar.dll unavailable: %u", GetLastError());
    return false;
  }
  // Taskbar.dll
  WindhawkUtils::SYMBOL_HOOK roots[] = {
      {{LR"(const CTaskBand::`vftable'{for `ITaskListWndSite'})"}, &siteVtable},
      {{LR"(public: virtual class std::shared_ptr<class TaskbarHost> __cdecl CTaskBand::GetTaskbarHost(void)const )"},
       &getHost},
      {{LR"(const CSecondaryTaskBand::`vftable'{for `ITaskListWndSite'})"}, &secondarySiteVtable, nullptr, true},
      {{LR"(public: virtual class std::shared_ptr<class TaskbarHost> __cdecl CSecondaryTaskBand::GetTaskbarHost(void)const )"},
       &getSecondaryHost, nullptr, true},
      {{LR"(public: int __cdecl TaskbarHost::FrameHeight(void)const )"}, &frameHeight},
      {{LR"(public: void __cdecl std::_Ref_count_base::_Decref(void))"}, &decref}};
  if (!WindhawkUtils::HookSymbols(taskbar, roots, ARRAYSIZE(roots)))
    Wh_Log(L"Taskbar root symbols unavailable; constructor/tap discovery retained");
  if (auto module = GetModuleHandleW(L"SystemTray.dll")) {
    moduleHooked = true;
    auto result = HookTray(module);
    if (result)
      audio->Start(VolumeChanged);
    return result;
  }
  auto load =
      reinterpret_cast<Load>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "LoadLibraryExW"));
  auto result = WindhawkUtils::SetFunctionHook(load, Loaded, &originalLoad);
  if (result)
    audio->Start(VolumeChanged);
  return result;
}
inline void AttachExisting() {
  for (auto taskbar : Taskbars())
    Dispatch(taskbar, [taskbar] {
      HookTrayMenus();
      EnsurePulse(taskbar);
      if (auto root = Root(taskbar))
        Walk(root.Content(), taskbar);
      SyncButtons(taskbar, SettingsSnapshot().separateTrayButtons);
    });
  size_t attached = 0;
  {
    std::lock_guard lock(recordsMutex);
    for (auto const &r : Records())
      if (r->attached)
        attached++;
  }
  Wh_Log(L"Sound panel: attached %zu volume icons", attached);
}
inline void ReleaseRecord(std::shared_ptr<Record> const &record) {
  try {
    if (record->timer) {
      record->timer.Stop();
      record->timer.Tick(record->tick);
      record->timer = nullptr;
    }
    if (auto icon = record->icon.get()) {
      if (record->layout.value) {
        icon.LayoutUpdated(record->layout);
        record->layout = {};
      }
      if (record->loaded.value) {
        icon.Loaded(record->loaded);
        record->loaded = {};
      }
      if (record->middleGesture) {
        icon.RemoveHandler(X::UIElement::PointerPressedEvent(), record->middleGesture);
        icon.RemoveHandler(X::UIElement::PointerReleasedEvent(), record->middleGesture);
      }
    }
    record->middleGesture = nullptr;
    for (auto &[identity, watch] : record->watchedLeaves)
      for (auto &revoke : watch.revoke)
        revoke();
    record->watchedLeaves.clear();
    record->networkFit.Restore();
    record->fittedNetwork = nullptr;
    RestoreGlyphs(record);
    RemoveVisual(record);
    record->animated.reset();
    std::lock_guard lock(recordsMutex);
    auto it = std::find(Records().begin(), Records().end(), record);
    if (it != Records().end())
      Records().erase(it);
  } catch (...) {
    Wh_Log(L"Tray record cleanup on UI thread %u: %08X",
           GetCurrentThreadId(), winrt::to_hresult());
  }
}
inline void ReleaseSplitIcons(X::FrameworkElement const &button) {
  std::vector<std::shared_ptr<Record>> local;
  {
    std::lock_guard lock(recordsMutex);
    for (auto const &record : Records())
      if (record->thread == GetCurrentThreadId())
        local.push_back(record);
  }
  for (auto const &record : local)
    for (auto e = record->icon.get(); e; e = Parent(e))
      if (e == button) {
        ReleaseRecord(record);
        break;
      }
}
// All XAML cleanup and the final Record destruction stay on the owner thread.
// Leave a record in the no_destroy vector if cleanup fails partway through.
inline void CleanupThreadRecords() {
  CancelLanguageTap();
  CancelSoundTap();
  splitBars.reset();
  std::vector<std::shared_ptr<Record>> local;
  std::vector<MenuEntry> menus;
  {
    std::lock_guard lock(recordsMutex);
    for (auto const &record : Records())
      if (record->thread == GetCurrentThreadId())
        local.push_back(record);
    for (auto const &entry : MenuEntries()) {
      if (entry.thread != GetCurrentThreadId())
        continue;
      menus.push_back(entry);
    }
  }
  for (auto const &entry : menus)
    try {
      auto item = entry.item.get();
      if (item)
        item.Click(entry.click);
      if (auto menu = entry.menu.get()) {
        uint32_t index;
        auto items = menu.Items();
        if (item && items.IndexOf(item, index))
          items.RemoveAt(index);
        if (auto separator = entry.separator.get(); separator && items.IndexOf(separator, index))
          items.RemoveAt(index);
      }
      std::lock_guard lock(recordsMutex);
      std::erase_if(MenuEntries(), [&](auto const &stored) {
        return stored.thread == entry.thread && stored.click.value == entry.click.value &&
               stored.menu.get() == entry.menu.get() && stored.item.get() == item;
      });
    } catch (...) {
      Wh_Log(L"Tray menu cleanup on UI thread %u: %08X", entry.thread, winrt::to_hresult());
    }
  for (auto const &record : local)
    ReleaseRecord(record);
}
inline void Shutdown() {
  stopping = true;
  powerWake.reset();
  if (ipNotification) {
    CancelMibChangeNotify2(ipNotification); // waits for a running callback
    ipNotification = nullptr;
  }
  std::vector<HWND> windows = Taskbars();
  auto rememberWindow = [&](HWND window) {
    if (window && std::find(windows.begin(), windows.end(), window) == windows.end())
      windows.push_back(window);
  };
  {
    std::lock_guard lock(pulsesMutex);
    for (auto const &[window, pulse] : pulses) {
      pulse->active = false;
      rememberWindow(window);
    }
  }
  if (audio)
    audio->Stop();
  {
    std::lock_guard lock(recordsMutex);
    for (auto const &record : Records())
      rememberWindow(record->taskbar);
  }
  for (auto window : windows) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (process == GetCurrentProcessId()) {
      // The subclass has its own synchronous removal message, independent
      // of whether our window-dispatch hook can be installed.
      WindhawkUtils::RemoveWindowSubclassFromAnyThread(window, VolumeProc);
      Dispatch(window, CleanupThreadRecords);
    }
  }
  std::map<DWORD, winrt::Windows::UI::Core::CoreDispatcher> remaining;
  {
    std::lock_guard lock(recordsMutex);
    for (auto const &record : Records())
      remaining.try_emplace(record->thread, record->dispatcher);
    for (auto const &entry : MenuEntries())
      remaining.try_emplace(entry.thread, entry.dispatcher);
  }
  for (auto const &[thread, dispatcher] : remaining) {
    auto threadHandle = OpenThread(SYNCHRONIZE, FALSE, thread);
    bool exited = threadHandle && WaitForSingleObject(threadHandle, 0) == WAIT_OBJECT_0;
    if (threadHandle)
      CloseHandle(threadHandle);
    if (exited) {
      Wh_Log(L"Tray UI thread %u has exited; retaining its XAML records", thread);
      continue;
    }
    if (DispatchCleanup(dispatcher, CleanupThreadRecords))
      Wh_Log(L"Tray shutdown: dispatcher cleanup ran on UI thread %u", thread);
    else
      Wh_Log(L"Tray UI thread %u is shutting down; retaining its XAML records", thread);
  }
  {
    std::lock_guard lock(pulsesMutex);
    pulses.clear();
  }
  {
    std::lock_guard lock(recordsMutex);
    if (recordStorage && recordStorage->empty())
      recordStorage.reset();
    else if (recordStorage)
      Wh_Log(L"Retaining %zu tray records on unreachable UI threads", recordStorage->size());
    if (menuStorage && menuStorage->empty())
      menuStorage.reset();
    else if (menuStorage)
      Wh_Log(L"Retaining %zu tray menu entries on unreachable UI threads", menuStorage->size());
  }
  audio.reset();
}
} // namespace native::tray
