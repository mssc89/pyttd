/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file recorder.cpp records the commands scripts (Squirrel AIs, game scripts, agents) execute */

#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include "command_args.h"
#include "engine.h"
#include "compat.h"


namespace nb = nanobind;

namespace pyttd_bridge {

/** one command a script executed */
struct RecordedCommand {
	uint64_t tick;
	int company;
	int cmd;
	bool ok;
	int64_t cost;
	int error; ///< ScriptError code (AIError.ERR_*) when the command failed
	std::vector<Arg> args;
};

static bool _recording = false;
static std::vector<RecordedCommand> _recorded;

using DecodeFn = std::vector<Arg> (*)(const CommandDataBuffer &);

template <Commands Tcmd>
static std::vector<Arg> Decode(const CommandDataBuffer &buffer)
{
	auto args = EndianBufferReader::ToValue<typename CommandTraits<Tcmd>::Args>(buffer);
	return std::apply([](const auto &...a) { return std::vector<Arg>{ToArg(a)...}; }, args);
}

template <typename T, T... i>
static constexpr auto MakeDecoders(std::integer_sequence<T, i...>)
{
	return std::array<DecodeFn, sizeof...(i)>{{ &Decode<static_cast<Commands>(i)>... }};
}

static constexpr auto _decoders = MakeDecoders(std::make_integer_sequence<std::underlying_type_t<Commands>, compat::COMMAND_COUNT>{});

static void OnScriptCommand(CompanyID company, Commands cmd, const CommandDataBuffer &args, const CommandCost &res)
{
	if (!_recording || cmd >= compat::COMMANDS_END) return;
	_recorded.push_back({GetTick(), company.base(), static_cast<int>(cmd), res.Succeeded(), static_cast<int64_t>(res.GetCost()), res.Succeeded() ? 0 : static_cast<int>(ScriptError::StringToError(res.GetErrorMessage())), _decoders[static_cast<size_t>(cmd)](args),});
}

} // namespace pyttd_bridge

void RegisterRecorder(nb::module_ &m)
{
	using namespace pyttd_bridge;
	_script_command_observer = &OnScriptCommand;

	m.def("record_commands", [](bool on) {
		auto state = LockState();
		_recording = on;
		if (!on) _recorded.clear();
	}, nb::arg("on"), "Start (True) or stop (False, dropping unread records) recording the commands scripts execute.");

	m.def("take_commands", [] {
		auto state = LockState();
		nb::list out;
		for (const RecordedCommand &r : _recorded) {
			out.append(nb::make_tuple(r.tick, r.company, r.cmd, r.ok, r.cost, r.error, nb::tuple(nb::cast(r.args))));
		}
		_recorded.clear();
		return out;
	}, "Commands recorded since the last call, as (tick, company, command, ok, cost, error, args) tuples.");

	m.def("command_names", [] {
		std::vector<std::string> names;
		for (int i = 0; i < compat::COMMAND_COUNT; i++) names.emplace_back(GetCommandName(static_cast<Commands>(i)));
		return names;
	}, "Names of the command procedures (e.g. CmdBuildRoad), indexed by command number.");
}
