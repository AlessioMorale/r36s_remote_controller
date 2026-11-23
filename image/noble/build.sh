#!/usr/bin/env bash
# Build everything the handheld needs, for Ubuntu 24.04 (noble) arm64, in a container.
#
#   image/noble/build.sh [out_dir]          default out_dir: dist/noble
#   RC_LICHTBLICK=0 image/noble/build.sh    skip the Lichtblick bundle (provision.sh keeps the
#                                           one already on the device)
#
# Output (consumed by image/noble/provision.sh):
#   bin/{control_daemon,ctl,rc_ui}            handheld binaries (UI: WebRTC video, WebEngine for Lichtblick)
#   gst-rs/lib/gstreamer-1.0/*.so             gst-plugins-rs 0.13 webrtc + rtp (webrtcsrc)
#   lichtblick/                               the pinned Lichtblick web bundle (lichtblick/build.sh),
#                                             index.html baked with layout.json and map.html with
#                                             layout_map.json (bake_index.py)
#   systemd/, config/                         units, udev rule, daemon/mapping/ui config
#
# The container is arm64 noble, the same glibc (2.39), GStreamer (1.24) and Qt (6.4) as the
# device, so on Apple Silicon this is a native build (x86_64 hosts need qemu binfmt and are slow).
#
# Caching, so a rebuild only compiles what changed:
#   * image rc-noble-builder, from image/noble/Dockerfile: the build packages, Rust and cargo-c.
#     Docker's layer cache keeps it; RC_BUILDER_REBUILD=1 rebuilds it from scratch with newer
#     packages.
#   * docker volume rc-lichtblick-cache: the Lichtblick checkout, the yarn cache and the built
#     bundle per pinned commit, so the (slow) webpack build runs once per Lichtblick version; the
#     layouts are baked into a copy on every build.
#   * docker volume rc-noble-cache: the cargo registry, the Rust target dir, the UI's CMake build
#     dir, and gst-plugins-rs (checkout and install, redone only when its branch or commit
#     changes). Delete the volume to start clean.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"
out="${1:-$root/dist/noble}"
mkdir -p "$out"

builder=rc-noble-builder
# Only the Dockerfile is sent as build context (stdin), not this directory.
docker build --platform linux/arm64 ${RC_BUILDER_REBUILD:+--pull --no-cache} -t "$builder" - < "$here/Dockerfile"

docker run --rm --platform linux/arm64 \
  -v "$root:/ws:ro" \
  -v "$out:/out" \
  -v rc-noble-cache:/cache \
  "$builder" bash -euxc '
    # Rust and cargo-c come from the image (PATH, RUSTUP_HOME); downloads and builds go to the volume
    export CARGO_HOME=/cache/cargo CARGO_TARGET_DIR=/cache/target

    # --- daemon + ctl (the cxx bindings need the elrs_joy submodule: deps/elrs_joy)
    cd /ws
    cargo build --release --locked -p control_daemon

    # --- UI: WebRTC video, no WebEngine (the handheld image has no Qt WebEngine)
    cmake -S ui -B /cache/ui -G Ninja -DCMAKE_BUILD_TYPE=Release -DRC_UI_WEBENGINE=ON -DRC_UI_TESTS=OFF -DRC_UI_WEBRTC=ON
    cmake --build /cache/ui

    # --- gst-plugins-rs (webrtcsrc): not packaged for noble. Installed into the cache volume and
    # rebuilt only when the checkout (branch 0.13, commit) differs from the stamp of the last install.
    gst_branch=0.13
    [ -d /cache/gst-plugins-rs ] || git clone --depth 1 --branch "$gst_branch" https://gitlab.freedesktop.org/gstreamer/gst-plugins-rs.git /cache/gst-plugins-rs
    gst_stamp="$gst_branch $(git -C /cache/gst-plugins-rs rev-parse HEAD)"
    if [ "$(cat /cache/gst-rs/.stamp 2>/dev/null)" != "$gst_stamp" ] || [ ! -f /cache/gst-rs/lib/gstreamer-1.0/libgstrswebrtc.so ]; then
      rm -rf /cache/gst-rs
      (cd /cache/gst-plugins-rs && cargo cinstall -p gst-plugin-webrtc -p gst-plugin-rtp --release --prefix=/cache/gst-rs --libdir=/cache/gst-rs/lib)
      echo "$gst_stamp" > /cache/gst-rs/.stamp
    fi

    rm -rf /out/*
    install -D /cache/target/release/control_daemon /cache/target/release/ctl -t /out/bin
    install -D /cache/ui/rc_ui -t /out/bin
    install -D /cache/gst-rs/lib/gstreamer-1.0/libgstrswebrtc.so /cache/gst-rs/lib/gstreamer-1.0/libgstrsrtp.so -t /out/gst-rs/lib/gstreamer-1.0
    mkdir -p /out/systemd /out/config
    cp systemd/*.service systemd/*.rules /out/systemd/
    cp crates/control_daemon/config/*.toml ui/config/rc_ui.json /out/config/
    cp image/noble/provision.sh /out/provision.sh
    find /out -type f | sort
  '

# --- Lichtblick bundle (platform independent, built with node in its own container)
if [ "${RC_LICHTBLICK:-1}" = 0 ]; then
  echo "== Lichtblick skipped (RC_LICHTBLICK=0)"
  rm -rf "$out/lichtblick"
else
  docker run --rm --platform linux/arm64 \
    -v "$root:/ws:ro" \
    -v "$out:/out" \
    -v rc-lichtblick-cache:/cache \
    -e YARN_GLOBAL_FOLDER=/cache/yarn \
    -e NODE_OPTIONS=--max-old-space-size=6144 \
    node:22-bookworm bash -euc '
      commit=$(sed -n "s/^LICHTBLICK_COMMIT=//p" /ws/lichtblick/build.sh)
      bundle=/cache/bundle-$commit
      if [ ! -f "$bundle/index.html" ]; then
        echo "== building the Lichtblick bundle $commit (once per version; slow)"
        rm -rf "$bundle.tmp"
        LICHTBLICK_SRC=/cache/src /ws/lichtblick/build.sh "$bundle.tmp"
        mv "$bundle.tmp" "$bundle"
      fi
      rm -rf /out/lichtblick
      cp -R "$bundle" /out/lichtblick
      # Source maps are only for debugging in a desktop browser: not shipped to the handheld.
      find /out/lichtblick -name "*.map" -delete
      # The map page first, from the copy, then index.html itself (bake_index.py re-bakes).
      python3 /ws/lichtblick/bake_index.py /out/lichtblick/index.html /ws/lichtblick/layout_map.json /out/lichtblick/map.html
      python3 /ws/lichtblick/bake_index.py /out/lichtblick/index.html /ws/lichtblick/layout.json
      grep -q "\"3D!map01\"" /out/lichtblick/map.html && grep -q "\"Image!video01\"" /out/lichtblick/index.html
      du -sh /out/lichtblick
    '
fi
echo "built into $out"
