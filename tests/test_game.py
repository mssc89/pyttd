import pytest

from pathlib import Path

import pyttd
from pyttd import TICKS_PER_DAY


def test_step_and_date(game):
    game.new_game(42)
    tick, date = game.tick, game.date
    game.step(TICKS_PER_DAY * 31)
    assert game.tick == tick + TICKS_PER_DAY * 31
    assert game.date > date
    assert game.map_size[0] > 0 and game.map_size[1] > 0


def test_save_load(game, tmp_path: Path):
    game.new_game(42)
    game.step(10 * TICKS_PER_DAY)
    save = tmp_path / "test.sav"
    saved_at = game.date
    game.save(save)
    game.step(30 * TICKS_PER_DAY)
    game.load(save)
    assert game.date == saved_at


def test_new_game_seed_is_deterministic(game):
    game.new_game(7)
    a = game.create_agent()
    towns_a = sorted(a.api.AITown.GetName(t) for t in a.api.AITownList())
    game.new_game(7)
    b = game.create_agent()
    towns_b = sorted(b.api.AITown.GetName(t) for t in b.api.AITownList())
    assert towns_a == towns_b


def test_console(game):
    assert game.console('echo "hello console"') == "hello console"


def test_private_home(game):
    assert (pyttd.home() / "openttd.cfg").parent.is_dir()
    assert "pyttd-test-" in str(pyttd.home())


def test_only_one_engine(game):
    import pytest

    with pytest.raises(RuntimeError):
        pyttd.Game(seed=1)


def test_version():
    assert pyttd.OPENTTD_VERSION.count(".") >= 1


def test_new_game_settings(game):
    game.new_game(5, settings={"game_creation.landscape": "arctic", "game_creation.map_x": 7, "game_creation.starting_year": 1990})
    try:
        assert game.map_size == (128, 256) and game.date[0] == 1990
        assert "arctic" in game.console("setting game_creation.landscape")
        with pytest.raises(ValueError):
            game.new_game(5, settings={"game_creation.landscape": "moon"})
    finally:
        game.new_game(0, settings={"game_creation.landscape": "temperate", "game_creation.map_x": 8, "game_creation.starting_year": 1950})
