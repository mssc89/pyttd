"""connect the biggest town to a neighbour by bus and watch the route for a year"""

import pyttd
from pyttd import observe

from bus_route import build_bus_route

game = pyttd.Game(seed=42)
agent = game.create_agent()
api = agent.api

towns = sorted(api.AITownList(), key=api.AITown.GetPopulation, reverse=True)
home = towns[0]


def distance(t: int) -> int:
    return api.AIMap.DistanceManhattan(api.AITown.GetLocation(home), api.AITown.GetLocation(t))


other = min((t for t in towns[1:] if distance(t) >= 20), key=distance)
print(f"connecting {api.AITown.GetName(home)} and {api.AITown.GetName(other)} ({distance(other)} tiles)")

result = build_bus_route(agent, home, other, buses=3)
if not result.ok:
    raise SystemExit(f"failed: {result.error}")
print(f"built for {result.cost:,}; buses {result.route.vehicles}")

for month in range(12):
    game.step(30 * pyttd.TICKS_PER_DAY)
    f = observe.finances(agent)
    v = observe.vehicles(agent)
    print(f"{game.date}: balance {f['balance']:>10,.0f}  bus profit this year {v.col('profit_this_year').sum():>8,.0f}")
