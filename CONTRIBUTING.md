# Contributing

## Development Setup (ESP-IDF)

This repository contains the ESP-IDF firmware for the ZecTrix ESP32-S3 4.2-inch four-color e-paper photo frame (`firmware/`), LAN photo push docs (`docs/`), and an optional legacy WebSocket harness (`server/mock_client.py`).

1. Install ESP-IDF with ESP32-S3 toolchain support and source its environment:
   ```bash
   source "$IDF_PATH/export.sh"
   ```
2. Configure and build the firmware from `firmware/`:
   ```bash
   cd firmware
   idf.py set-target esp32s3
   idf.py build
   ```
3. Flash and monitor on hardware:
   ```bash
   cd firmware
   idf.py -p <PORT> flash monitor
   ```
   On Windows, you can also use `firmware/build_windows.ps1`.

### Host-Side Regression Tests

Before submitting changes, run the host-side Wi-Fi provisioning tests (no ESP-IDF required; see `firmware/tests/README.md`):

```bash
cd firmware
c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I main/components/78__esp-wifi-connect/include \
  tests/wifi_provisioning_test.cc -o /tmp/wifi_provisioning_test
/tmp/wifi_provisioning_test
```

### Feature Toggles and Scope

- Default builds keep legacy UI pages, audio, BLE transfer, and voice streaming disabled (`CONFIG_ZECTRIX_ENABLE_*=n`) in `firmware/main/Kconfig.projbuild`.
- Keep changes to conditional compilation localized to `firmware/main/CMakeLists.txt`, `firmware/main/application.h`, `firmware/main/application.cc`, `firmware/main/ui/rawdraw_ui_manager.h`, `firmware/main/ui/rawdraw_ui_manager.cc`, and board/factory-test audio hooks.
- When modifying audio or factory-test paths, verify both the default photo-frame build (`CONFIG_ZECTRIX_ENABLE_AUDIO=n`) and the audio-enabled build (`CONFIG_ZECTRIX_ENABLE_AUDIO=y`).
- Preserve 1bpp panel fallback compatibility under `CONFIG_ZECTRIX_EPD_PANEL_1BPP`.

## Board Notes (ZecTrix S3 E-Paper 4.2)

These notes record hardware bring-up behaviors observed on the ZecTrix ESP32-S3 4.2-inch e-paper board.

### 1. Flash reset path is not the same as a normal reboot

Observed symptom:

- The board can behave differently immediately after flashing than after a later USB reset or power cycle.
- Some reset paths looked like "Wi-Fi reconnect broke", when the actual issue was the post-flash reset path.

Root cause:

- `esptool` post-flash reset behavior matters on this board.
- Overly broad deep-sleep bounce logic on external resets was flaky after flashing.
- The stable path is:
  - use `--after hard_reset` in `firmware/build_windows.ps1`
  - keep the one-shot deep-sleep bounce in `firmware/main/main.cc` narrowly scoped to `ESP_RST_SW`
  - do not bounce `ESP_RST_EXT` after flashing

Relevant files:

- `firmware/build_windows.ps1`
- `firmware/main/main.cc`

Rule:

- When debugging "works after USB reset but not right after flash", check the reset reason and flashing script before touching Wi-Fi reconnect logic.

### 2. Serial monitoring can change the behavior under test

Observed symptom:

- Opening the serial monitor after flashing can trigger a USB disconnect/reconnect and reset the board again, masking the original "first boot after flash" behavior.

Root cause:

- The ESP32-S3 USB Serial/JTAG path can re-enumerate on monitor attach or reset-related actions.

Rule:

- If investigating a "first boot after flash" issue, reproduce it once without attaching a serial monitor first.
- Distinguish "first boot after flash" from "boot after monitor-triggered USB reset".

### 3. Button ownership and UI responsiveness

- Board buttons (`UP`, `DOWN`, `BOOT`) are owned by `firmware/main/boards/zectrix-s3-epaper-4.2/zectrix-s3-epaper-4.2.cc` and routed into `Application` / `RawDrawUiManager` (or `FactoryTestService` when no UI manager is active).
- Keep long network or refresh operations off the button callback path so input handling remains responsive.

### 4. Hardware regression checklist

When touching board bring-up, flashing, Wi-Fi provisioning, or display refresh behavior, verify:

1. Flash -> automatic reboot -> device boots cleanly into `Gallery` and all buttons (`UP`, `DOWN`, `BOOT`) respond.
2. Flash -> do not open serial monitor -> verify first-boot behavior separately.
3. Boot without an active audio codec (`CONFIG_ZECTRIX_ENABLE_AUDIO=n`) -> no fatal error, reaches `Gallery`.
4. Provision Wi-Fi via config AP (`UP+DOWN` long press) -> connects to router, syncs SNTP time, and serves LAN HTTP (`docs/LAN_PHOTO_PUSH_API.md`).
5. Upload a `400x300` `bwry2bpp` photo via AP mode (`BOOT` long press on `Gallery`) or LAN HTTP -> photo displays properly in gallery and fullscreen.
6. Manual sleep from `Settings` -> device enters deep sleep and wakes cleanly on `BOOT`.

## Secrets and Local Data

- Never commit `.env`, `firmware/sdkconfig`, `firmware/build/`, `firmware/managed_components/`, or `firmware/releases/`.
- Do not hardcode Wi-Fi credentials, API keys, local usernames, or machine-specific paths in code, scripts, or documentation.
