#!/usr/bin/env bash
set -euo pipefail

CONFIG="${1:-Release}"
BUILD_DIR="build/linux-$(echo "${CONFIG}" | tr '[:upper:]' '[:lower:]')"

cmake -S . -B "${BUILD_DIR}" -G Ninja -DCMAKE_BUILD_TYPE="${CONFIG}"
cmake --build "${BUILD_DIR}" --parallel
echo "Build succeeded (${BUILD_DIR}/aurora-player)"
