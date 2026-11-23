#!/usr/bin/env bash
# Turn a fresh Armbian (Ubuntu 24.04 noble, mainline kernel) R36S install into the handheld.
# Runs ON the device as root; idempotent, one stage per concern, safe to re-run. Normally it is
# driven by image/noble/deploy.sh, which copies dist/noble over, runs this, reboots when it asks
# for it and runs it again.
#
#   sudo ./provision.sh [--dist DIR] [--verify]
#
# Exit status: 0 done, 10 a reboot is needed (run it again afterwards), anything else failed.
#
# Stages (each skipped when already done):
#   resize    grow the root partition to fill the SD card (online, no reboot)
#   packages  Qt 6 runtime (with WebEngine for Lichtblick), GStreamer plugins (v4l2 decode, libav,
#             nice), plus fonts. Runs again whenever the package list changes.
#   desktop   no display manager: the UI owns the display on eglfs
#   files     rc user, binaries, gst-plugins-rs, the Lichtblick bundle (video and map pages), config,
#             systemd units, udev rule
#   uart      free UART2 for the ELRS TX module: no kernel console, no getty (needs reboot)
#   wifi      access point mode for the USB WiFi dongle (RTL8822BU, 88x2bu driver): driver
#             options, regulatory country, the NetworkManager AP profile, and the polkit rule that
#             lets the UI switch between client and AP
#
# WiFi settings (environment, or $dist/wifi.env written by deploy.sh; all optional on re-runs):
#   RC_WIFI_COUNTRY  ISO country code (e.g. GB, IT, DE, US; UK is taken as GB). Needed for a 5 GHz AP: on the world
#                    domain the dongle may not transmit first on 5 GHz. Remembered in /etc/rc.
#   RC_AP_SSID       default kvn-rc
#   RC_AP_PSK        WPA2 passphrase (8-63 chars). Default: keep the profile's, or generate one
#                    (printed once, kept in /etc/rc/ap-psk, root only)
#   RC_AP_BAND       a (5 GHz, default) or bg (2.4 GHz: shares the band with the ELRS 2.4 GHz link)
#   RC_AP_CHANNEL    default 36 for a, 6 for bg (non-DFS channels only on a)
set -euo pipefail

dist=/tmp/rc-dist
base=/opt/kvn_remote_control     # everything installed lives here (bin, gst-rs, systemd, provision.sh)
verify_only=0
while [ $# -gt 0 ]; do
  case "$1" in
    --dist) dist=$2; shift 2 ;;
    --verify) verify_only=1; shift ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
[ "$(id -u)" = 0 ] || { echo "run as root (sudo)" >&2; exit 2; }

state=/var/lib/rc-provision
mkdir -p "$state"
export DEBIAN_FRONTEND=noninteractive
log() { printf '\n== %s\n' "$*"; }
need_reboot=0

PACKAGES=(
  libqt6quick6 libqt6qml6 libqt6network6 libqt6multimedia6 libqt6shadertools6 qt6-qpa-plugins
  qml6-module-qtquick qml6-module-qtquick-window qml6-module-qtquick-shapes qml6-module-qtquick-layouts
  qml6-module-qtquick-templates qml6-module-qtqml qml6-module-qtqml-workerscript qml6-module-qtmultimedia
  qml6-module-qtwebengine
  gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-libav
  gstreamer1.0-nice gstreamer1.0-alsa gstreamer1.0-tools libgles2 fonts-dejavu-core evtest
  dnsmasq-base iw
)
AP_CON=rc-ap                 # NetworkManager profile; the UI's wifi.ap_connection
AP_ADDR=10.42.0.1/24         # the handheld on its own AP; the robot is wifi.ap_robot_host (10.42.0.10)

stage_resize() {
  log "resize: root partition"
  local part dev num
  part=$(findmnt -n -o SOURCE /)                      # /dev/mmcblk1p2
  dev="/dev/$(lsblk -no PKNAME "$part")"              # /dev/mmcblk1
  num=$(cat "/sys/class/block/$(basename "$part")/partition")
  # Size in MiB of the free space after the last partition (the last line of the listing).
  local free_mib
  free_mib=$(parted -s -m "$dev" unit MiB print free | tail -n 1 | awk -F: '$5 ~ /^free/ {gsub("MiB","",$4); print int($4)}')
  if [ "${free_mib:-0}" -lt 64 ]; then
    echo "already uses the whole card ($(lsblk -bno SIZE "$part" | awk '{printf "%.1f GB", $1/1e9}'))"
    return
  fi
  echo "growing $part into ${free_mib} MiB of free space"
  # Same method as growpart: rewrite only this partition's size, then tell the kernel (parted
  # refuses to resize a mounted partition non-interactively).
  echo ", +" | sfdisk --force --no-reread -N "$num" "$dev"
  partx -u --nr "$num" "$dev"
  resize2fs "$part"
  df -h /
}

stage_packages() {
  log "packages"
  apt-get update -qq
  apt-get install -y --no-install-recommends "${PACKAGES[@]}"
  apt-get clean
}

stage_desktop() {
  log "desktop: no display manager"
  if [ "$(systemctl get-default)" != multi-user.target ]; then
    systemctl set-default multi-user.target
  fi
  for dm in lightdm gdm3 sddm; do
    if systemctl cat "$dm.service" >/dev/null 2>&1; then
      systemctl disable "$dm.service" 2>/dev/null || true
      if systemctl is-active --quiet "$dm.service"; then systemctl stop "$dm.service" || true; fi
    fi
  done
}

stage_files() {
  log "files from $dist into $base"
  [ -x "$dist/bin/control_daemon" ] || { echo "no $dist/bin/control_daemon: run image/noble/build.sh" >&2; exit 1; }
  id rc >/dev/null 2>&1 || useradd --system --create-home --home-dir /var/lib/rc --shell /usr/sbin/nologin rc
  usermod -aG input,dialout,video,render,audio rc
  install -d -o rc -g rc /var/lib/rc

  # Stop the services before replacing their binaries (running executables cannot be overwritten).
  systemctl stop rc-ui.service rc-control-daemon.service 2>/dev/null || true

  install -d "$base/bin" "$base/gst-rs/lib/gstreamer-1.0" "$base/systemd"
  install -m 0755 "$dist"/bin/control_daemon "$dist"/bin/ctl "$dist"/bin/rc_ui "$base/bin/"
  install -m 0644 "$dist"/gst-rs/lib/gstreamer-1.0/*.so "$base/gst-rs/lib/gstreamer-1.0/"
  install -m 0644 "$dist"/systemd/* "$base/systemd/"
  install -m 0755 "$dist/provision.sh" "$base/provision.sh"

  # Lichtblick (the UI's video+plots and map pages): replaced as a whole, so no stale files stay.
  # A dist built with RC_LICHTBLICK=0 has none: the bundle already here is kept.
  if [ -f "$dist/lichtblick/index.html" ]; then
    rm -rf "$base/lichtblick.new"
    cp -R "$dist/lichtblick" "$base/lichtblick.new"
    chown -R root:root "$base/lichtblick.new"
    chmod -R u=rwX,go=rX "$base/lichtblick.new"
    rm -rf "$base/lichtblick"
    mv "$base/lichtblick.new" "$base/lichtblick"
  else
    echo "no Lichtblick bundle in $dist: keeping $base/lichtblick"
  fi

  # Older passes of this script installed to other places: remove those copies.
  rm -f /usr/local/bin/control_daemon /usr/local/bin/ctl /usr/local/bin/rc_ui
  rm -rf /opt/rc
  for u in rc-control-daemon.service rc-ui.service; do
    [ -L "/etc/systemd/system/$u" ] || rm -f "/etc/systemd/system/$u"
  done
  [ -L /etc/udev/rules.d/99-elrs-tx.rules ] || rm -f /etc/udev/rules.d/99-elrs-tx.rules

  # Config: written once, then owned by the operator (re-runs never overwrite edits).
  install -d /etc/rc
  if [ ! -e /etc/rc/daemon.toml ]; then
    install -m 0644 "$dist/config/daemon.toml" /etc/rc/daemon.toml
    # This kernel exposes one combined pad, "r36s_Gamepad" (odroidgo3-joypad); the repo default
    # expects the adc-joystick + gpio-keys pair of other boards.
    sed -i 's|^devices *=.*|devices = ["r36s_Gamepad"]|' /etc/rc/daemon.toml
  fi
  [ -e /etc/rc/mapping.toml ] || install -m 0644 "$dist/config/mapping.toml" /etc/rc/mapping.toml
  [ -e /etc/rc/ui.json ] || install -m 0644 "$dist/config/rc_ui.json" /etc/rc/ui.json

  # Units and the udev rule stay in $base; the system directories only get links to them.
  ln -sf "$base/systemd/99-elrs-tx.rules" /etc/udev/rules.d/99-elrs-tx.rules
  udevadm control --reload
  systemctl link "$base/systemd/rc-control-daemon.service" "$base/systemd/rc-ui.service"
  systemctl daemon-reload
  systemctl enable rc-control-daemon.service rc-ui.service
  systemctl restart rc-control-daemon.service rc-ui.service
}

stage_uart() {
  log "uart: free UART2 (ttyS2) for the ELRS TX module"
  local ini=/boot/u-boot/boot.ini
  if [ -f "$ini" ] && grep -q 'console=ttyS2' "$ini"; then
    [ -e "$ini.rc-backup" ] || cp -a "$ini" "$ini.rc-backup"
    # Drop only the serial console; console=tty0 stays, and so does everything else on the line.
    sed -i -E 's/ ?console=ttyS2(,[0-9]+[a-z0-9]*)?//g; s/ ?earlycon[^ "]*//g' "$ini"
    grep -n 'setenv bootargs' "$ini"
    grep -q 'console=ttyS2' "$ini" && { echo "failed to remove console=ttyS2" >&2; cp -a "$ini.rc-backup" "$ini"; exit 1; }
    sync
    need_reboot=1
  fi
  systemctl mask serial-getty@ttyS2.service
  if systemctl is-active --quiet serial-getty@ttyS2.service; then
    systemctl stop serial-getty@ttyS2.service || true
  fi
  # The kernel console only goes away on the next boot.
  if grep -q 'console=ttyS2' /proc/cmdline; then need_reboot=1; fi
}

stage_wifi() {
  log "wifi: access point profile $AP_CON"
  # Settings from deploy.sh: read, then removed (the passphrase must not stay in /tmp).
  if [ -f "$dist/wifi.env" ]; then
    # shellcheck disable=SC1091
    . "$dist/wifi.env"
    rm -f "$dist/wifi.env"
  fi
  # NetworkManager's shared mode (DHCP for the robot) needs dnsmasq; the packages stage may have
  # run before it was in the list.
  dpkg -s dnsmasq-base iw >/dev/null 2>&1 || apt-get install -y --no-install-recommends dnsmasq-base iw

  local country=${RC_WIFI_COUNTRY:-}
  if [ -n "$country" ]; then
    country=$(printf '%s' "$country" | tr '[:lower:]' '[:upper:]')
    [ "$country" != UK ] || country=GB   # ISO 3166 (and wireless-regdb) has GB, not UK
    case "$country" in [A-Z][A-Z]) ;; *) echo "RC_WIFI_COUNTRY must be two letters, not '$country'" >&2; exit 2 ;; esac
    echo "$country" > /etc/rc/wifi-country
  elif [ -f /etc/rc/wifi-country ]; then
    country=$(cat /etc/rc/wifi-country)
  fi

  # Driver options. The R36S port is USB 2.0, so never switch the dongle to USB 3 mode. Power
  # saving off: an AP that naps drops its clients. Takes effect when the module next loads
  # (replug the dongle or reboot).
  {
    echo "# Written by provision.sh (remote_controller): RTL8822BU as an access point"
    echo "options 88x2bu rtw_power_mgnt=0 rtw_enusbss=0 rtw_switch_usb_mode=0${country:+ rtw_country_code=$country}"
  } > /etc/modprobe.d/rc-88x2bu.conf
  if [ -n "$country" ]; then
    echo "options cfg80211 ieee80211_regdom=$country" > /etc/modprobe.d/rc-regdom.conf
    iw reg set "$country" || true
  fi

  # The UI runs as rc and may only bring connections up and down (not edit them).
  install -d -m 0755 /etc/polkit-1/rules.d
  cat > /etc/polkit-1/rules.d/50-rc-network.rules <<'RULES'
// Written by provision.sh (remote_controller): the handheld UI (user rc) switches the WiFi
// between client and access point by activating and deactivating NetworkManager connections.
polkit.addRule(function(action, subject) {
    if (subject.user == "rc" && action.id == "org.freedesktop.NetworkManager.network-control") {
        return polkit.Result.YES;
    }
});
RULES

  local band=${RC_AP_BAND:-a}
  local channel=${RC_AP_CHANNEL:-}
  case "$band" in
    a)  channel=${channel:-36}
        case "$channel" in 36|40|44|48) ;; *) echo "RC_AP_CHANNEL $channel: use a non-DFS channel (36-48)" >&2; exit 2 ;; esac
        [ -n "$country" ] || echo "WARNING: no RC_WIFI_COUNTRY: a 5 GHz access point will not start on the world regulatory domain" ;;
    bg) channel=${channel:-6}
        echo "WARNING: a 2.4 GHz access point shares the band with the ELRS 2.4 GHz control link" ;;
    *)  echo "RC_AP_BAND must be a or bg, not '$band'" >&2; exit 2 ;;
  esac

  local exists=0
  nmcli -t -f NAME connection show | grep -qxF "$AP_CON" && exists=1
  local psk=${RC_AP_PSK:-}
  if [ -z "$psk" ] && [ "$exists" = 0 ]; then
    if [ -s /etc/rc/ap-psk ]; then
      psk=$(cat /etc/rc/ap-psk)
    else
      psk=$(tr -dc 'A-Za-z0-9' </dev/urandom | head -c 12)
      (umask 077; printf '%s\n' "$psk" > /etc/rc/ap-psk)
      echo "generated an AP passphrase: $psk (kept in /etc/rc/ap-psk)"
    fi
  fi
  if [ -n "$psk" ] && { [ ${#psk} -lt 8 ] || [ ${#psk} -gt 63 ]; }; then
    echo "RC_AP_PSK must be 8 to 63 characters" >&2; exit 2
  fi
  if [ "$exists" = 0 ]; then
    nmcli connection add type wifi con-name "$AP_CON" ssid "${RC_AP_SSID:-kvn-rc}" >/dev/null
  fi
  # Not autoconnect: at boot NetworkManager joins known networks as usual, and the UI brings the AP
  # up when the operator chose it (persisted in the UI's settings).
  nmcli connection modify "$AP_CON" \
    connection.autoconnect no \
    802-11-wireless.mode ap \
    802-11-wireless.band "$band" \
    802-11-wireless.channel "$channel" \
    802-11-wireless.powersave 2 \
    wifi-sec.key-mgmt wpa-psk wifi-sec.proto rsn wifi-sec.pairwise ccmp wifi-sec.group ccmp \
    ipv4.method shared ipv4.addresses "$AP_ADDR" \
    ipv6.method disabled
  [ -z "${RC_AP_SSID:-}" ] || nmcli connection modify "$AP_CON" 802-11-wireless.ssid "$RC_AP_SSID"
  [ -z "$psk" ] || nmcli connection modify "$AP_CON" wifi-sec.psk "$psk"
  nmcli -f connection.id,802-11-wireless.ssid,802-11-wireless.band,802-11-wireless.channel,ipv4.addresses \
    connection show "$AP_CON"
  echo "regulatory domain: $(iw reg get 2>/dev/null | awk '/^country/ {print $2; exit}')"
}

stage_verify() {
  log "verify"
  local bad=0
  check() { # description, command...
    local d=$1; shift
    if "$@" >/dev/null 2>&1; then printf '  ok    %s\n' "$d"; else printf '  FAIL  %s\n' "$d"; bad=1; fi
  }
  check "root partition uses the card (>20 GB)" test "$(lsblk -bno SIZE "$(findmnt -n -o SOURCE /)")" -gt 20000000000
  check "no console on ttyS2 in /proc/cmdline" bash -c '! grep -q "console=ttyS2" /proc/cmdline'
  check "serial-getty@ttyS2 masked" bash -c '[ "$(systemctl is-enabled serial-getty@ttyS2.service)" = masked ]'
  check "/dev/elrs_tx -> ttyS2" bash -c '[ "$(readlink -f /dev/elrs_tx)" = /dev/ttyS2 ]'
  check "Lichtblick video page (index.html)" grep -q '"Image!video01"' "$base/lichtblick/index.html"
  check "Lichtblick map page (map.html)" grep -q '"3D!map01"' "$base/lichtblick/map.html"
  check "Lichtblick pages clear saved layouts" grep -q lichtblick-layouts "$base/lichtblick/map.html"
  check "QtWebEngine QML module" dpkg -s qml6-module-qtwebengine
  check "webrtcsrc plugin loads" env GST_PLUGIN_PATH="$base/gst-rs/lib/gstreamer-1.0" gst-inspect-1.0 webrtcsrc
  check "H.264 decoder (v4l2slh264dec)" gst-inspect-1.0 v4l2slh264dec
  check "software H.264 decoder (avdec_h264)" gst-inspect-1.0 avdec_h264
  check "rc-control-daemon active" systemctl is-active --quiet rc-control-daemon.service
  check "rc-ui active" systemctl is-active --quiet rc-ui.service
  check "daemon IPC answers (ctl state)" timeout 5 "$base/bin/ctl" --socket /run/rc/control.sock state
  check "dnsmasq-base for the access point" dpkg -s dnsmasq-base
  check "access point profile $AP_CON" bash -c "nmcli -t -f NAME connection show | grep -qxF $AP_CON"
  check "polkit rule: rc may switch WiFi" test -f /etc/polkit-1/rules.d/50-rc-network.rules
  check "WiFi country set (/etc/rc/wifi-country)" test -s /etc/rc/wifi-country
  return $bad
}

if [ "$verify_only" = 1 ]; then stage_verify; exit $?; fi

run_stage() { # name function [stamp]
  # files and wifi always run: they are cheap and apply new binaries, units, config and settings.
  # A stage with a stamp (packages: the package list) runs again when the stamp changes.
  local stamp=${3:-}
  if [ "$1" != files ] && [ "$1" != wifi ] && [ -e "$state/$1.done" ] && [ "$(cat "$state/$1.done")" = "$stamp" ]; then
    echo "== $1: done earlier"; return
  fi
  "$2"
  # uart is "done" only once the reboot happened; the others are done now
  if [ "$1" != uart ] || [ "$need_reboot" = 0 ]; then printf '%s' "$stamp" > "$state/$1.done"; fi
}

run_stage resize   stage_resize
run_stage packages stage_packages "${PACKAGES[*]}"
run_stage desktop  stage_desktop
run_stage files    stage_files
run_stage uart     stage_uart
run_stage wifi     stage_wifi

if [ "$need_reboot" = 1 ]; then
  log "reboot needed to release the UART"
  exit 10
fi
log "all stages done"
stage_verify || { echo "some checks failed (see above)" >&2; exit 1; }
