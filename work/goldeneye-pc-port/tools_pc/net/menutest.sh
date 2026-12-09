#!/bin/sh
# menutest.sh <players> <outdir>   drive the in-game lobby screens with scripted pads.
# env: GE_BIN GE_RUN PORT W H SHOTS="t1 t2 .." (seconds after start)  SECS (total)
#      SCRIPT1..SCRIPTn (GE_INPUTSCRIPT per instance)  GE_NETMENU=1 jumps to the lobby screens
# Private pilobby + one Xvfb per instance; screenshots $OUT/shot-i<k>-<t>.png. Kills only its own PIDs.
set -u
N=${1:-2}; OUT=${2:-/tmp/menutest}; PORT=${PORT:-27031}; SECS=${SECS:-60}; BASE=${DISPBASE:-140}
BIN=${GE_BIN:-/home/user/n64/ge-build-dbg/ge007.x86_64}
LOBBY=${PILOBBY:-/home/user/n64/pilobby}
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$OUT"; mkdir -p "$OUT"
PIDS=""
cleanup() { for p in $PIDS; do kill "$p" 2>/dev/null; done; sleep 1; for p in $PIDS; do kill -9 "$p" 2>/dev/null; done; }
trap cleanup EXIT INT TERM
$LOBBY -p "$PORT" -v > "$OUT/pilobby.log" 2>&1 & PIDS="$PIDS $!"
sleep 0.5
k=1
while [ $k -le "$N" ]; do
  GE_NETPORT=$PORT GE_NETNAME=${NAMEPFX:-}P$k sh "$HERE/mkinst.sh" "$OUT/i$k" ${W:-440} ${H:-330}
  Xvfb ":$((BASE+k))" -screen 0 ${W:-440}x${H:-330}x24 >/dev/null 2>&1 & PIDS="$PIDS $!"
  sleep 0.5
  eval S=\${SCRIPT$k:-}
  eval X=\${EXTRA$k:-}
  ( cd "$OUT/i$k" && env $X DISPLAY=":$((BASE+k))" GE_NETMENU=${GE_NETMENU:-1} GE_INPUTSCRIPT="$S" \
      timeout "$((SECS+20))" "$BIN" > run.log 2>&1 ) & PIDS="$PIDS $!"
  eval GP$k=$!
  k=$((k+1))
done
T0=$(date +%s)
# KILLAT="<instance>:<seconds>" simulates a player dropping (kills only that instance's own process)
if [ -n "${KILLAT:-}" ]; then
  ( ki=${KILLAT%%:*}; kt=${KILLAT##*:}; sleep "$kt"; eval kp=\$GP$ki; pkill -TERM -P "$kp" 2>/dev/null; kill -TERM "$kp" 2>/dev/null ) &
  PIDS="$PIDS $!"
fi
for t in ${SHOTS:-}; do
  while [ $(( $(date +%s) - T0 )) -lt "$t" ]; do sleep 1; done
  j=1; while [ $j -le "$N" ]; do DISPLAY=":$((BASE+j))" import -window root "$OUT/shot-i$j-$t.png" 2>/dev/null; j=$((j+1)); done
done
while [ $(( $(date +%s) - T0 )) -lt "$SECS" ]; do sleep 1; done
