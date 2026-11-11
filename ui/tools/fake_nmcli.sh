#!/bin/sh
# Stand-in for nmcli, for UI work without NetworkManager (wifi.nmcli in the UI config).
# Answers only the calls WifiMode makes. The AP profile's state ("yes" / "no") lives in
# $FAKE_NMCLI_STATE (default /tmp/fake_nmcli_state); create "$FAKE_NMCLI_STATE.fail" to make
# `connection up` fail.
state=${FAKE_NMCLI_STATE:-/tmp/fake_nmcli_state}
[ -e "$state" ] || echo no > "$state"
a=$(cat "$state")
case "$*" in
  "-t -f NAME,ACTIVE,DEVICE connection show")
    dev=; [ "$a" = yes ] && dev=wlx1cbfce000001
    printf 'Wired connection 1:yes:enx00e04c361458\nrover-wifi:no:\nrc-ap:%s:%s\n' "$a" "$dev" ;;
  "-g 802-11-wireless.ssid connection show id rc-ap") echo 'kvn-rc' ;;
  "--wait 30 connection up id rc-ap")
    sleep 1
    if [ -e "$state.fail" ]; then echo "Error: Connection activation failed: No suitable device found." >&2; exit 4; fi
    echo yes > "$state" ;;
  "--wait 15 connection down id rc-ap") echo no > "$state" ;;
  *) echo "Error: fake nmcli does not know: $*" >&2; exit 2 ;;
esac
