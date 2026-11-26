#!/bin/sh
# ============================================================================
#  vram-swap uninstall.sh — remove VRAM-swap setup cleanly
# ============================================================================
set -u

die() { echo "FATAL: $*" >&2; exit 1; }
[ "$(id -u)" = 0 ] || die "run as root"

echo "[vram-swap] removing swap /dev/mtdblock0"
grep -q mtdblock0 /proc/swaps 2>/dev/null && swapoff /dev/mtdblock0

echo "[vram-swap] unloading modules"
modprobe -r mtdblock 2>/dev/null
modprobe -r phram 2>/dev/null

echo "[vram-swap] removing blacklist + autostart"
rm -f /etc/modprobe.d/vram-swap-nouveau.conf \
      /etc/local.d/vram-swap.start \
      /etc/local.d/vram-swap.stop 2>/dev/null

echo "[vram-swap] done.  Run 'free -h' to verify swap is gone."
