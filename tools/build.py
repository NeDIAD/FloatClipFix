import argparse
import hashlib
import importlib.util
import io
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / ".cache"
MM = ROOT / "third_party/metamod-source/core"
SDK_REV = "9cf2f325ea273559c7cae27b4f98518c18b8e322"
LIB_HASH = "be5d3db817293d7a067e455a9cec2fd8870914ece941e484e6f297a1da7273ce"
DEB_HASH = "a262f9ad4e4b4adcb6a2663051e36e6c117159b048ae7ce8d4af215e90de3e5e"
NAME = "floatclipfix_mm_i486.so"


def find_zig(path):
    if not path:
        path = shutil.which("zig")
    if not path:
        package = importlib.util.find_spec("ziglang")
        if package and package.submodule_search_locations:
            path = Path(next(iter(package.submodule_search_locations))) / (
                "zig.exe" if os.name == "nt" else "zig")
    if not path or not Path(path).is_file():
        raise SystemExit("Install requirements-dev.txt or supply --zig PATH.")
    zig = Path(path).resolve()
    version = subprocess.check_output([zig, "version"], text=True).strip()
    if version != "0.15.2":
        raise SystemExit(f"Expected Zig 0.15.2, got {version}")
    return zig


def get_sdk():
    sdk = CACHE / ("hl2sdk-" + SDK_REV[:8])

    def git(*args):
        subprocess.run(["git", "-C", sdk, *args], check=True)

    if not (sdk / ".git").is_dir():
        sdk.mkdir(exist_ok=True)
        git("init", "-q")
    if not (sdk / "tier1/interface.cpp").is_file():
        git("config", "remote.origin.url", "https://github.com/alliedmodders/hl2sdk.git")
        git("sparse-checkout", "set", "--no-cone", "/public/", "/game/shared/", "/tier1/interface.cpp")
        git("fetch", "--depth=1", "--filter=blob:none", "origin", SDK_REV)
        git("checkout", "--detach", SDK_REV)
    git("diff", "--exit-code", "--quiet", SDK_REV, "--")
    return sdk


def get_libstdcpp():
    # Only used for linking. The game provides the runtime on the server.
    lib = CACHE / "libstdc++.so.6"
    if not lib.exists():
        url = ("https://deb.debian.org/debian/pool/main/g/gcc-12/"
               "libstdc++6_12.2.0-14+deb12u1_i386.deb")
        with urllib.request.urlopen(url, timeout=90) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != DEB_HASH:
            raise SystemExit("Unexpected Debian package digest")
        offset = data.index(b"data.tar.xz") + 60
        with tarfile.open(fileobj=io.BytesIO(data[offset:]), mode="r:xz") as archive:
            binary = archive.extractfile("./usr/lib/i386-linux-gnu/libstdc++.so.6.0.30").read()
        lib.write_bytes(binary)
    if hashlib.sha256(lib.read_bytes()).hexdigest() != LIB_HASH:
        raise SystemExit("Unexpected i386 libstdc++ digest")
    return lib


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--zig", default=os.environ.get("ZIG"))
    args = parser.parse_args()
    zig = find_zig(args.zig)
    CACHE.mkdir(exist_ok=True)
    sdk = get_sdk()
    lib = get_libstdcpp()
    env = os.environ.copy()
    env.setdefault("ZIG_GLOBAL_CACHE_DIR", str(CACHE / "zig-global"))
    env.setdefault("ZIG_LOCAL_CACHE_DIR", str(CACHE / "zig-local"))

    target = ["-target", "x86-linux-gnu.2.17"]
    flags = ["-std=c++17", "-O2", "-ffp-contract=off", "-fno-exceptions", "-fPIC",
             "-fno-sized-deallocation", "-fvisibility=hidden", "-fno-strict-aliasing",
             "-fms-extensions", "-ffunction-sections", "-fdata-sections",
             "-DPOSIX", "-D_LINUX", "-DLINUX", "-DGNUC", "-DCOMPILER_GCC",
             "-DSE_CSGO=12", "-DSOURCE_ENGINE=12", "-Dstricmp=strcasecmp",
             "-D_stricmp=strcasecmp", "-D_snprintf=snprintf", "-D_vsnprintf=vsnprintf",
             "-D_alloca=alloca"]
    for directory in [MM, MM / "sourcehook", sdk / "public", sdk / "public/tier0",
                      sdk / "public/tier1", sdk / "game/shared",
                      sdk / "public/game/server"]:
        flags.extend(["-isystem", directory])

    def run(*args):
        subprocess.run([zig, *args], cwd=CACHE, env=env, check=True)

    run("c++", *target, *flags, "-w", "-c", sdk / "tier1/interface.cpp", "-o", "interface.o")
    run("c++", *target, *flags, "-fno-rtti", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-parameter", "-Wno-deprecated-copy-with-user-provided-copy",
        "-c", ROOT / "src/floatclipfix.cpp", "-o", "floatclipfix.o")
    run("cc", *target, "-shared", "-s", "floatclipfix.o", "interface.o", lib.name,
        "-ldl", "-Wl,--gc-sections", "-Wl,--no-undefined", "-Wl,-z,relro,-z,now",
        "-Wl,--version-script=../src/floatclipfix.exports", "-o", NAME)

    out = ROOT / "dist/addons/floatclipfix/bin"
    metamod = ROOT / "dist/addons/metamod"
    out.mkdir(parents=True, exist_ok=True)
    metamod.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(CACHE / NAME, out / NAME)
    shutil.copyfile(ROOT / "addons/metamod/floatclipfix.vdf", metamod / "floatclipfix.vdf")
    print(out / NAME)
    print(metamod / "floatclipfix.vdf")


if __name__ == "__main__":
    main()
