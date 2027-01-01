# Smart Refresh 9RT (60 / 120 Hz)

Native **Auto-select** (`120 Hz` on touch → `60 Hz` on idle) and **universal per-app refresh rate overrides** for the **OnePlus 9RT** running **OxygenOS 16** ported ROMs.

> **Hardware Note:** The OnePlus 9RT's kernel DRM panel driver (`/sys/class/drm/card0-DSI-1/modes`) exposes only two hardware timing modes: **`60 Hz`** (`1080x2400x60x183333cmd`) and **`120 Hz`** (`1080x2400x120x183333cmd`). There is no hardware 90 Hz mode, so this project strictly switches between real hardware `60 Hz` and `120 Hz` modes.

---

## Option 1: LSPosed Module (Recommended — `v1.6.0`)

Integrates directly into OxygenOS **Settings → Display → Screen refresh rate** using **100% native OxygenOS names, layouts, and localized strings**—with **no launcher app**, **no background daemon**, and **no extra permissions**.

### Features
* **Native `Auto-select` in Display Settings:** Unhides OxygenOS's built-in `refresh_rate_auto` option (`SysFeatureUtils.isScreenRateRefreshAsAuto()`) with its original title, summary, footer, and Settings Search indexing.
* **Dynamic `60 ↔ 120 Hz` in `system_server`:** Hooks `OplusRefreshRatePolicyImpl` and `DisplayModeDirector` using `WindowManagerService.registerPointerEventListener` and `DisplayContent.setFocusedApp`—switches to `120 Hz` on touch and drops back to `60 Hz` after `2.5 s` idle (with a `2.0 s` wake boost in Auto-select mode only, and low-brightness guard disabled).
* **True `60 Hz` in Standard Mode:** Overrides `getKeyguardRefreshRateId()` and enforces `60 Hz` when Standard (`60 Hz`) is selected so waking/unlocking (`keyguardShown` / `PRIORITY_FOD_SHOW`) does not spike to `120 Hz`.
* **Native `App-specific refresh rate` Unlocked in All Modes:** Keeps OxygenOS's built-in full-screen per-app page enabled under **Auto-select**, **Standard (`60 Hz`)**, and **High (`120 Hz`)**.
* **4 Per-App Options (`[Default, Auto-select, 60 Hz, 120 Hz]`):**
  * **`Default`** (`rateId=0`) — follows the selected universal mode.
  * **`Auto-select`** (`rateId=5`, unused on 9RT) — dynamic `120 Hz` on touch → `60 Hz` on idle for that app, even when universal mode is `60 Hz` or `120 Hz`.
  * **`60 Hz`** (`rateId=2`) — locked at `60 Hz`, ignoring universal mode.
  * **`120 Hz`** (`rateId=3`) — locked at `120 Hz`, ignoring universal mode (overrides `DisplayModeDirector` even when `peak_refresh_rate=60`).
* **First-Tap Popup Anchoring Fix:** Restores `PreciseClickHelper` inside `ScreenRefreshAppPreference.onBindViewHolder` so the popup menu opens right where you tap on the very first tap.
* **Screen-Off & AOD Pause:** Stops touch/idle switching whenever the screen is off or in Always-On Display.

### Installation (LSPosed)
1. Download `SmartRefresh9RT-LSPosed-v1.6.0.apk` from [Releases](../../releases) and install it.
2. Open **LSPosed Manager → Modules → Smart Refresh 9RT**, enable it, and make sure both scopes are checked:
   * **System Framework** (`android`)
   * **Settings** (`com.android.settings`)
3. If you previously installed the legacy Magisk/APatch `smart_refresh_9rt` module, **disable or remove it** so its `smart_refreshd` daemon doesn't lock `SurfaceFlinger` via transaction `1035`.
4. **Reboot**.
5. Open **Settings → Display → Screen refresh rate** to choose **Auto-select**, **Standard**, **High**, or configure **App-specific refresh rate**.

### Building LSPosed Module from Source (On-Device in Termux)
```sh
pkg install -y openjdk-21 aapt2 d8 apksigner zip
curl -L -o lsposed/android.jar \
  https://raw.githubusercontent.com/Sable/android-platforms/master/android-35/android.jar
cd lsposed
sh build.sh
```
The signed APK is generated at `lsposed/dist/SmartRefresh9RT-LSPosed-v1.6.0.apk` (`~21 KB`).

---

## Option 2: Legacy Magisk / APatch / KernelSU Module (`v1.0.0`)

A standalone native `arm64` C daemon (`src/smart_refreshd.c`) with `rrctl` CLI and WebUI (`webroot/`).

> **Note:** While the Magisk/APatch module is active (`enabled=1`), the OxygenOS system **Settings → Display → Refresh rate** toggle is overridden and effectively ignored (because `smart_refreshd` uses `SurfaceFlinger` transaction `1035`). Use the module's WebUI, Action button, or `rrctl` instead. Do **not** run both modules at the same time—disable/uninstall this module and reboot before using the LSPosed version.

### Building Legacy Module from Source
```sh
pkg install -y clang zip
sh build.sh
```
The flashable zip is generated at `dist/SmartRefresh9RT-v1.0.0.zip`.

---

## Repository Layout
```text
├── lsposed/                  # Recommended LSPosed module (v1.6.0, native OxygenOS UI)
│   ├── AndroidManifest.xml
│   ├── build.sh
│   ├── assets/xposed_init
│   ├── res/values/
│   ├── src/com/smartrefresh9rt/lsp/
│   │   ├── XposedEntry.java
│   │   ├── SettingsHooks.java
│   │   ├── SystemServerHooks.java
│   │   └── RefreshEngine.java
│   └── stubs/                # Compile-only Xposed API stubs (not bundled in APK)
├── src/smart_refreshd.c      # Legacy Magisk/APatch native arm64 daemon
├── scripts/                  # Legacy module scripts (rrctl, service.sh, action.sh, etc.)
├── webroot/                  # Legacy APatch/KSU/MMRL WebUI
└── build.sh                  # Legacy Magisk/APatch module builder
```

## Verification
Enable **Developer Options → Show refresh rate** to verify live `60 ↔ 120 Hz` transitions across **Auto-select**, **Standard (60 Hz)** wake/unlock, **High (120 Hz)**, and **App-specific refresh rate** overrides.
