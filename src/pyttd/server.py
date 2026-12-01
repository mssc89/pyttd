"""ask an OpenTTD multiplayer server about itself, without joining or loading an engine

    info = pyttd.server.query("example.org")
    info.revision          # "15.3": the OpenTTD version a client needs to join

this is the request the in-game server list makes (PACKET_CLIENT_GAME_INFO on the game port)
"""

from __future__ import annotations

import socket
import struct
from dataclasses import dataclass

__all__ = ["ServerInfo", "parse_address", "query"]

DEFAULT_PORT = 3979
_SERVER_FULL, _SERVER_BANNED, _SERVER_GAME_INFO, _CLIENT_GAME_INFO = 0, 1, 6, 7
_LANDSCAPES = ("temperate", "arctic", "tropic", "toyland")


@dataclass(frozen=True)
class ServerInfo:
    name: str
    revision: str  # OpenTTD version, e.g. "15.3"; clients must run the same
    password: bool
    dedicated: bool
    clients: int
    clients_max: int
    companies: int
    companies_max: int
    spectators: int
    map_size: tuple[int, int]
    landscape: str
    calendar_date: int  # days since year 0, as OpenTTD counts them
    ticks_playing: int
    game_script: str  # name of the game script, "" if none
    newgrfs: int


def parse_address(server: str) -> tuple[str, int]:
    """"host", "host:port", "[v6]:port" -> (host, port); a "#company" suffix is ignored"""
    server = server.split("#", 1)[0]
    if server.startswith("["):
        host, _, rest = server[1:].partition("]")
        return host, int(rest[1:]) if rest.startswith(":") else DEFAULT_PORT
    if server.count(":") == 1:
        host, port = server.split(":")
        return host, int(port)
    return server, DEFAULT_PORT


class _Reader:
    def __init__(self, data: bytes):
        self.data, self.pos = data, 0

    def take(self, fmt: str):
        values = struct.unpack_from("<" + fmt, self.data, self.pos)
        self.pos += struct.calcsize("<" + fmt)
        return values[0] if len(values) == 1 else values

    def string(self) -> str:
        end = self.data.index(b"\0", self.pos)
        s = self.data[self.pos : end].decode("utf-8", errors="replace")
        self.pos = end + 1
        return s


def _parse(payload: bytes) -> ServerInfo:
    r = _Reader(payload)
    version = r.take("B")
    ticks = r.take("Q") if version >= 7 else 0
    grf_format = r.take("B") if version >= 6 else 0
    game_script = ""
    if version >= 5:
        r.take("I")
        game_script = r.string()
    newgrfs = 0
    if version >= 4:
        newgrfs = r.take("B")
        for _ in range(newgrfs):
            if grf_format == 2:  # lookup table index
                r.take("I")
            else:  # GRF ID + MD5, and with format 1 the name
                r.take("I16s")
                if grf_format == 1:
                    r.string()
    date = 0
    if version >= 3:
        date, _start = r.take("II")
    companies_max = companies_on = 0
    if version >= 2:
        companies_max, companies_on, _ = r.take("BBB")
    name = r.string()
    revision = r.string()
    password = bool(r.take("B"))
    clients_max, clients_on, spectators = r.take("BBB")
    width, height = r.take("HH")
    landscape = r.take("B")
    dedicated = bool(r.take("B"))
    return ServerInfo(name=name, revision=revision, password=password, dedicated=dedicated, clients=clients_on, clients_max=clients_max, companies=companies_on, companies_max=companies_max, spectators=spectators, map_size=(width, height), landscape=_LANDSCAPES[landscape] if landscape < len(_LANDSCAPES) else str(landscape), calendar_date=date, ticks_playing=ticks, game_script=game_script, newgrfs=newgrfs)


def _recv_exact(sock: socket.socket, n: int) -> bytes:
    buf = b""
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("the server closed the connection")
        buf += chunk
    return buf


def query(server: str, *, timeout: float = 10.0) -> ServerInfo:
    """ask the server at "host[:port]" for its game info (name, OpenTTD version, map, players)"""
    host, port = parse_address(server)
    with socket.create_connection((host, port), timeout=timeout) as sock:
        sock.sendall(struct.pack("<HB", 3, _CLIENT_GAME_INFO))
        while True:
            size, kind = struct.unpack("<HB", _recv_exact(sock, 3))
            payload = _recv_exact(sock, size - 3)
            if kind == _SERVER_GAME_INFO:
                return _parse(payload)
            if kind == _SERVER_FULL:
                raise ConnectionRefusedError(f"{server} is full")
            if kind == _SERVER_BANNED:
                raise ConnectionRefusedError(f"{server} has banned this address")
