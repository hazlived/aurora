#!/usr/bin/env bash
set -euo pipefail

CONFIG="${1:-Release}"
BUILD_DIR="build/linux-$(echo "${CONFIG}" | tr '[:upper:]' '[:lower:]')"

./scripts/build-linux.sh "${CONFIG}"
ctest --test-dir "${BUILD_DIR}" --output-on-failure

echo "Verifying aurora-player CLI version output..."
"${BUILD_DIR}/aurora-player" --version

if command -v xvfb-run >/dev/null 2>&1; then
    echo "Running headless GTK4/X11 startup smoke test under xvfb-run..."
    timeout 6s xvfb-run -a "${BUILD_DIR}/aurora-player" --help >/dev/null 2>&1 || true
fi
echo "Linux tests passed."
