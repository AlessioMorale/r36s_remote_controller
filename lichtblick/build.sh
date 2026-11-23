#!/usr/bin/env bash
# Build a pinned, static Lichtblick web bundle for the handheld (plan T1.5).
#
#   lichtblick/build.sh [out_dir]          default out_dir: ./dist
#
# Pinned release: v1.29.1  (commit 95713edb309d77589b130286642ab149995a5f7b,
# tag object verified via the GitHub API on 2026-10-08). Bump LICHTBLICK_TAG and
# LICHTBLICK_COMMIT together; the script refuses a tag that resolves elsewhere.
#
# Build commands, as in the upstream Dockerfile at that tag:
#   corepack enable && yarn install --immutable && yarn run web:build:prod
# (package.json: "web:build:prod": "webpack --mode production ... web/webpack.config.ts";
#  packageManager yarn@4.17.0, engines node >=20, Docker build image node:22.)
# The bundle lands in web/.webpack; this script copies it to out_dir and bakes
# layout.json plus a workspace seed (sidebars closed) into index.html (bake_index.py), and
# layout_map.json into map.html, the UI's map view (same bundle, another default layout).
# image/noble/build.sh runs it in a node:22 container (about 1.5 min on Apple Silicon, cached
# per commit) and ships the result; run it by hand only to build a bundle elsewhere.
#
# Layout injection: upstream's index.html contains
#   globalThis.LICHTBLICK_SUITE_DEFAULT_LAYOUT = [/*LICHTBLICK_SUITE_DEFAULT_LAYOUT_PLACEHOLDER*/][0];
# (the Docker entrypoint substitutes it the same way). We substitute layout.json
# at build time so the handheld needs no extra mount and no ?layout= parameter.
# Because the layout is the "default layout", Lichtblick selects it only when the
# user has none stored: the UI runs QtWebEngine off-the-record, so that is every start.
#
# Runtime URL (built by the UI from config):
#   file:///opt/kvn_remote_control/lichtblick/index.html?ds=foxglove-websocket&ds.url=ws%3A%2F%2F<robot-zt-ip>%3A8765&openIn=web
# and the same with map.html for the map view.
# Needs: git, node >= 20, corepack (ships with node), network access.
set -euo pipefail

LICHTBLICK_REPO=https://github.com/lichtblick-suite/lichtblick
LICHTBLICK_TAG=v1.29.1
LICHTBLICK_COMMIT=95713edb309d77589b130286642ab149995a5f7b

HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/dist}
SRC=${LICHTBLICK_SRC:-$HERE/.src}

command -v git >/dev/null || { echo "git not found" >&2; exit 1; }
command -v node >/dev/null || { echo "node (>=20) not found" >&2; exit 1; }
NODE_MAJOR=$(node -p 'process.versions.node.split(".")[0]')
[ "$NODE_MAJOR" -ge 20 ] || { echo "node >= 20 required, found $(node -v)" >&2; exit 1; }

if [ ! -d "$SRC/.git" ]; then
  git clone --depth 1 --branch "$LICHTBLICK_TAG" "$LICHTBLICK_REPO" "$SRC"
fi
git -C "$SRC" fetch --depth 1 origin tag "$LICHTBLICK_TAG" --no-tags 2>/dev/null || true
git -C "$SRC" checkout --quiet "$LICHTBLICK_TAG"
HEAD_SHA=$(git -C "$SRC" rev-parse HEAD)
if [ "$HEAD_SHA" != "$LICHTBLICK_COMMIT" ]; then
  echo "tag $LICHTBLICK_TAG resolves to $HEAD_SHA, expected $LICHTBLICK_COMMIT; refusing" >&2
  exit 1
fi

cd "$SRC"
corepack enable
yarn install --immutable
yarn run web:build:prod

BUNDLE=$SRC/web/.webpack
[ -f "$BUNDLE/index.html" ] || { echo "build produced no $BUNDLE/index.html" >&2; exit 1; }
rm -rf "$OUT"
mkdir -p "$OUT"
cp -R "$BUNDLE"/. "$OUT"/

# Bake the fixed layouts and the closed-sidebar workspace seed: the map page first, from the
# fresh index.html, then index.html itself.
python3 "$HERE/bake_index.py" "$OUT/index.html" "$HERE/layout_map.json" "$OUT/map.html"
python3 "$HERE/bake_index.py" "$OUT/index.html" "$HERE/layout.json"

{
  echo "lichtblick $LICHTBLICK_TAG"
  echo "commit $LICHTBLICK_COMMIT"
  echo "built $(date -u +%Y-%m-%dT%H:%M:%SZ) node $(node -v)"
} > "$OUT/BUILD_INFO.txt"
echo "Lichtblick bundle in $OUT (deploy to /opt/kvn_remote_control/lichtblick on the handheld)"
