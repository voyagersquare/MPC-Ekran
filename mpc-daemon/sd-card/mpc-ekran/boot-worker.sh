#!/bin/sh
# MPC-Ekran RAM-only boot worker for Akai MPC Sample (fw 1.4+)
# Copies ARM64 binaries to /run/mpc-ekran (tmpfs), injects LD_PRELOAD into
# ac50.service via a volatile /run systemd drop-in, and verifies health with
# automatic rollback to 100% stock ac50.service on any error.
set -eu

SRC="${1:-/media/MPC SAMPLE/mpc-ekran}"
RUN="/run/mpc-ekran"
LOG="$RUN/boot.log"
DROPIN_DIR="/run/systemd/system/ac50.service.d"
DROPIN="$DROPIN_DIR/90-mpc-ekran.conf"

[ "$(id -u)" -eq 0 ] || exit 1
[ -d /run ] || exit 1
[ -f "$SRC/libmpc_ekran.so" ] || exit 1

mkdir -p "$RUN" "$DROPIN_DIR"
exec >> "$LOG" 2>&1
echo "=== mpc-ekran boot $(date) ==="

# Stop any previous mirror-only fallback unit before reloading ac50
systemctl stop mpc-ekran-mirror.service 2>/dev/null || true

cp "$SRC/libmpc_ekran.so" "$RUN/libmpc_ekran.so.new"
chmod 755 "$RUN/libmpc_ekran.so.new"
mv -f "$RUN/libmpc_ekran.so.new" "$RUN/libmpc_ekran.so"

if [ -f "$SRC/mpc-ekran-standalone" ]; then
    cp "$SRC/mpc-ekran-standalone" "$RUN/mpc-ekran-standalone.new"
    chmod 755 "$RUN/mpc-ekran-standalone.new"
    mv -f "$RUN/mpc-ekran-standalone.new" "$RUN/mpc-ekran-standalone"
fi

# Preserve any existing LD_PRELOAD on ac50.service if another mod set one.
EXISTING_PRELOAD=""
for tok in $(systemctl show -p Environment --value ac50.service 2>/dev/null || true); do
    case "$tok" in
        LD_PRELOAD=*)
            EXISTING_PRELOAD="${tok#LD_PRELOAD=}"
            ;;
    esac
done

NEW_PRELOAD="$RUN/libmpc_ekran.so"
if [ -n "$EXISTING_PRELOAD" ]; then
    case " $EXISTING_PRELOAD " in
        *" $RUN/libmpc_ekran.so "*) NEW_PRELOAD="$EXISTING_PRELOAD" ;;
        *) NEW_PRELOAD="$EXISTING_PRELOAD $RUN/libmpc_ekran.so" ;;
    esac
fi

cat > "$DROPIN" <<EOF
[Service]
Environment="LD_PRELOAD=$NEW_PRELOAD"
Environment="MPC_EKRAN_PORT=7420"
EOF
echo "Wrote drop-in LD_PRELOAD=$NEW_PRELOAD"

# Mark active BEFORE restarting ac50 so the next autorun check doesn't loop.
date +%s > "$RUN/active"

systemctl daemon-reload
systemctl restart ac50.service || true

# Wait up to 8 seconds for ac50.service to stabilize
OK=0
for i in 1 2 3 4 5 6 7 8; do
    sleep 1
    if systemctl is-active --quiet ac50.service; then
        OK=1
    else
        OK=0
        echo "ac50 inactive at t=${i}s"
        break
    fi
done

if [ "$OK" -ne 1 ]; then
    echo "Rolling back LD_PRELOAD and starting mirror-only fallback"
    rm -f "$DROPIN" "$RUN/active"
    systemctl daemon-reload
    systemctl start ac50.service || true
    if [ -x "$RUN/mpc-ekran-standalone" ]; then
        systemd-run --unit=mpc-ekran-mirror --collect --no-block \
            "$RUN/mpc-ekran-standalone" 7420 || true
    fi
    exit 1
fi

PID=$(pidof "MPC Sample" 2>/dev/null || true)
echo "ac50 active, pid=$PID"
if [ -n "$PID" ] && grep -q "libmpc_ekran.so" "/proc/$PID/maps" 2>/dev/null; then
    echo "Verified libmpc_ekran.so loaded in MPC Sample"
else
    echo "WARNING: libmpc_ekran.so not seen in /proc/$PID/maps"
fi

exit 0
