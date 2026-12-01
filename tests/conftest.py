"""one OpenTTD engine serves the whole test session (one engine per process)"""

import os
import sys
import tempfile
from pathlib import Path

import pytest

# keep tests away from the user's pyttd data directory; set before the engine starts
os.environ.setdefault("PYTTD_HOME", tempfile.mkdtemp(prefix="pyttd-test-"))

import pyttd  # noqa: E402

# the examples' bus route builder serves as a test fixture too
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "examples"))

SEED = 42


@pytest.fixture(scope="session")
def game() -> pyttd.Game:
    return pyttd.Game(seed=SEED)


@pytest.fixture
def agent(game: pyttd.Game) -> pyttd.Agent:
    """a new agent company in a fresh game"""
    game.new_game(SEED)
    return game.create_agent()


def record_bus_demo(game: pyttd.Game, out) -> tuple[list, int, int]:
    """record a small demonstration: a PyAgent company builds a bus route and runs it for 20 days

    returns the recorded commands, the tick the recording ended at and the company's balance then
    """
    import gzip
    import json
    from bus_route import build_bus_route
    from pyttd import TICKS_PER_DAY
    from pyttd.record import CommandRecorder

    game.new_game(SEED)
    agent = game.create_agent()
    api = agent.api
    (out / "saves").mkdir(parents=True)
    game.save(out / "saves" / f"{game.tick:09d}.sav")
    game.step(1)  # a snapshot holds the commands of its own tick, as record_game's are (AIs act within ticks)
    with CommandRecorder() as rec:
        towns = sorted(api.AITownList(), key=api.AITown.GetPopulation, reverse=True)
        dist = lambda t: api.AIMap.DistanceManhattan(api.AITown.GetLocation(towns[0]), api.AITown.GetLocation(t))
        b = min((t for t in towns[1:] if dist(t) >= 15), key=dist)
        assert build_bus_route(agent, towns[0], b, buses=2).ok
        game.step(20 * TICKS_PER_DAY)
        assert api.AIVehicle.SellVehicle(next(iter(api.AIVehicleList()))) is False  # a failed command
        game.step(1)
        cmds = rec.take()
    with gzip.open(out / "commands.jsonl.gz", "wt") as f:
        for c in cmds:
            f.write(json.dumps([c.tick, c.company, c.command, c.ok, c.cost, c.error, c.args]) + "\n")
    (out / "meta.json").write_text(json.dumps({"companies": {str(agent.company): "PyAgent"}}))
    return cmds, game.tick, api.AICompany.GetBankBalance(agent.company)
