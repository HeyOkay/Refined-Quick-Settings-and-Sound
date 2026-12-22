# Refined Quick Settings, Sound & Separate Tray Icons

[Русский](docs/README.ru.md) · [Changelog](docs/CHANGELOG.md)

![Quick Settings, the Sound mixer and drag-and-drop tray icons](docs/assets/preview-1.0.0-hq.webp)

Choose how Quick Settings and the volume mixer look in Windows 11. Open Sound, Bluetooth devices or available networks with one click, then drag the tray icons into the order you want.

The mod uses the native Windows panels and taskbar, keeps your theme and Acrylic effects, and restores the original layout when disabled.

## Features

**Quick Settings**

- Choose up to four **Additional shortcuts** to the right of **Settings**. Empty slots and duplicates are skipped. **Display settings** appears here automatically when the brightness row has no Display button.
- **Display brightness** uses the Windows slider in the default **Auto** mode and falls back to DDC/CI on compatible monitors with DDC/CI enabled. **Disable** hides the brightness row.
- The mod places Night light and Display settings beside the brightness slider. If the native slider cannot be moved, Windows keeps its original row. Night light uses the native quick action when available and opens Night light settings otherwise.
- On devices with a battery, the battery button moves into the **Settings** row.
- In HDR mode on an external monitor, the added brightness slider adjusts Windows SDR-content brightness (80–480 nits). It does not change HDR peak brightness. The native built-in-display slider remains preferred when available.
- **Hide the media widget** is on by default. Turn it off to show the playback card above Quick Settings. Playback continues either way.
- **Rows of tiles** lets you choose 1–4 rows per page. The default is three. Windows keeps its own row count on unsupported layouts.
- **Tile shape** defaults to **Pills**, with rounded outer edges. Choose **Standard** for the Windows shape.

**Sound**

- The "Sound output" page is now simply "Sound".
- Change the output and input devices and the spatial sound provider from dropdown lists.
- The app volume mixer starts collapsed the first time you open Sound on each ShellHost UI thread. It remembers its state on subsequent openings.
- **Microphone volume** defaults to **Auto**. A slider appears above system volume when the selected microphone has an adjustable level. The button on the left mutes and unmutes the microphone without changing its level.
- **Microphone settings shortcut** shows the volume percentage by default. **Device settings** replaces it with a button for the selected microphone's Windows settings.
- **Sound settings shortcut** puts the Windows Sound settings button beside system volume by default. **None (Percentage)** shows the volume percentage. **Device settings** opens the selected output device's settings. Both modes move the Sound settings button to the header.
- **Spatial sound** controls whether the spatial audio menu appears. It is on by default.
- **Sound field shape** defaults to **Pills** for the closed output, input and spatial sound selectors. The menus keep their Windows shape.
- Volume sliders show the new value when dragged or scrolled. The default wheel step is 2 percentage points.
- Slider value tooltips use compact native controls with Windows themes and animations.
- Press a volume number to set that slider to 100. The app icon mutes or restores the app.
- **Hide from the volume mixer** takes app names or executable names, one per row. The list is empty by default. Hidden apps keep playing audio.

**Taskbar**

- **Separate tray buttons** is on by default. Click a button to open Sound, Bluetooth devices, available networks or Quick Settings. Click it again to close the panel. On devices with a battery, its button opens power settings. Drag to reorder the buttons, release to save or press Esc to cancel. Turn this option off to restore the combined Windows button.
- **Quick access to Sound** opens Sound with a click on the taskbar volume icon.
- **Middle-click to mute** is on by default. Middle-click the volume icon to mute or restore sound at the same level.
- **More sound settings** in the volume icon menu opens the classic Sound Control Panel.
- **Device Manager** is available in the network and battery icon menus.
- **Alternative icons** lets you choose icons for each location. Ethernet uses its Windows icon by default. The other alternative icons are enabled.

**Compatibility.** Keep [Separate System Tray Icons](https://github.com/ramensoftware/windhawk-mods/blob/main/mods/separate-system-tray-icons.wh.cpp) disabled while using Refined’s separate buttons. Both replace the same Windows tray group. Refined uses the Windows button template, supports dragging buttons directly on the taskbar and keeps the active button in sync with Quick Settings and the redesigned Sound page.

If HaloBattery is running, Refined recognizes its rings to coordinate tooltips and dismiss the current panel when you click a ring. HaloBattery is optional.

The interface is available in English, Russian, Spanish, German, Brazilian Portuguese and Simplified Chinese.

## Screenshots

![Quick Settings](docs/assets/quick-settings.png)

![Sound](docs/assets/sound.png)

## Compatibility

Requires Windows 11 24H2 or later (x64 or ARM64). ARM64 has not been tested; **Rows of tiles** keeps Windows' native row count there.

Instant slider-value tooltips use the native pointer-handler vtable and do not require Windows.UI.Xaml.dll symbols. If the required native handlers are unavailable, Windows' normal hover delay is retained.

Disable other mods or styling rules that modify the same Quick Settings, Sound or taskbar volume elements.

Control Center discovery uses COM-interface symbol hooks in ControlCenter.dll and the public XAML visual tree; it does not open a XAML Diagnostics connection. Compatibility with other mods that edit the same controls still requires live testing. If the panel was already open when enabling the mod, close and reopen it; restart ShellHost if it is not picked up.

## Installation from source

1. Install [Windhawk](https://windhawk.net/).
2. Download [the standalone mod source](mod/dist/refined-quick-settings-and-sound.wh.cpp).
3. In Windhawk, create a new mod, replace the template with the downloaded source, then compile and enable it.
4. If the panels do not update, restart ShellHost. Windhawk logs contain diagnostic errors.

No prebuilt DLL is required. Open Quick Settings with Win+A and Sound with Win+Ctrl+V. The taskbar volume icon also opens Sound when **Quick access to Sound** is enabled.

The repeatable mouse demo recorder is documented in [docs/PREVIEW.ru.md](docs/PREVIEW.ru.md).

## Building

Requires Python 3 and an installed Windhawk (`build.ps1` uses `C:/Program Files/Windhawk/Compiler` and Engine 1.7.3; adjust the paths for another installation).

```powershell
cd mod
.\build.ps1
.\test-model.ps1
.\test-brightness.ps1
.\test-tooltips.ps1
.\test-exit.ps1
.\test-volume-notifications.ps1
```

`build.ps1` first runs `package.py`, which assembles `mod/dist/refined-quick-settings-and-sound.wh.cpp`, a single file for the Windhawk editor. Edit the sources in `mod/`, not `dist`. `mod/test-model.ps1` checks the model logic and property interfaces. Panel opening timing: `tools/measure-panel-open.ps1`.

`test-brightness.ps1` checks HDR conversion and backend selection without changing display settings. `test-tooltips.ps1` checks callback cleanup using real Windows sliders in an isolated process without opening a panel. `test-exit.ps1` checks command restoration and cancellation of navigation and snapshot work. `test-volume-notifications.ps1` checks queued audio messages and registry notifications without changing audio or display settings; it creates and removes a temporary HKCU test key.

## Licenses

Contributions by [CTravkin](https://github.com/CTravkin).

The mod is [GPL-3.0-only](LICENSE). The UI-thread dispatch technique follows m417z's Notification Center Styler (GPL-3.0); the hidden-apps parser is adapted from the Sound Output Direct and Taller mod. Lucide icons are ISC licensed, see [third-party notices](docs/THIRD-PARTY-NOTICES.md) and `mod/LUCIDE-LICENSE.txt`.
