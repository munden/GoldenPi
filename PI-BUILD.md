# Raspberry Pi Zero 2 W cross-build (AArch64, SDL2, OpenGL ES)

Target: Cortex-A53, Raspberry Pi OS Trixie 64-bit (glibc 2.41), SDL2
(`libSDL2-2.0.so.0`), GLES via `libGLESv2.so.2`. Host: Ubuntu 24.04 x86_64.

## Host packages

```sh
sudo dpkg --add-architecture arm64
# restrict the stock sources to amd64 (add "Architectures: amd64" to each
# stanza of /etc/apt/sources.list.d/ubuntu.sources) and add arm64 ports:
sudo tee /etc/apt/sources.list.d/ubuntu-arm64.sources <<'EOT'
Types: deb
URIs: http://ports.ubuntu.com/ubuntu-ports
Suites: noble noble-updates noble-backports noble-security
Components: main universe restricted multiverse
Architectures: arm64
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
EOT
sudo apt-get update
# build
sudo apt-get install -y cmake make ccache pkg-config file python3 \
  gcc-aarch64-linux-gnu g++-aarch64-linux-gnu binutils-aarch64-linux-gnu \
  libc6-dev-arm64-cross libsdl2-dev:arm64 libgles-dev:arm64 libegl-dev:arm64 \
  zlib1g-dev:arm64
# run under emulation (qemu-user + Xvfb + Mesa llvmpipe, arm64 libs)
sudo apt-get install -y qemu-user-static xvfb imagemagick \
  libgl1-mesa-dri:arm64 libgles2:arm64 libegl1:arm64 libglx-mesa0:arm64 libgbm1:arm64
```

(`libsdl2-dev:arm64` is installable directly on noble; the CI workflow's
`dpkg-deb -x` workaround is not needed.)

## Build

```sh
./build-pi.sh                         # -> build/pi-arm64/ge007.aarch64
BUILD_DIR=/path ./build-pi.sh         # other build dir
BUILD_TYPE=RelWithDebInfo ./build-pi.sh
```

Flags: `-DUSE_GLES=1 -mcpu=cortex-a53 -O2` (Release; no `-DNDEBUG`, no
`-march=native`). The project adds `-fno-omit-frame-pointer` itself.

## Runtime data

The game reads `data/` relative to CWD (else next to the exe):

```
<rundir>/data/ge007.ntsc-final.z64            your ROM (sha1 abe01e4a...)
<rundir>/data/pcmodels-ntsc-final/pcmodels.bin (+manifest.csv)
<rundir>/data/pccg-ntsc-final/pccg.bin        (+manifest.csv)
```

Generate the sidecars from the ROM (stdlib-only Python, ~2 s). Copy the tool
out of the repo first: it stages the ROM next to itself.

```sh
cp -r bundle/prepare-assets /somewhere/ && cd /somewhere/prepare-assets
python3 -I prepare-assets.py --rom /path/to/rom.z64 --out <rundir>
cp /path/to/rom.z64 <rundir>/data/ge007.ntsc-final.z64
```

Never commit the ROM or generated `.bin` files.

## Run under qemu

```sh
BUILD_DIR=... DATA_DIR=<rundir> TIMEOUT=120 SHOT=/tmp/x.png SHOT_DELAY="40 90" \
  tools_pi/run-qemu.sh [game args]
```

See the header of `tools_pi/run-qemu.sh` for all variables. Without
binfmt_misc the script calls `qemu-aarch64-static` directly; the arm64 loader
and libs are found through the multiarch `/lib/ld-linux-aarch64.so.1`.

### GL version selection

`--gl-version "<maj>.<min>[es|core]"` (command line only, no env var / ini).
Wrapper: `GL_VERSION=2.0es tools_pi/run-qemu.sh`. Without it the port tries
3.0 compat, 4.1 core, 3.2 core, 3.0 ES, 2.1 compat in that order. `--debug-gl`
logs GL_VERSION / GLSL version.

Note: Mesa gives an ES **3.2** context for a "2.0es" request. To get a real
ES 2.0 context on llvmpipe also set `MESA_GLES_VERSION_OVERRIDE=2.0`. Today the
port then aborts: `Could not load OpenGL 2.1` (gfx_opengl.cpp), and it hardcodes
`#version 300 es` shaders for any ES context.

## pi-games menu integration

`port/src/pigames.c` (always on): leave the game with exit code 0 by holding
both top touch corners (outer 12% x top 20%) for 2 s, Start+Back on any
controller for 2 s, or `q` from the web remote. With `PG_REMOTE=1` it also
serves the web-remote pipe `/dev/shm/pg-remote-<uid>/in` and writes `info`
(`goldeneye`); `info` and `frame.bmp` are removed at exit. The renderer
supplies the picture: poll `pgRemoteTakeFrameRequest()` on the render thread
and answer with `pgRemoteWriteFrameBMP()` (see `port/include/pigames.h`).
Controllers: every pad is opened (hot-plug, ~1 s rescan, generic mapping for
unmapped joysticks, touch/sensor devices ignored); in solo play and the front
end pads 1-3 are merged into player 1.
