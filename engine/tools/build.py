"""build pyttd-engine wheels (and test servers) for the OpenTTD versions in versions.toml

    python engine/tools/build.py                       # the default version -> engine/dist/
    python engine/tools/build.py --version 16.0-RC2 --server

each version gets its own build directory (engine/build/<version>/...), so switching versions does not throw away the other's incremental build. --server also builds a plain dedicated OpenTTD server of the same version (engine/build/<version>/server/openttd) for the client tests
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path

ENGINE = Path(__file__).resolve().parent.parent


def run(cmd: list[str], **kw) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, **kw)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--version", help="OpenTTD version from versions.toml (default: its `default`)")
    parser.add_argument("--server", action="store_true", help="also build a dedicated server for the tests")
    parser.add_argument("--jobs", type=int, default=int(os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL", os.cpu_count() or 1)))
    parser.add_argument("--out", default=str(ENGINE / "dist"), help="wheel directory")
    args = parser.parse_args()

    version = args.version or tomllib.loads((ENGINE / "versions.toml").read_text())["default"]
    prepare = [sys.executable, str(ENGINE / "tools" / "prepare.py"), "--version", version]
    # prepare.py keeps a tree made from the same version and patches (incremental builds) and refuses to replace anything else unless forced; the build always wants the requested version
    prepare.append("--replace")
    run(prepare)

    env = {**os.environ, "CMAKE_BUILD_PARALLEL_LEVEL": str(args.jobs)}
    run([sys.executable, "-m", "pip", "wheel", str(ENGINE), "--no-deps", "-w", args.out, "-C", f"build-dir=build/{version}/{{wheel_tag}}"], env=env)

    if args.server:
        cmake = shutil.which("cmake") or str(Path(sys.executable).parent / "cmake")
        build = ENGINE / "build" / version / "server"
        run([cmake, "-S", str(ENGINE / "openttd"), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release", "-DOPTION_DEDICATED=ON", "-DCMAKE_DISABLE_FIND_PACKAGE_CURL=ON"], env=env)
        run([cmake, "--build", str(build), "--target", "openttd", "-j", str(args.jobs)], env=env)
        # OpenTTD's baseset target copies only its listed files; OpenGFX is put next to them by hand
        for tar in (ENGINE / "openttd" / "media" / "baseset").glob("opengfx-*.tar"):
            shutil.copy2(tar, build / "baseset" / tar.name)
        print(f"server: {build / 'openttd'}")


if __name__ == "__main__":
    main()
