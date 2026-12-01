"""game (the process's OpenTTD engine) and Agent (a company controlled from Python)"""

from __future__ import annotations

import atexit
import os
import re
import tempfile
import time
from pathlib import Path

from . import engines, server as _server
from ._engine import _openttd, home, load
from .api import AgentAPI, _bind

__all__ = ["TICKS_PER_DAY", "Agent", "Game"]

TICKS_PER_DAY = 74


class Game:
    """the single OpenTTD engine of this process

    OpenTTD keeps its state in globals, so there is one engine per process and it cannot be restarted after quit(). Use new_game()/load() to reset it instead, and subprocesses for several games at once

    `version` picks the OpenTTD version (e.g. "15.3"), downloading its engine if needed; by default the installed pyttd-engine runs (see pyttd.engines). `config` is an openttd.cfg to use; by default pyttd keeps its own in pyttd's data directory (see `pyttd.home()`). It is never written back
    """

    _started = False
    _instance: Game | None = None

    def __init__(self, seed: int = 0, *, version: str | None = None, config: str | os.PathLike | None = None, args: list[str] | None = None, _realtime: bool = False):
        if Game._started:
            raise RuntimeError("only one OpenTTD engine per process")
        if version is not None:
            engines.use(version)
        engine = load()
        if config is None:
            home().mkdir(parents=True, exist_ok=True)
            config = home() / "openttd.cfg"
        argv = ["-x", "-c", str(config)]
        if not _realtime:
            argv += ["-g", "-G", str(seed)]
        argv += args or []
        _openttd.start(str(engine.BINARY_PATH), argv, _realtime)
        Game._started = True
        Game._instance = self
        atexit.register(self.quit)

    @classmethod
    def instance(cls) -> Game | None:
        """the engine this process started, if any"""
        return cls._instance

    @classmethod
    def join(cls, server: str, name: str = "pyttd", *, timeout: float = 120.0, config: str | os.PathLike | None = None, version: str | None = None) -> Game:
        """join a multiplayer server as an ordinary client and found a new company

        `server` is "host[:port]"; append "#<company>" to join an existing company instead. The game then runs in real time at the server's pace: step() waits for ticks to pass, and the network keeps being serviced between calls. The client is a normal player: no admin rights or server-side AI slot are needed. The server must run the same OpenTTD version as the client: unless `version` is given, the server is asked for its version first and the matching engine is used, downloaded if needed (see pyttd.engines). That only works while this process has not loaded an engine yet
        """
        if version is None:
            version = _server.query(server.split("#", 1)[0], timeout=min(timeout, 30.0)).revision
        if (running := engines.current()) is not None and running.lower() != version.lower():
            raise RuntimeError(f"{server} runs OpenTTD {version}, but this process already runs {running} " f"(one engine per process): join from a new process")
        game = cls(version=version, config=config, _realtime=True)
        _openttd.connect(server, name)
        deadline = time.monotonic() + timeout
        while not (state := _openttd.client_state())["has_company"]:
            if time.monotonic() > deadline:
                game.quit()
                raise TimeoutError(f"joining {server} did not finish within {timeout}s: {state}")
            time.sleep(0.05)
        return game

    # --- running the game ---

    @property
    def version(self) -> str:
        """the OpenTTD version this game runs, e.g. "15.3" """
        return engines.current()

    @property
    def realtime(self) -> bool:
        """whether this is a network client running at the server's pace"""
        return _openttd.is_realtime()

    def step(self, ticks: int = 1, timeout: float | None = None) -> None:
        """advance the game by `ticks` ticks; on a network client, wait until that many have passed"""
        if self.realtime:
            if timeout is None:
                timeout = 60.0 + ticks * 0.1
            if not _openttd.wait_ticks(ticks, timeout):
                raise TimeoutError(f"{ticks} ticks did not pass within {timeout}s (server paused?)")
        else:
            _openttd.step(ticks)

    def new_game(self, seed: int, settings: dict[str, object] | None = None) -> None:
        """replace the game with a new random one; existing Agent objects become invalid

        `settings` are OpenTTD settings for the new game and later ones, by their full name and console value, e.g. {"game_creation.landscape": "arctic", "game_creation.map_x": 9} (map sizes are log2). They stay in effect for later new games of this process
        """
        for name, value in (settings or {}).items():
            # the console is silent on success (out-of-range numbers are clamped)
            if out := self.console(f"setting_newgame {name} {value}").strip():
                raise ValueError(f"setting {name}={value!r}: {out}")
        _openttd.forget_agents()
        _openttd.new_game(seed)

    def load(self, path: str | os.PathLike, *, pause_scripts: bool = False) -> None:
        """load a savegame; existing Agent objects become invalid (see attach_agent)

        the game is then at the saved tick. With `pause_scripts` the companies' own AIs (e.g. Squirrel AIs restored from the save) are paused before they run, so that only agents act, as when replaying a recording (see control_company)
        """
        _openttd.forget_agents()
        _openttd.load(str(Path(path).resolve()), pause_scripts)

    def save(self, path: str | os.PathLike) -> None:
        if not _openttd.save(str(Path(path).resolve())):
            raise RuntimeError(f"saving to {path} failed")

    def quit(self) -> None:
        """stop the engine; it cannot be started again in this process"""
        if _openttd.is_running():
            _openttd.quit()

    def console(self, command: str) -> str:
        """run an OpenTTD console command and return what it printed

        commands that work asynchronously (e.g. content downloads) only progress while the game runs (step()). Some commands are refused by OpenTTD on network clients
        """
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "console.log"
            _openttd.console(f'script "{log}"')
            _openttd.console(command)
            _openttd.console("script")
            lines = log.read_text(errors="replace").splitlines() if log.exists() else []
        # strip the log timestamps and the log's own start and end lines
        lines = [re.sub(r"^\[[^\]]*\] ", "", line) for line in lines]
        return "\n".join(line for line in lines if not line.startswith(("Console log output started", "Console log file closed")))

    # --- state ---

    @property
    def tick(self) -> int:
        """ticks since the start of the game"""
        return _openttd.tick()

    @property
    def date(self) -> tuple[int, int, int]:
        """(year, month, day) of the game calendar"""
        return _openttd.date()

    @property
    def map_size(self) -> tuple[int, int]:
        """(x, y) size of the map in tiles"""
        return _openttd.map_size()

    # --- IDs for raw commands (Agent.do_command): orders and some commands name depots and wagons by IDs the Script API does not list ---

    def depot_at(self, tile: int) -> int:
        """the ID of the depot on a tile, as orders name it, or -1 (hangars are named by their airport's station)"""
        return _openttd.depot_at(tile)

    def depot_tile(self, depot: int) -> int:
        """the tile of a depot by its ID, or -1"""
        return _openttd.depot_tile(depot)

    def rail_chain(self, vehicle: int) -> list[int]:
        """the vehicle IDs of a train's chain, head first (articulated parts left out); wagons are in no vehicle list. [] for no rail vehicle"""
        return _openttd.rail_chain(vehicle)

    def vehicle_lost(self, vehicle: int) -> bool:
        """whether a vehicle's pathfinder is lost: the flag behind the "cannot reach" news and ScriptEventVehicleLost"""
        return _openttd.vehicle_lost(vehicle)

    # --- agents ---

    def create_agent(self, *, auto_wait: bool = True) -> Agent:
        """a new AI company controlled from Python; on a network client, the company this client plays"""
        company = _openttd.create_client_agent() if self.realtime else _openttd.create_agent()
        return Agent(self, company, auto_wait=auto_wait)

    def observe_company(self, company: int) -> Agent:
        """a read-only agent for any company, e.g. a Squirrel AI's: its `api` answers queries as that company sees them (pyttd.observe works with it), and commands are refused"""
        return Agent(self, _openttd.create_observer(company), auto_wait=False)

    def control_company(self, company: int, *, auto_wait: bool = True) -> Agent:
        """an agent that issues commands for any company through its own stub script, e.g. to replay a recorded game; load with pause_scripts so the company's own AI stays idle"""
        return Agent(self, _openttd.create_controller(company), auto_wait=auto_wait)

    def pause_scripts(self) -> None:
        """pause every company's own AI script (e.g. Squirrel AIs restored from a savegame)"""
        _openttd.pause_scripts()

    def hand_over(self, company: int, ai: str) -> None:
        """hand an AI company (e.g. an agent's) over to the AI script `ai`, which starts in it with default settings as if newly started; the company's agent, if any, becomes invalid"""
        _openttd.hand_over(company, ai)

    def attach_agent(self, company: int, *, auto_wait: bool = True) -> Agent:
        """an agent for an AI company of a loaded savegame that runs the PyAgent stub"""
        return Agent(self, _openttd.attach_agent(company), auto_wait=auto_wait)


class Agent:
    """a company whose Script API calls come from Python, through `agent.api`

    like any AI, after a successful command the agent is suspended for at least one tick. With `auto_wait` (the default) a command issued before then waits for the agent's command slot, stepping a local game or waiting on a network client, as a suspended Squirrel AI would. Without it, the command raises BlockingIOError
    """

    def __init__(self, game: Game, company: int, *, auto_wait: bool = True):
        self.game = game
        self.company = company
        self.auto_wait = auto_wait
        self.api = AgentAPI(self)

    def __repr__(self) -> str:
        return f"<Agent company={self.company}>"

    @property
    def ready(self) -> bool:
        """whether the agent may issue a command now"""
        return _openttd.agent_ready(self.company)

    def wait_ready(self) -> None:
        """let the game run until the agent may issue a command"""
        while not self.ready:
            self.game.step(1)

    def do_command(self, command: int | str, args: tuple, chained: bool = False) -> bool:
        """issue a raw OpenTTD command, as pyttd.record records them (e.g. "BuildRoad" or its number)

        it goes through the same script path as Script API calls: the same rate limit, waiting and error reporting (api.AIError). Only commands the AI Script API can issue are allowed. `chained`: the command continues the previous one's callback chain, issued by the script in the same tick (e.g. the road pieces at both ends of a road bridge), so it is not rate limited
        """
        from .record import command_names

        cmd = command_names().index(command) if isinstance(command, str) else command
        return _bind(self, lambda: _openttd.do_command(cmd, tuple(args), chained))()
