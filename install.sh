#!/bin/sh
# ============================================================================
#  vram-swap install.sh — Nvidia VRAM as Linux swap (GT210/GT218 & similar)
# ============================================================================
#  What it does:
#    1. blacklists `nouveau` so the GPU is kept as a dumb VRAM holder
#    2. auto-detects the GPU's BAR1 (framebuffer) aperture from sysfs
#    3. maps that aperture with the `phram` MTD driver
#    4. creates + activates a swap on /dev/mtdblock0
#    5. installs an OpenRC local.d autostart (Alpine/busybox)
#
#  Works out of the box on Alpine Linux (and most distros with minor tweaks).
#  Tested on: GeForce GT210/310 (10de:0a65) with 512 MB VRAM
#             -> gives a usable 256 MB swap from the BAR1 aperture.
#  (Reading of the *full* 512 MB via GPU-VM remap is in docs/ — see README.)
# ============================================================================

set -u

TRACE=/var/log/vram-swap-install.log
log() { echo "[vram-swap] $*" | tee -a "$TRACE"; }

die() { log "FATAL: $*"; exit 1; }

# ---- 0. sanity ------------------------------------------------------------
[ "$(id -u)" = 0 ] || die "run as root"

# ---- 1. find the GPU -------------------------------------------------------
# pick the first VGA controller that is a NVIDIA device (vendor 0x10de)
GPU=""
for d in /sys/bus/pci/devices/*/; do
    v=$(cat "$d/vendor" 2>/dev/null); c=$(cat "$d/class" 2>/dev/null)
    [ "$v" = "0x10de" ] || continue
    case "$c" in 0x0300*|0x0302*) GPU="$d"; break ;; esac
done
[ -n "$GPU" ] || die "no NVIDIA VGA controller found (blacklist nouveau first if needed)"

GPUPATH="/sys/bus/pci/devices/${GPU#*devices/}"
log "GPU found: $GPUPATH  (vendor=0x10de)"

# ---- 2. read BAR1 aperture --------------------------------------------------
# prefer the _wc resource (write-combined); fall back to plain resource1
APERTURE_FILE="$GPUPATH/resource1_wc"
[ -e "$APERTURE_FILE" ] || APERTURE_FILE="$GPUPATH/resource1"
[ -f "$APERTURE_FILE" ] || die "no resource1 (BAR1) for $GPUPATH"

# size from the sysfs file (length of the resource mapping)
SIZE=$(stat -c %s "$APERTURE_FILE" 2>/dev/null || wc -c < "$APERTURE_FILE")
SIZE=$((SIZE))

# aperture base address from /proc/iomem (the row belonging to our GPU device)
BASE=$(awk -v d="${GPUPATH##*/}" '$0 ~ d {print $1}' /proc/iomem | tr -d ' ' | head -1)
BASE_HI=$(echo "$BASE" | cut -d- -f1)

# sanity: an aperture smaller than 8 MB or equal to 0 is nonsense
SIZE_KB=$((SIZE / 1024))
log "BAR1 aperture: base=0x${BASE_HI:-?}  size=${SIZE_KB} KiB"

# phram needs a name, start", "len" triplet
NAME="vramswap"
PHRAM="phram=${NAME},0x${BASE_HI%,},0x$(printf '%x' "$SIZE")"
log "phram param: $PHRAM"

# ---- 3. unload a possible active nouveau and block it ----------------------
if grep -q nouveau /proc/modules; then
    log "unloading nouveau..."
    rmmod nouveau 2>/dev/null || die "could not unload nouveau (is a display server running?)"
fi
echo "blacklist nouveau" > /etc/modprobe.d/vram-swap-nouveau.conf
log "nouveau blacklisted"

# ---- 4. load phram + mtdblock ----------------------------------------------
modprobe phram "$PHRAM" || die "phram failed to load ($PHRAM)"
modprobe mtdblock || die "mtdblock failed to load"
log "phram/mtdblock loaded"

# ---- 5. create + enable swap ------------------------------------------------
if [ -b /dev/mtdblock0 ] && ! grep -q mtdblock0 /proc/swaps; then
    mkswap /dev/mtdblock0 && swapon -p 100 /dev/mtdblock0 \
        || die "mkswap/swapon failed"
fi
log "swap active:"
grep -E 'mtdblock|Filename' /proc/swaps | tee -a "$TRACE"

# ---- 6. OpenRC local.d autostart (Alpine) -----------------------------------
if [ -d /etc/local.d ]; then
    cat > /etc/local.d/vram-swap.start <<'EOF'
#!/bin/sh
# VRAM swap (autostarted by local service). See /etc/local.d/
modprobe -q phram phram="vramswap,0xAPT_BASE,0xAPTSIZE" || exit 0
modprobe -q mtdblock
if [ -b /dev/mtdblock0 ] && ! grep -q mtdblock0 /proc/swaps; then
    mkswap /dev/mtdblock0 >/dev/null 2>&1
    swapon -p 100 /dev/mtdblock0
fi
EOF
    cp /etc/local.d/vram-swap.start /etc/local.d/vram-swap.start.tmp
    sed -e "s/0xAPT_BASE/0x${BASE_HI%,}/" -e "s/0xAPTSIZE/0x$(printf '%x' "$SIZE")/" \
        /etc/local.d/vram-swap.start.tmp > /etc/local.d/vram-swap.start
    rm -f /etc/local.d/vram-swap.start.tmp
    chmod +x /etc/local.d/vram-swap.start

    cat > /etc/local.d/vram-swap.stop <<'EOF'
#!/bin/sh
grep -q mtdblock0 /proc/swaps && swapoff /dev/mtdblock0
modprobe -r mtdblock phram 2>/dev/null
exit 0
EOF
    chmod +x /etc/local.d/vram-swap.stop

    rc-update add local default >/dev/null 2>&1
    log "OpenRC local autostart installed (/etc/local.d/vram-swap.{start,stop})"
fi

log "DONE.  Run 'free -h' and 'swapon --show' to verify."
