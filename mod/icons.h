#pragma once
// Lucide ISC assets are used for the mixer and the taskbar Ethernet icon.
// The two vertical sliders are shared by the Sound device settings buttons.
namespace sound {
inline PCWSTR IconMarkup(std::wstring_view name) {
  // Two switches distinguish Quick Settings from the Sound mixer.
  if (name == L"quick-settings")
    return LR"icon(
<Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2"
      Data="M6 3.5H18 A3.5 3.5 0 0 1 18 10.5H6 A3.5 3.5 0 0 1 6 3.5Z
            M6 13.5H18 A3.5 3.5 0 0 1 18 20.5H6 A3.5 3.5 0 0 1 6 13.5Z"/>
<Ellipse Canvas.Left="16.25" Canvas.Top="5.25" Width="3.5" Height="3.5"
         Fill="{ThemeResource SystemControlForegroundBaseHighBrush}"/>
<Ellipse Canvas.Left="4.25" Canvas.Top="15.25" Width="3.5" Height="3.5"
         Fill="{ThemeResource SystemControlForegroundBaseHighBrush}"/>
)icon";
  if (name == L"device-settings")
    return LR"icon(
<Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2"
      StrokeStartLineCap="Round" StrokeEndLineCap="Round"
      Data="M7 3V5 M7 11V21 M17 3V13 M17 19V21
            M7 6 A2 2 0 1 1 7 10 A2 2 0 1 1 7 6 Z
            M17 14 A2 2 0 1 1 17 18 A2 2 0 1 1 17 14 Z"/>
)icon";
  if (name == L"sliders-horizontal")
    return LR"icon(<Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M10 5H3"/><Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M12 19H3"/><Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M14 3v4"/><Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M16 17v4"/><Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M21 12h-9"/><Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M21 19h-5"/><Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M21 5h-7"/><Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M8 10v4"/><Path Stroke="{ThemeResource SystemControlForegroundBaseHighBrush}" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Data="M8 12H3"/>)icon";
  return L"";
}
// Lucide ethernet-port (ISC), 24x24 grid, for the taskbar network icon.
// Polylines generated from the Lucide path; the "cut" variants leave a gap in
// the outline where the status badge sits (XAML has no masks), the badges are
// filled with EvenOdd holes. Stroke 1.5 on the 24 grid = 1 DIP at 16 DIP.
inline constexpr PCWSTR ethernetPort =
    L"M10,8 L10,9 M14,8 L14,9 M18,8 L18,9 M6,8 L6,9 M19,17 L18.7,17.02 18.31,17.12 17.95,17.29 "
    L"17.71,17.47 17.5,17.68 17.32,17.92 16.75,18.98 16.52,19.3 16.31,19.52 16.06,19.69 "
    L"15.89,19.79 15.61,19.9 15.32,19.97 15.02,20 8.92,20 8.53,19.94 8.24,19.85 7.97,19.72 "
    L"7.65,19.48 7.51,19.34 7.33,19.1 6.76,18.04 6.59,17.79 6.32,17.5 6,17.27 5.63,17.1 5.24,17.01 "
    L"5.04,17 3.94,17 3.65,16.97 3.45,16.92 3.17,16.82 2.82,16.62 2.53,16.35 2.4,16.2 2.24,15.95 "
    L"2.12,15.67 2.06,15.48 2,15.08 2,5.88 2.04,5.59 2.13,5.3 2.21,5.11 2.36,4.86 2.55,4.62 "
    L"2.69,4.49 2.85,4.36 3.11,4.21 3.39,4.1 3.58,4.04 3.98,4 20.08,4 20.38,4.04 20.67,4.11 "
    L"20.94,4.24 21.19,4.4 21.49,4.67 21.72,4.99 21.82,5.17 21.92,5.45 21.99,5.84 22,14.94 "
    L"21.97,15.34 21.9,15.63 21.83,15.82 21.63,16.16 21.36,16.46 21.13,16.65 20.96,16.75 "
    L"20.59,16.91 20.2,16.99 19,17 Z";
inline constexpr PCWSTR ethernetPortCutX =
    L"M10,8 L10,9 M14,8 L14,9 M18,8 L18,9 M6,8 L6,9 M11.32,20 L8.92,20 8.53,19.94 8.15,19.81 "
    L"7.97,19.72 7.73,19.54 7.45,19.26 7.28,19.01 6.65,17.87 6.4,17.57 6.08,17.32 5.73,17.14 "
    L"5.34,17.03 5.04,17 3.84,16.99 3.55,16.95 3.36,16.89 2.99,16.73 2.74,16.56 2.46,16.28 "
    L"2.24,15.95 2.12,15.67 2.06,15.48 2,15.08 2,5.88 2.04,5.59 2.09,5.39 2.25,5.03 2.42,4.78 "
    L"2.55,4.62 2.85,4.36 3.11,4.21 3.39,4.1 3.68,4.03 3.98,4 19.98,4 20.38,4.04 20.76,4.15 "
    L"20.94,4.24 21.19,4.4 21.35,4.52 21.55,4.74 21.72,4.99 21.82,5.17 21.92,5.45 21.98,5.74 "
    L"22,6.04 22,12.14";
inline constexpr PCWSTR ethernetPortCutWarn =
    L"M10,8 L10,9 M14,8 L14,9 M18,8 L18,9 M6,8 L6,9 M11.82,20 L8.92,20 8.53,19.94 8.24,19.85 "
    L"7.97,19.72 7.81,19.6 7.58,19.41 7.45,19.26 7.28,19.01 6.65,17.87 6.4,17.57 6.08,17.32 "
    L"5.73,17.14 5.34,17.03 5.04,17 3.84,16.99 3.55,16.95 3.36,16.89 2.99,16.73 2.74,16.56 "
    L"2.46,16.28 2.24,15.95 2.12,15.67 2.06,15.48 2,15.08 2,5.88 2.04,5.59 2.09,5.39 2.16,5.2 "
    L"2.3,4.94 2.42,4.78 2.62,4.55 2.85,4.36 3.02,4.26 3.2,4.17 3.48,4.07 3.78,4.01 4.08,4 19.98,4 "
    L"20.28,4.02 20.48,4.06 20.76,4.15 20.94,4.24 21.19,4.4 21.35,4.52 21.55,4.74 21.67,4.9 "
    L"21.82,5.17 21.89,5.35 21.97,5.64 21.99,5.84 22,14.34";
inline constexpr PCWSTR ethernetBadgeX =
    L"F0 M13.5,18.5 A5,5 0 1 1 23.5,18.5 A5,5 0 1 1 13.5,18.5 Z M19.42,16.45 L20.55,17.58 "
    L"L19.63,18.5 L20.55,19.42 L19.42,20.55 L18.5,19.63 L17.58,20.55 L16.45,19.42 L17.37,18.5 "
    L"L16.45,17.58 L17.58,16.45 L18.5,17.37 Z";
inline constexpr PCWSTR ethernetBadgeWarn =
    L"F0 M18.5,12.7 L24.1,22.8 L12.9,22.8 Z M17.8,16.1 L19.2,16.1 L19.05,19.6 L17.95,19.6 Z "
    L"M17.65,21.25 A0.85,0.85 0 1 1 19.35,21.25 A0.85,0.85 0 1 1 17.65,21.25 Z";
} // namespace sound
