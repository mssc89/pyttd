"""the OpenTTD engine this process runs, and pyttd's private data directory

the engine (the `_openttd` extension module of a pyttd-engine build) is imported lazily, on first use, so that the OpenTTD version can still be chosen before then: by `pyttd.engines.use()`, by `Game(version=...)`, by `Game.join()` (which asks the server), or by $PYTTD_ENGINE. Without a choice, the pip-installed pyttd-engine is used
"""

from __future__ import annotations

import importlib
import os
import sys
from pathlib import Path
from types import ModuleType

__all__ = ["home", "load", "loaded", "_openttd"]


def home() -> Path:
    """pyttd's own OpenTTD personal directory: config, saves, downloaded content and engines

    $PYTTD_HOME if set, otherwise the platform's user data directory. The user's own OpenTTD config is never read or written
    """
    if env := os.environ.get("PYTTD_HOME"):
        return Path(env)
    if sys.platform == "win32":
        base = Path(os.environ.get("LOCALAPPDATA") or Path.home() / "AppData" / "Local")
    elif sys.platform == "darwin":
        base = Path.home() / "Library" / "Application Support"
    else:
        base = Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local" / "share")
    return base / "pyttd"


_package: ModuleType | None = None  # the imported pyttd_engine package


def loaded() -> ModuleType | None:
    """the imported pyttd_engine package, or None while no engine is loaded"""
    return _package


def load(site: Path | None = None) -> ModuleType:
    """import the engine; `site` is a directory holding a pyttd_engine package (default: the one $PYTTD_ENGINE selects, else the pip-installed one). Returns the pyttd_engine package"""
    global _package
    if _package is not None:
        if site is not None and Path(_package.__file__).resolve().parent.parent != site.resolve():
            raise RuntimeError(f"OpenTTD {_package.OPENTTD_VERSION} is already loaded; one engine per process")
        return _package
    if site is None and (wanted := os.environ.get("PYTTD_ENGINE")):
        from .engines import locate

        site = locate(wanted, fetch=True)
    if site is not None:
        sys.path.insert(0, str(site))
    try:
        _package = importlib.import_module("pyttd_engine")
    except ImportError as e:  # pragma: no cover - depends on the installation
        raise ImportError("pyttd needs an OpenTTD engine: pip install pyttd-engine") from e
    finally:
        if site is not None:
            sys.path.remove(str(site))
    return _package


class _LazyEngine:
    """stands for the `_openttd` extension module, which is imported on first attribute access"""

    def __getattr__(self, name: str):
        return getattr(load()._openttd, name)

    def __repr__(self) -> str:
        return "<OpenTTD engine (not loaded yet)>" if _package is None else repr(_package._openttd)


_openttd = _LazyEngine()
