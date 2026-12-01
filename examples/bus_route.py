"""a bus route between two towns, built from Script API calls and pyttd.roads

a small worked example of composing the API, as a Squirrel AI would: find stop sites, path-find and build the road, build a depot, buy buses and give them orders. The other examples and the tests import it (`from bus_route import build_bus_route`)
"""

from __future__ import annotations

from dataclasses import dataclass, field

from pyttd import Agent, roads


@dataclass
class Route:
    town_a: int
    town_b: int
    station_a: int  # station tiles
    station_b: int
    depot: int
    vehicles: list[int] = field(default_factory=list)


@dataclass
class Result:
    ok: bool
    cost: int = 0
    error: str = ""
    route: Route | None = None


def _area(agent: Agent, center: int, radius: int):
    """tiles around center, nearest first"""
    Map = agent.api.AIMap
    cx, cy = Map.GetTileX(center), Map.GetTileY(center)
    tiles = []
    for dy in range(-radius, radius + 1):
        for dx in range(-radius, radius + 1):
            tile = Map.GetTileIndex(cx + dx, cy + dy)
            if Map.IsValidTile(tile):
                tiles.append((abs(dx) + abs(dy), tile))
    return [t for _, t in sorted(tiles)]


def build_town_bus_stop(agent: Agent, town: int, radius: int = 6) -> int | None:
    """a drive-through bus stop on a straight town road near the centre; returns its tile"""
    api = agent.api
    Road, Map = api.AIRoad, api.AIMap
    row = Map.GetTileIndex(0, 1)
    for tile in _area(agent, api.AITown.GetLocation(town), radius):
        if not Road.IsRoadTile(tile) or Road.IsDriveThroughRoadStationTile(tile):
            continue
        for axis in (1, row):
            if not (Road.AreRoadTilesConnected(tile, tile + axis) and Road.AreRoadTilesConnected(tile, tile - axis)):
                continue
            with api.AITestMode():
                if not Road.BuildDriveThroughRoadStation(tile, tile + axis, Road.ROADVEHTYPE_BUS, api.AIStation.STATION_NEW):
                    continue
            if Road.BuildDriveThroughRoadStation(tile, tile + axis, Road.ROADVEHTYPE_BUS, api.AIStation.STATION_NEW):
                return tile
    return None


def build_depot_near(agent: Agent, tile: int, radius: int = 6) -> int | None:
    """a road depot on a free tile next to connected road near `tile`; returns the depot tile"""
    api = agent.api
    Road, Tile, Map = api.AIRoad, api.AITile, api.AIMap
    row = Map.GetTileIndex(0, 1)
    for spot in _area(agent, tile, radius):
        if not Tile.IsBuildable(spot):
            continue
        for front in (spot + 1, spot - 1, spot + row, spot - row):
            if not Road.IsRoadTile(front) or Road.IsDriveThroughRoadStationTile(front):
                continue
            with api.AITestMode():
                if not (Road.BuildRoadDepot(spot, front) and Road.BuildRoad(spot, front)):
                    continue
            if Road.BuildRoadDepot(spot, front):
                if Road.BuildRoad(spot, front) or api.AIError.GetLastError() == api.AIError.ERR_ALREADY_BUILT:
                    return spot
                api.AITile.DemolishTile(spot)
    return None


def best_bus(agent: Agent) -> int | None:
    """the buildable road vehicle for passengers with the best capacity x speed"""
    api = agent.api
    Engine = api.AIEngine
    buses = [e for e in api.AIEngineList(api.AIVehicle.VT_ROAD) if Engine.IsBuildable(e) and Engine.GetRoadType(e) == api.AIRoad.ROADTYPE_ROAD and api.AICargo.HasCargoClass(Engine.GetCargoType(e), api.AICargo.CC_PASSENGERS)]
    return max(buses, key=lambda e: Engine.GetCapacity(e) * Engine.GetMaxSpeed(e), default=None)


def add_buses(agent: Agent, route: Route, count: int) -> int:
    """buy `count` more buses for a route, sharing the orders of its first bus; returns how many were added"""
    api = agent.api
    Vehicle, Order = api.AIVehicle, api.AIOrder
    engine = best_bus(agent)
    if engine is None:
        return 0
    added = 0
    for _ in range(count):
        v = Vehicle.BuildVehicle(route.depot, engine)
        if not Vehicle.IsValidVehicle(v):
            break
        if route.vehicles:
            ok = Order.ShareOrders(v, route.vehicles[0])
        else:
            ok = Order.AppendOrder(v, route.station_a, Order.OF_NON_STOP_INTERMEDIATE) and Order.AppendOrder(v, route.station_b, Order.OF_NON_STOP_INTERMEDIATE)
        if not ok:
            Vehicle.SellVehicle(v)
            break
        Vehicle.StartStopVehicle(v)
        route.vehicles.append(v)
        added += 1
    return added


def build_bus_route(agent: Agent, town_a: int, town_b: int, buses: int = 2) -> Result:
    """connect two towns by road with a bus stop in each, a depot and `buses` buses"""
    api = agent.api
    api.AIRoad.SetCurrentRoadType(api.AIRoad.ROADTYPE_ROAD)
    with api.AIAccounting() as acc:

        def fail(error: str) -> Result:
            return Result(ok=False, cost=acc.GetCosts(), error=error)

        a = build_town_bus_stop(agent, town_a)
        if a is None:
            return fail(f"no bus stop site in {api.AITown.GetName(town_a)}")
        b = build_town_bus_stop(agent, town_b)
        if b is None:
            return fail(f"no bus stop site in {api.AITown.GetName(town_b)}")

        path = roads.find_path(agent, a, b)
        if path is None:
            return fail("no road path between the towns")
        built = roads.build_path(agent, path)
        if not built.ok:
            return fail(f"building road failed: {built.error}")

        depot = build_depot_near(agent, a)
        if depot is None:
            return fail("no depot site")

        route = Route(town_a, town_b, a, b, depot)
        if add_buses(agent, route, buses) == 0:
            return fail(f"buying buses failed: {api.AIError.GetLastErrorString()}")
        return Result(ok=True, cost=acc.GetCosts(), route=route)
