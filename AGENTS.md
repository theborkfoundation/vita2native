# AGENTS

How to build vita2native and get a binary onto a test bed.

**`ISSUES.md` is the issue tracker — read it before starting work and update it
as you go.** It lists every open defect, performance target and planned feature
with a stable `I-nn` id, a location to start from, and the evidence behind it.
It is git-ignored, so it will not appear in `git status`; it exists in the
working tree. What the emulator supports today is in `README.md`.

## Build

```sh
git submodule update --init --recursive   # once: zig-cross and the vendored libs
tools/debian-sysroot.py    # once: the armhf sysroot
tools/ffmpeg-armhf.py      # once: minimal static armhf FFmpeg for SceAvPlayer
cmake --preset release
cmake --build --preset release
```

The artifact is `build/release/vita2native`. For on-device debugging use
`debug`, which keeps symbols.

Cross builds link the target's SDL2 from `build/sysroot-armhf`, pinned by
`tools/sysroots/armhf.lock`. `tools/debian-sysroot.py --verify` checks the tree
against its lock.

`tools/ffmpeg-armhf.py` unpacks a pinned FFmpeg release into `build/ffmpeg-src`
and cross-builds only the MOV demuxer, H.264/AAC decoders and parsers, and
libswresample into `build/ffmpeg-armhf` (static, LGPL, NEON). `SceAvPlayer`
links those archives; CMake stops with the script name if the prefix is
missing. The script skips an existing build unless `--rebuild` is passed, and
its source tarball is cached in `build/ffmpeg-cache`.

Both targets share one toolchain mechanism: `cmake/toolchains/zig-armhf.cmake`
and `zig-arm64.cmake` include `external/zig-cross/cmake/zig-toolchain.cmake`,
which sets the Zig wrappers and `CMAKE_SYSTEM_*`. Only `ZIG_TARGET`, the sysroot
and the multiarch triplet differ. Note that Zig resolves `-L` relative to
`--sysroot` but `-I` absolutely, so the two files differ on `CMAKE_SYSROOT_LINK`:
the arm64 build clears it because its pkg-config paths are absolute, while the
armhf build keeps it because `cmake/deps.cmake` leaves `PKG_CONFIG_SYSROOT_DIR`
unset and passes sysroot-relative `-L`.

The launcher under `source/launcher` is its own ARM64 project. It cross-builds from
macOS with the `external/zig-cross` submodule and a separate bookworm/arm64
sysroot, leaving the armhf one alone:

```sh
tools/debian-sysroot.py --arch arm64      # once: build/sysroot-arm64
cmake -S source/launcher --preset arm64-cross
cmake --build build/launcher-arm64-cross
```

The artifact is `build/launcher-arm64-cross/launcher`, an aarch64 ELF for
glibc 2.36. The preset links with `-s`: `zig cc` emits DWARF even at `-O3`, and
stripping takes it from ~26 MB to ~6 MB, so a symbolized build needs a separate
directory and an empty `CMAKE_EXE_LINKER_FLAGS`. The `vm` bed runs aarch64
natively; it has no display, so use `SDL_VIDEODRIVER=offscreen` for a load check
and a display-backed bed for GL.

The host utilities are `source/utils`, which builds `v2n-utils` natively (no
cross toolchain). It links the same `source/package` extraction pipeline and the
`source/download` catalog/download core as the launcher:

```sh
cmake -S source/utils --preset macos     # or --preset linux
cmake --build build/utils-macos
```

For an aarch64 Linux target, `--preset arm64-cross` builds the same tool with
the launcher's zig toolchain and the arm64 sysroot; install it where a
non-interactive shell finds it:

```sh
cmake -S source/utils --preset arm64-cross
cmake --build build/utils-arm64-cross
scp build/utils-arm64-cross/v2n-utils opiz3:/tmp/
ssh opiz3 'sudo install -m 0755 /tmp/v2n-utils /usr/local/bin/ && rm /tmp/v2n-utils'
```

The cross build links libcrypto and zlib in and needs only libcurl on the
target, which every Ubuntu bed here has. `v2n-utils search <term>` fetches the
catalog, so it is the cheapest check that an install works.

The artifact is `build/utils-macos/v2n-utils`:

```sh
build/utils-macos/v2n-utils extract --pkg game.pkg --work-bin work.bin --out ~/tests/apps
build/utils-macos/v2n-utils download PCSA00003 --out ~/tests/apps
```

`extract` peels the pkg, PFS and SELF layers. `download` matches a title ID
exactly in the NoPayStation `PSV_GAMES.tsv`, fetches the `.pkg`, verifies the
catalog's SHA-256 when present and installs `<out>/<TITLE_ID>/`; the zRIF in the
catalog is the license, so no `work.bin` is required. Both commands share the
launcher's pipeline, and engine chatter from psvpfstools/libzrif goes to stderr
so `download --json` stays parseable.

## Staging the binary

**Copy it as `vita2native`, into `~/vita2native/` on the test bed:**

```sh
scp build/release/vita2native <host>:~/vita2native/vita2native
```

That directory is the layout the loader and launcher expect:

```
vita2native/            launcher, launcher.toml, games/<ID>/, storage/
```

`launcher.toml` names the paths: `games` (imported titles), `loader` (the
binary below it) and `storage` (the guest filesystem — `ux0/`, `savedata/`,
`system/`, `cache/`, `log.txt`). The loader reads `paths.storage` from it in
the working directory, defaulting to `storage`, so run titles from that
directory; a run started elsewhere creates a fresh `storage/` beside it:

```sh
ssh <host> 'cd ~/vita2native && ./vita2native games/<TITLEID>/eboot.bin'
```

The binary keeps the name `vita2native`. The guest root is `storage/`, not a
directory named after the binary.

A running binary cannot be overwritten (`text file busy` on ARM). Stop it first,
or upload to a temporary name and move:

```sh
scp build/release/vita2native <host>:~/vita2native/vita2native.new
ssh <host> 'pkill -x vita2native; sleep 1; mv ~/vita2native/vita2native.new ~/vita2native/vita2native'
```

Use `pkill -x`, which matches the process name only. `pkill -f vita2native`
also matches the shell running the command and kills your own SSH session.

## Staging a title from Vita3K

For a title in the NoPayStation catalog, `v2n-utils download <TITLE_ID> --out
~/tests/apps` replaces this whole procedure: the catalog supplies the zRIF, so
there is nothing to decrypt out of Vita3K.

Vita3K decrypts a title the first time it runs it and caches the result beside
the installed copy, in its data directory (macOS:
`~/Library/Application Support/Vita3K/Vita3K/`):

```
fs/ux0/app/<TITLEID>/              installed title: encrypted eboot.bin,
                                   sce_module/, sce_sys/ and the assets
cache/decrypted_selfs/<TITLEID>/   decrypted eboot.bin, sce_module/*.suprx,
                                   sce_sys/about/*.suprx
```

A runnable directory needs the assets with the decrypted binary overlaid,
because the loader reads a decrypted ELF and the app directory's copy is still
encrypted:

```sh
V3K="$HOME/Library/Application Support/Vita3K/Vita3K"
ID=<TITLEID>
mkdir -p /tmp/stage-$ID
cp -R  "$V3K/fs/ux0/app/$ID" /tmp/stage-$ID/
cp -f  "$V3K/cache/decrypted_selfs/$ID/eboot.bin" /tmp/stage-$ID/$ID/
cp -Rf "$V3K/cache/decrypted_selfs/$ID/sce_module/." /tmp/stage-$ID/$ID/sce_module/
cp -Rf "$V3K/cache/decrypted_selfs/$ID/sce_sys/."    /tmp/stage-$ID/$ID/sce_sys/
```

Then copy the title into the install directory's `games/`:
`<host>:~/vita2native/games/<TITLEID>/`, so `eboot.bin` sits at
`~/vita2native/games/<TITLEID>/eboot.bin`.

Notes that save time:

- `decrypted_selfs/<ID>` alone is not enough — it is only the executable and its
  modules (6 MB for Shakedown), while the assets are the bulk (125 MB).
- The directory name is the title ID and doubles as the savedata namespace
  (`host_fs_title_id()`), so do not rename it to the game's name.
- `sce_sys/about/right.suprx` comes from the decrypted tree as well; copying the
  whole decrypted `sce_sys` over the app's one covers it.
- If `fs/ux0/app/<ID>` is missing, the title is not installed in that Vita3K
  profile — check the GUI's game list rather than assuming a path.
- A decrypted `eboot.bin` starts with `SCE\0` followed by `0x000000c0` at
  offset 8; `0x00000540` means it is still encrypted and will not load.
- macOS `tar` ships AppleDouble `._*` files. Strip them, or use `rsync -a
  --exclude '._*'`, or `tar --disable-copyfile`.
- The stage dir already contains the title-ID directory, so copying it with a
  trailing slash into `games/<TITLEID>/` doubles the nesting. Move the inner
  directory up afterwards.

## Test beds

### ubuntu (x86_64 Ubuntu 24.04 VM)

An x86_64 Ubuntu 24.04 VM at `ssh ubuntu`, running a `handbeam-session`
sway/virpipe session. It does not have the armhf multiarch runtime installed
system-wide, so a bare `./vita2native` through binfmt fails with
`arm-binfmt-P: Could not open '/lib/ld-linux-armhf.so.3'`. The dedicated
`~/Projects/multi-sysroot` checkout provides the Ubuntu noble armhf sysroot at
`~/Projects/multi-sysroot/build/sysroot-armhf` (populated with `uv run
multi-sysroot populate armhf`), including the armhf loader and libraries. QEMU
user-mode uses it when `QEMU_LD_PREFIX` is set, so background tasks can run the
loader directly:

```sh
scp build/release/vita2native ubuntu:~/vita2native/vita2native
ssh ubuntu '/home/bachnx/.local/bin/handbeam-session run \
  --name=<task> --dir=/home/bachnx/vita2native \
  --env QEMU_LD_PREFIX=/home/bachnx/Projects/multi-sysroot/build/sysroot-armhf \
  --background -- ./vita2native games/<TITLEID>/eboot.bin'
```

- `handbeam-session` is in `~/.local/bin`, not on a non-interactive `PATH`;
  call it by full path. `run --background` starts a transient
  `handbeam-task-<name>.service`; `handbeam-session tasks` lists active tasks.
- `--dir` is required for background tasks: without it the service does not
  inherit the caller's working directory (the loader needs `launcher.toml` in
  its cwd).
- The session injects `WAYLAND_DISPLAY=sway-kiosk`, `GALLIUM_DRIVER=virpipe`
  and `VTEST_SOCKET_NAME=/run/user/1000/virpipe/vtest.sock`, so commands started
  via `handbeam-session run` inherit the Wayland and VirGL environment directly.
  `handbeam-session status` reports the `virpipe` service and socket as enabled.
- Alternatively pass the sysroot explicitly:
  `/usr/bin/qemu-arm-static -L /home/bachnx/Projects/multi-sysroot/build/sysroot-armhf ...`.
  Setting `QEMU_LD_PREFIX` in the environment (or via `handbeam-session run
  --env`) is the same thing without changing the command.

### Orange Pi Zero 3

2 GB Allwinner H618 with Mali-G31 (Panfrost), `ssh opiz3`. Runs
`handbeam-session` (binary in `~/.local/bin`, not on a non-interactive `PATH`),
which manages a sway session on the wlroots **headless** backend with GLES2
(`WAYLAND_DISPLAY=sway-kiosk`, 640x480) and a `handbeam-agent` that streams the
session. The config is `~/.config/handbeam/session.toml`; on this board
`virpipe` is disabled because Panfrost is the real GPU. Check it with
`handbeam-session status` and apply config changes with `handbeam-session up`.

Launch titles as background tasks from the loader's directory; the session
injects the Wayland environment, `--dir` sets the working directory (the loader
needs `launcher.toml` in its cwd), and `--background` runs a transient
`handbeam-task-<name>.service`. `handbeam-session tasks` lists running tasks and
`handbeam-session kill <name>` stops one:

```sh
ssh opiz3 '/home/bachnx/.local/bin/handbeam-session run \
  --name=<task> --dir=/home/bachnx/vita2native \
  --background -- ./vita2native games/<TITLEID>/eboot.bin'
```

- **This is the way to get the GPU headlessly on this board.** Weston 13's
  `vnc-backend` and `rdp-backend` are pixman-only: `--backend=vnc
  --renderer=gl` initialises the GL renderer on Mali and then dies with
  "failed to create compositor backend", so the guest fell back to llvmpipe and
  ran at 9-10 fps. Under sway/GLES2 the guest reports `Mali-G31 (Panfrost)` and
  holds 57-59 fps at 640x480.
- The headless backend has no DRM fd (`Failed to get backend DRM FD`), so
  presentation has an extra compositor capture step instead of a zero-copy
  scanout. A real KMS output — a dummy HDMI plug, or
  `video=HDMI-A-1:640x480@60e` on the kernel cmdline — would make that hop
  zero-copy.
- `handbeam-agent` listens on `[::]:8480` with its PSK file in
  `~/.config/handbeam/psk`; `handbeam-session status` reports agent health.
  Session settings (`[display]`, `[virpipe]`, `[agent]`, `[tasks]`) live in
  `~/.config/handbeam/session.toml`.
- **This board hard-hangs on asset-heavy loads** (SSH banner times out, ping and
  TCP still fine, needs a power cycle). See `ISSUES.md` I-15: handbeam tasks are
  capped at `MemoryMax=1G` via `[tasks] memory_max = "1G"`; run with
  `VITA2NATIVE_DEBUG_FINISH_PER_FRAME=1` and logs on disk rather than tmpfs. Do
  not assume a `dummy`-driver run is cheap — the guest still loads and decodes
  every asset.

### R36S

Rockchip RK3326 (4x Cortex-A35) with Mali-G31 through the vendor blob, 640x480
DSI panel, 1 GB RAM, `ssh r36s`. It now runs **dArkOSen**, an ArkOS fork on
Debian 13 (trixie): aarch64 userland, glibc 2.41, SDL 2.32.4, kernel 4.4.189,
with armhf multiarch installed, so the ARM32 artifact still runs natively. That
is the same glibc and SDL version as the armhf sysroot, so `build/release` is
the binary to copy.

There is **no compositor**: EmulationStation owns the panel through KMS/DRM and
holds DRM master, so stop it before running a title and start it afterwards.
The KMS presenter cannot adopt a CRTC that another DRM master is scanning out
(`KMS: no configured output to adopt`, then `EGL window attach failed` on every
present) and the guest renders to nothing while the fps counter stays healthy.

```sh
ssh r36s 'sudo systemctl stop emulationstation'
ssh r36s 'cd ~/vita2native && ./vita2native games/<TITLEID>/eboot.bin'
ssh r36s 'sudo systemctl start emulationstation'
```

SDL picks `kmsdrm` itself; `SDL_VIDEODRIVER` is not needed. A Shakedown: Hawaii
(PCSE01125) run reports `GPU: GLES 3.2 ... (Mali-G31, EGL 1.4)` and holds 30 fps
at 640x480.

- **The vendor blob is GBM-only.** It exposes `EGL_KHR_platform_gbm` and no
  surfaceless platform, so `eglGetDisplay(EGL_DEFAULT_DISPLAY)` returns
  `EGL_NO_DISPLAY` and EGL only initialises on a real `gbm_device`
  (`eglGetPlatformDisplayEXT(EGL_PLATFORM_GBM_KHR, gbm, NULL)`). That is what
  SDL's KMSDRM window reports, so presentation works; a probe written without
  one fails with the misleading `0x3000` (`EGL_SUCCESS`).
- `/dev/mali0` is the vendor kernel driver, built in (no `mali` module), so
  nothing appears in `lsmod`. Panfrost is not in use on this bed. Mesa 25.0.7
  is installed but `libEGL.so.1` and `libGLESv2.so.2` are symlinks to
  `libmali-bifrost-g31-rxp0-gbm.so`, for both armhf and aarch64.
- **This is now the direct KMS/DRM bed**, not a Wayland one: no sway, no
  Wayland screencast agent, no X11, and `apt` lists are empty until `apt update`.
  The panel is scanned out directly, which is what the KMS presenter is for.
- `/dev/uinput` is `0600 root:root` until EmulationStation's launcher runs
  `chmod 666` on it, so `tests/uinput_pad` needs `sudo`.
- The image identifies itself as `RG351MP rotated` in `~/.config/.DEVICE` and
  ships matching `~/device_info_*` files. The hardware under it is R36S-V21
  (`/proc/cpuinfo`); do not trust the profile name for the panel or the board.
- Root is an 11 GB btrfs volume with ~3.6 GB free; `/roms` is a separate 48 GB
  exFAT partition. `/roms/ports` is the EmulationStation ports directory.
- Deploy as described under *Staging the binary*; the layout there
  (`~/vita2native/games/<ID>/`) is what this bed uses. `launcher.toml` is
  optional and the defaults (`games`, `vita2native`, `storage`) match it.
- `v2n-utils` in `build/utils-arm64-cross` runs here and can download titles
  straight onto the bed (`/tmp/v2n-utils search shakedown` works).

Two host defects blocked this bed and are fixed here. `main()` forced
`g_headless` whenever `DISPLAY` and `WAYLAND_DISPLAY` were unset, which is
exactly KMS/DRM, so the GL layer asked EGL for a surfaceless display and the
vendor blob has none; a readable `/dev/dri/card0` now counts as a display.
And `video_try_gl_window()` compared SDL's driver name with lowercase
`"kmsdrm"`, but SDL reports `"KMSDRM"`, so the window was never handed to EGL
(`strcasecmp` now). Either bug alone leaves the guest rendering offscreen.

## Rendering traps

- **A black panel with a healthy fps counter means every draw is being dropped.**
  Set `VITA2NATIVE_DEBUG_GL_CHECK=1`: `GL error 0x506` is
  `GL_INVALID_FRAMEBUFFER_OPERATION`, and GL silently discards the draw.
  `gxm_gl_check()` names the cause:

  ```
  SceGxm: GL error 0x506 at draw (fbo 1 status 0x8cd7)
  ```

  `0x8cd5` is `GL_FRAMEBUFFER_COMPLETE`; `0x8cd7` is
  `GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT`.

- **A framebuffer's attachment list may not follow its name across threads** on
  some vendor GLES blobs. A title creating its render target on one thread and
  drawing from another sees the same framebuffer with *no attachments* and every
  draw rejected, while still presenting at full rate. Shakedown: Hawaii did this
  (created on `<main>`, drew from `thread_render`): 4964 rejected draws, black
  panel, 60 fps. `sceGxmBeginScene` re-attaches colour/depth when the drawing
  thread changes (`SceGxmRenderTarget.attached_thread`).
  Angry Birds Trilogy never hits it — "works on title X" proves nothing here.

- **The `.dsm` shader dump is guest GXP disassembly, not what reaches GL.**
  `VITA2NATIVE_DEBUG_DUMP_SHADERS=<dir>` writes `.dsm` plus the translated
  `.vert`/`.frag`. Read the GLSL when a draw is black or wrong-coloured. It only
  writes on a cache *miss*, so clear `vita2native/cache/shaders` first.

- **Validate a diagnostic knob before trusting a negative result.** Three that
  silently did nothing: `VITA2NATIVE_GFX_NO_FB_FETCH` (the cache is read before the
  flag, so clear it), `VITA2NATIVE_DEBUG_FORCE_COLOR` (needs a `_Color` uniform) and
  `VITA2NATIVE_DEBUG_TEXCOLOR` (needs `fragTex_tex` and `v_TexCoord0`).
  `VITA2NATIVE_DEBUG_PROGRAM_COLORS` does work generally — use it to prove
  fragment output reaches the framebuffer at all.
