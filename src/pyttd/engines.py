"""OpenTTD engines: which OpenTTD version this process runs, and getting other versions

pyttd runs a real OpenTTD, built as a Python extension by the pyttd-engine distribution. `pip install pyttd` installs the newest engine, which is what local games use. A multiplayer server only accepts clients of its exact OpenTTD version, so `Game.join` asks the server for its version first and, when it differs, uses (and if needed downloads) the matching engine:

    game = pyttd.Game.join("example.org")        # a 15.3 server: runs OpenTTD 15.3

engines other than the installed one are kept in `pyttd.home()/engines/<version>/`, unpacked from the pyttd-engine wheel for this platform. They come from PyPI, or from $PYTTD_ENGINE_INDEX: a directory of wheels, or the base URL of a simple package index serving PEP 691 JSON, e.g. https://test.pypi.org/simple

one process runs one engine, chosen before the first game starts:

    pyttd.engines.use("15.3")                     # or $PYTTD_ENGINE=15.3, or Game(version="15.3")

versions are OpenTTD's own revision strings ("15.3", "16.0-RC2"). pyttd-engine's package versions map onto them: 15.3.0, 15.3.1, ... are builds of 15.3; 16.0.0rc2 is 16.0-RC2
"""

from __future__ import annotations

import hashlib
import importlib.metadata
import json
import os
import shutil
import tempfile
import urllib.request
import zipfile
from pathlib import Path

from packaging.tags import sys_tags
from packaging.utils import parse_wheel_filename
from packaging.version import InvalidVersion, Version

from . import _engine

__all__ = ["available", "current", "fetch", "locate", "revision_of", "use"]

DISTRIBUTION = "pyttd-engine"
PYPI = "https://pypi.org/simple"


def revision_of(package_version: str | Version) -> str:
    """the OpenTTD version a pyttd-engine package version builds: "15.3.1" -> "15.3", "16.0.0rc2" -> "16.0-RC2" """
    v = Version(str(package_version))
    revision = f"{v.major}.{v.minor}"
    if v.pre is not None:
        kind, n = v.pre
        revision += {"a": "-alpha", "b": "-beta", "rc": "-RC"}[kind] + str(n)
    return revision


def _same(a: str, b: str) -> bool:
    return a.strip().lower() == b.strip().lower()


def _cache() -> Path:
    return _engine.home() / "engines"


def _installed() -> tuple[str, Path] | None:
    try:
        dist = importlib.metadata.distribution(DISTRIBUTION)
    except importlib.metadata.PackageNotFoundError:
        return None
    return revision_of(dist.version), Path(dist.locate_file(""))


def available() -> dict[str, Path]:
    """the engines usable without downloading: OpenTTD version -> directory holding its pyttd_engine package"""
    found = {}
    root = _cache()
    if root.is_dir():
        for d in sorted(root.iterdir()):
            if (d / "pyttd_engine" / "__init__.py").exists():
                found[d.name] = d
    if (inst := _installed()) is not None:
        found[inst[0]] = inst[1]  # the pip-installed one wins
    return found


def current() -> str | None:
    """the OpenTTD version of the engine this process has loaded, or None before the first use"""
    package = _engine.loaded()
    return None if package is None else package.OPENTTD_VERSION


def locate(version: str, *, fetch: bool = True) -> Path:
    """the directory holding the engine for OpenTTD `version`, downloading it if needed and allowed"""
    for revision, site in available().items():
        if _same(revision, version):
            return site
    if not fetch:
        raise LookupError(f"no engine for OpenTTD {version} is installed (have: {', '.join(available()) or 'none'})")
    return globals()["fetch"](version)


def use(version: str, *, fetch: bool = True) -> None:
    """run OpenTTD `version` in this process. Call before the first game; downloads the engine if needed"""
    if (now := current()) is not None:
        if not _same(now, version):
            raise RuntimeError(f"this process already runs OpenTTD {now}; one engine per process " f"(start a new process for {version})")
        return
    _engine.load(locate(version, fetch=fetch))


# --- downloading ---


def _candidates() -> list[tuple[Version, str, str | None]]:
    """(package version, wheel URL or path, sha256) of every pyttd-engine wheel the index has"""
    index = os.environ.get("PYTTD_ENGINE_INDEX", PYPI)
    out = []
    if os.path.isdir(index):
        for path in Path(index).glob("pyttd_engine-*.whl"):
            _, version, _, _ = parse_wheel_filename(path.name)
            out.append((version, str(path), None))
        return out
    # the JSON form of the simple index (PEP 691), as pip reads it; PyPI updates it as soon as a release is uploaded
    request = urllib.request.Request(f"{index.rstrip('/')}/{DISTRIBUTION}/", headers={"Accept": "application/vnd.pypi.simple.v1+json", "User-Agent": "pyttd"})
    with urllib.request.urlopen(request, timeout=30) as response:
        files = json.load(response)["files"]
    for f in files:
        if f["filename"].endswith(".whl") and not f.get("yanked"):
            _, version, _, _ = parse_wheel_filename(f["filename"])
            out.append((version, f["url"], f.get("hashes", {}).get("sha256")))
    return out


def _best_wheel(version: str) -> tuple[str, str | None]:
    rank = {tag: i for i, tag in enumerate(sys_tags())}
    best = None
    for package_version, where, sha256 in _candidates():
        try:
            if not _same(revision_of(package_version), version):
                continue
        except (InvalidVersion, KeyError):
            continue
        _, _, _, tags = parse_wheel_filename(Path(where).name if os.path.exists(where) else where.rsplit("/", 1)[1])
        fit = min((rank[t] for t in tags if t in rank), default=None)
        if fit is None:
            continue
        key = (package_version, -fit)
        if best is None or key > best[0]:
            best = (key, where, sha256)
    if best is None:
        raise LookupError(f"no pyttd-engine wheel for OpenTTD {version} on this platform " f"({os.environ.get('PYTTD_ENGINE_INDEX', PYPI)})")
    return best[1], best[2]


def fetch(version: str) -> Path:
    """download and unpack the engine for OpenTTD `version` into pyttd's engine cache; returns its directory"""
    where, sha256 = _best_wheel(version)
    root = _cache()
    root.mkdir(parents=True, exist_ok=True)
    target = root / version
    with tempfile.TemporaryDirectory(dir=root, prefix=".fetch-") as tmp:
        wheel = Path(tmp) / "engine.whl"
        if os.path.exists(where):
            shutil.copyfile(where, wheel)
        else:
            request = urllib.request.Request(where, headers={"User-Agent": "pyttd"})
            with urllib.request.urlopen(request, timeout=300) as response, open(wheel, "wb") as out:
                shutil.copyfileobj(response, out)
        if sha256 is not None and hashlib.sha256(wheel.read_bytes()).hexdigest() != sha256:
            raise OSError(f"sha256 mismatch for {where}")
        unpacked = Path(tmp) / "site"
        with zipfile.ZipFile(wheel) as zf:
            zf.extractall(unpacked)
        try:
            unpacked.rename(target)
        except OSError:
            # another process unpacked the same engine meanwhile
            if not (target / "pyttd_engine" / "__init__.py").exists():
                raise
    return target
