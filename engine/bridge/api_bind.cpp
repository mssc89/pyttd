/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file api_bind.cpp Python bindings for the Script API: the hand-written part. Most classes are generated from ai/ *.sq.hpp by gen_bindings.py; this file adds the agent functions, the *Mode and AIAccounting scope objects and the lists whose constructors take a Squirrel filter function */

#include "api_bind.h"
#include "depot_base.h"
#include "depot_map.h"
#include "group.h"
#include "industry.h"
#include "signs_base.h"
#include "subsidy_base.h"
#include "town.h"
#include "train.h"
#include "vehiclelist_func.h"
#include "strings_func.h"
#include "script/api/script_accounting.hpp"
#include "script/api/script_basestation.hpp"
#include "script/api/script_companymode.hpp"
#include "script/api/script_execmode.hpp"
#include "script/api/script_sign.hpp"
#include "script/api/script_testmode.hpp"
#include "script/api/script_vehicle.hpp"
#include "compat.h"

using namespace pyttd_bridge;

void RegisterObservations(nb::module_ &m);

/** item indices of all pool items matching a predicate, as a fresh list (values 0) */
template <typename T, typename Pred>
static ListPairs PoolList(Pred pred)
{
	ListPairs pairs;
	for (const T *item : T::Iterate()) {
		if (pred(item)) pairs.emplace_back(item->index.base(), 0);
	}
	return pairs;
}

/* the lists below mirror script_*list.cpp without the optional Squirrel filter function; filter in Python with AIList.Valuate/Keep* instead */

static ListPairs FillTownList() { return Invoke<ListPairs>([] { return PoolList<Town>([](const Town *) { return true; }); }); }
static ListPairs FillIndustryList() { return Invoke<ListPairs>([] { return PoolList<Industry>([](const Industry *) { return true; }); }); }
static ListPairs FillSubsidyList() { return Invoke<ListPairs>([] { return PoolList<Subsidy>([](const Subsidy *) { return true; }); }); }

static ListPairs FillSignList()
{
	return Invoke<ListPairs>([] { return PoolList<Sign>([](const Sign *s) { return ScriptSign::IsValidSign(s->index); }); });
}

static ListPairs FillGroupList()
{
	return Invoke<ListPairs>([] {
		::CompanyID owner = ScriptAccess::GetCompany();
		return PoolList<Group>([owner](const Group *g) { return g->owner == owner; });
	});
}

static ListPairs FillVehicleList()
{
	return Invoke<ListPairs>([] {
		bool is_deity = ScriptCompanyMode::IsDeity();
		::CompanyID owner = ScriptAccess::GetCompany();
		return PoolList<Vehicle>([is_deity, owner](const Vehicle *v) {
			return (is_deity || v->owner == owner) && (v->IsPrimaryVehicle() || (v->type == compat::VEHICLE_TRAIN && ::Train::From(v)->IsFreeWagon()));
		});
	});
}

static ListPairs FillVehicleListStation(int64_t station, std::optional<int64_t> vehicle_type)
{
	return Invoke<ListPairs>([&] {
		ListPairs pairs;
		StationID station_id = static_cast<StationID>(station);
		if (!ScriptBaseStation::IsValidBaseStation(station_id)) return pairs;
		if (vehicle_type.has_value() && (*vehicle_type < ScriptVehicle::VT_RAIL || *vehicle_type > ScriptVehicle::VT_AIR)) return pairs;

		bool is_deity = ScriptCompanyMode::IsDeity();
		::CompanyID owner = ScriptAccess::GetCompany();
		::VehicleType type = vehicle_type.has_value() ? static_cast<::VehicleType>(*vehicle_type) : compat::VEHICLE_INVALID;
		FindVehiclesWithOrder([is_deity, owner, type](const Vehicle *v) { return (is_deity || v->owner == owner) && (type == compat::VEHICLE_INVALID || v->type == type); }, [station_id](const Order *order) { return (order->IsType(OT_GOTO_STATION) || order->IsType(OT_GOTO_WAYPOINT)) && order->GetDestination() == station_id; }, [&pairs](const Vehicle *v) { pairs.emplace_back(v->index.base(), 0); });
		return pairs;
	});
}

/** kinds of scope objects; the values are used by pyttd/api.py */
enum ScopeKind { SCOPE_TEST_MODE, SCOPE_EXEC_MODE, SCOPE_ACCOUNTING };

/** create a scope object for the current agent, like `local mode = AITestMode();` in Squirrel */
static size_t PushScope(int kind)
{
	return Invoke<size_t>([kind] {
		Agent &agent = GetCurrentAgent();
		ScriptObject *obj;
		switch (kind) {
			case SCOPE_TEST_MODE: obj = new ScriptTestMode(); break;
			case SCOPE_EXEC_MODE: obj = new ScriptExecMode(); break;
			case SCOPE_ACCOUNTING: obj = new ScriptAccounting(); break;
			default: throw std::invalid_argument("unknown scope kind");
		}
		obj->AddRef();
		agent.scopes.push_back(obj);
		return agent.scopes.size() - 1;
	});
}

/** destroy the innermost scope object, restoring the previous mode or costs */
static void PopScope(size_t index)
{
	Invoke<void>([index] {
		Agent &agent = GetCurrentAgent();
		if (agent.scopes.empty() || index != agent.scopes.size() - 1) throw std::logic_error("scope objects must be closed innermost first");
		ScriptObject *obj = agent.scopes.back();
		agent.scopes.pop_back();
		obj->Release();
	});
}

static ScriptAccounting &GetAccounting(size_t index)
{
	Agent &agent = GetCurrentAgent();
	ScriptAccounting *acc = index < agent.scopes.size() ? dynamic_cast<ScriptAccounting *>(agent.scopes[index]) : nullptr;
	if (acc == nullptr) throw std::logic_error("not an open AIAccounting");
	return *acc;
}

void RegisterScriptAPI(nb::module_ &m)
{
	nb::register_exception_translator([](const std::exception_ptr &p, void *) {
		try {
			std::rethrow_exception(p);
		} catch (const AgentBusy &e) {
			PyErr_SetString(PyExc_BlockingIOError, e.what());
		}
	});

	m.def("create_agent", [] { return CreateAgent().base(); }, "Create an AI company controlled from Python; returns its company index.");
	m.def("create_client_agent", [] {
		auto state = LockState();
		return CreateClientAgent().base();
	}, "Network client: make the company this client plays into an agent; returns its company index.");
	m.def("attach_agent", [](int company) { return AttachAgent(CompanyID(company)).base(); }, nb::arg("company"), "Register an existing AI company running the stub script (e.g. after loading a savegame) as an agent.");
	m.def("create_observer", [](int company) {
		auto state = LockState();
		return CreateObserver(CompanyID(company)).base();
	}, nb::arg("company"), "A read-only agent for any company (queries answer as that company sees them; commands are refused).");
	m.def("create_controller", [](int company) {
		auto state = LockState();
		return CreateObserver(CompanyID(company), false).base();
	}, nb::arg("company"), "An agent for any company with its own stub script, which can issue commands (e.g. to replay a recording).");
	m.def("pause_scripts", [] {
		auto state = LockState();
		PauseScripts();
	}, "Pause every company's own AI script, so that only agents act.");
	m.def("hand_over", [](int company, const std::string &ai_name) {
		auto state = LockState();
		HandOver(CompanyID(company), ai_name);
	}, nb::arg("company"), nb::arg("ai_name"), "Stop an AI company's script (and forget its agent) and start the AI script ai_name in it.");
	m.def("forget_agents", &ForgetAgents, "Forget all agents; called before a new game or load.");
	m.def("set_agent", [](int company) { SetCurrentAgent(CompanyID(company)); }, nb::arg("company"));
	m.def("agent_ready", [](int company) { return IsAgentReady(CompanyID(company)); }, nb::arg("company"));

	/* raw-command helpers: raw commands and orders name depots and wagons by IDs that the Script API does not list */
	m.def("depot_tile", [](int depot) -> int64_t {
		auto state = LockState();
		const Depot *d = Depot::GetIfValid(DepotID(depot));
		return d == nullptr ? -1 : static_cast<int64_t>(d->xy.base());
	}, nb::arg("depot"), "The tile of a depot by its ID (as in orders), or -1.");
	m.def("depot_at", [](int64_t tile) -> int {
		auto state = LockState();
		if (tile < 0 || static_cast<uint64_t>(tile) >= Map::Size()) return -1;
		TileIndex t(static_cast<uint32_t>(tile));
		if (!IsRailDepotTile(t) && !IsRoadDepotTile(t) && !IsShipDepotTile(t)) return -1;
		return GetDepotIndex(t).base();
	}, nb::arg("tile"), "The ID of the depot on a tile (as orders name it), or -1; hangars are named by their airport's station.");
	/* wagons inside a train are in no vehicle list (only primaries and free-chain heads are); this gives the chain */
	m.def("rail_chain", [](int vehicle) {
		auto state = LockState();
		std::vector<int> ids;
		const Train *t = Train::GetIfValid(VehicleID(vehicle));
		if (t == nullptr) return ids;
		for (const Train *u = t->First(); u != nullptr; u = u->GetNextVehicle()) ids.push_back(u->index.base());
		return ids;
	}, nb::arg("vehicle"), "The vehicles of a rail vehicle's chain, head first (articulated parts left out), or [].");
	/* the game shows a player "cannot reach ..." and sends an AI ScriptEventVehicleLost; this is the flag behind both */
	m.def("vehicle_lost", [](int vehicle) {
		auto state = LockState();
		const Vehicle *v = Vehicle::GetIfValid(VehicleID(vehicle));
		return v != nullptr && v->vehicle_flags.Test(VehicleFlag::PathfinderLost);
	}, nb::arg("vehicle"), "Whether a vehicle's pathfinder is lost (it cannot reach its destination).");

	RegisterObservations(m);

	m.def("push_scope", &PushScope, nb::arg("kind"));
	m.def("pop_scope", &PopScope, nb::arg("index"));
	m.attr("SCOPE_TEST_MODE") = static_cast<int>(SCOPE_TEST_MODE);
	m.attr("SCOPE_EXEC_MODE") = static_cast<int>(SCOPE_EXEC_MODE);
	m.attr("SCOPE_ACCOUNTING") = static_cast<int>(SCOPE_ACCOUNTING);
	m.def("accounting_get_costs", [](size_t index) {
		return Invoke<int64_t>([index] { return static_cast<int64_t>(GetAccounting(index).GetCosts()); });
	});
	m.def("accounting_reset_costs", [](size_t index) { Invoke<void>([index] { GetAccounting(index).ResetCosts(); }); });

	/* like Squirrel valuators, Python valuators may not issue commands */
	m.def("no_commands_begin", [] { _no_commands++; });
	m.def("no_commands_end", [] { _no_commands--; });

	nb::module_ api = m.def_submodule("api", "Script API, mirroring the AI* classes of Squirrel AIs.");
	nb::module_ lists = api.def_submodule("_lists", "Constructors of the AIList subclasses; see pyttd.api.");
	_list_returning = new nb::list();
	api.attr("_list_returning") = *_list_returning;

	RegisterGeneratedAPI(api, lists);

	auto fill = [&lists](const char *name, auto fn, auto... extra) {
		nb::borrow<nb::module_>(lists.attr(name)).def("fill", fn, extra...);
	};
	fill("AITownList", &FillTownList);
	fill("AIIndustryList", &FillIndustryList);
	fill("AISubsidyList", &FillSubsidyList);
	fill("AISignList", &FillSignList);
	fill("AIGroupList", &FillGroupList);
	fill("AIVehicleList", &FillVehicleList);
	fill("AIVehicleList_Station", &FillVehicleListStation, nb::arg("station_id"), nb::arg("vehicle_type") = nb::none());
}
