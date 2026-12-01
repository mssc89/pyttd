/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file engine.h runs the OpenTTD engine on its own thread, driven step by step from an embedding host (Python) */

#ifndef PYTTD_BRIDGE_ENGINE_H
#define PYTTD_BRIDGE_ENGINE_H

#include <mutex>
#include <cstdint>
#include <string>
#include <vector>

namespace pyttd_bridge {

/**
 * start the engine thread with the given OpenTTD command line (without argv[0]) and block until the first game is set up and the engine is parked
 * @param binary_path path used as argv[0]; its directory is searched for lang/ and baseset/
 * @param args extra command line arguments, e.g. {"-g", "-G", "42"}
 */
void Start(const std::string &binary_path, const std::vector<std::string> &args, bool realtime);

/** lock on the game state. The engine thread holds it while running game code; the host must hold it while calling into the game (Invoke does). Do not hold it across Step() */
std::unique_lock<std::mutex> LockState();

/** advance the game by \a ticks game loops and block until the engine is parked again. Not in realtime mode */
void Step(uint32_t ticks);

/** @return whether the engine runs in realtime mode (network client) */
bool IsRealtime();

/**
 * realtime mode: wait until the game has advanced \a ticks ticks
 * @param timeout seconds to wait at most
 * @return whether the ticks passed before the timeout
 */
bool WaitTicks(uint32_t ticks, double timeout);

/** realtime mode: join a server as client \a client_name; poll GetClientState() for progress */
void Connect(const std::string &server, const std::string &client_name);

struct ClientState {
	bool networking; ///< connected (or joining)
	bool in_game; ///< the map is loaded and running
	bool has_company; ///< we play a company (not spectating)
	int company; ///< our company index (or spectator)
};

ClientState GetClientState();

/** process a pending mode switch (new game, load) and block until it is done */
void Settle();

/** shut the engine down and join its thread. The engine cannot be restarted in the same process */
void Quit();

/** @return whether the engine thread is running and parked */
bool IsRunning();

/* the functions below must only be called while the engine is parked */

struct Date {
	int32_t year;
	uint8_t month; ///< 1..12
	uint8_t day; ///< 1..31
};

uint64_t GetTick();
Date GetDate();
uint32_t GetMapSizeX();
uint32_t GetMapSizeY();
uint32_t GetTownCount();
uint32_t GetIndustryCount();

/** a company as the league sees it */
struct CompanyInfo {
	int id;
	std::string name;
	std::string ai; ///< name of the Squirrel AI running it ("" for none, e.g. agents' stub is "PyAgent")
	int64_t money;
	int64_t loan;
	int64_t value; ///< company value now, as OpenTTD computes it (at least 1)
};
std::vector<CompanyInfo> GetCompanies();

/** run an OpenTTD console command (e.g. "start_ai SimpleAI", "set ...") */
void ConsoleExec(const std::string &command);

/** request a new random game with the given seed; call Settle() afterwards */
void RequestNewGame(uint32_t seed);

/** request loading a savegame (absolute or relative path); call Settle() afterwards. The game is then at the saved tick. With \a pause_scripts the companies' own AI scripts are paused before they run (see PauseScripts) */
void RequestLoad(const std::string &path, bool pause_scripts = false);

/** save the game synchronously. @return Whether saving succeeded */
bool Save(const std::string &path);

} // namespace pyttd_bridge

#endif /* PYTTD_BRIDGE_ENGINE_H */
