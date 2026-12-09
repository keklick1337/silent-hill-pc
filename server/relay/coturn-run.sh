#!/bin/sh
# coturn with the shared secret the relay agent receives from the master (use-auth-secret: TURN REST credentials).
# Waits for the secret, restarts coturn when it changes, and stops it while the file is empty (a revoked relay).
SECRET_FILE=${SH_RELAY_SECRET_FILE:-/run/shrelay/turn-secret}
CONF=${SH_RELAY_TURN_CONF:-/etc/coturn/turnserver.conf}
TURNSERVER=${SH_RELAY_TURNSERVER:-turnserver}
set -- -c "$CONF" --use-auth-secret --log-file=stdout --simple-log --pidfile=/tmp/turnserver.pid
[ -n "$SH_RELAY_TURN_PORT" ] && set -- "$@" --listening-port="$SH_RELAY_TURN_PORT"
[ -n "$SH_RELAY_EXTERNAL_IP" ] && set -- "$@" --external-ip="$SH_RELAY_EXTERNAL_IP"
for ip in $(echo "$SH_RELAY_LISTEN_IP" | tr ',' ' '); do
    set -- "$@" --listening-ip="$ip"
done
pid=""
current=""
trap '[ -n "$pid" ] && kill "$pid" 2>/dev/null; exit 0' TERM INT
while true; do
    secret=$(cat "$SECRET_FILE" 2>/dev/null || true)
    if [ "$secret" != "$current" ]; then
        [ -n "$pid" ] && kill "$pid" 2>/dev/null && wait "$pid" 2>/dev/null
        pid=""
        current=$secret
        if [ -n "$secret" ]; then
            "$TURNSERVER" "$@" --static-auth-secret="$secret" &
            pid=$!
        else
            echo "coturn-run: no secret yet (the relay is not approved): coturn waits"
        fi
    fi
    if [ -n "$pid" ] && ! kill -0 "$pid" 2>/dev/null; then
        current=""  # coturn stopped: start it again on the next round
        pid=""
    fi
    sleep 5 &
    wait $!
done
