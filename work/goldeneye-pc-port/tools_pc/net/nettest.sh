#!/bin/sh
# nettest.sh <players> [outdir]   env: GE_BIN (binary), PORT, SECS, plus the GE_NET* knobs
# Starts a private pilobby, N game instances (1 host, N-1 join) under xvfb, waits SECS,
# and kills only the processes it started. Logs: $OUT/i<k>/run.log, $OUT/pilobby.log.
set -u
N=${1:-2}; OUT=${2:-/tmp/nettest}; PORT=${PORT:-27011}; SECS=${SECS:-60}
BIN=${GE_BIN:-/home/user/n64/ge-build-net/ge007.x86_64}
LOBBY=${PILOBBY:-/home/user/n64/pilobby}
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$OUT"; mkdir -p "$OUT"
PIDS=""
cleanup() { for p in $PIDS; do kill "$p" 2>/dev/null; done; sleep 1; for p in $PIDS; do kill -9 "$p" 2>/dev/null; done; }
trap cleanup EXIT INT TERM
if [ -z "${NOLOBBY:-}" ]; then
  $LOBBY -p "$PORT" -v > "$OUT/pilobby.log" 2>&1 & PIDS="$PIDS $!"
  sleep 0.5
fi
k=1
while [ $k -le "$N" ]; do
  eval IB=\${GE_BIN_$k:-$BIN}   # per-instance binary (e.g. x86 and arm64 in one match)
  GE_NETPORT=$PORT GE_NETNAME=P$k sh "$HERE/mkinst.sh" "$OUT/i$k" ${W:-320} ${H:-240}
  if [ $k = 1 ]; then M=host; else M=join; fi
  if [ -n "${SHOTAT:-}" ]; then
    # own Xvfb per instance (display :$((SHOTBASE+k))) so the harness can screenshot it
    Xvfb ":$((${SHOTBASE:-120}+k))" -screen 0 ${W:-320}x${H:-240}x24 >/dev/null 2>&1 & PIDS="$PIDS $!"
    sleep 0.5
    ( cd "$OUT/i$k" && DISPLAY=":$((${SHOTBASE:-120}+k))" GE_NETTEST=$M GE_NETPLAYERS=$N GE_NETSLOT=$k \
        timeout "$((SECS+20))" "$BIN" > run.log 2>&1 ) &
  else
    ( cd "$OUT/i$k" && GE_NETTEST=$M GE_NETPLAYERS=$N GE_NETSLOT=$k SHOT_DIR=$OUT/i$k \
        timeout "$((SECS+20))" xvfb-run -a "$IB" > run.log 2>&1 ) &
  fi
  PIDS="$PIDS $!"
  k=$((k+1))
done
if [ -n "${SHOTAT:-}" ]; then
  sleep "$SHOTAT"
  j=1; while [ $j -le "$N" ]; do DISPLAY=":$((${SHOTBASE:-120}+j))" import -window root "$OUT/shot-i$j.png" 2>/dev/null; j=$((j+1)); done
  sleep "$((SECS-SHOTAT))"
else
  sleep "$SECS"
fi
