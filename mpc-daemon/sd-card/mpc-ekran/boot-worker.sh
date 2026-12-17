#!/bin/sh
# MPC-Ekran RAM-only boot worker for Akai MPC Sample (fw 1.4+)
# Copies ARM64 binaries to /run/mpc-ekran (tmpfs), injects LD_PRELOAD into
# ac50.service via a volatile /run systemd drop-in, and verifies health with
# automatic rollback to 100% stock ac50.service on any error.
set -eu

SRC="${1:-/media/MPC SAMPLE/mpc-ekran}"
RUN="/run/mpc-ekran"
DROPIN_DIR="/run/systemd/system/ac50.service.d"
DROPIN="$DROPIN_DIR/90-mpc-ekran.conf"

[ "$(id -u)" -eq 0 ] || exit 1
[ -d /run ] || exit 1
[ -f "$SRC/libmpc_ekran.so" ] || exit 1

mkdir -p "$RUN" "$DROPIN_DIR"
cp "$SRC/libmpc_ekran.so" "$RUN/libmpc_ekran.so"
chmod 755 "$RUN/libmpc_ekran.so"

if [ -f "$SRC/mpc-ekran-standalone" ]; then
    cp "$SRC/mpc-ekran-standalone" "$RUN/mpc-ekran-standalone"
    chmod 755 "$RUN/mpc-ekran-standalone"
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
    case ":$EXISTING_PRELOAD:" in
        *":$RUN/libmpc_ekran.so:"*) NEW_PRELOAD="$EXISTING_PRELOAD" ;;
        *) NEW_PRELOAD="$EXISTING_PRELOAD:$RUN/libmpc_ekran.so" ;;
    esac
fi

cat > "$DROPIN" <<EOF
[Service]
Environment="LD_PRELOAD=$NEW_PRELOAD"
Environment="MPC_EKRAN_PORT=7420"
EOF

# Mark active BEFORE restarting ac50 so the next autorun check doesn't loop.
date +%s > "$RUN/active"

systemctl daemon-reload
systemctl restart ac50.service || true

# Verify ac50.service stays up for 6 seconds; roll back immediately if it fails.
OK=0
for _ in 1 2 3 4 5 6; do
    sleep 1
    if systemctl is-active --quiet ac50.service; then
        OK=1
    else
        OK=0
        break
    fi
done

if [ "$OK" -ne 1 ]; then
    rm -f "$DROPIN" "$RUN/active"
    systemctl daemon-reload
    systemctl start ac50.service || true
    # Safe mirror-only fallback without touching ac50
    if [ -x "$RUN/mpc-ekran-standalone" ]; then
        systemd-run --unit=mpc-ekran-mirror --collect --no-block \
            "$RUN/mpc-ekran-standalone" 7420 || true
    fi
    exit 1
fi

exit 0
