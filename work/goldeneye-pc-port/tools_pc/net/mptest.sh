#!/bin/sh
# mptest.sh <players 2..4> <mp-stage-index> <outdir> [secs]   env: GE_BIN, GE_RUN, GE_MPLEN, GE_MPSCEN, GE_MPWPN, DISP
# Offline split-screen with scripted pads (GE_MPTEST) under a private Xvfb. Takes a screenshot
# every SHOTEVERY seconds into $OUT/shot-NN.png. Kills only what it started.
set -u
P=${1:-2}; ST=${2:-1}; OUT=${3:-/tmp/mptest}; SECS=${4:-60}; D=${DISP:-:77}
BIN=${GE_BIN:-/home/user/n64/ge-build-dbg/ge007.x86_64}
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$OUT"; mkdir -p "$OUT"
GE_RUN=${GE_RUN:-/home/user/n64/ge-mp} sh "$HERE/mkinst.sh" "$OUT" ${W:-640} ${H:-480}
Xvfb "$D" -screen 0 ${W:-640}x${H:-480}x24 >/dev/null 2>&1 & XP=$!
sleep 1
( cd "$OUT" && DISPLAY=$D GE_MPTEST=$P GE_MPSTAGE=$ST timeout "$((SECS+10))" "$BIN" > run.log 2>&1 ) & GP=$!
trap 'kill $GP $XP 2>/dev/null; sleep 1; kill -9 $GP $XP 2>/dev/null' EXIT INT TERM
t=0; n=0
while [ $t -lt "$SECS" ]; do
  sleep "${SHOTEVERY:-10}"; t=$((t+${SHOTEVERY:-10})); n=$((n+1))
  DISPLAY=$D import -window root "$OUT/shot-$(printf %02d $n).png" 2>/dev/null
  kill -0 $GP 2>/dev/null || break
done
