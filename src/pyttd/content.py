"""Squirrel AIs from BaNaNaS (OpenTTD's content service), as opponents for agents

downloads go to pyttd's own content_download directory (see `pyttd.home()`), together with the libraries the AIs need. Content traffic runs inside the game loop, so these functions step the game while they wait; use them on a local game
"""

from __future__ import annotations

import time
from dataclasses import dataclass

from .game import Game

__all__ = ["ContentInfo", "download", "search", "start_ai"]


@dataclass
class ContentInfo:
    id: int
    type: str
    state: str  # as OpenTTD reports it: "Not selected", "Selected", "Dep Selected", "Installed" or "Unknown"
    name: str


def _pump(game: Game, seconds: float) -> None:
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        game.step(5)
        time.sleep(0.02)


def _state(game: Game, name: str) -> list[ContentInfo]:
    rows = []
    for line in game.console(f'content state "{name}"').splitlines():
        # "id, type, state, name, unique id, md5"
        fields = [f.strip() for f in line.split(",")]
        if len(fields) >= 4 and fields[0].isdigit():
            rows.append(ContentInfo(int(fields[0]), fields[1], fields[2], fields[3]))
    return rows


def search(game: Game, name: str, timeout: float = 30.0) -> list[ContentInfo]:
    """content whose name contains `name`, after fetching the content list from the server"""
    game.console("content update")
    deadline = time.monotonic() + timeout
    while not (rows := _state(game, name)) and time.monotonic() < deadline:
        _pump(game, 1.0)
    return rows


def download(game: Game, names: list[str], timeout: float = 120.0) -> dict[str, bool]:
    """download the AIs with these exact names, and their dependencies; returns which ones are installed"""
    wanted = {}
    for name in names:
        match = next((c for c in search(game, name) if c.type.upper() == "AI" and c.name == name), None)
        if match is None:
            raise LookupError(f"no AI named {name!r} on BaNaNaS")
        wanted[name] = match
        if match.state != "Installed":
            game.console(f"content select {match.id}")
    game.console("content download")

    def installed() -> dict[str, bool]:
        return {n: any(c.id == wanted[n].id and c.state == "Installed" for c in _state(game, n)) for n in names}

    deadline = time.monotonic() + timeout
    while not all((done := installed()).values()) and time.monotonic() < deadline:
        _pump(game, 1.0)
    # downloaded AIs become startable after a rescan
    game.console("rescan_ai")
    return done


def start_ai(game: Game, name: str) -> None:
    """start a Squirrel AI as a new competitor company"""
    out = game.console(f'start_ai "{name}"')
    if "Failed" in out or "not found" in out.lower():
        raise RuntimeError(f"could not start AI {name!r}: {out}")
