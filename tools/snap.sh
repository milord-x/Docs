#!/bin/sh
out="$1"; shift; file="$1"; size="${2:-1280x760}"
dir=$(cd "$(dirname "$0")/.." && pwd)
OD_SNAPSHOT="$out" OD_SIZE="$size" GDK_BACKEND=x11 GDK_SCALE=1 NO_AT_BRIDGE=1 \
  xvfb-run -a -s "-screen 0 1920x1080x24" "$dir/build/docs" ${file:+"$file"} 2>&1 | grep -v -E "dbus|portal|Gtk-Message" | head -20
