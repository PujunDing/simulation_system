"""Build and launch the native Release Cmdenv, with each process isolated by its cwd."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
OMNET = Path(os.environ.get("SIM_OMNET_ROOT", "D:/software/omnetpp/omnetpp-6.4.0"))
INET = Path(os.environ.get("SIM_INET_ROOT", "D:/software/omnetpp/inet-4.7.0"))
CLANG = OMNET / "tools/win32.x86_64/clang64/bin"
BUILD = ROOT / "build/native-network"
APP_DIRS = [ROOT / "models/apps/vobree", ROOT / "models/apps/webrtc"]
CORE = ROOT / "models/network"


def environment():
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join(map(str, [OMNET/"bin", CLANG, INET/"src", env["PATH"]]))
    return env


def build_module(folder):
    sources = sorted(folder.glob("*.cc"))
    if not sources:
        return None
    # INET 4.7 does not export two non-template ModuleMixin display helpers on Windows.
    sources.append(INET / "src/inet/common/ModuleMixin.cc")
    digest = hashlib.sha256()
    for path in [Path(__file__), *sources, *sorted(folder.glob("*.h")),
                 *sorted((ROOT/"models/apps").glob("*.h")), *sorted((ROOT/"include/sim").glob("*.hpp"))]:
        digest.update(path.read_bytes())
    digest.update(str((OMNET.resolve(), INET.resolve(), (INET/"src/libINET.dll").stat().st_mtime_ns)).encode())
    library = BUILD / f"lib{folder.name}-{digest.hexdigest()[:16]}.dll"
    if not library.exists():
        BUILD.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=BUILD) as job:
            tmp = Path(job) / library.name
            cmd = [CLANG/"clang++.exe", "-shared", "-std=c++17", "-O2", "-DNDEBUG=1",
                   "-DOMNETPPLIBS_IMPORT", "-DINET_IMPORT", "-I"+str(OMNET/"include"),
                   "-I"+str(INET/"src"), "-I"+str(ROOT/"include"), *sources,
                   "-L"+str(INET/"src"), "-L"+str(OMNET/"lib"), "-lINET", "-loppsim",
                   "-loppenvir", "-loppcommon", "-o", tmp]
            build_env = environment()
            build_env.update(TEMP=job, TMP=job, TMPDIR=job)
            subprocess.run(cmd, env=build_env, check=True)
            try:
                tmp.rename(library)
            except FileExistsError:
                pass
    return library


def launch_spec(ini, out, config="General", *, run_id=None, window=None):
    ini = Path(ini).resolve(strict=True)
    out = Path(out).resolve()
    directories = [CORE, *APP_DIRS]
    libraries = [build_module(d) for d in directories]
    argv = [OMNET/"bin/opp_run_release.exe", "-u", "Cmdenv", "-n",
            ";".join(p.as_posix() for p in [INET/"src", *directories]),
            "-x", ";".join((INET/".nedexclusions").read_text().splitlines()),
            "-l", (INET/"src/libINET.dll").as_posix()]
    for lib in filter(None, libraries):
        argv.extend(["-l", lib.as_posix()])
    argv.extend(["-f", ini.as_posix(), "-c", config, "--cmdenv-interactive=false",
                 "--output-scalar-file="+(out/"native.sca").as_posix(),
                 "--output-vector-file="+(out/"native.vec").as_posix()])
    env = environment()
    if window is not None:
        start, end, follow_up = (window[key] for key in ("start_ns", "end_ns", "follow_up_ns"))
        env["SIM_NETWORK_OBSERVATION"] = f"{run_id} {start} {end} {end + follow_up}"
        if env.get("SIM_WORKBENCH_COMPACT") == "1":
            argv.append("--**.vector-recording=false")
    return [str(arg) for arg in argv], env


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ini", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--config", default="General")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    argv, env = launch_spec(args.ini, args.out, args.config)
    return subprocess.run(argv, env=env, cwd=args.out).returncode


if __name__ == "__main__":
    raise SystemExit(main())
