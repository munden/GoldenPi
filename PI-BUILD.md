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
ES 2.0 context on llvmpipe also set `MESA_GLES_VERSION_OVERRIDE=2.0`. The port
supports that: it detects a strict ES 2.0 context (`gl_es2`), generates GLSL ES
1.00 shaders, limits attributes / varyings to the ES 2.0 minimums; it has no
framebuffer-effect path (draws straight to the default framebuffer). Other contexts use
`#version 300 es` (ES 3) or the desktop GLSL versions.

## Render size (low-resolution render + scale-up)

Environment, set by the pi-games menu (`PG_*` wins, `GE_*` is the fallback):

| `PG_RENDER_RES` | Behaviour |
|---|---|
| unset / `0` | draw straight to the screen at its own size (no off-screen target is created) |
| `240`, `360`, `480`, `540`, `720`, any 64..4096 | that many lines, width = lines x screen aspect (even; 426x240 on 1280x720), scaled to fill the screen. Lines >= the screen height: native, off-screen step skipped |
| `320x240`, `640x480`, any `WxH` | exactly that size; the game frames the scene for that shape; scaled up as far as it fits, centred, screen cleared to black first. Same size as the screen: native |

`PG_RENDER_FILTER=nearest` gives hard pixels, anything else bilinear.

How it works (`gfx_pc.cpp` decides, `gfx_opengl.cpp` draws):

- `gfx_start_frame` computes the render size from the real screen size every frame (window resizes work) and, while it is
  on, makes it `gfx_current_window_dimensions` / `gfx_current_dimensions`, so the aspect, viewport and scissor maths, the
  HUD scaling and the 4:3 letterboxing all work in render pixels. The real size is `gfx_get_screen_dimensions()`.
- The target is an RGBA texture (unsized format, `CLAMP_TO_EDGE`, no mipmaps: core ES 2.0, NPOT ok) plus a depth
  renderbuffer: 24-bit with `GL_OES_depth24` (always on desktop GL / ES 3), otherwise 16-bit; the log says which
  (`GL: render target 426x240 RGBA texture + 24-bit depth renderbuffer (GL_OES_depth24)`).
- `gfx_run` calls `begin_scene` (bind the target) after `start_frame` and `end_scene` after the last draw. `end_scene`
  first serves a pending web-remote picture (below), then draws one full-screen triangle with a tiny shader
  (GLSL ES 1.00 on ES 2.0; also 1.20 / 1.30 / 3.00 es / 1.50 core, so it can be compared on GL 3). It saves and restores
  program, texture unit 0 binding and active unit, vertex arrays (no VAO on ES 2.0: the scene's attribute arrays are
  re-enabled and re-pointed), viewport, and scissor / depth-test / blend / cull enables, so the renderer's redundant-state
  filter stays valid. MSAA is forced to 1 while a render size is in use.
- Frame dumps (`GE_PCDUMP`, F12 screenshot) capture the final screen by default; `GE_PCDUMP_SRC=render` dumps the
  low-resolution target (before scale-up) instead. Xvfb `SHOT=` always shows the final screen.
- Web-remote picture (`s W`): once per frame, before scale-up, if `pgRemoteTakeFrameRequest()` returns a width, the
  render target (or the back buffer when native) is read with `glReadPixels(RGBA, UNSIGNED_BYTE)` into a reused buffer and
  handed to `pgRemoteWriteFrameBMP(pixels, w, h, 4, flip_y=1, out_w)`. Both are `weak` symbols declared in
  `gfx_opengl.cpp`: without `port/src/pigames.c` linked in, nothing is read.

Try it under qemu (true ES 2.0 context, 16:9 screen):

```sh
GEOM=1280x720x24 GL_VERSION=2.0es MESA_GLES_VERSION_OVERRIDE=2.0 PG_RENDER_RES=240 \
  PG_RENDER_FILTER=nearest tools_pi/run-qemu.sh --debug-gl -level_33   # window size: [Window] Width/Height in data/ge007.ini
```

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
