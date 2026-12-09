#!/usr/bin/env bash
# Build all firmware targets for pico_w and run every host test (Git Bash on Windows).
# Uses the VS Code Pico extension tool layout under ~/.pico-sdk (SDK 2.3.1, GCC 15_2_Rel1).
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
P="$HOME/.pico-sdk"
export PATH="$P/toolchain/15_2_Rel1/bin:$P/cmake/v4.3.4/bin:$P/ninja/v1.13.2:$PATH"
export PICO_TOOLCHAIN_PATH="$P/toolchain/15_2_Rel1"
cd "$HERE"
echo "=== host tests ==="
cmake -S tests/host -B tests/host/build -G Ninja -DCMAKE_C_COMPILER=gcc > /dev/null
cmake --build tests/host/build
ctest --test-dir tests/host/build --output-on-failure
echo "=== ownership audit ==="
python -I tools/ownership_audit.py
echo "=== laptop camera stub self-test (stub only, no vision) ==="
python -I tools/laptop_camera_stub.py --self-test
echo "=== camera link end to end: firmware camlink vs Pair C backend, USB + TCP (simulated camera, no hardware) ==="
PAIRC_PY="$HERE/../../pair-c-web-vision-main/.venv/Scripts/python.exe"
[ -x "$PAIRC_PY" ] || PAIRC_PY="$HERE/../../pair-c-web-vision-main/.venv/bin/python"
if [ -x "$PAIRC_PY" ]; then "$PAIRC_PY" tools/link_e2e.py; else echo "link_e2e NOT RUN: Pair C .venv missing (see its README)"; fi
echo "=== firmware (pico_w) ==="
cmake -S . -B build -G Ninja -DPICO_SDK_PATH="$P/sdk/2.3.1" -Dpicotool_DIR="$P/picotool/2.3.1/picotool" > /dev/null
cmake --build build
arm-none-eabi-size build/team71_final.elf build/team71_stage_a.elf build/team71_rtos_smoke.elf
echo "=== flash layout: image must end below the 2 record sectors (last 8 KiB of the 2 MiB flash) ==="
END_HEX=$(arm-none-eabi-nm build/team71_final.elf | awk '/ __flash_binary_end$/ {print $1}')
END_OFF=$(( 0x$END_HEX - 0x10000000 ))
STORE_OFF=$(( 2 * 1024 * 1024 - 2 * 4096 ))
echo "image end offset = $END_OFF B, record sectors start at $STORE_OFF B, free gap = $(( STORE_OFF - END_OFF )) B"
if [ "$END_OFF" -gt "$STORE_OFF" ]; then echo "FLASH LAYOUT OVERLAP"; exit 1; fi
ls -l build/*.uf2
