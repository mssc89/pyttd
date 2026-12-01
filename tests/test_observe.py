import numpy as np

from pyttd import observe


def test_tiles(agent):
    grid = observe.tiles(agent)
    x, y = agent.game.map_size
    assert grid.shape == (len(observe.TILE_CHANNELS), y, x)
    assert grid.dtype == np.uint8
    assert grid.any()


def test_tables(agent):
    towns = observe.towns(agent)
    assert len(towns) == agent.api.AITownList().Count()
    assert (towns.col("population") > 0).all()
    assert len(observe.industries(agent)) > 0
    assert len(observe.vehicles(agent)) == 0
    assert len(observe.stations(agent)) == 0


def test_finances(agent):
    f = observe.finances(agent)
    assert f["balance"] > 0 and f["max_loan"] > 0
