"""road pathfinding and building on top of the Script API

the pathfinder is a plain A* over tiles. Whether a new piece of road can be built between two adjacent tiles is decided by the game itself, with a test-mode AIRoad.BuildRoad (slopes, houses, water, ownership, local authority...), so the result needs no knowledge of OpenTTD's rules. Test mode runs locally and does not use the agent's command slot. Where the straight way on is blocked or sloped, the search also tries bridges and tunnels (pyttd.crossings); a path stores one as two consecutive tiles that are not neighbours (the two ramps)

every function takes the agent it acts for
"""

from __future__ import annotations

import heapq
from dataclasses import dataclass

from . import crossings
from .game import Agent

COST_EXISTING = 1  # following road that is already connected
COST_NEW = 3  # building a new road piece
COST_SLOPE = 2  # extra for a new piece on a sloped tile
COST_TURN = 1  # extra for changing direction (fewer, longer BuildRoad calls)
COST_CROSSING = 4  # per tile of a bridge or tunnel
HEURISTIC_WEIGHT = 2  # times the tile distance: >1 trades path optimality for a faster, greedier search


def _neighbours(tile: int, size_x: int, size_y: int):
    x, y = tile % size_x, tile // size_x
    if x > 1:
        yield tile - 1, 0
    if x < size_x - 2:
        yield tile + 1, 1
    if y > 1:
        yield tile - size_x, 2
    if y < size_y - 2:
        yield tile + size_x, 3


def find_path(agent: Agent, start: int, goal: int, max_nodes: int = 100_000, bridges: bool = True) -> list[int] | None:
    """cheapest road path from `start` to `goal` as a list of tiles, or None

    uses existing connected road where it helps and new road elsewhere; with `bridges`, also bridges and tunnels
    """
    api = agent.api
    Map, Road, Tile = api.AIMap, api.AIRoad, api.AITile
    size_x, size_y = Map.GetMapSizeX(), Map.GetMapSizeY()
    gx, gy = goal % size_x, goal // size_x

    def h(tile: int) -> int:
        return HEURISTIC_WEIGHT * (abs(tile % size_x - gx) + abs(tile // size_x - gy))

    # search states are (tile, direction of arrival): a sloped tile can only be crossed straight, so the cheapest way into a tile is not always one that can continue to the goal. Arriving at the far end of a bridge or tunnel is direction + 4: the road must go on straight
    offsets = (-1, 1, -size_x, size_x)
    start_state = (start, -1)
    came_from: dict[tuple[int, int], tuple[int, int] | None] = {start_state: None}
    cost = {start_state: 0}
    frontier = [(h(start), 0, start_state)]
    expanded = 0
    jumps: dict[tuple[int, int], list] = {}  # (tile, direction) -> crossings from there
    # nested accounting: the estimates of the search are dropped when it closes
    with api.AITestMode(), api.AIAccounting():
        while frontier:
            _, g, state = heapq.heappop(frontier)
            tile, prev_dir = state
            if tile == goal:
                path = []
                while state is not None:
                    path.append(state[0])
                    state = came_from[state]
                return path[::-1]
            if g > cost[state]:
                continue
            expanded += 1
            if expanded > max_nodes:
                break
            # each half-piece is tested on its own, but a corner on a slope is not allowed
            landed = prev_dir >= 4
            arrived = prev_dir % 4 if prev_dir != -1 else -1
            can_turn = Tile.GetSlope(tile) == Tile.SLOPE_FLAT and not landed
            for nxt, direction in _neighbours(tile, size_x, size_y):
                if arrived != -1 and direction != arrived and not can_turn:
                    continue
                if Road.AreRoadTilesConnected(tile, nxt):
                    step = COST_EXISTING
                elif Road.BuildRoad(tile, nxt):
                    step = COST_NEW + (COST_SLOPE if Tile.GetSlope(nxt) != Tile.SLOPE_FLAT else 0)
                else:
                    continue
                if arrived != -1 and direction != arrived:
                    step += COST_TURN
                ng = g + step
                nstate = (nxt, direction)
                if ng < cost.get(nstate, 1 << 60):
                    cost[nstate] = ng
                    came_from[nstate] = state
                    heapq.heappush(frontier, (ng + h(nxt), ng, nstate))
            if bridges and arrived != -1 and not landed and not Road.IsRoadTile(tile):
                # `tile` as a ramp or tunnel entrance, entered straight
                if (tile, arrived) not in jumps:
                    jumps[tile, arrived] = list(crossings.candidates(api, api.AIVehicle.VT_ROAD, tile, offsets[arrived]))
                for end, length in jumps[tile, arrived]:
                    ng = g + COST_CROSSING * (length + 1)
                    nstate = (end, arrived + 4)
                    if ng < cost.get(nstate, 1 << 60):
                        cost[nstate] = ng
                        came_from[nstate] = state
                        heapq.heappush(frontier, (ng + h(end), ng, nstate))
    if bridges and expanded > max_nodes:
        # crossings widen the search; if that runs out of nodes, the plain search may still find a way
        return find_path(agent, start, goal, max_nodes, bridges=False)
    return None


def segments(path: list[int]) -> list[tuple[int, int]]:
    """split a path without crossings into straight (start, end) runs, one BuildRoad call each"""
    if len(path) < 2:
        return []
    runs, start = [], path[0]
    direction = path[1] - path[0]
    for a, b in zip(path[1:], path[2:]):
        if b - a != direction:
            runs.append((start, a))
            start, direction = a, b - a
    runs.append((start, path[-1]))
    return runs


@dataclass
class BuildResult:
    ok: bool
    commands: int = 0
    error: str = ""


def build_path(agent: Agent, path: list[int]) -> BuildResult:
    """build the road along a path found by find_path, skipping parts that already exist. Bridges and tunnels first, then the road between them (up to their ramps)"""
    api = agent.api
    Road = api.AIRoad
    size_x = api.AIMap.GetMapSizeX()
    result = BuildResult(ok=True)
    pieces, first = [], 0
    for k in range(len(path) - 1):
        if crossings.is_jump(api, path[k], path[k + 1]):
            result.commands += 1
            if not crossings.build(api, api.AIVehicle.VT_ROAD, path[k], path[k + 1]):
                return BuildResult(ok=False, commands=result.commands, error=f"{api.AIError.GetLastErrorString()} (crossing {path[k]} - {path[k + 1]})")
            pieces.append(path[first : k + 1])
            first = k + 1
    pieces.append(path[first:])
    for a, b in (run for piece in pieces for run in segments(piece)):
        # runs along x stay within one row (|b - a| < size_x); runs along y step by whole rows
        stride = (1 if abs(b - a) < size_x else size_x) * (1 if b > a else -1)
        tiles = list(range(a, b + stride, stride))
        if all(Road.AreRoadTilesConnected(t, u) for t, u in zip(tiles, tiles[1:])):
            continue
        result.commands += 1
        if Road.BuildRoad(a, b) or api.AIError.GetLastError() == api.AIError.ERR_ALREADY_BUILT:
            continue
        # the run as a whole failed; build it piece by piece, which is what the pathfinder tested
        for t, u in zip(tiles, tiles[1:]):
            if Road.AreRoadTilesConnected(t, u):
                continue
            result.commands += 1
            if not Road.BuildRoad(t, u) and api.AIError.GetLastError() != api.AIError.ERR_ALREADY_BUILT:
                return BuildResult(ok=False, commands=result.commands, error=api.AIError.GetLastErrorString())
    return result
