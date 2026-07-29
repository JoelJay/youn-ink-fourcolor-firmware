# Repository Guidelines

## Project Structure & Module Organization

The primary deliverable is the ESP-IDF project in `firmware/`. Application startup and component registration live in `firmware/main/application.cc` and `firmware/main/CMakeLists.txt`. Keep hardware-specific code under `firmware/main/boards/`, shared services under `firmware/main/common/`, drawing primitives in `firmware/main/rawdraw/`, and screen implementations in `firmware/main/ui/renderers/rawdraw/`. Fonts and bundled components are under `firmware/main/components/`. `docs/` contains protocol notes and image-conversion tooling; `server/mock_client.py` is the checked-in host-side WebSocket test client. Treat `firmware/build/`, `managed_components/`, `sdkconfig`, and release archives as generated local state.

## Build, Test, and Development Commands

Use ESP-IDF 5.4 or newer:

```bash
cd firmware
source "$IDF_PATH/export.sh"
idf.py set-target esp32s3   # first setup or after changing target
idf.py build               # compile the firmware
idf.py menuconfig          # select panel and device options
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

When flashing a merged image from `0x0000`, preserve Wi-Fi and other NVS settings:

```bash
cd firmware
make -C build merge-bin
./tools/flash_merged_preserve_nvs.sh /dev/cu.usbmodemXXXX
```

The script backs up the 16 KiB NVS partition, embeds it into the merged image, and then performs one verified full-chip-range write.

For host-protocol changes, run `python3 server/mock_client.py --server ws://127.0.0.1:9001` while a compatible service is running. Add every new C/C++ source file to `firmware/main/CMakeLists.txt`; ESP-IDF will not compile an unregistered file.

## Coding Style & Naming Conventions

Match nearby C++: four-space indentation, opening braces on the same line, and paired `.h`/`.cc` files. Use `snake_case` for C-style functions and files, `PascalCase` for C++ types and renderer APIs, and `kPascalCase` or `UPPER_SNAKE_CASE` for constants according to the surrounding module. Prefer RawDraw theme tokens and reusable components over hard-coded BWRY colors. Keep network or storage work off the UI task when it may block.

## Testing Guidelines

There is no repository-wide automated test suite. At minimum, require a clean `idf.py build`. For UI, networking, sleep, or board changes, also test on the 400x300 SSD2683 device: cold boot, button navigation, Wi-Fi reconnect, display refresh, and wake/deep-sleep behavior as applicable. Record the board configuration and relevant serial-log evidence in the PR. Use the mock client for protocol regressions.

## Commit & Pull Request Guidelines

History uses concise Conventional Commit subjects, for example `feat: add NAS e-paper sync client`. Keep commits scoped and use prefixes such as `feat:`, `fix:`, `docs:`, or `refactor:`. PRs should explain behavior and risk, list validation commands and hardware results, link related issues, and include device photos for visible UI changes. Never commit credentials, `.env`, local Wi-Fi settings, generated binaries, or `sdkconfig`.

## Security & Configuration

Copy `firmware/.env.example` for local configuration and keep real values untracked. The LAN photo-push API is unauthenticated; expose it only on a trusted network and document any protocol or endpoint change in `docs/LAN_PHOTO_PUSH_API.md`.
