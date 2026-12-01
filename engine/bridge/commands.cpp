/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file commands.cpp raw commands for agents: an agent issues an OpenTTD command (the kind pyttd.record records) directly, through the same script path, rate limit and suspension as its Script API calls. Only the commands the AI Script API itself can issue are allowed */

#include "command_args.h"
#include "agent.h"
#include "compat.h"


namespace nb = nanobind;

namespace pyttd_bridge {

/** the commands reachable from the AI Script API (not game-script-only ones such as goals or story pages), by the name of their command function, which stays the same across OpenTTD versions */
static constexpr std::string_view AI_COMMANDS[] = {"CmdAddVehicleGroup", "CmdAlterGroup", "CmdBuildAirport", "CmdBuildBridge", "CmdBuildBuoy", "CmdBuildCanal", "CmdBuildDock", "CmdBuildIndustry", "CmdBuildLock", "CmdBuildLongRoad", "CmdBuildObject", "CmdBuildRailStation", "CmdBuildRailWaypoint", "CmdBuildRailroadTrack", "CmdBuildRoad", "CmdBuildRoadDepot", "CmdBuildRoadStop", "CmdBuildShipDepot", "CmdBuildSingleSignal", "CmdBuildTrainDepot", "CmdBuildTunnel", "CmdBuildVehicle", "CmdBuyCompany", "CmdChangeCompanySetting", "CmdCloneOrder", "CmdCloneVehicle", "CmdConvertRail", "CmdConvertRoad", "CmdCreateGroup", "CmdDecreaseLoan", "CmdDeleteGroup", "CmdDeleteOrder", "CmdDoTownAction", "CmdFoundTown", "CmdIncreaseLoan", "CmdInsertOrder", "CmdLandscapeClear", "CmdLevelLand", "CmdModifyOrder", "CmdMoveOrder", "CmdMoveRailVehicle", "CmdOpenCloseAirport", "CmdOrderRefit", "CmdPlaceSign", "CmdPlantTree", "CmdRefitVehicle", "CmdRemoveFromRailStation", "CmdRemoveFromRailWaypoint", "CmdRemoveLongRoad", "CmdRemoveRailroadTrack", "CmdRemoveRoadStop", "CmdRemoveSingleSignal", "CmdRenameCompany", "CmdRenamePresident", "CmdRenameSign", "CmdRenameStation", "CmdRenameVehicle", "CmdRenameWaypoint", "CmdReverseTrainDirection", "CmdSellVehicle", "CmdSendVehicleToDepot", "CmdSetAutoReplace", "CmdSetCompanyColour", "CmdSetCompanyManagerFace", "CmdSetGroupFlag", "CmdSetGroupLivery", "CmdSkipToOrder", "CmdStartStopVehicle", "CmdTerraformLand", "CmdTurnRoadVeh", "CmdWantEnginePreview",};

/** access to ScriptObject's command helper, which issues a command for the active script */
struct RawCommand : ScriptObject {
	template <Commands Tcmd, typename... A>
	static bool Do(A &...args)
	{
		return ScriptObject::Command<Tcmd>::Do(args...);
	}
};

/** the compiler's name of type T, e.g. "RoadType" or "PoolID<..., VehicleIDTag, ...>" (aliases are resolved) */
template <class T>
static std::string TypeName()
{
#ifdef _MSC_VER
	/* MSVC: "... __cdecl pyttd_bridge::TypeName<class X>(void)", with class/struct/enum keywords and __int64 for 64-bit integers; brought to the GCC/Clang spelling */
	std::string_view p = __FUNCSIG__;
	size_t start = p.find("TypeName<") + 9;
	std::string name(p.substr(start, p.rfind(">(void)") - start));
	for (std::string_view word : {"class ", "struct ", "enum "}) {
		for (size_t i; (i = name.find(word)) != std::string::npos;) name.erase(i, word.size());
	}
	for (size_t i; (i = name.find("__int64")) != std::string::npos;) name.replace(i, 7, "long long");
	return name;
#else
	std::string_view p = __PRETTY_FUNCTION__;
	size_t start = p.find("T = ") + 4;
	size_t end = p.find_first_of(";]", start);
	return std::string(p.substr(start, end - start));
#endif
}

template <Commands Tcmd>
static std::vector<std::string> Signature()
{
	using Args = typename CommandTraits<Tcmd>::Args;
	return []<size_t... I>(std::index_sequence<I...>) {
		return std::vector<std::string>{TypeName<std::tuple_element_t<I, Args>>()...};
	}(std::make_index_sequence<std::tuple_size_v<Args>>{});
}

template <typename T, T... i>
static std::vector<std::vector<std::string>> MakeSignatures(std::integer_sequence<T, i...>)
{
	return {Signature<static_cast<Commands>(i)>()...};
}

template <class Tuple, size_t... I>
static Tuple ArgsFromPy(const nb::tuple &t, std::index_sequence<I...>)
{
	return Tuple{FromArg<std::tuple_element_t<I, Tuple>>(t[I])...};
}

using ExecuteFn = bool (*)(const nb::tuple &, bool);

/** the vehicle the last BuildVehicle from do_command built (also a wagon that joined a free chain), or -1 */
static int64_t _last_new_vehicle = -1;

static constexpr bool IsAICommand(std::string_view name)
{
	for (std::string_view c : AI_COMMANDS) {
		if (c == name) return true;
	}
	return false;
}

template <Commands Tcmd>
static bool Execute(const nb::tuple &py_args, bool chained)
{
	if constexpr (!IsAICommand(CommandTraits<Tcmd>::name)) {
		throw std::invalid_argument("not a command an AI may issue: " + std::string(GetCommandName(Tcmd)));
	} else {
		using Args = typename CommandTraits<Tcmd>::Args;
		constexpr size_t n = std::tuple_size_v<Args>;
		if (py_args.size() != n) {
			throw std::invalid_argument(std::string(GetCommandName(Tcmd)) + " takes " + std::to_string(n) + " arguments, got " + std::to_string(py_args.size()));
		}
		Args args = ArgsFromPy<Args>(py_args, std::make_index_sequence<n>{});
		auto run = [&]() { return std::apply([](auto &...a) { return RawCommand::Do<Tcmd>(a...); }, args); };
		if constexpr (CommandTraits<Tcmd>::name == "CmdBuildVehicle") {
			/* an executed command suspends the script and its result data is kept on resolving; a test-mode one returns without suspending and leaves the buffer empty */
			_last_result_data.clear();
			bool ok = Invoke<bool>(run, chained);
			_last_new_vehicle = ok && !_last_result_data.empty() ? EndianBufferReader::ToValue<VehicleID>(_last_result_data).base() : -1;
			return ok;
		} else {
			return Invoke<bool>(run, chained);
		}
	}
}

template <typename T, T... i>
static constexpr auto MakeExecutors(std::integer_sequence<T, i...>)
{
	return std::array<ExecuteFn, sizeof...(i)>{{ &Execute<static_cast<Commands>(i)>... }};
}

template <typename T, T... i>
static std::vector<int> AICommandNumbers(std::integer_sequence<T, i...>)
{
	std::vector<int> out;
	((IsAICommand(CommandTraits<static_cast<Commands>(i)>::name) ? out.push_back(i) : void()), ...);
	return out;
}

static constexpr auto _executors = MakeExecutors(std::make_integer_sequence<std::underlying_type_t<Commands>, compat::COMMAND_COUNT>{});

} // namespace pyttd_bridge

void RegisterCommands(nb::module_ &m)
{
	using namespace pyttd_bridge;
	m.def("do_command", [](int cmd, const nb::tuple &args, bool chained) {
		if (cmd < 0 || cmd >= compat::COMMAND_COUNT) throw std::invalid_argument("no command " + std::to_string(cmd));
		return _executors[cmd](args, chained);
	}, nb::arg("cmd"), nb::arg("args"), nb::arg("chained") = false, "Issue a raw command (number and arguments as recorded) for the current agent; returns success like a Script API call. chained: it continues the previous command's callback chain in the same tick (no suspension check).");
	m.def("last_new_vehicle", [] { return _last_new_vehicle; }, "The ID of the vehicle the last do_command BuildVehicle built (a wagon too, also one that joined a free wagon chain and so is not in AIVehicleList), or -1 if it failed or ran in test mode. Local games only: a network client learns the ID when the server's echo arrives.");
	m.def("command_signatures", [] {
		return MakeSignatures(std::make_integer_sequence<std::underlying_type_t<Commands>, compat::COMMAND_COUNT>{});
	}, "The C++ argument types of every command, by command number.");
	m.def("ai_commands", [] {
		return AICommandNumbers(std::make_integer_sequence<std::underlying_type_t<Commands>, compat::COMMAND_COUNT>{});
	}, "Numbers of the commands agents may issue with do_command.");
}
