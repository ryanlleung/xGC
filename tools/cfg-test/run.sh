#!/bin/sh
# Builds and runs the PC test of the settings record (test_cfg.c): the
# firmware's cfg.c and store.c over a serial flash held in RAM, with the
# older records in simulator/tests/fixtures. Needs gcc. -v prints the events.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
PROJ="$HERE/../../firmware"
HOST="$HERE/../host"
mkdir -p "$HERE/out"
. "$HERE/../fw-inc.sh"
gcc -O1 -g -Wall -Wextra -Wno-unused-parameter -DXGC_LINK_ETHERNET=0 \
  -DFIXTURES="\"$HERE/../../simulator/tests/fixtures\"" -I"$HOST" $FW_INC \
  -o "$HERE/out/test_cfg" "$HERE/test_cfg.c" "$HOST/host.c" \
  "$PROJ/app/cfg.c" "$PROJ/app/gauges.c" "$PROJ/lib/store/store.c" "$PROJ/lib/net/netaddr.c" "$PROJ/lib/board/fixed.c" -lm
"$HERE/out/test_cfg" "$@"
