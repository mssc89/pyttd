"""prepare engine/openttd: an OpenTTD release from versions.toml with our patches, plus OpenGFX

downloads the release tarball and OpenGFX named in engine/versions.toml (cached in engine/.cache), verifies their sha256, unpacks OpenTTD into engine/openttd, applies engine/patches/*.patch (or engine/patches/<version>/*.patch where a release needs its own) and puts the OpenGFX tar into media/baseset. The bridge itself stays in engine/bridge; the patch makes OpenTTD's CMake build it from there. Writes engine/VERSION, the pyttd-engine package version the build gets

usage: python engine/tools/prepare.py [--version 15.3] [--force]
       python engine/tools/prepare.py --list
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
import tomllib
import urllib.request
import zipfile
from pathlib import Path

ENGINE = Path(__file__).resolve().parent.parent
CACHE = ENGINE / ".cache"
TREE = ENGINE / "openttd"


MARKER = ".pyttd-openttd-version"


def read_versions() -> dict:
    return tomllib.loads((ENGINE / "versions.toml").read_text())


def fetch(url: str, sha256: str) -> Path:
    """download url into the cache, unless an intact copy is already there"""
    CACHE.mkdir(exist_ok=True)
    path = CACHE / url.rsplit("/", 1)[1]
    if not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest() != sha256:
        print(f"downloading {url}")
        tmp = path.with_suffix(path.suffix + ".part")
        # the OpenTTD CDN refuses urllib's default User-Agent
        request = urllib.request.Request(url, headers={"User-Agent": "pyttd-engine-prepare"})
        with urllib.request.urlopen(request) as response, open(tmp, "wb") as out:
            shutil.copyfileobj(response, out)
        digest = hashlib.sha256(tmp.read_bytes()).hexdigest()
        if digest != sha256:
            tmp.unlink()
            sys.exit(f"sha256 mismatch for {url}: got {digest}, expected {sha256}")
        tmp.replace(path)
    return path


def unpack_openttd(tarball: Path) -> None:
    """unpack the release into TREE, dropping its top-level openttd-<tag>/ directory"""
    with tarfile.open(tarball) as tar:
        members = []
        for member in tar.getmembers():
            _, _, rest = member.name.partition("/")
            if not rest:
                continue
            member.name = rest
            members.append(member)
        tar.extractall(TREE, members=members, filter="data")


def patches_for(version: str) -> list[Path]:
    own = ENGINE / "patches" / version
    return sorted((own if own.is_dir() else ENGINE / "patches").glob("*.patch"))


def stamp(version: str, pin: dict) -> str:
    """what a prepared tree is made of: the version, its tarball and the patches applied to it"""
    h = hashlib.sha256(pin["sha256"].encode())
    for patch in patches_for(version):
        h.update(patch.read_bytes())
    return f"{version} {h.hexdigest()[:16]}"


def apply_patches(version: str) -> None:
    for patch in patches_for(version):
        print(f"applying {patch.name}")
        # stop git from finding an enclosing repository, where it would silently skip files
        env = {**os.environ, "GIT_CEILING_DIRECTORIES": str(ENGINE)}
        subprocess.run(["git", "apply", "-p1", str(patch)], cwd=TREE, env=env, check=True)


def add_opengfx(archive: Path) -> None:
    with zipfile.ZipFile(archive) as zf:
        for name in zf.namelist():
            if name.endswith(".tar"):
                (TREE / "media" / "baseset" / Path(name).name).write_bytes(zf.read(name))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--version", help="OpenTTD version from versions.toml (default: its `default`)")
    parser.add_argument("--force", action="store_true", help="delete and recreate an existing engine/openttd")
    parser.add_argument("--replace", action="store_true", help="replace engine/openttd if it holds another version or other patches, keep it otherwise")
    parser.add_argument("--list", action="store_true", help="list the versions and exit")
    args = parser.parse_args()

    table = read_versions()
    if args.list:
        for name, pin in table["openttd"].items():
            print(f"{name:12} pyttd-engine {pin['package']}{'  (default)' if name == table['default'] else ''}")
        return
    version = args.version or table["default"]
    if version not in table["openttd"]:
        sys.exit(f"OpenTTD {version} is not in versions.toml (have: {', '.join(table['openttd'])})")
    pin = table["openttd"][version]

    if TREE.exists():
        prepared = (TREE / MARKER).read_text().strip() if (TREE / MARKER).exists() else "?"
        if not args.force:
            if prepared == stamp(version, pin):
                print(f"OpenTTD {version} is already prepared in {TREE}")
                (ENGINE / "VERSION").write_text(pin["package"] + "\n")
                return
            if not args.replace:
                sys.exit(f"{TREE} holds {prepared}; pass --replace to prepare {version} with the current patches")
        shutil.rmtree(TREE)

    tarball = fetch(pin["url"], pin["sha256"])
    opengfx = fetch(table["opengfx"]["url"], table["opengfx"]["sha256"])

    unpack_openttd(tarball)
    apply_patches(version)
    add_opengfx(opengfx)
    (TREE / MARKER).write_text(stamp(version, pin) + "\n")
    (ENGINE / "VERSION").write_text(pin["package"] + "\n")
    print(f"prepared OpenTTD {version} in {TREE} (pyttd-engine {pin['package']})")


if __name__ == "__main__":
    main()
