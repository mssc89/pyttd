"""rail pathfinding and building on top of the Script API

like pyttd.roads: a plain A* in which the game itself decides, with a test-mode AIRail.BuildRail(from, tile, to), whether a piece of track can be laid (slopes, foundations, houses, water, ownership, crossings...). Test mode runs locally and does not use the agent's command slot

a search state is (previous tile, tile, last turn). A piece of track joins the previous tile to the next one through the current tile; a direction change is a curve piece. Two curves the same way on consecutive tiles make a 90 degree turn, which trains take very slowly (or not at all with pf.forbid_90_deg), so the search does not allow them; alternating curves make diagonal track, which is fine. Where the straight way on is blocked or sloped, the search also tries bridges and tunnels (pyttd.crossings); a path stores one as two consecutive tiles that are not neighbours (the two ramps)

every function takes the agent it acts for
"""

from __future__ import annotations

import heapq
from dataclasses import dataclass

from . import crossings
from .game import Agent

COST_NEW = 3  # a new piece of track
COST_EXISTING = 1  # a piece that is already there (our own track)
COST_SLOPE = 3  # extra for a piece on a sloped tile (foundations, slower trains)
COST_TURN = 2  # extra for a curve
COST_CROSSING = 5  # per tile of a bridge or tunnel (they cost more to build than track)
HEURISTIC_WEIGHT = 2  # times the tile distance: >1 trades optimality for a faster, greedier search


@dataclass
class RailPath:
    """tiles from the tile before the first new piece to the tile after the last one

    tiles[0] and tiles[-1] are only connected to (e.g. station ends); track is laid on tiles[1:-1], except on bridge ramps and tunnel ends: two consecutive tiles that are not neighbours
    """

    tiles: list[int]


def _turn(size_x: int, a: int, b: int, c: int) -> int:
    """turn at b going a -> b -> c: 0 straight, +1 / -1 for the two curve senses"""
    d1, d2 = b - a, c - b
    if d1 == d2:
        return 0
    v = lambda d: (1, 0) if d == 1 else (-1, 0) if d == -1 else (0, 1) if d == size_x else (0, -1)
    (x1, y1), (x2, y2) = v(d1), v(d2)
    return 1 if x1 * y2 - y1 * x2 > 0 else -1


def find_path(agent: Agent, start_from: int, start: int, goal: int, goal_to: int, max_nodes: int = 200_000, bridges: bool = True) -> RailPath | None:
    """cheapest track from `start` (entered from `start_from`) to `goal` (leaving towards `goal_to`), or None

    `start_from` and `goal_to` are typically the end tiles of two stations, and `start` and `goal` the tiles just outside them. With `bridges`, bridges and tunnels are allowed
    """
    api = agent.api
    Map, Rail, Tile, Error = api.AIMap, api.AIRail, api.AITile, api.AIError
    size_x, size_y = Map.GetMapSizeX(), Map.GetMapSizeY()
    gx, gy = goal % size_x, goal // size_x

    def h(tile: int) -> int:
        return HEURISTIC_WEIGHT * (abs(tile % size_x - gx) + abs(tile // size_x - gy))

    def piece(a: int, b: int, c: int) -> int | None:
        """cost of the track a -> b -> c on tile b, or None if it cannot be there"""
        if Rail.AreTilesConnected(a, b, c):
            return COST_EXISTING
        if not Rail.BuildRail(a, b, c):
            if Error.GetLastError() != Error.ERR_ALREADY_BUILT:
                return None
        return COST_NEW + (COST_SLOPE if Tile.GetSlope(b) != Tile.SLOPE_FLAT else 0)

    def neighbours(tile: int):
        x, y = tile % size_x, tile // size_x
        if x > 1:
            yield tile - 1
        if x < size_x - 2:
            yield tile + 1
        if y > 1:
            yield tile - size_x
        if y < size_y - 2:
            yield tile + size_x

    start_state = (start_from, start, 0)
    came_from: dict[tuple, tuple | None] = {start_state: None}
    cost = {start_state: 0}
    frontier = [(h(start), 0, start_state)]
    expanded = 0
    jumps: dict[tuple[int, int], list] = {}  # (tile, direction) -> crossings from there
    with api.AITestMode(), api.AIAccounting():  # estimates of the search are dropped
        while frontier:
            _, g, state = heapq.heappop(frontier)
            prev, tile, last_turn = state
            if g > cost[state]:
                continue
            if tile == goal:
                turn = _turn(size_x, prev, tile, goal_to)
                if not (turn and turn == last_turn) and piece(prev, tile, goal_to) is not None:
                    path = [goal_to]
                    while state is not None:
                        path.append(state[1])
                        last = state
                        state = came_from[state]
                        if state is not None and last[0] != state[1]:
                            path.append(last[0])  # the far end of a crossing that starts at state[1]
                    path.append(last[0])
                    return RailPath(path[::-1])
                continue
            expanded += 1
            if expanded > max_nodes:
                break
            for nxt in neighbours(tile):
                if nxt == prev:
                    continue
                turn = _turn(size_x, prev, tile, nxt)
                if turn and turn == last_turn:
                    continue  # a 90 degree turn
                step = piece(prev, tile, nxt)
                if step is None:
                    continue
                if turn:
                    step += COST_TURN
                ng = g + step
                nstate = (tile, nxt, turn)
                if ng < cost.get(nstate, 1 << 60):
                    cost[nstate] = ng
                    came_from[nstate] = state
                    heapq.heappush(frontier, (ng + h(nxt), ng, nstate))
            if bridges and tile != start:
                # `tile` as a ramp or tunnel entrance, entered straight from prev; the search goes on from the tile after the far end, whose track must lead straight away from it
                d = tile - prev
                if (tile, d) not in jumps:
                    jumps[tile, d] = list(crossings.candidates(api, api.AIVehicle.VT_RAIL, tile, d))
                for end, length in jumps[tile, d]:
                    after = end + d
                    if not Map.IsValidTile(after) or Map.DistanceManhattan(after, end) != 1:
                        continue
                    ng = g + COST_CROSSING * (length + 1)
                    nstate = (end, after, 0)
                    if ng < cost.get(nstate, 1 << 60):
                        cost[nstate] = ng
                        came_from[nstate] = state
                        heapq.heappush(frontier, (ng + h(after), ng, nstate))
    if bridges and expanded > max_nodes:
        # crossings widen the search; if that runs out of nodes, the plain search may still find a way
        return find_path(agent, start_from, start, goal, goal_to, max_nodes, bridges=False)
    return None


@dataclass
class BuildResult:
    ok: bool
    commands: int = 0
    error: str = ""


def build_path(agent: Agent, path: RailPath) -> BuildResult:
    """lay the track of a path found by find_path, skipping pieces that already exist"""
    api = agent.api
    Rail, Error = api.AIRail, api.AIError
    t = path.tiles
    result = BuildResult(ok=True)
    ramps = set()
    for k in range(1, len(t) - 2):
        if crossings.is_jump(api, t[k], t[k + 1]):
            ramps.update((k, k + 1))
            result.commands += 1
            if not crossings.build(api, api.AIVehicle.VT_RAIL, t[k], t[k + 1]):
                return BuildResult(ok=False, commands=result.commands, error=f"{Error.GetLastErrorString()} (crossing {t[k]} - {t[k + 1]})")
    i = 1
    while i < len(t) - 1:
        if i in ramps:
            i += 1
            continue
        # the longest straight run from t[i]: one BuildRail(from, tile, to) lays all of it
        j = i
        while j + 1 < len(t) - 1 and t[j + 1] - t[j] == t[i] - t[i - 1] and t[j + 2] - t[j + 1] == t[i] - t[i - 1]:
            j += 1
        if Rail.AreTilesConnected(t[i - 1], t[i], t[i + 1]) and j == i:
            i += 1
            continue
        result.commands += 1
        if j > i and Rail.BuildRail(t[i - 1], t[i], t[j + 1]):
            i = j + 1
            continue
        # one piece at a time, which is what the pathfinder tested
        for k in range(i, j + 1):
            if Rail.AreTilesConnected(t[k - 1], t[k], t[k + 1]):
                continue
            result.commands += 1
            if not Rail.BuildRail(t[k - 1], t[k], t[k + 1]) and Error.GetLastError() != Error.ERR_ALREADY_BUILT:
                return BuildResult(ok=False, commands=result.commands, error=f"{Error.GetLastErrorString()} at {t[k]}")
        i = j + 1
    return result
