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

When flashing the ESP32-S3 device, always write a full merged image starting from `0x0000` rather than partial app-only writes, and preserve Wi-Fi and device NVS settings:

```bash
cd firmware
make -C build merge-bin
./tools/flash_merged_preserve_nvs.sh /dev/cu.usbmodem101 build/merged-binary.bin
```

`./tools/flash_merged_preserve_nvs.sh` backs up the 16 KiB NVS partition at `0x9000` (into `firmware/.flash-backups/`), embeds it into the merged image, keeps download mode active across read/write, and performs one verified write from `0x0000`. It defaults to `/dev/cu.usbmodem101` and `firmware/build/merged-binary.bin`; when using an out-of-tree build directory, always pass `<build_dir>/merged-binary.bin` explicitly as the second argument so a stale `firmware/build/merged-binary.bin` is not flashed by mistake. It also requires `esptool` in Python (`PATH` must include the ESP-IDF Python venv if `firmware/build/CMakeCache.txt` points to a nonexistent Python path).

If `idf.py` is not in `PATH` or `~/esp`, check for the temporary macOS ESP-IDF v6.0 toolchain and out-of-tree build under `/private/tmp` (ephemeral across reboots):

```bash
cd firmware
export IDF_TOOLS_PATH=/private/tmp/youn-ink-idf-tools
source /private/tmp/youn-ink-idf-v6.0/export.sh

BUILD_ROOT=/private/tmp/youn-ink-community-build.<id>   # or mktemp -d + cp sdkconfig "$BUILD_ROOT/sdkconfig"
idf.py -B "$BUILD_ROOT/build" -DSDKCONFIG="$BUILD_ROOT/sdkconfig" build
make -C "$BUILD_ROOT/build" merge-bin

PATH="/private/tmp/youn-ink-idf-tools/python_env/idf6.0_py3.14_env/bin:$PATH" \
  ./tools/flash_merged_preserve_nvs.sh /dev/cu.usbmodem101 "$BUILD_ROOT/build/merged-binary.bin"
```

For host-protocol changes, run `python3 server/mock_client.py --server ws://127.0.0.1:9001` while a compatible service is running. Add every new C/C++ source file to `firmware/main/CMakeLists.txt`; ESP-IDF will not compile an unregistered file.

## Coding Style & Naming Conventions

Match nearby C++: four-space indentation, opening braces on the same line, and paired `.h`/`.cc` files. Use `snake_case` for C-style functions and files, `PascalCase` for C++ types and renderer APIs, and `kPascalCase` or `UPPER_SNAKE_CASE` for constants according to the surrounding module. Prefer RawDraw theme tokens and reusable components over hard-coded BWRY colors. Keep network or storage work off the UI task when it may block.

## Testing Guidelines

There is no repository-wide automated test suite. At minimum, require a clean `idf.py build`. For UI, networking, sleep, or board changes, also test on the 400x300 SSD2683 device: cold boot, button navigation, Wi-Fi reconnect, display refresh, and wake/deep-sleep behavior as applicable. Record the board configuration and relevant serial-log evidence in the PR. Use the mock client for protocol regressions.

## Commit & Pull Request Guidelines

History uses concise Conventional Commit subjects, for example `feat: add NAS e-paper sync client`. Keep commits scoped and use prefixes such as `feat:`, `fix:`, `docs:`, or `refactor:`. PRs should explain behavior and risk, list validation commands and hardware results, link related issues, and include device photos for visible UI changes. Never commit credentials, `.env`, local Wi-Fi settings, generated binaries, or `sdkconfig`.

## Security & Configuration

Copy `firmware/.env.example` for local configuration and keep real values untracked. The LAN photo-push API is unauthenticated; expose it only on a trusted network and document any protocol or endpoint change in `docs/LAN_PHOTO_PUSH_API.md`.
