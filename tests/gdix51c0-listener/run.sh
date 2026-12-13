#!/usr/bin/env bash
# Run against this checkout and an already configured libfprint source tree.
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
source_tree=${LIBFPRINT_SOURCE:?Set LIBFPRINT_SOURCE to a configured libfprint source tree}
builddir=${LIBFPRINT_BUILD:-"$source_tree/builddir"}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=gnu99 -Wall -Wextra -Werror -pthread \
  -I"$repo/drivers/gdix51c0" -I"$builddir" -I"$builddir/libfprint" \
  -I"$source_tree/libfprint" -I"$source_tree" \
  $(pkg-config --cflags glib-2.0 gio-2.0 gusb libgpiod) \
  "$repo/drivers/gdix51c0/gdix51c0-listener.c" \
  "$repo/tests/gdix51c0-listener/test-suppress-wakeup.c" \
  -Wl,--wrap=poll $(pkg-config --libs glib-2.0 gio-2.0 gusb) \
  -o "$tmp/test-suppress-wakeup"
"$tmp/test-suppress-wakeup"
