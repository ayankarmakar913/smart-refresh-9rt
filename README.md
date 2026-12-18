# Smart Refresh 9RT (60 / 120 Hz)

A lightweight, event-driven Magisk / APatch / KernelSU module that adds dynamic **touch-to-120 Hz / idle-to-60 Hz** refresh rate switching, **per-app refresh rate overrides**, an optional **low-brightness E4 AMOLED flicker guard**, and a **WebUI** for the OnePlus 9RT running OxygenOS 16 ported ROMs.

## Why?
OxygenOS 16 ported ROMs on the OnePlus 9RT (non-LTPO E4 AMOLED with discrete hardware modes **60 Hz** and **120 Hz**) often lack a working Auto refresh rate option—keeping the display locked at 120 Hz continuously. This module provides responsive dynamic switching using strictly native hardware-supported modes (`60 Hz` and `120 Hz`) with near-zero CPU overhead.

## Features
* **Touch-to-120 Hz / Idle-to-60 Hz (`auto` mode):** Switches to `120 Hz` on touch and drops back to `60 Hz` after a configurable idle delay (default `2.5s` so inertial fling scrolling stays smooth).
* **Per-App Overrides (`apps.conf`):** Rules (`120`, `60`, or `auto`) completely ignore the universal mode—ideal for keeping games locked at `120 Hz` or video/reading apps at `60 Hz`.
* **Direct `SurfaceFlinger` Binder Control:** Uses `libbinder_ndk.so` transaction `1035` directly from C without spawning shell processes or thrashing `settings` SQLite databases.
* **Event-Driven Architecture (`0%` idle CPU):** Uses Linux `epoll`, `timerfd`, `inotify`, `signalfd`, `/dev/input/event*` touchscreen auto-discovery, and filtered `logcat` events (`wm_set_resumed_activity`, `power_screen_state`, `wm_set_keyguard_shown`, `RefreshRateSelector`).
* **Screen-Off & AOD Pause:** Automatically pauses switching when the display is off or in Always-On Display.
* **Optional Low-Brightness Guard:** Locks `auto` mode to `60 Hz` or `120 Hz` below a configured panel backlight threshold to reduce low-brightness gamma/tint flicker on E4 AMOLED panels.
* **Built-in WebUI + CLI (`rrctl`) + Action Button:** Configure universal mode, sliders, brightness guard, and per-app rules directly inside APatch / KernelSU / MMRL WebUI.

## Project Layout
```
├── build.sh                  # Compiles smart_refreshd and builds dist/SmartRefresh9RT-v1.0.0.zip
├── src/
│   └── smart_refreshd.c      # Native arm64 C daemon
├── scripts/
│   ├── rrctl                 # CLI & WebUI backend helper
│   ├── service.sh            # Boot daemon launcher
│   ├── action.sh             # Module Action button (cycles auto -> 120 -> 60)
│   ├── customize.sh          # Installer (verifies arm64 & native 60/120 Hz hardware modes)
│   ├── uninstall.sh          # Stops daemon, restores original setting, cleans up data
│   └── module.prop           # Module metadata
└── webroot/                  # APatch / KSU / MMRL WebUI
    ├── index.html
    ├── style.css
    └── app.js
```

## Building from Source (On-Device in Termux)
Install build dependencies in Termux:
```sh
pkg install -y clang zip
```
Build the flashable module zip:
```sh
sh build.sh
```
The output zip is generated at `dist/SmartRefresh9RT-v1.0.0.zip`.

## Installation & Usage
> **Note:** While this module is active (`enabled=1`), the OxygenOS system **Settings → Display → Refresh rate** toggle is overridden and effectively ignored. Use the module's **WebUI**, **Action** button, or `rrctl` to change refresh rate modes. Pausing the module in WebUI or uninstalling it restores your original system refresh rate setting.

1. Flash `SmartRefresh9RT-v1.0.0.zip` in **APatch** / **KernelSU** / **Magisk** (or download from [Releases](../../releases)).
2. **Reboot** to activate the module.
3. Open the module's **WebUI** in APatch / KSU / MMRL to configure:
   * Universal mode (`Auto`, `Force 120`, `Force 60`)
   * Touch idle delay & screen-on wake boost
   * Low-brightness guard
   * Per-app refresh rate overrides
4. Or use the module **Action** button to cycle universal mode (`auto -> 120 -> 60`).

### CLI (`rrctl`)
```sh
su -c '/data/adb/modules/smart_refresh_9rt/bin/rrctl status'
su -c '/data/adb/modules/smart_refresh_9rt/bin/rrctl set-config universal_mode auto'
su -c '/data/adb/modules/smart_refresh_9rt/bin/rrctl set-app com.tencent.ig 120'
su -c '/data/adb/modules/smart_refresh_9rt/bin/rrctl log 40'
```

## Verification
Enable **Developer Options → Show refresh rate** to verify live `60 ↔ 120` Hz transitions on touch, idle timeout, and per-app overrides.
