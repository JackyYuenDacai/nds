# T113-S4 portrait Linux port

This build uses the bundled ARMHF DraStic core, the NDS SDL2 fork, native ALSA
and hardware or software scaling to a Linux framebuffer. The board must already
drive the panel in portrait orientation. The port does not initialize the OLED
controller, set DSI timings or change the video mode.

## First run

Extract into a new directory on a writable, executable filesystem. Preserve
existing backup, savestates, config and hack/hack.cfg files when upgrading.
Use a short install path without spaces. Stop any other program drawing on
the same framebuffer before testing.

```sh
tar -xzf nds-t113-armhf.tar.gz
cd drastic
./launch.sh --panel-test
./launch.sh --check
./launch.sh /path/to/game.nds
```

The standalone panel test draws a warm upper screen and a blue lower screen
with a white border and circle on each for five seconds, then clears the
visible framebuffer. It does not start DraStic. On 1080 × 1240 the circles
should look round. Expect about 823 × 617 per screen with a six-pixel gap
using the Display Engine, or 824 × 618 with a four-pixel gap in software. The test exercises a 32-bit
upper screen and a 16-bit RGB565 lower screen. The menu uses a centered
1080 × 810 canvas.

## Sound on T113Boy

On a T113Boy with the audiocodec card and Soft Volume Master, the launcher
uses a private ALSA profile for playback. The core requests stereo at
44.1 kHz with 8,192 frames and a 2,048-frame period. The handheld’s
48 kHz mixer previously offered only 3,763 frames at the game rate.
The private profile retains the volume control and uses the codec
exclusively while the game runs. An existing ALSA_CONFIG_PATH takes
precedence. For shared playback or if the device is busy, run
`NDS_AUDIO=system ./launch.sh /path/to/game.nds`.

## Hardware scaling

On T113Boy the port uses the Allwinner Display Engine with two RGB565
framebuffer pages. Keep `NDS_G2D=0`. The Display Engine requires no DMA-BUF
export, which can break the framebuffer on this Linux 5.4 kernel.

N05 places two native 256 × 192 screens in a centered 336 × 386 crop.
N03 centers one screen in 256 × 294. Touch follows the active crop and
screen swap. In N05, `NDS_SCALE=fill` requests a stretched 256 × 384 crop.
The panel stays at 1080 × 1240. The display worker releases the emulator
buffers before panning at vblank and verifies the first crop of each layout
in sysfs. Look for `NDS DE:` in stderr. Menus, overlays, high-resolution
rendering and unsupported displays use software scaling. Set `NDS_DE=0`
to disable this path. Test with `./launch.sh --panel-test` first.

On boards with a compatible framebuffer export, `NDS_G2D=auto` targets the [T113 Linux 5.4 enhanced bitblt API](https://github.com/MYIR-ALLWINNER/myir-t1-kernel/blob/develop-yt113x-L5.4.61/include/linux/g2d_driver.h).
It requires /dev/g2d with mixer support, [fbdev DMA-BUF export](https://github.com/MYIR-ALLWINNER/myir-t1-kernel/blob/develop-yt113x-L5.4.61/drivers/video/fbdev/sunxi/disp2/disp/dev_fb.c),
and a contiguous DMA heap (linux,cma or reserved) or a Linux 5.4 ION DMA
heap. ION system memory is used only when the G2D IOMMU group is visible
in sysfs or you explicitly set NDS_G2D_IOMMU=1 on a board known to have
G2D IOMMU translation. Leave this override unset when unsure.

On a compatible board run `NDS_G2D=auto ./launch.sh --panel-test`. Look for **T113 G2D scaling
active (DMA-BUF)** after the startup color and scaling probe. If the probe
or a later hardware blit fails, the program logs the reason and switches
to software. Check both screens and the log. To force the CPU path, use
`NDS_DE=0 NDS_G2D=0 ./launch.sh --panel-test` or prefix the normal game command the
same way. For an A/B comparison use the performance build with the same game
scene, settings and N05 layout, changing only the scaler under test.

The CPU copies each changed screen into one reusable DMA buffer.
G2D scales and writes directly to the exported framebuffer, handling format
changes there. Menus, overlays and unscaled images use the CPU. The software
path keeps 565 pixels packed and retains nearest-neighbor sampling. G2D
filtering may look different from the software path.

## Performance settings

Fresh T113 installs enable DraStic's threaded 3D renderer so it can run on
the second core. Native 3D resolution, sound and automatic frameskip remain
enabled. On an existing installation, set `threaded_3d = 1` in
`config/drastic.cfg` with the emulator closed. To compare or troubleshoot
rendering glitches, set it back to `0` and restart. Check for per-game
overrides when comparing. Threading can add overhead in some games.

In N05 and N03 the display worker compares each packed native screen with
its previous source pixels. The Display Engine tracks modified rows for
each page so alternating pages stay current. Unchanged frames skip panning.
The other paths skip copies and blits for identical screens. The software scaler redraws only changed groups of eight
source rows. If every group changes on four consecutive comparisons, that
screen bypasses comparisons and snapshot copies for the next 16 updates.
The two snapshots use up to 384 KiB. Menus, overlays, layout
changes and G2D errors invalidate the snapshots. The video thread waits for
work and the keypad thread waits for evdev events.

For games with constant motion on both screens, compare the default with
`NDS_REUSE=0 ./launch.sh /roms/game.nds` to measure the cost of comparisons
and snapshot copies. This switch is independent of `NDS_G2D`. Keep other
framebuffer writers disabled when using screen reuse.

## System requirements

The loader check lists dependencies and checks device permissions. It does
not verify sound playback, input events or emulator performance. The image
needs 32-bit ARM hard-float glibc with /lib/ld-linux-armhf.so.3, libgcc_s,
libstdc++, zlib, libasound, libfreetype, libbz2 and libpng16. Configure a
working ALSA default PCM for stereo playback. The package includes json-c,
SDL2_image and SDL2_ttf from this repository. No ROMs are included.

## Display and controls

The launcher defaults to NDS_FB=/dev/fb0 and NDS_SCALE=fit. It detects a
PMHID keypad or keyboard and the T113Boy touch_sub_dev touchscreen.
It falls back to /dev/input/event0 for the keypad. Explicit paths take precedence.
Use a packed true-color framebuffer with RGB565, BGR565, XRGB8888 or XBGR8888.
The scaler reads the visible resolution, offsets and line length from fbdev.
The optional NDS_SCALE=fill stretches the stacked screens to 1080 × 620 each.
The default N05 layout preserves the original aspect ratio. N03 shows the
second display alone. Use Menu + A to alternate and R2 to swap screens.

Use /proc/bus/input/devices or evtest to find the keypad and optional touch
device. For example, if your keypad is event2 and your touchscreen is event4,

```sh
NDS_INPUT=/dev/input/event2 NDS_TOUCH=/dev/input/event4 ./launch.sh /roms/game.nds
```

The optional touchscreen expects portrait-oriented ABS_X/Y with BTN_TOUCH
or a type-B multitouch device using slot zero. It maps gameplay in N05 and
N03 only, following screen swap and ignoring margins. Set `NDS_TOUCH=""`
for keypad-only play. The keyboard defaults use Linux EV_KEY codes.

| Function | Key |
| --- | --- |
| D-pad | Arrows |
| A, B, X, Y | Space, left Ctrl, left Shift, left Alt |
| L1, R1 | E, T |
| L2, R2 | Tab, Backspace |
| Start, Select, Menu | Enter, right Ctrl, Esc |
| Toggle stylus mode (keypad-only) | L2, then arrows to move and A to press |
| Settings | Menu + Start |
| Cycle layout | Menu + Left or Right |
| Save, load | Menu + L2, Menu + R2 |
| Exit | Menu + L1 |

Adapt the T113 key definitions in sdl2/src/video/nds/nds_event.h for a
different GPIO keypad.

With a working touchscreen only the panel controls the stylus. L2 alone
cannot redirect the D-pad or A button to the touchscreen. Menu + L2
still saves. If the panel is unavailable, L2 toggles the button stylus.

One Linux gamepad can connect or reconnect during play. The D-pad and
left stick both move. On a DualShock 4, Cross, Circle, Triangle and Square
map to A, B, X and Y. Options is Start, Share is Select and PS is Menu.
L1, R1, L2 and R2 correspond to the shoulder controls above.
The gamepad test in `make -f Makefile.t113 test` requires Linux input headers.

This port uses single-buffer updates. Tearing is possible.
Shaders, mask effects, rotated book layouts,
CPU hotplug and overlay transparency are not implemented on this target.

## Rebuild

From the project root on Linux with Python 3.9+, an arm-linux-gnueabihf GCC
toolchain, binutils and target json-c headers, run the following commands.

```sh
make -f Makefile.t113 test
make -f Makefile.t113
```

Set CROSS to your toolchain prefix and JSON_INCLUDE to the directory containing
json-c/json.h if needed. Alternatively, set ZIG to the Zig 0.13.0 executable
and run python t113/build.py. This cross-build also works on Windows with
ARM Linux json-c headers. The output is build/t113/nds-t113-armhf.tar.gz.
It uses temporary staging and never cleans a deployed emulator.
The hook addresses require the exact elf/drastic_armhf file pinned by the build.

## Performance diagnostics

Run `make -f Makefile.t113 bench` for a host RAM scaling benchmark. Compare
`reuse=0` and `reuse=1` for the same number of changing screens (`moving`).
Both sizes use the same software scaler. This does not time the original Mini
graphics accelerator, Linux framebuffer memory, game emulation or scanout.

Build the separate diagnostic archive with `make -f Makefile.t113 perf`
or `python t113/build.py --perf`. Extract nds-t113-perf-armhf.tar.gz in
its own directory, then run a game with normal speed and sound enabled.

```sh
cd drastic
./launch.sh /roms/game.nds 2>perf.log
grep t113-perf perf.log
```

Compare the same scene for at least 60 seconds after warm-up. Use the same
game settings and CPU clock. Avoid menus, state loads and fast-forward.
Every five seconds the diagnostic build reports emulated DS frames/s,
submitted screen updates/s after DraStic frameskip, completed video passes/s,
updates missed because the display worker was busy, mean video processing
time per pass in ms (excluding the Display Engine pan), total process CPU (100% equals one core) and unchanged
individual screens skipped per second (`reused`, up to two per N05 pass).
The video counter includes passes where both screens were unchanged.
These are software completions, not measured OLED refreshes. The first
30 screen updates are excluded. A pause over one second or a discontinuity
in the emulated frame counter restarts sampling.

At normal speed, expect about 60 emulated frames/s. If submissions fall
below that rate, DraStic can be skipping frames. If busy counts grow,
the display worker is falling behind. Compare N05 and N03 (Menu + A) to
check how the display workload affects the same game. The regular package
does not compile in these counters.
