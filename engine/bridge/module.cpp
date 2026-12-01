/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file module.cpp Python extension module "_openttd" */

#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>

#include "engine.h"
#include "rev.h"

namespace nb = nanobind;

void RegisterScriptAPI(nb::module_ &m);
void RegisterRecorder(nb::module_ &m);
void RegisterCommands(nb::module_ &m);

/** call a game-state accessor under the state lock (the engine may be running in realtime mode) */
template <auto Fn, typename... A>
static auto Locked(A... args)
{
	auto state = pyttd_bridge::LockState();
	return Fn(args...);
}

NB_MODULE(_openttd, m)
{
	m.doc() = "OpenTTD engine embedded in Python (low-level; use the pyttd package).";
	m.attr("OPENTTD_REVISION") = _openttd_revision;

	m.def("start", [](const std::string &binary_path, const std::vector<std::string> &args, bool realtime) {
		nb::gil_scoped_release release;
		pyttd_bridge::Start(binary_path, args, realtime);
	}, nb::arg("binary_path"), nb::arg("args"), nb::arg("realtime") = false, "Start the engine with an OpenTTD command line and block until the first game is ready. In realtime mode (network clients) the game loop keeps running between calls.");

	m.def("wait_ticks", [](uint32_t ticks, double timeout) {
		nb::gil_scoped_release release;
		return pyttd_bridge::WaitTicks(ticks, timeout);
	}, nb::arg("ticks"), nb::arg("timeout"), "Realtime mode: wait for the game to advance; returns False on timeout.");
	m.def("is_realtime", &pyttd_bridge::IsRealtime);

	m.def("connect", [](const std::string &server, const std::string &client_name) {
		auto state = pyttd_bridge::LockState();
		pyttd_bridge::Connect(server, client_name);
	}, nb::arg("server"), nb::arg("client_name"), "Realtime mode: start joining a server (host[:port][#company]).");
	m.def("client_state", [] {
		pyttd_bridge::ClientState c = Locked<&pyttd_bridge::GetClientState>();
		nb::dict d;
		d["networking"] = c.networking;
		d["in_game"] = c.in_game;
		d["has_company"] = c.has_company;
		d["company"] = c.company;
		return d;
	});

	m.def("step", [](uint32_t ticks) {
		nb::gil_scoped_release release;
		pyttd_bridge::Step(ticks);
	}, nb::arg("ticks") = 1, "Advance the game by the given number of ticks.");

	m.def("quit", [] {
		nb::gil_scoped_release release;
		pyttd_bridge::Quit();
	}, "Shut the engine down. It cannot be restarted in this process.");

	m.def("is_running", &pyttd_bridge::IsRunning);

	m.def("new_game", [](uint32_t seed) {
		Locked<&pyttd_bridge::RequestNewGame>(seed);
		nb::gil_scoped_release release;
		pyttd_bridge::Settle();
	}, nb::arg("seed"), "Generate a new random game with the given seed.");

	m.def("load", [](const std::string &path, bool pause_scripts) {
		Locked<&pyttd_bridge::RequestLoad>(path, pause_scripts);
		nb::gil_scoped_release release;
		pyttd_bridge::Settle();
	}, nb::arg("path"), nb::arg("pause_scripts") = false, "Load a savegame or scenario; the game is then at the saved tick. pause_scripts pauses the companies' own AIs before they run.");

	m.def("save", [](const std::string &path) { return Locked<&pyttd_bridge::Save>(path); }, nb::arg("path"), "Save the game synchronously; returns success.");

	m.def("console", [](const std::string &command) { Locked<&pyttd_bridge::ConsoleExec>(command); }, nb::arg("command"), "Run an OpenTTD console command. Output goes to the console log (see pyttd.Game.console).");

	m.def("tick", &Locked<&pyttd_bridge::GetTick>, "Ticks since the start of the game.");
	m.def("date", [] {
		pyttd_bridge::Date d = Locked<&pyttd_bridge::GetDate>();
		return std::make_tuple(d.year, d.month, d.day);
	}, "Calendar date as (year, month, day).");
	m.def("map_size", [] {
		auto state = pyttd_bridge::LockState();
		return std::make_tuple(pyttd_bridge::GetMapSizeX(), pyttd_bridge::GetMapSizeY());
	});
	m.def("town_count", &Locked<&pyttd_bridge::GetTownCount>);
	m.def("industry_count", &Locked<&pyttd_bridge::GetIndustryCount>);
	m.def("companies", [] {
		nb::list out;
		for (const pyttd_bridge::CompanyInfo &c : Locked<&pyttd_bridge::GetCompanies>()) {
			nb::dict d;
			d["id"] = c.id;
			d["name"] = c.name;
			d["ai"] = c.ai;
			d["money"] = c.money;
			d["loan"] = c.loan;
			d["value"] = c.value;
			out.append(d);
		}
		return out;
	}, "Every company: id, name, ai (the Squirrel AI running it, or \"\"), money, loan, value (company value now).");

	RegisterScriptAPI(m);
	RegisterRecorder(m);
	RegisterCommands(m);
}
