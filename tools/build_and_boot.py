#!/usr/bin/env python3
"""Build and boot a private native Ray2Dream development executable from an original CHD."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from prepare_recomp import ED, sha

ROOT = Path(__file__).resolve().parents[1]
SUFFIX = ".exe" if os.name == "nt" else ""
UPSTREAM = "aff4dcc2b44ef0f6a76767768804d7a3efa8a025"

def run(args, log):
    args = [str(x) for x in args]
    print("+", subprocess.list2cmdline(args), flush=True)
    with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors="replace", cwd=ROOT, bufsize=1) as proc:
        for line in proc.stdout:
            print(line, end="", flush=True)
            log.write(line)
        if proc.wait():
            raise RuntimeError(f"Command failed: {args[0]} (exit {proc.returncode})")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("chd", type=Path, nargs="?")
    parser.add_argument("--probe", type=Path, default=ROOT / ("Ray2DreamCHDProbe" + SUFFIX))
    parser.add_argument("--window", action="store_true", help="Requires Vulkan, glslc and SDL3 development libraries")
    parser.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 2))
    args = parser.parse_args()
    if args.chd is None:
        candidates = [p for p in ROOT.iterdir() if p.is_file() and p.suffix.lower() == ".chd"]
        if len(candidates) != 1:
            parser.error("Place exactly one CHD beside the package, or specify its path")
        args.chd = candidates[0]
    disc = args.chd.resolve(strict=True)
    probe = args.probe.resolve(strict=True)
    if not shutil.which("cmake"):
        parser.error("CMake 3.24+ and a C++20 compiler are required for this development build")
    build = ROOT / "recomp" / ("build-window" if args.window else "build")
    vendor = ROOT / "recomp" / "vendor" / "dream-recomp"
    with (ROOT / "Ray2Dream_build.log").open("w", encoding="utf-8") as log:
        if not (vendor / "CMakeLists.txt").is_file():
            if vendor.exists():
                raise RuntimeError("Incomplete upstream checkout; repair it manually")
            vendor.parent.mkdir(parents=True, exist_ok=True)
            run(["git", "clone", "https://github.com/phobos665/dream-recomp.git", vendor], log)
            run(["git", "-C", vendor, "checkout", UPSTREAM], log)
            run(["git", "-C", vendor, "submodule", "update", "--init", "--recursive"], log)
        if not (vendor / "third_party/libchdr/CMakeLists.txt").is_file():
            raise RuntimeError("Missing upstream libchdr submodule")
        with tempfile.TemporaryDirectory(prefix="ray2dream-") as tmp:
            out = Path(tmp) / "probe"
            run([probe, disc, out], log)
            boot, ip = [(out / f).read_bytes() for f in ("BOOT.BIN", "IP.BIN")]
            regions = [r for r, (_, b, i, _) in ED.items() if sha(boot) == b and sha(ip) == i]
            if len(regions) != 1:
                raise RuntimeError("Unknown edition; no recompilation performed")
            region = regions[0]
            game = "ray2dream_" + region.lower()
            target = ROOT / "recomp/local" / game
            run([sys.executable, ROOT / "tools/prepare_recomp.py", disc, out], log)
        run(["cmake", "-S", ROOT / "recomp", "-B", build,
             "-DCMAKE_BUILD_TYPE=Release", "-DDREAM_DEV_INTERPRETER=ON",
             "-DDREAM_BUILD_TESTS=OFF", "-DDREAM_WERROR=OFF",
             "-DDREAM_RENDERER=" + ("ON" if args.window else "OFF")], log)
        run(["cmake", "--build", build, "--config", "Release", "--target", game+"_boot",
             "--parallel", str(max(1, args.jobs))], log)
        exe_dir = build / "local" / game
        exe = next((p for p in (exe_dir / (game+"_boot"+SUFFIX),
                   exe_dir / "Release" / (game+"_boot"+SUFFIX)) if p.is_file()), None)
        if exe is None:
            raise RuntimeError("Native executable not found")
        print(f"Native executable: {exe}", flush=True)
        args_run = [exe, "--config", target / (game+".toml"), "--rtc-seed", "1",
                    "--max-seconds", "20", "--report", ROOT / f"Ray2Dream_{region}_boot.txt",
                    "--suggest-config", ROOT / f"Ray2Dream_{region}_suggest.toml"]
        args_run += ["--window"] if args.window else ["--no-audio"]
        run(args_run, log)
if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as e:
        print(f"ERROR: {e}", file=sys.stderr)
        sys.exit(1)
