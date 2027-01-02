#!/usr/bin/env bash
set -euo pipefail

OUT_DIR="${1:-release/linux}"
mkdir -p "${OUT_DIR}"

if command -v dpkg-buildpackage >/dev/null 2>&1; then
    chmod +x debian/rules
    dpkg-buildpackage -b -us -uc
    mv -f ../aurora-player_*.deb "${OUT_DIR}/" || true
    mv -f ../aurora-player_*.buildinfo "${OUT_DIR}/" || true
    mv -f ../aurora-player_*.changes "${OUT_DIR}/" || true
else
    cmake -S . -B build/linux-pkg -G Ninja -DCMAKE_BUILD_TYPE=Release -DAURORA_BUILD_TESTS=OFF -DCMAKE_INSTALL_PREFIX=/usr
    cmake --build build/linux-pkg --parallel
    (cd build/linux-pkg && cpack -G DEB)
    cp -f build/linux-pkg/*.deb "${OUT_DIR}/"
fi

echo "Debian packages exported to ${OUT_DIR}:"
ls -lh "${OUT_DIR}"/*.deb
