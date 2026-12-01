"""join a multiplayer server as an ordinary client, found a company and put up a sign

pyttd picks the engine matching the server's OpenTTD version, downloading it if needed. For example, against a dedicated server of an official OpenTTD build:  openttd -D 127.0.0.1:3979 -g Usage: python examples/join_server.py [host:port]
"""

import sys

import pyttd

server = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1:3979"
info = pyttd.server.query(server)
print(f"{info.name!r}: OpenTTD {info.revision}, {info.clients}/{info.clients_max} clients, map {info.map_size}")
game = pyttd.Game.join(server, name="pyttd-bot")
agent = game.create_agent()
api = agent.api
print(f"playing company {agent.company} on {server}, date {game.date}")

api.AICompany.SetName("Python Transport")
town = max(api.AITownList(), key=api.AITown.GetPopulation)
sign = api.AISign.BuildSign(api.AITown.GetLocation(town), "hello from Python")
print(f"sign {api.AISign.GetName(sign)!r} in {api.AITown.GetName(town)}")
game.step(10 * pyttd.TICKS_PER_DAY)
api.AISign.RemoveSign(sign)
game.quit()
