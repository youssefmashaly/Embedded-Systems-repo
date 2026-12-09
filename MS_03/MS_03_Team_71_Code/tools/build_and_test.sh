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
echo "=== firmware (pico_w) ==="
cmake -S . -B build -G Ninja -DPICO_SDK_PATH="$P/sdk/2.3.1" -Dpicotool_DIR="$P/picotool/2.3.1/picotool" > /dev/null
cmake --build build
arm-none-eabi-size build/team71_final.elf build/team71_stage_a.elf build/team71_rtos_smoke.elf
ls -l build/*.uf2
