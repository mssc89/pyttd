"""bulk observations for learning agents

everything here is assembled from Script API queries an AI could make itself, so observations keep AI parity. The per-tile grids are computed in C++ in one call (`_openttd.tile_channels`, `_openttd.tile_features`, `_openttd.network_links`, `_openttd.network_components`); the entity tables are small and built from ordinary API calls. Every function takes the agent it observes for

tiles() is a compact, agent-relative grid; features() is the full one (rail tracks, signals, depots, station and crossing kinds, road links, terrain, ...), with absolute company indices
"""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np

from ._engine import _openttd
from .game import Agent


def __getattr__(name: str):
    # TILE_CHANNELS / TILE_FEATURES: the channel names of tiles() / features(), in order; read from the engine on first use
    if name in ("TILE_CHANNELS", "TILE_FEATURES"):
        value = globals()[name] = list(getattr(_openttd, name))
        return value
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


def tiles(agent: Agent) -> np.ndarray:
    """the map as a (channels, height, width) uint8 array; channel names in TILE_CHANNELS"""
    _openttd.set_agent(agent.company)
    return _openttd.tile_channels()


def features(agent: Agent, x0: int = 0, y0: int = 0, w: int = -1, h: int = -1) -> np.ndarray:
    """the full per-tile features of a rectangle of the map (default: all of it) as a (features, h, w) uint8 array; feature names in TILE_FEATURES

    owner is the company index (255: none), station / depot / crossing / water / ground are kinds (see the engine's TILE_FEATURES docs), rail_tracks are ScriptRail RailTrack bits, signals and road_links are per-direction bits. Values do not depend on the observing agent; reading a small rectangle after a command is a cheap way to keep a map up to date
    """
    _openttd.set_agent(agent.company)
    return _openttd.tile_features(x0, y0, w, h)


def network_links(agent: Agent) -> tuple[np.ndarray, list[tuple[int, int, int]]]:
    """how neighbouring tiles of the road and rail networks join: a (2, height, width) uint8 array (plane 0 road, 1 rail) of bits 1 (has road / rail), 2 (joined to x + 1), 4 (joined to y + 1), and the bridges and tunnels as (network, tile, other end tile)

    rail tiles join where both have a track piece reaching the shared edge (a depot only through its front, a bridge or tunnel end only on its open side); whether a train can turn between two pieces on one tile is not checked
    """
    _openttd.set_agent(agent.company)
    return _openttd.network_links()


def network_components(agent: Agent) -> np.ndarray:
    """the connected pieces of the road and of the rail network under network_links' rules, as a (2, height, width) int32 array of labels (0, 1, ... per piece, numbered by first tile; -1 where there is no road / rail)"""
    _openttd.set_agent(agent.company)
    return _openttd.network_components()


@dataclass
class Table:
    """rows of entities with named float64 columns"""

    columns: list[str]
    data: np.ndarray

    def __len__(self) -> int:
        return len(self.data)

    def col(self, name: str) -> np.ndarray:
        return self.data[:, self.columns.index(name)]


def _table(columns: list[str], rows: list[list[float]]) -> Table:
    data = np.asarray(rows, dtype=np.float64).reshape(len(rows), len(columns))
    return Table(columns, data)


def _passengers(api) -> int:
    return next((c for c in api.AICargoList() if api.AICargo.HasCargoClass(c, api.AICargo.CC_PASSENGERS)), -1)


def towns(agent: Agent) -> Table:
    api = agent.api
    Town, Map = api.AITown, api.AIMap
    pax = _passengers(api)
    me = api.AICompany.ResolveCompanyID(api.AICompany.COMPANY_SELF)
    rows = []
    for t in api.AITownList():
        loc = Town.GetLocation(t)
        rows.append([t, Map.GetTileX(loc), Map.GetTileY(loc), Town.GetPopulation(t), Town.GetHouseCount(t), Town.GetLastMonthProduction(t, pax), Town.GetLastMonthTransportedPercentage(t, pax), Town.GetRating(t, me)])
    return _table(["id", "x", "y", "population", "houses", "pax_produced", "pax_transported_pct", "rating"], rows)


def industries(agent: Agent) -> Table:
    api = agent.api
    Ind, Map = api.AIIndustry, api.AIMap
    rows = []
    for i in api.AIIndustryList():
        loc = Ind.GetLocation(i)
        produced = list(api.AICargoList_IndustryProducing(i))[:2] + [-1, -1]
        amounts = [Ind.GetLastMonthProduction(i, c) if c >= 0 else 0 for c in produced[:2]]
        transported = [Ind.GetLastMonthTransportedPercentage(i, c) if c >= 0 else 0 for c in produced[:2]]
        rows.append([i, Ind.GetIndustryType(i), Map.GetTileX(loc), Map.GetTileY(loc), produced[0], amounts[0], transported[0], produced[1], amounts[1], transported[1]])
    return _table(["id", "type", "x", "y", "cargo0", "produced0", "transported0_pct", "cargo1", "produced1", "transported1_pct"], rows)


def vehicles(agent: Agent) -> Table:
    """the agent's own vehicles"""
    api = agent.api
    V, Map = api.AIVehicle, api.AIMap
    rows = []
    for v in api.AIVehicleList():
        loc = V.GetLocation(v)
        cargo = api.AIEngine.GetCargoType(V.GetEngineType(v))
        rows.append([v, V.GetVehicleType(v), Map.GetTileX(loc), Map.GetTileY(loc), V.GetState(v), V.GetAge(v), V.GetProfitThisYear(v), V.GetProfitLastYear(v), V.GetCurrentValue(v), V.GetCargoLoad(v, cargo), V.GetCapacity(v, cargo)])
    return _table(["id", "type", "x", "y", "state", "age", "profit_this_year", "profit_last_year", "value", "load", "capacity"], rows)


def stations(agent: Agent) -> Table:
    """the agent's own stations, with passenger figures"""
    api = agent.api
    S, Map = api.AIStation, api.AIMap
    pax = _passengers(api)
    rows = []
    for s in api.AIStationList(api.AIStation.STATION_ANY):
        loc = S.GetLocation(s)
        rows.append([s, Map.GetTileX(loc), Map.GetTileY(loc), S.GetCargoWaiting(s, pax), S.GetCargoRating(s, pax)])
    return _table(["id", "x", "y", "pax_waiting", "pax_rating"], rows)


def finances(agent: Agent) -> dict[str, float]:
    api = agent.api
    C = api.AICompany
    me = C.ResolveCompanyID(C.COMPANY_SELF)
    return {
        "balance": C.GetBankBalance(me),
        "loan": C.GetLoanAmount(),
        "max_loan": C.GetMaxLoanAmount(),
        # the current quarter is unfinished and reads 1; use the last finished one
        "value": C.GetQuarterlyCompanyValue(me, C.CURRENT_QUARTER + 1),
    }
