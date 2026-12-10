#!/bin/sh
# Builds and runs the PC test of the sequence's safety rules (test_seq.c):
# the firmware's seq.c, outputs.c, gauges.c, cfg.c and valvelog.c over a
# model of the two valves, the valve switches, the gauges and the helium
# supply switch. Needs gcc. -v prints the events.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
PROJ="$HERE/../../firmware"
HOST="$HERE/../host"
mkdir -p "$HERE/out"
. "$HERE/../fw-inc.sh"
gcc -O1 -g -Wall -Wextra -Wno-unused-parameter -DXGC_LINK_ETHERNET=0 -I"$HOST" $FW_INC \
  -o "$HERE/out/test_seq" "$HERE/test_seq.c" "$HOST/host.c" \
  "$PROJ/app/seq.c" "$PROJ/app/outputs.c" "$PROJ/app/gauges.c" "$PROJ/app/cfg.c" "$PROJ/app/valvelog.c" \
  "$PROJ/lib/store/store.c" "$PROJ/lib/net/netaddr.c" "$PROJ/lib/board/fixed.c" -lm
"$HERE/out/test_seq" "$@"
