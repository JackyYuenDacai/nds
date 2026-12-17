"""Build the T113 Linux armhf distribution from the repository root."""
import os
import hashlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

os.chdir(Path(__file__).resolve().parents[1])
if sys.argv[1:] not in ([], ["--perf"]):
    raise SystemExit("usage: python t113/build.py [--perf]")
profile = "--perf" in sys.argv
if hashlib.sha256(Path("elf/drastic_armhf").read_bytes()).hexdigest() != (
        "caecd505c79ebb56701906e64bc9f487d9fcb03c06cb8b113a9165e2ca7c016d"):
    raise SystemExit("The hook table requires the original ARMHF executable.")
out = Path("build/t113")
out.mkdir(parents=True, exist_ok=True)
staging = tempfile.TemporaryDirectory(dir=out)
stage = Path(staging.name) / "drastic"
lib = stage / "hack/lib"
bios = stage / "system"
headers = out / "include"
for directory in (lib, bios, headers, stage / "config"):
    directory.mkdir(parents=True, exist_ok=True)

# Keep generated files independent of other targets' autotools builds.
for path in Path("sdl2/include").glob("*.h"):
    if path.name not in ("SDL_config.h", "SDL_revision.h"):
        shutil.copyfile(path, headers / path.name)
shutil.copyfile("t113/SDL_config.h", headers / "SDL_config.h")
(headers / "SDL_revision.h").write_text('#define SDL_REVISION "nds-t113"\n')

zig = os.getenv("ZIG")
cross = os.getenv("CROSS", "arm-linux-gnueabihf-")
cc = [cross + "gcc"]
if zig:
    cc = [zig, "cc", "-target", "arm-linux-gnueabihf.2.17", "-mcpu=cortex_a7"]
flags = ["-O2", "-g0", "-fPIC", "-marm", "-mfpu=neon-vfpv4", "-mfloat-abi=hard",
         "-DT113", "-DNDS_VIDEO", "-Icommon", "-Idetour", "-It113",
         "-I" + str(headers), "-Iinc/sdl2"]
if not zig:
    flags += ["-mcpu=cortex-a7"]
if profile:
    flags += ["-DT113_PERF"]
if os.getenv("JSON_INCLUDE"):
    flags += ["-I" + os.environ["JSON_INCLUDE"]]

def run(*args):
    print("Building", args[args.index("-o") + 1], flush=True)
    subprocess.run(args, check=True)

def shared(name, sources, libraries):
    run(*cc, *flags, "-shared", "-Wl,-soname," + name, "-Wl,--no-undefined",
        "-o", lib / name, *sources, *libraries, "-lm", "-ldl", "-lpthread", "-lrt")

# These three ARMHF user-space dependencies are already bundled with the repo.
for name in ("libjson-c.so.5", "libSDL2_image-2.0.so.0", "libSDL2_ttf-2.0.so.0"):
    shutil.copyfile(Path("assets/mini/hack/lib") / name, lib / name)

display_sources = ["t113/display.c", "t113/g2d.c"]
run(*cc, *flags, "-o", stage / "panel-test", "t113/panel_test.c", *display_sources)
shared("libcommon.so", ["common/common.c"], [lib / "libjson-c.so.5"])
shared("libdtr.so", ["detour/hook.c", "detour/hook.S", "detour/pfc.c"], [lib / "libcommon.so"])
dirs = """. atomic audio audio/dummy cpuinfo dynapi events file filesystem/unix
haptic haptic/dummy hidapi joystick joystick/dummy libm loadso/dlopen locale
locale/dummy misc misc/dummy power render render/nds render/software sensor
sensor/dummy stdlib thread thread/pthread timer timer/unix video video/nds video/yuv2rgb"""
sources = [file for d in dirs.split() for file in sorted((Path("sdl2/src") / d).glob("*.c"))]
sources.append("sdl2/src/core/linux/SDL_threadprio.c")
shared("libSDL2-2.0.so.0", [*sources, *display_sources], [
    lib / name for name in ("libdtr.so", "libcommon.so", "libSDL2_image-2.0.so.0",
                             "libSDL2_ttf-2.0.so.0", "libjson-c.so.5")])

for arm, cpu in ((7, "arm7tdmi"), (9, "arm926ej_s")):
    obj = out / f"bios{arm}.o"
    binary = bios / f"drastic_bios_arm{arm}.bin"
    if zig:
        # LLVM's integrated assembler requires unified conditional mnemonics.
        assembler = [zig, "cc", "-target", "arm-freestanding-eabi", "-mcpu=" + cpu,
                     "-Dldreqb=ldrbeq", "-Dldrneb=ldrbne", "-Dstrneh=strhne",
                     "-Dldmeqia=ldmiaeq"]
        objcopy = [zig, "objcopy"]
    else:
        assembler = [*cc, "-marm", "-mfloat-abi=soft", "-march=armv4t" if arm == 7 else "-march=armv5te"]
        objcopy = [cross + "objcopy"]
    run(*assembler, f"-DBIOS_ARM{arm}", "-c", "freebios/bios_common.S", "-o", obj)
    subprocess.run([*objcopy, "-O", "binary", obj, binary], check=True)

shutil.copyfile("elf/drastic_armhf", stage / "drastic")
shutil.copytree("drastic/hack", stage / "hack", dirs_exist_ok=True,
                ignore=shutil.ignore_patterns("lib", "hack.cfg", "752x560"))
for name in ("drastic_logo_0.raw", "drastic_logo_1.raw", "game_database.xml", "readme.txt"):
    shutil.copyfile(Path("drastic") / name, stage / name)
for name in ("drastic.cfg", "drastic.cf2"):
    source = Path("assets/mini/config") / name
    data = source.read_bytes()
    if name.endswith(".cfg"):
        data = data.replace(b"\r\n", b"\n")
        # Use DraStic's render worker on dual-core T113 boards. Only change
        # the fresh-install preset, never a user's saved settings.
        data = data.replace(b"\nthreaded_3d = 0\n", b"\nthreaded_3d = 1\n")
    (stage / "config" / name).write_bytes(data)
(stage / "launch.sh").write_bytes(Path("t113/launch.sh").read_text().encode())
shutil.copyfile("t113/t113boy-alsa.conf", stage / "t113boy-alsa.conf")
for path in ("launch.sh", "drastic", "panel-test"):
    (stage / path).chmod(0o755)
for source in ("LICENSE", "freebios/LICENSE.txt", "sdl2/LICENSE.txt", "t113/README.md"):
    dest = source.replace("/", "-")
    shutil.copyfile(source, stage / dest)

archive = out / ("nds-t113-perf-armhf.tar.gz" if profile else "nds-t113-armhf.tar.gz")
with tarfile.open(archive, "w:gz") as tar:
    for path in sorted(stage.rglob("*")):
        if not path.is_file():
            continue
        info = tar.gettarinfo(str(path), path.relative_to(stage.parent).as_posix())
        info.mode = 0o755 if path.name in ("launch.sh", "drastic", "panel-test") else 0o644
        with path.open("rb") as f:
            tar.addfile(info, f)
staging.cleanup()
print("Built", archive)
