#!/usr/bin/env bash

set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
firmware_dir="$(cd "$script_dir/.." && pwd)"
port="${1:-/dev/cu.usbmodem101}"
merged_bin="${2:-$firmware_dir/build/merged-binary.bin}"
nvs_offset=$((0x9000))
nvs_size=$((0x4000))

if [[ ! -e "$port" ]]; then
    echo "Serial port not found: $port" >&2
    exit 1
fi

if [[ ! -f "$merged_bin" ]]; then
    echo "Merged firmware not found: $merged_bin" >&2
    echo "Run: make -C $firmware_dir/build merge-bin" >&2
    exit 1
fi

python_bin=""
if [[ -f "$firmware_dir/build/CMakeCache.txt" ]]; then
    python_bin="$(sed -n 's/^PYTHON:UNINITIALIZED=//p' "$firmware_dir/build/CMakeCache.txt" | head -n 1)"
fi
if [[ -z "$python_bin" || ! -x "$python_bin" ]]; then
    if python3 -c 'import esptool' >/dev/null 2>&1; then
        python_bin="$(command -v python3)"
    else
        echo "ESP-IDF Python environment with esptool was not found." >&2
        exit 1
    fi
fi

merged_size="$(wc -c < "$merged_bin" | tr -d ' ')"
if (( merged_size < nvs_offset + nvs_size )); then
    echo "Merged firmware is too small to contain the NVS region." >&2
    exit 1
fi

backup_dir="$firmware_dir/.flash-backups"
mkdir -p "$backup_dir"
timestamp="$(date '+%Y%m%d-%H%M%S')"
nvs_backup="$backup_dir/nvs-$timestamp.bin"
task_temp_dir="$(mktemp -d "${TMPDIR:-/tmp}/note4c-flash.XXXXXX")"
patched_bin="$task_temp_dir/merged-preserve-nvs.bin"
trap 'rm -rf "$task_temp_dir"' EXIT

echo "Preserving the device's current NVS. Configure Wi-Fi once before the first use."
echo "Backing up NVS (Wi-Fi and device settings) from $port..."
"$python_bin" -m esptool --chip esp32s3 -p "$port" \
    --before default-reset --after no-reset \
    read-flash "$nvs_offset" "$nvs_size" "$nvs_backup"

backup_size="$(wc -c < "$nvs_backup" | tr -d ' ')"
if (( backup_size != nvs_size )); then
    echo "NVS backup size mismatch: expected $nvs_size, got $backup_size" >&2
    exit 1
fi

cp "$merged_bin" "$patched_bin"
dd if="$nvs_backup" of="$patched_bin" bs=1 seek="$nvs_offset" conv=notrunc 2>/dev/null

echo "Flashing merged firmware from 0x0000 with the saved NVS embedded..."
# Stay in download mode between backup and write. Booting the application here
# can make USB-JTAG unavailable before the second connection is established.
"$python_bin" -m esptool --chip esp32s3 -p "$port" -b 460800 \
    --before no-reset --after hard-reset \
    write-flash 0x0000 "$patched_bin"

echo "Flash complete. Preserved NVS backup: $nvs_backup"
