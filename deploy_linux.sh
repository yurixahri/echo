#!/usr/bin/env bash
set -euo pipefail

# Portable Linux deployment script for Echo Client
# Usage: ./deploy_linux.sh [build_dir]
#   build_dir defaults to ./build

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${1:-$SCRIPT_DIR/build}"
BIN="$BUILD_DIR/echo"
VERSION="1.0.5"
DIST_NAME="echo-linux-x86_64-${VERSION}"
OUT_DIR="$SCRIPT_DIR/dist/$DIST_NAME"

if [[ ! -f "$BIN" ]]; then
    echo "Error: $BIN not found. Build in Release mode first:"
    echo "  mkdir -p build && cd build && qmake6 ../echo.pro CONFIG+=release && make -j\$(nproc)"
    exit 1
fi

QT_PLUGINS_DIR="$(qmake6 -query QT_INSTALL_PLUGINS 2>/dev/null || echo /usr/lib/qt6/plugins)"

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/lib" "$OUT_DIR/plugins"

echo "==> Copying Echo binary and runtime assets..."
cp "$BIN" "$OUT_DIR/echo"
chmod +x "$OUT_DIR/echo"
cp "$SCRIPT_DIR/ChatProtocol.asn" "$OUT_DIR/"
cp -r "$SCRIPT_DIR/assets" "$OUT_DIR/"
cp -r "$SCRIPT_DIR/styles" "$OUT_DIR/"

# System libraries that MUST NOT be bundled (must match host kernel/glibc/GPU/audio)
is_excluded_lib() {
    local name="$1"
    case "$name" in
        linux-vdso*|ld-linux*|libc.so*|libm.so*|libdl.so*|librt.so*|libpthread.so*|\
        libresolv.so*|libutil.so*|libnsl.so*|libcrypt.so*|libanl.so*|\
        libstdc++.so*|libgcc_s.so*|\
        libGL.so*|libGLX.so*|libGLdispatch.so*|libEGL.so*|libOpenGL.so*|libvulkan.so*|libdrm.so*|libgbm.so*|\
        libX11.so*|libX11-xcb.so*|libxcb.so*|libXext.so*|libXrender.so*|libXfixes.so*|\
        libwayland-client.so*|libwayland-egl.so*|libwayland-cursor.so*|\
        libasound.so*|libpulse.so*|libpulse-simple.so*|libpipewire-0.3.so*|\
        libdbus-1.so*|libfontconfig.so*|libfreetype.so*|libexpat.so*|libglib-2.0.so*|\
        libgobject-2.0.so*|libgthread-2.0.so*|libgio-2.0.so*|libz.so*|\
        libgpg-error.so*|libgcrypt.so*|libsystemd.so*|libcap.so*|libudev.so*)
            return 0 ;;
        *)
            return 1 ;;
    esac
}

bundle_deps() {
    local target="$1"
    ldd "$target" 2>/dev/null | awk '/=> \// {print $1, $3}' | while read -r soname path; do
        if [[ -z "$path" || ! -f "$path" ]]; then continue; fi
        soname="$(basename "$soname")"
        if is_excluded_lib "$soname"; then continue; fi
        if [[ ! -f "$OUT_DIR/lib/$soname" ]]; then
            cp -L "$path" "$OUT_DIR/lib/$soname"
        fi
    done
}

echo "==> Copying Qt6 plugins..."
PLUGIN_GROUPS=(
    platforms
    wayland-shell-integration
    wayland-decoration-client
    wayland-graphics-integration-client
    xcbglintegrations
    imageformats
    iconengines
    multimedia
    tls
    networkinformation
    platformthemes
)

for grp in "${PLUGIN_GROUPS[@]}"; do
    if [[ -d "$QT_PLUGINS_DIR/$grp" ]]; then
        mkdir -p "$OUT_DIR/plugins/$grp"
        cp -L "$QT_PLUGINS_DIR/$grp"/*.so "$OUT_DIR/plugins/$grp/" 2>/dev/null || true
    fi
done

echo "==> Bundling shared libraries..."
bundle_deps "$OUT_DIR/echo"
find "$OUT_DIR/plugins" -name '*.so' | while read -r plug; do
    bundle_deps "$plug"
done
# Second pass for transitive deps of bundled libs
for _ in 1 2; do
    find "$OUT_DIR/lib" -name '*.so*' | while read -r lib; do
        bundle_deps "$lib"
    done
done

# Ensure bundled libs also find sibling libs in $ORIGIN
if command -v patchelf >/dev/null 2>&1; then
    echo "==> Patching RPATH with patchelf..."
    patchelf --set-rpath '$ORIGIN/lib' "$OUT_DIR/echo" || true
    find "$OUT_DIR/lib" -name '*.so*' -exec patchelf --set-rpath '$ORIGIN' {} \; 2>/dev/null || true
    find "$OUT_DIR/plugins" -name '*.so' -exec patchelf --set-rpath '$ORIGIN/../../lib' {} \; 2>/dev/null || true
fi

cat > "$OUT_DIR/qt.conf" <<'EOF'
[Paths]
Plugins = plugins
Libraries = lib
EOF

cat > "$OUT_DIR/Echo.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Echo
Comment=Echo Voice & Chat Client
Exec=./Echo
Icon=assets/icons/logo_small.ico
Terminal=false
Categories=Network;Chat;AudioVideo;
EOF

echo "==> Creating tarball..."
mkdir -p "$SCRIPT_DIR/dist"
tar -C "$SCRIPT_DIR/dist" -czf "$SCRIPT_DIR/dist/${DIST_NAME}.tar.gz" "$DIST_NAME"

echo "Done!"
echo "  Folder:  $OUT_DIR"
echo "  Archive: $SCRIPT_DIR/dist/${DIST_NAME}.tar.gz"
