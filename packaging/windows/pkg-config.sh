#!/bin/sh
R=${DOCS_WIN_ROOT:-$HOME/.cache/docs-win/root}
export PKG_CONFIG_LIBDIR=$R/ucrt64/lib/pkgconfig:$R/ucrt64/share/pkgconfig PKG_CONFIG_SYSROOT_DIR=$R
exec pkg-config "$@"
