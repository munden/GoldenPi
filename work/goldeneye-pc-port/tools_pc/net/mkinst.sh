#!/bin/sh
# mkinst.sh <instance-dir> [width height]
# Make a private run folder for one game instance: data/ holds symlinks to the
# (shared, read-only) ROM + sidecars of $GE_RUN (default /home/user/n64/ge-run)
# and its OWN ge007.ini / ge007.eep, so several instances can run side by side
# (the game writes its config and save into data/).
set -eu
dir=$1; w=${2:-320}; h=${3:-240}
run=${GE_RUN:-/home/user/n64/ge-run}
mkdir -p "$dir/data"
for f in "$run"/data/ge007.*.z64 "$run"/data/pccg-* "$run"/data/pcmodels-*; do
  [ -e "$f" ] && ln -sfn "$f" "$dir/data/$(basename "$f")"
done
rm -f "$dir/data/ge007.eep"
cat > "$dir/data/ge007.ini" <<INI
[Audio]
Mute = 1
[Video]
VSync = 0
MSAA = 1
Anisotropy = 1
FramebufferEffects = 0
MipmapFilter = 0
TextureFilter = 0
Fullscreen = 0
[Window]
Width = $w
Height = $h
INI
cat >> "$dir/data/ge007.ini" <<INI
[Net]
Server = ${GE_NETSERVER:-127.0.0.1}
Port = ${GE_NETPORT:-27007}
Name = ${GE_NETNAME:-$(basename "$dir" | tr a-z A-Z)}
INI
