#!/usr/bin/env bash
# Reproducible screenshots of the 4 UI scenarios against tools/mock_daemon.py.
#   tools/screenshots.sh <path-to-rc_ui> [out_dir] [dark|light]
# RC_SHOT_ONLY="map map_control" takes only those shots.
set -euo pipefail
UI_BIN=${1:?usage: screenshots.sh <rc_ui binary> [out_dir] [theme]}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${2:-$HERE/../../docs/screenshots}
THEME=${3:-dark}
SUFFIX=""; [ "$THEME" = light ] && SUFFIX="_light"
mkdir -p "$OUT"
TMP=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$TMP"' EXIT
PORT=18765

# Test config: robot = the mock's fake bridge on localhost; Lichtblick page = the
# local stand-ins (tools/fake_lichtblick.html, tools/fake_lichtblick_map.html for the map view) so
# the full-mode screenshots show a view.
cat > "$TMP/cfg.json" <<EOF
{ "ipc": {"socket_path": "$TMP/rc.sock"},
  "robot": {"host": "127.0.0.1", "bridge_port": $PORT, "probe_interval_ms": 500},
  "lichtblick": {"enabled": ${RC_SHOT_LICHTBLICK:-true}, "url": "file://$HERE/fake_lichtblick.html",
                 "map_url": "file://$HERE/fake_lichtblick_map.html"},
  "net": {"interfaces": "off", "zerotier_cli": "zerotier-cli-missing-for-test"},
  "wifi": {"nmcli": "$HERE/fake_nmcli.sh"},
  "ui": {"sound": false, "theme": "$THEME", "font_family": "${RC_SHOT_FONT:-}"} }
EOF

shoot() { # name scenario delay_ms [mock extra args]; VIEW=map shows the map
  local name=$1 scen=$2 delay=$3; shift 3
  if [ -n "${RC_SHOT_ONLY:-}" ] && [[ " $RC_SHOT_ONLY " != *" $name "* ]]; then return; fi
  python3 "$HERE/mock_daemon.py" --socket "$TMP/rc.sock" --scenario "$scen" --bridge-port $PORT "$@" 2>"$TMP/mock_$name.log" &
  local mpid=$!
  sleep 0.5
  FAKE_NMCLI_STATE="$TMP/nm_state" QT_QPA_PLATFORM=${QT_QPA_PLATFORM:-offscreen} "$UI_BIN" --config "$TMP/cfg.json" --windowed --mute --theme "$THEME" --view "${VIEW:-video}" \
      --screenshot "$OUT/$name$SUFFIX.png" --screenshot-delay "$delay" 2>&1 | grep -E 'screenshot|rror' || true
  kill $mpid 2>/dev/null || true; wait $mpid 2>/dev/null || true
  cp "$TMP/mock_$name.log" "$OUT/../mock_$name.log" 2>/dev/null || true
  rm -f "$OUT/../mock_$name.log"
}

shoot full full 6000
shoot degraded degraded 3000
shoot menu menu 3000
shoot elrs_lost elrs_lost 3000
shoot menu_system menu 5000 --script 1.0:down,1.1:down,1.2:down,1.3:down,1.4:down,1.5:down,1.6:down,1.7:down,1.8:down,1.9:down,2.0:down,2.1:down,2.2:down,2.3:down,2.4:down
shoot lq_degraded lq_degraded 3000
# Map view: the drive screen, and the menu's pan and zoom mode after D-pad right, up, right and X.
VIEW=map shoot map full 6000
VIEW=map shoot map_control menu 6000 --script 3.0:down,3.2:a,3.6:right,3.8:up,4.0:right,4.2:x
# Driving: FN from video to the map, Start to zoom mode, D-pad up twice (zoom in).
shoot map_drive full 7000 --script 3.0:+fn,3.1:-fn,4.5:+start,4.6:-start,4.8:+up,4.9:-up,5.0:+up,5.1:-up
ls -l "$OUT"
