"""engine versions and the engine cache; needs no running game"""

import os
import zipfile
from pathlib import Path

import pytest

from pyttd import engines, server


@pytest.mark.parametrize("package, revision", [("15.3.0", "15.3"), ("15.3.2", "15.3"), ("16.0.0rc2", "16.0-RC2"), ("16.0.0rc2.post1", "16.0-RC2"), ("16.0.0b1", "16.0-beta1"), ("16.1.0", "16.1")])
def test_revision_of(package, revision):
    assert engines.revision_of(package) == revision


def test_installed_engine_is_available():
    import importlib.metadata

    have = engines.available()
    assert engines.revision_of(importlib.metadata.version("pyttd-engine")) in have


def _fake_wheel(directory: Path, version: str, tag: str) -> Path:
    path = directory / f"pyttd_engine-{version}-cp312-abi3-{tag}.whl"
    with zipfile.ZipFile(path, "w") as zf:
        zf.writestr("pyttd_engine/__init__.py", f"OPENTTD_VERSION = {engines.revision_of(version)!r}\n")
        zf.writestr(f"pyttd_engine-{version}.dist-info/METADATA", f"Metadata-Version: 2.1\nName: pyttd-engine\nVersion: {version}\n")
    return path


def test_fetch_picks_the_newest_build_for_this_platform(tmp_path, monkeypatch):
    from packaging.tags import sys_tags

    platform = next(t.platform for t in sys_tags() if t.platform != "any")
    index = tmp_path / "index"
    index.mkdir()
    _fake_wheel(index, "99.1.0", platform)
    _fake_wheel(index, "99.1.1", platform)
    _fake_wheel(index, "99.1.2", "win_arm64" if platform != "win_arm64" else "macosx_11_0_arm64")
    _fake_wheel(index, "99.2.0", platform)
    monkeypatch.setenv("PYTTD_ENGINE_INDEX", str(index))
    monkeypatch.setenv("PYTTD_HOME", str(tmp_path / "home"))
    site = engines.fetch("99.1")
    assert site == tmp_path / "home" / "engines" / "99.1"
    assert (site / "pyttd_engine-99.1.1.dist-info").is_dir()
    assert engines.locate("99.1", fetch=False) == site
    assert "99.1" in engines.available()
    with pytest.raises(LookupError):
        engines.locate("98.0", fetch=False)
    with pytest.raises(LookupError):
        engines.fetch("98.0")


def test_use_refuses_a_second_version(game):
    assert engines.current() == game.version
    engines.use(game.version)  # the running one: fine
    with pytest.raises(RuntimeError, match="one engine per process"):
        engines.use("1.0")


@pytest.mark.parametrize("address, expected", [("example.org", ("example.org", 3979)), ("example.org:4000", ("example.org", 4000)), ("[::1]:4000", ("::1", 4000)), ("[::1]", ("::1", 3979)), ("host:3979#2", ("host", 3979))])
def test_parse_address(address, expected):
    assert server.parse_address(address) == expected
