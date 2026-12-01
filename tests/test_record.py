from pyttd import TICKS_PER_DAY
from pyttd.record import CommandRecorder, command_names


def test_records_agent_commands(agent):
    api = agent.api
    other = agent.game.create_agent()
    assert other.api.AICompany.SetName("Taken Co")
    town = next(iter(api.AITownList()))
    with CommandRecorder() as rec:
        assert api.AICompany.SetName("Recorded Co")
        with api.AITestMode():  # estimates are not recorded
            api.AITile.DemolishTile(api.AITown.GetLocation(town))
        assert not api.AICompany.SetName("Taken Co")  # fails in the command: recorded with its error
        agent.game.step(TICKS_PER_DAY)
        cmds = [c for c in rec.take() if c.company == agent.company]
    assert [(c.name, c.ok, c.args) for c in cmds] == [("RenameCompany", True, ("Recorded Co",)), ("RenameCompany", False, ("Taken Co",))]
    assert cmds[1].error == api.AIError.GetLastError() != 0
    assert "BuildRoad" in command_names() and "InsertOrder" in command_names()


def test_recording_stops(agent):
    with CommandRecorder() as rec:
        pass
    agent.api.AICompany.SetName("Not Recorded")
    assert rec.take() == []


def test_replay_reproduces_a_route(game):
    """recorded commands, issued again as raw commands in the same game, rebuild the same thing"""
    import pytest
    from bus_route import build_bus_route

    def build_and_run(cmds=None):
        game.new_game(42)
        agent = game.create_agent()
        api = agent.api
        with CommandRecorder() as rec:
            if cmds is None:
                towns = sorted(api.AITownList(), key=api.AITown.GetPopulation, reverse=True)
                b = min((t for t in towns[1:] if api.AIMap.DistanceManhattan(api.AITown.GetLocation(towns[0]), api.AITown.GetLocation(t)) >= 15), key=lambda t: api.AIMap.DistanceManhattan(api.AITown.GetLocation(towns[0]), api.AITown.GetLocation(t)))
                assert build_bus_route(agent, towns[0], b, buses=2).ok
            else:
                # each command does what it did when recorded, failures included
                assert [agent.do_command(c.command, c.args) for c in cmds] == [c.ok for c in cmds]
            game.step(1)
            recorded = [c for c in rec.take() if c.company == agent.company]
        game.step(30 * TICKS_PER_DAY)
        return recorded, api.AICompany.GetBankBalance(agent.company), len(list(api.AIVehicleList()))

    cmds, balance, vehicles = build_and_run()
    replayed, balance2, vehicles2 = build_and_run(cmds)
    assert [(c.name, c.args) for c in replayed] == [(c.name, c.args) for c in cmds]
    assert (balance2, vehicles2) == (balance, vehicles) and vehicles == 2

    agent = game.create_agent()
    with pytest.raises(ValueError):
        agent.do_command("ChangeBankBalance", (0, 10**6, 0, 0))  # game-script only


def test_arg_kinds_and_ai_commands():
    from pyttd.record import AI_COMMANDS, arg_kinds

    kinds = arg_kinds("BuildVehicle")
    # the cargo argument is a plain number before OpenTTD 16 and a CargoType enum from 16 on
    assert kinds[:3] + kinds[4:] == ("tile", "engine", "bool", "client") and kinds[3] in ("int", "enum:CargoType")
    assert arg_kinds("InsertOrder") == ("vehicle", "int", "order")
    assert command_names().index("BuildRailroadTrack") in AI_COMMANDS
    assert command_names().index("ChangeBankBalance") not in AI_COMMANDS


def test_observer_reads_but_cannot_act(agent, tmp_path):
    import pytest
    from pyttd import observe

    game = agent.game
    assert agent.api.AICompany.SetName("Observed Co")
    with pytest.raises(RuntimeError):
        game.observe_company(agent.company)  # an agent's own company: use the agent
    game.step(1)
    game.save(tmp_path / "observed.sav")
    game.load(tmp_path / "observed.sav")  # the company is now run by its (stub) AI, not an agent
    view = game.observe_company(agent.company)
    assert view.api.AICompany.GetName(agent.company) == "Observed Co"
    assert observe.tiles(view).shape[1:] == game.map_size[::-1]
    with pytest.raises(RuntimeError, match="only observed"):
        view.api.AICompany.SetName("Hijacked")
    game.step(1)
    assert view.api.AICompany.GetName(agent.company) == "Observed Co"
