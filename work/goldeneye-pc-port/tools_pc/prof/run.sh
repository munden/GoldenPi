#!/bin/sh
# run.sh <outdir> <bin> <args...>  env: DISP W H FRAMES AUDIO(1=on) PRE(wrapper e.g. valgrind...) GE_RUN
OUT=$1; BIN=$2; shift 2
D=${DISP:-:78}; DETERM=${DETERM-1}; DETERMENV=; [ -n "$DETERM" ] && DETERMENV=GE_DETERM=1
rm -rf "$OUT"; mkdir -p "$OUT/data"
run=${GE_RUN:-/home/user/n64/ge-mp}
for f in "$run"/data/ge007.*.z64 "$run"/data/pccg-* "$run"/data/pcmodels-*; do
  [ -e "$f" ] && ln -sfn "$f" "$OUT/data/$(basename "$f")"
done
cat > "$OUT/data/ge007.ini" <<INI
[Audio]
Mute = $([ "${AUDIO:-0}" = 1 ] && echo 0 || echo 1)
[Video]
VSync = 0
MSAA = 1
Anisotropy = 1
FramebufferEffects = 0
MipmapFilter = 0
TextureFilter = 0
Fullscreen = 0
[Window]
Width = ${W:-640}
Height = ${H:-480}
INI
Xvfb "$D" -screen 0 ${W:-640}x${H:-480}x24 >/dev/null 2>&1 & XP=$!
sleep 1
cd "$OUT"
env DISPLAY=$D SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe LP_NUM_THREADS=${LPT:-2} \
 $DETERMENV GE_RSEED=${RSEED:-1234} GE_QUITFRAME=${FRAMES:-600} GE_GLCOUNT=${GLC:-60} GE_D250=1 \
 timeout ${TMO:-300} $PRE "$BIN" --gl-version 2.0es "$@" > run.log 2>&1
echo "exit=$?" >> run.log
kill $XP 2>/dev/null; sleep 0.5; kill -9 $XP 2>/dev/null
