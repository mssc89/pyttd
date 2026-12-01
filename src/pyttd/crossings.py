"""bridges and tunnels for the rail and road pathfinders

a crossing is a jump in a path: from a ramp or tunnel entrance `start`, entered straight in direction `d` (a tile offset), to the other end `end = start + k * d`. The pathfinders offer crossings only where the straight way on is blocked or sloped, and the game decides with a test-mode build whether one fits (heights, water, what is underneath). A path stores a crossing as two consecutive tiles that are not neighbours: `start`, then `end`

every function takes the agent's API and uses only Script API calls
"""

from __future__ import annotations

MAX_BRIDGE = 12  # tiles from ramp to ramp
MAX_TUNNEL = 16


def _in_map(api, tile: int) -> bool:
    Map = api.AIMap
    x, y = Map.GetTileX(tile), Map.GetTileY(tile)
    return 1 <= x < Map.GetMapSizeX() - 1 and 1 <= y < Map.GetMapSizeY() - 1


def _bridge_type(api, length: int) -> int | None:
    """the fastest bridge type for a bridge of `length` tiles (ramps included)"""
    Bridge = api.AIBridge
    types = list(api.AIBridgeList_Length(length))
    return max(types, key=Bridge.GetMaxSpeed, default=None)


def is_jump(api, a: int, b: int) -> bool:
    """whether consecutive path tiles a, b are a crossing rather than neighbours"""
    return api.AIMap.DistanceManhattan(a, b) > 1


def candidates(api, vehicle_type: int, start: int, d: int):
    """(end, length) of the tunnel and the shortest bridge that can start at `start` going in direction `d`, in test mode. Only offered when the next tile is not plain buildable flat land"""
    Tile, Bridge, Tunnel = api.AITile, api.AIBridge, api.AITunnel
    nxt = start + d
    if not _in_map(api, nxt):
        return
    if Tile.IsBuildable(nxt) and Tile.GetSlope(nxt) == Tile.SLOPE_FLAT:
        return
    if Tile.GetSlope(start) != Tile.SLOPE_FLAT:
        end = Tunnel.GetOtherTunnelEnd(start)
        if end != start and _in_map(api, end) and (end - start) % d == 0 and 2 <= (end - start) // d <= MAX_TUNNEL:
            if Tunnel.BuildTunnel(vehicle_type, start):
                yield end, (end - start) // d
    for k in range(2, MAX_BRIDGE + 1):
        end = start + k * d
        if not _in_map(api, end):
            break
        if Tile.IsWaterTile(end):
            continue  # a bridge cannot end in water
        bt = _bridge_type(api, k + 1)
        if bt is not None and Bridge.BuildBridge(vehicle_type, bt, start, end):
            yield end, k
            return


def build(api, vehicle_type: int, start: int, end: int) -> bool:
    """build the crossing from `start` to `end` (a tunnel if one leads there, else a bridge)"""
    Tile, Bridge, Tunnel, Map = api.AITile, api.AIBridge, api.AITunnel, api.AIMap
    if Tunnel.IsTunnelTile(start) and Tunnel.GetOtherTunnelEnd(start) == end:
        return True
    if Bridge.IsBridgeTile(start) and Bridge.GetOtherBridgeEnd(start) == end:
        return True
    if Tile.GetSlope(start) != Tile.SLOPE_FLAT and Tunnel.GetOtherTunnelEnd(start) == end:
        if Tunnel.BuildTunnel(vehicle_type, start):
            return True
    bt = _bridge_type(api, Map.DistanceManhattan(start, end) + 1)
    return bt is not None and Bridge.BuildBridge(vehicle_type, bt, start, end)
