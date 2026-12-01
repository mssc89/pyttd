"""recording what scripts do: every command a Squirrel AI, game script or agent executes

the record is at the level of OpenTTD commands (BuildRoad, BuildRailStation, InsertOrder...), the same commands an agent's Script API calls turn into, so a recorded Squirrel AI is a demonstration in the agent's own action language:

    with CommandRecorder(game) as rec:
        game.step(365 * TICKS_PER_DAY)
        for cmd in rec.take():
            print(cmd.company, cmd.name, cmd.args, cmd.ok)

cost estimates (test mode) are not recorded; failed commands are, with their error
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from functools import cache

from ._engine import _openttd

__all__ = ["AI_COMMANDS", "Command", "CommandRecorder", "arg_kinds", "command_names"]


@cache
def command_names() -> tuple[str, ...]:
    """command names by command number, without OpenTTD's "Cmd" prefix (e.g. "BuildRoad")"""
    return tuple(n.removeprefix("Cmd") for n in _openttd.command_names())


def __getattr__(name: str):
    # AI_COMMANDS: the command numbers agents may issue (Agent.do_command); read from the engine on first use
    if name == "AI_COMMANDS":
        value = globals()["AI_COMMANDS"] = frozenset(_openttd.ai_commands())
        return value
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


_ID_KINDS = {"TileIndexTag": "tile", "VehicleIDTag": "vehicle", "StationIDTag": "station", "EngineIDTag": "engine", "GroupIDTag": "group", "TownIDTag": "town", "CompanyIDTag": "company", "SignIDTag": "sign"}


def _kind(type_name: str) -> str:
    for tag, kind in _ID_KINDS.items():
        if tag in type_name:
            return kind
    if "basic_string" in type_name:
        return "string"
    if type_name.startswith("OverflowSafeInt"):
        return "money"
    if type_name in ("bool", "Order", "ClientID"):
        return {"bool": "bool", "Order": "order", "ClientID": "client"}[type_name]
    if type_name == "VehicleListIdentifier":
        return "vehicle_list"
    if m := re.match(r"EnumBitSet<(\w+),", type_name):
        return f"flags:{m.group(1)}"
    if re.fullmatch(r"(short |long )?(unsigned )?(char|short|int|long)( int)?", type_name):
        return "int"
    return f"enum:{type_name}"


@cache
def arg_kinds(command: int | str) -> tuple[str, ...]:
    """what each argument of a command is: "tile", "vehicle", "station", "engine", "group", "town", "company", "sign", "money", "bool", "string", "order", "vehicle_list", "client", "int" (a plain number), "enum:<Name>" or "flags:<Name>" """
    cmd = command_names().index(command) if isinstance(command, str) else command
    return tuple(_kind(t) for t in _openttd.command_signatures()[cmd])


@dataclass(frozen=True, slots=True)
class Command:
    tick: int
    company: int
    command: int  # command number; see command_names()
    ok: bool
    cost: int
    error: int  # AIError.ERR_* code when the command failed, else 0
    args: tuple  # ints, strings, and tuples of ints for orders and vehicle lists

    @property
    def name(self) -> str:
        return command_names()[self.command]


class CommandRecorder:
    """records the commands scripts execute while it is open (one recorder at a time)"""

    def __init__(self, game=None):
        self.game = game

    def __enter__(self) -> CommandRecorder:
        _openttd.record_commands(True)
        return self

    def __exit__(self, *exc) -> None:
        _openttd.record_commands(False)

    def take(self) -> list[Command]:
        """commands recorded since the last call"""
        return [Command(tick, company, cmd, ok, cost, error, tuple(tuple(a) if isinstance(a, list) else a for a in args)) for tick, company, cmd, ok, cost, error, args in _openttd.take_commands()]
