import pytest

from pyttd import TICKS_PER_DAY, api as raw


def test_company_self(agent):
    api = agent.api
    me = api.AICompany.ResolveCompanyID(api.AICompany.COMPANY_SELF)
    assert me == agent.company
    assert api.AICompany.GetBankBalance(me) > 0


def test_failed_command_sets_error(agent):
    api = agent.api
    api.AIRoad.SetCurrentRoadType(api.AIRoad.ROADTYPE_ROAD)
    ok = api.AIRoad.BuildRoad(api.AIMap.GetTileIndex(1, 1), api.AIMap.GetTileIndex(5, 7))
    assert not ok
    assert api.AIError.GetLastErrorString()


def test_text_arguments(agent):
    api = agent.api
    assert api.AICompany.SetName("Python Transport")
    assert api.AICompany.GetName(agent.company) == "Python Transport"


def test_commands_wait_for_the_slot(agent):
    api = agent.api
    center = api.AITown.GetLocation(next(iter(api.AITownList())))
    tick = agent.game.tick
    sign = api.AISign.BuildSign(center, "one")
    assert api.AISign.IsValidSign(sign)
    # back to back: the second command waits until the agent may act again
    assert api.AISign.SetName(sign, "two")
    assert api.AISign.GetName(sign) == "two"
    assert agent.game.tick > tick


def test_without_auto_wait_commands_are_refused(agent):
    agent.auto_wait = False
    api = agent.api
    center = api.AITown.GetLocation(next(iter(api.AITownList())))
    sign = api.AISign.BuildSign(center, "one")
    with pytest.raises(BlockingIOError):
        api.AISign.SetName(sign, "too fast")
    agent.wait_ready()
    assert api.AISign.SetName(sign, "in time")


def test_two_agents_act_for_their_own_company(game, agent):
    other = game.create_agent()
    assert agent.api.AICompany.SetName("First")
    assert other.api.AICompany.SetName("Second")
    assert agent.api.AICompany.GetName(agent.api.AICompany.COMPANY_SELF) == "First"
    assert other.api.AICompany.GetName(other.api.AICompany.COMPANY_SELF) == "Second"
    # lists are per agent too
    sign = other.api.AISign.BuildSign(other.api.AITown.GetLocation(next(iter(other.api.AITownList()))), "mine")
    assert sign in other.api.AISignList()
    assert sign not in agent.api.AISignList()


def test_lists_and_valuators(agent):
    api = agent.api
    towns = api.AITownList()
    towns.Valuate(api.AITown.GetPopulation)
    towns.KeepTop(3)
    assert towns.Count() == 3
    assert list(towns)[0] == max(api.AITownList(), key=api.AITown.GetPopulation)
    towns.Sort(api.AIList.SORT_BY_ITEM, api.AIList.SORT_ASCENDING)
    assert list(towns) == sorted(towns)
    assert isinstance(towns, raw.AITownList) and isinstance(towns, raw.AIList)


def test_valuators_may_not_issue_commands(agent):
    api = agent.api
    towns = api.AITownList()
    with pytest.raises(RuntimeError):
        towns.Valuate(lambda t: api.AISign.BuildSign(api.AITown.GetLocation(t), "x"))


def test_list_results_and_constructor_arguments(agent):
    api = agent.api
    industry = next(iter(api.AIIndustryList()))
    tiles = api.AITileList_IndustryProducing(industry, 3)
    assert tiles.Count() > 0
    produced = api.AIIndustryType.GetProducedCargo(api.AIIndustry.GetIndustryType(industry))
    assert isinstance(produced, raw.AIList)
    rect = api.AITileList()
    rect.AddRectangle(api.AIMap.GetTileIndex(10, 10), api.AIMap.GetTileIndex(12, 11))
    assert rect.Count() == 6


def test_test_mode_and_accounting(agent):
    api = agent.api
    api.AIRoad.SetCurrentRoadType(api.AIRoad.ROADTYPE_ROAD)
    center = api.AITown.GetLocation(next(iter(api.AITownList())))
    a, b = center + api.AIMap.GetTileIndex(12, 12), center + api.AIMap.GetTileIndex(12, 20)
    agent.wait_ready()
    with api.AITestMode(), api.AIAccounting() as acc:
        ok = api.AIRoad.BuildRoad(a, b)
        api.AIRoad.BuildRoad(a, b)  # no command slot needed in test mode
        cost = acc.GetCosts()
    assert agent.ready
    if ok:
        assert cost > 0
        assert not api.AIRoad.IsRoadTile(a + api.AIMap.GetTileIndex(0, 1))


def test_array_arguments(agent):
    api = agent.api
    center = api.AITown.GetLocation(next(iter(api.AITownList())))
    parts = api.AIRoad.CanBuildConnectedRoadParts(api.AITile.SLOPE_FLAT, [center + 1], center, center - 1)
    assert isinstance(parts, int)


def test_events(agent):
    api = agent.api
    agent.game.step(365 * TICKS_PER_DAY)
    kinds = set()
    while api.AIEventController.IsEventWaiting():
        e = api.AIEventController.GetNextEvent()
        kinds.add(type(e).__name__)
        assert isinstance(e, api.AIEvent)
        if isinstance(e, api.AIEventSubsidyOffer):
            assert api.AIEventSubsidyOffer.Convert(e) is e
            assert api.AIEventVehicleCrashed.Convert(e) is None
    assert kinds


def test_unknown_names(agent):
    with pytest.raises(AttributeError):
        agent.api.AINoSuchClass
    with pytest.raises(AttributeError):
        agent.api.AIRoad.NoSuchFunction
