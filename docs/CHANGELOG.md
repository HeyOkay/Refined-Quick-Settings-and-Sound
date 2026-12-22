# Refined Quick Settings, Sound & Separate Tray Icons 1.0.0

Changes since 0.9.13

## What's new

- **Separate tray buttons** open Sound, Bluetooth devices, available networks and Quick Settings directly. The active button stays highlighted. Click it again to close the panel. On devices with a battery, its button opens power settings.
- **Drag to reorder** the tray buttons. Release to save the order or press Esc to cancel. The battery keeps its place even when Windows hides it.
- **Hide the media widget** removes the playback card above Quick Settings without interrupting playback.

## What's changed

- Opening Sound directly now uses a single slide-up animation. Navigation within Quick Settings keeps the familiar side-to-side transition.
- Sound starts loading audio devices while the panel opens and defers loading app controls when the mixer is collapsed.
- The speaker icon stays centered as the volume changes in Quick Settings, Sound and the tray.
- The **Display settings** shortcut appears beside the brightness slider or automatically moves to the Settings row. Four additional shortcuts remain customizable.
- **Tray defaults.** Separate buttons and middle-click to mute are enabled by default. Ethernet uses the Windows icon. Turn off **Separate tray buttons** to restore the combined button.
- **Panel defaults.** Quick Settings starts with three rows of pill-shaped tiles and the media widget hidden. Closed Sound selectors use the same shape. Microphone volume defaults to Auto.

## What's fixed

- Quick Settings could briefly show two rows of tiles before switching to the configured row count on first open.
- Sound could jump in height during opening if Windows had not yet reported the panel width.
- Repeatedly opening Sound could leave old device menus in memory after the panel closed.
