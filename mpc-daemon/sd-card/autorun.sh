#!/bin/sh
# MPC-Ekran autorun entrypoint for Akai MPC Sample firmware v1.4+
# Runs from microSD root when Developer Mode is enabled.
# Writes ONLY to /run (RAM). Never modifies rootfs, /data, or /factory.
set -eu

DIR="$(dirname -- "$0")/mpc-ekran"
[ -f "$DIR/boot-worker.sh" ] || exit 0

# Already running in this boot session? Exit cleanly so restarting ac50 never loops.
if [ -f /run/mpc-ekran/active ] && systemctl is-active --quiet ac50.service 2>/dev/null; then
    exit 0
fi

# Hand off asynchronously to systemd so MPC Sample's autorun runner returns immediately.
exec systemd-run --unit=mpc-ekran-boot --collect --no-block \
    --property=Type=oneshot \
    --property=TimeoutStartSec=45 \
    /bin/sh "$DIR/boot-worker.sh" "$DIR"
