#!/bin/sh
# Builds simulator/xgc-wasm.js (the WebAssembly, base64): the firmware in
# firmware/ (screens, modes, interlocks, settings, the text port) for the
# browser, over the simulated rig in this folder (sim_io.c). Needs zig 0.13
# (pip install ziglang==0.13.0, then ZIG="python3 -m ziglang") for its
# WebAssembly C library.
#
# The firmware files go in unchanged. The Click drivers (spi1.c, adswio.c,
# dio.c, rs485.c), the Ethernet files and the display and touch drivers stay
# out: sim_io.c and sim_main.c stand in for them.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
PROJ="$HERE/../../firmware"
OUT="$HERE/out"
ZIG=${ZIG:-"python3 -m ziglang"}
mkdir -p "$OUT/lvgl"

# The firmware's folders: the project folder, the libraries, the Clicks,
# the application and the screens.
FW_INC="-I$PROJ -I$PROJ/clicks -I$PROJ/app -I$PROJ/screens"
for d in "$PROJ"/lib/*/; do FW_INC="$FW_INC -I${d%/}"; done
CFLAGS="-target wasm32-wasi -O2 -w -DXGC_LINK_ETHERNET=0 -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE \
  -I$HERE/include -I$PROJ/lvgl_940 $FW_INC -I$HERE"

if [ ! -f "$OUT/liblvgl.a" ]; then
  echo "Compiling LVGL (once)..."
  find "$PROJ/lvgl_940/src" -name '*.c' | while read -r f; do
    o="$OUT/lvgl/$(echo "$f" | sed "s|$PROJ/lvgl_940/src/||; s|/|_|g").o"
    $ZIG cc $CFLAGS -c "$f" -o "$o"
  done
  $ZIG ar rcs "$OUT/liblvgl.a" "$OUT"/lvgl/*.o
fi

FW="lib/board/tick.c lib/board/rtclock.c lib/board/sysinfo.c lib/board/fixed.c lib/net/link.c lib/net/netaddr.c \
    lib/store/store.c lib/hours/hours.c lib/events/events.c lib/uikit/ui_font_12.c lib/uikit/ui_font_16.c lib/uikit/ui_font_26.c \
    lib/net/textport.c lib/trend/trend.c lib/uikit/uikit.c lib/uikit/ui_popup.c lib/uikit/ui_font_40.c \
    clicks/io.c clicks/rpt200.c app/gauges.c app/outputs.c app/seq.c app/valvelog.c app/trendlog.c app/remote.c app/cfg.c \
    screens/ui.c screens/ui_home.c screens/ui_events.c screens/ui_settings.c screens/ui_valves.c screens/ui_trend.c \
    screens/ui_img_logo.c screens/ui_font_hdr_16.c"
SRC=""
for f in $FW; do SRC="$SRC $PROJ/$f"; done

WASM="$OUT/xgc.wasm"
$ZIG cc $CFLAGS -mexec-model=reactor -o "$WASM" \
  "$HERE/sim_main.c" "$HERE/sim_io.c" "$HERE/textfit.c" \
  $SRC "$OUT/liblvgl.a" \
  -Wl,--export=malloc -Wl,--strip-all -lm
# The page loads it from a script, so it also opens from a file:// path.
{ printf '// Built by simulator/wasm/build.sh from firmware/ (XGC_FW_VERSION in xgc_config.h). Do not edit.\n'
  printf 'window.XGC_WASM = "'; base64 -w0 "$WASM"; printf '";\n'; } > "$HERE/../xgc-wasm.js"
ls -l "$WASM" "$HERE/../xgc-wasm.js"
