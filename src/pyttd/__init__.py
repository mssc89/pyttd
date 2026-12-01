"""pyttd: play OpenTTD from Python through the AI Script API

    game = pyttd.Game(seed=42)          # the process's OpenTTD engine
    agent = game.create_agent()         # a company controlled from Python
    api = agent.api                     # the AI Script API, acting for this agent

submodules: api, engines, server, observe, record, content, roads, rails, crossings
"""

from __future__ import annotations

from importlib.metadata import PackageNotFoundError, version as _version

from . import engines, server
from ._engine import home
from .game import TICKS_PER_DAY, Agent, Game

try:
    __version__ = _version("pyttd")
except PackageNotFoundError:  # pragma: no cover - running from a source tree
    __version__ = "0+unknown"

__all__ = ["OPENTTD_VERSION", "TICKS_PER_DAY", "Agent", "Game", "engines", "home", "server"]


def __getattr__(name: str):
    if name == "OPENTTD_VERSION":
        # the OpenTTD version this process runs; reading it loads the engine
        from ._engine import load

        return load().OPENTTD_VERSION
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")
