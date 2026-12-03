#pragma once
#include <windows.h>
#include <algorithm>
#include <vector>

namespace native::hdr {
// Windows' SDR-content-brightness slider spans 80..480 nits. DisplayConfig
// expresses this as thousandths of 80 nits, not as the panel's backlight level.
// https://learn.microsoft.com/windows/win32/api/wingdi/ns-wingdi-displayconfig_sdr_white_level
constexpr ULONG WhiteLevel(int percent) {
  return 1000 + 50 * std::clamp(percent, 0, 100);
}
constexpr int Percentage(ULONG white) {
  return white <= 1000 ? 0 : white >= 6000 ? 100 : int((white - 1000 + 25) / 50);
}
constexpr bool IsHdrMode(UINT32 activeColorMode) {
  // DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR. WCG/ACM (1) is not HDR.
  return activeColorMode == 2;
}
struct Target {
  LUID adapter{};
  UINT32 id = 0;
};
struct State {
  Target target;
  bool enabled = false;
  LONG error = ERROR_SUCCESS;
};
template <class T>
void Header(T &info, DISPLAYCONFIG_DEVICE_INFO_TYPE type, Target target) {
  info.header.type = type;
  info.header.size = sizeof(info);
  info.header.adapterId = target.adapter;
  info.header.id = target.id;
}
inline LONG Enabled(Target target, bool &enabled) {
  // The newer SDK declaration is hidden behind NTDDI_WIN11_GA in MinGW.
  // Keep the ABI local so the mod still builds with Windhawk's existing target.
  // https://github.com/microsoft/win32metadata/blob/main/generation/WinSDK/RecompiledIdlHeaders/um/wingdi.h
  struct ColorInfo2 {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 flags;
    DISPLAYCONFIG_COLOR_ENCODING encoding;
    UINT32 bitsPerChannel;
    UINT32 activeColorMode;
  } info2{};
  static_assert(sizeof(ColorInfo2) == 36);
  Header(info2, static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(15), target);
  LONG error = DisplayConfigGetDeviceInfo(&info2.header);
  if (error == ERROR_SUCCESS) {
    enabled = IsHdrMode(info2.activeColorMode);
    return error;
  }
  if (error != ERROR_INVALID_PARAMETER && error != ERROR_NOT_SUPPORTED)
    return error;
  DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info{};
  Header(info, DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, target);
  error = DisplayConfigGetDeviceInfo(&info.header);
  if (error == ERROR_SUCCESS) {
    // The mod targets Windows 11 24H2+, where INFO_2 normally succeeds.
    // Legacy Advanced Color enabled can mean either HDR or SDR with ACM.
    // Fail closed rather than change the wrong control on an ambiguous driver.
    if (info.advancedColorEnabled)
      return ERROR_NOT_SUPPORTED;
    enabled = false;
  }
  return error;
}
inline State Probe(HMONITOR monitor) {
  State result;
  MONITORINFOEXW monitorInfo{};
  monitorInfo.cbSize = sizeof(monitorInfo);
  if (!monitor || !GetMonitorInfoW(monitor, &monitorInfo)) {
    result.error = ERROR_INVALID_MONITOR_HANDLE;
    return result;
  }
  // Topology can change between the size query and the actual enumeration.
  for (int attempt = 0; attempt < 3; ++attempt) {
    UINT32 pathCount = 0, modeCount = 0;
    result.error = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
    if (result.error != ERROR_SUCCESS)
      return result;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    result.error = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                                     &modeCount, modes.data(), nullptr);
    if (result.error == ERROR_INSUFFICIENT_BUFFER)
      continue;
    if (result.error != ERROR_SUCCESS)
      return result;
    unsigned matches = 0;
    LONG colorError = ERROR_SUCCESS;
    for (UINT32 i = 0; i < pathCount; ++i) {
      auto const &path = paths[i];
      DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
      Header(source, DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
             {path.sourceInfo.adapterId, path.sourceInfo.id});
      if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
          _wcsicmp(source.viewGdiDeviceName, monitorInfo.szDevice) != 0)
        continue;
      ++matches;
      Target target{path.targetInfo.adapterId, path.targetInfo.id};
      bool enabled = false;
      LONG error = Enabled(target, enabled);
      if (error != ERROR_SUCCESS)
        colorError = error;
      if (enabled) {
        result.enabled = true;
        result.target = target;
      }
    }
    // A cloned GDI source may identify several physical targets. A single
    // slider must not silently change a different target or all cloned panels.
    result.error = !matches ? ERROR_NOT_FOUND
                   : result.enabled && matches != 1 ? ERROR_NOT_SUPPORTED
                                                    : colorError;
    return result;
  }
  return result;
}
inline LONG Read(Target target, int &percent) {
  DISPLAYCONFIG_SDR_WHITE_LEVEL info{};
  Header(info, DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, target);
  LONG error = DisplayConfigGetDeviceInfo(&info.header);
  if (error == ERROR_SUCCESS) {
    if (!info.SDRWhiteLevel)
      return ERROR_INVALID_DATA;
    percent = Percentage(info.SDRWhiteLevel);
  }
  return error;
}
inline LONG Write(Target target, int percent) {
  // There is no documented setter for the system SDR white level. Windows'
  // private DisplayConfig request -18 is also used by HDRTray/Luma:
  // https://github.com/res2k/HDRTray/blob/main/common/HDR.cpp
  // https://github.com/Filoppi/Luma-Framework/blob/main/Source/Core/utils/display.inl
  // Always return its real status; a working getter does not prove this private
  // request is supported on a particular Windows build/driver.
  struct SetWhite {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    ULONG whiteLevel;
    BYTE finalValue;
  } info{};
  static_assert(sizeof(SetWhite) == 28);
  Header(info, static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-18), target);
  info.whiteLevel = WhiteLevel(percent);
  info.finalValue = TRUE;
  return DisplayConfigSetDeviceInfo(&info.header);
}
} // namespace native::hdr
