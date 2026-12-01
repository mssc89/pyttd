/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file engine.cpp the "rl" video driver and the engine thread hand-off */

#include "stdafx.h"
#include "openttd.h"
#include "gfx_func.h"
#include "window_func.h"
#include "progress.h"
#include "fios.h"
#include "map_func.h"
#include "town.h"
#include "industry.h"
#include "settings_type.h"
#include "core/random_func.hpp"
#include "blitter/factory.hpp"
#include "video/video_driver.hpp"
#include "saveload/saveload.h"
#include "timer/timer_game_calendar.h"
#include "timer/timer_game_tick.h"
#include "console_func.h"
#include "company_base.h"
#include "company_func.h"
#include "network/network.h"
#include "network/network_func.h"
#include "settings_type.h"
#include "strings_func.h"
#include "ai/ai_info.hpp"
#include "table/strings.h"
#include "engine.h"
#include "agent.h"
#include "compat.h"

#include <condition_variable>
#include <csignal>
#include <filesystem>
#include <chrono>
#include <ctime>
#include <mutex>
#include <stdexcept>
#include <thread>

/** set while a NewGRF scan is pending (openttd.cpp); start-up is only done after it */
extern bool _request_newgrf_scan;
/** our hook in fileio.cpp: where OpenTTD looks for its data files instead of next to the process's executable (python.exe on Windows) */
extern std::string _external_binary_dir;

namespace pyttd_bridge {

/** what the host asks the parked engine thread to do */
enum class Request : uint8_t {
	None,
	Step,
	Settle,
	Quit,
};

/** hand-off state between the host thread and the engine thread. Exactly one side runs at a time */
/** held by the engine thread while it runs game code, and by the host while it calls into the game */
static std::mutex _state_mutex;

static struct {
	std::mutex mutex;
	std::condition_variable cv;
	Request request = Request::None;
	uint32_t ticks = 0;
	bool parked = false; ///< engine thread is waiting for a request
	bool finished = false; ///< engine thread has left openttd_main
	bool realtime = false; ///< network client: keep the game loop running in real time while parked
	int exit_code = 0;
	std::thread thread;
} _hand_off;

/** one iteration of the game loop, as a video driver would run it each frame */
static void LoopOnce()
{
	::GameLoop();
	::InputLoop();
	::UpdateWindows();
}

/** run game loops until any pending mode switch (world generation, loading) has completed */
/** whether the pending load pauses the companies' own AI scripts (see RequestLoad) */
static bool _pause_scripts_on_load = false;

static void SettleMode()
{
	/* host-paced engines wait for a running game; network clients wait for the main menu (start-up finishes with the NewGRF scan, which reloads the config) before joining */
	GameMode target = _hand_off.realtime ? compat::GAME_MENU : compat::GAME_NORMAL;
	for (int i = 0; i < 1000 && !_exit_game; i++) {
		if (_switch_mode == compat::SWITCH_NONE && !HasModalProgress() && !_request_newgrf_scan && _game_mode == target) return;
		if (_switch_mode == compat::SWITCH_LOAD_GAME && !HasModalProgress() && !_request_newgrf_scan && !_hand_off.realtime) {
			/* load without running a tick afterwards (GameLoop would run one), so the game is at the saved tick and nothing, e.g. a restored AI, has acted yet */
			_load_without_startup_company = true; // headless, as after a new game: no local company, the player spectates
			SwitchToMode(compat::SWITCH_LOAD_GAME);
			_load_without_startup_company = false;
			_switch_mode = compat::SWITCH_NONE;
			if (_pause_scripts_on_load && _game_mode == compat::GAME_NORMAL) PauseScripts();
			continue;
		}
		LoopOnce();
	}
}

/**
 * called on the engine thread: mark the engine as parked and wait for the host's next request. In realtime mode the game loop keeps running meanwhile (a network client must keep up with the server or it is dropped)
 * @return the request, with the parameters in _hand_off
 */
static Request Park()
{
	std::unique_lock lock(_hand_off.mutex);
	_hand_off.request = Request::None;
	_hand_off.parked = true;
	_hand_off.cv.notify_all();
	if (_hand_off.realtime) {
		/* a client runs at most the frames the server allowed, so polling often is harmless */
		while (!_hand_off.cv.wait_for(lock, std::chrono::milliseconds(1), [] { return _hand_off.request != Request::None; })) {
			lock.unlock();
			{
				std::lock_guard state(_state_mutex);
				LoopOnce();
			}
			lock.lock();
			if (_exit_game) {
				_hand_off.parked = false;
				return Request::Quit;
			}
		}
	} else {
		_hand_off.cv.wait(lock, [] { return _hand_off.request != Request::None; });
	}
	_hand_off.parked = false;
	return _hand_off.request;
}

/**
 * called on the host thread: hand a request to the parked engine and wait until it parks again
 * @param request the request
 * @param ticks number of ticks for Request::Step
 */
static void Submit(Request request, uint32_t ticks = 0)
{
	std::unique_lock lock(_hand_off.mutex);
	if (!_hand_off.parked) throw std::runtime_error("OpenTTD engine is not running");
	_hand_off.request = request;
	_hand_off.ticks = ticks;
	_hand_off.parked = false;
	_hand_off.cv.notify_all();
	_hand_off.cv.wait(lock, [] { return _hand_off.parked || _hand_off.finished; });
}

/** video driver that lets the embedding host drive the game loop */
class VideoDriver_RL : public VideoDriver {
public:
	std::optional<std::string_view> Start(const StringList &) override
	{
		this->UpdateAutoResolution();
		_screen.width = _screen.pitch = _cur_resolution.width;
		_screen.height = _cur_resolution.height;
		_screen.dst_ptr = nullptr;
		ScreenSizeChanged();

		/* do not render, nor blit */
		BlitterFactory::SelectBlitter("null");
		return std::nullopt;
	}

	void Stop() override {}
	void MakeDirty(int, int, int, int) override {}
	bool ChangeResolution(int, int) override { return false; }
	bool ToggleFullscreen(bool) override { return false; }
	std::string_view GetName() const override { return "rl"; }
	bool HasGUI() const override { return false; }

	void MainLoop() override
	{
		{
			std::lock_guard state(_state_mutex);
			SettleMode();
		}
		while (!_exit_game) {
			Request request = Park();
			std::lock_guard state(_state_mutex);
			switch (request) {
				case Request::Step:
					for (uint32_t i = 0; i < _hand_off.ticks && !_exit_game; i++) LoopOnce();
					break;

				case Request::Settle:
					SettleMode();
					break;

				case Request::Quit:
					_exit_game = true;
					break;

				case Request::None:
					NOT_REACHED();
			}
		}
	}
};

/** factory for the "rl" video driver. Priority 0, so it is only used when asked for with "-v rl" */
class FVideoDriver_RL : public DriverFactoryBase {
public:
	FVideoDriver_RL() : DriverFactoryBase(compat::DRIVER_VIDEO, 0, "rl", "Host-driven Video Driver for RL") {}
	std::unique_ptr<Driver> CreateInstance() const override { return std::make_unique<VideoDriver_RL>(); }
};

static FVideoDriver_RL iFVideoDriver_RL;

std::unique_lock<std::mutex> LockState()
{
	return std::unique_lock(_state_mutex);
}

void Start(const std::string &binary_path, const std::vector<std::string> &args, bool realtime)
{
	{
		std::lock_guard lock(_hand_off.mutex);
		if (_hand_off.thread.joinable()) throw std::runtime_error("OpenTTD engine was already started in this process");
		_hand_off.realtime = realtime;
	}

	/* OpenTTD finds its data files through our fileio.cpp hook, on every platform: next to the process's executable is python's own directory */
	std::string data_dir = FS2OTTD(std::filesystem::path(OTTD2FS(binary_path)).parent_path().native());
	if (!data_dir.empty() && data_dir.back() != PATHSEPCHAR) data_dir += PATHSEPCHAR;
	_external_binary_dir = data_dir;

	std::vector<std::string> argv = { "openttd", "-v", "rl", "-s", "null", "-m", "null", "-b", "null" };
	argv.insert(argv.end(), args.begin(), args.end());

	_hand_off.thread = std::thread([argv = std::move(argv)]() mutable {
		std::vector<std::string_view> params;
		for (std::string &arg : argv) {
			StrMakeValidInPlace(arg);
			params.emplace_back(arg);
		}

		SetRandomSeed(static_cast<uint32_t>(time(nullptr)));
#ifndef _WIN32
		/* a dropped network connection must not kill the Python process */
		signal(SIGPIPE, SIG_IGN);
#endif

		int exit_code = openttd_main(params);

		std::lock_guard lock(_hand_off.mutex);
		_hand_off.exit_code = exit_code;
		_hand_off.finished = true;
		_hand_off.parked = false;
		_hand_off.cv.notify_all();
	});

	std::unique_lock lock(_hand_off.mutex);
	_hand_off.cv.wait(lock, [] { return _hand_off.parked || _hand_off.finished; });
	if (_hand_off.finished) {
		lock.unlock();
		_hand_off.thread.join();
		throw std::runtime_error("OpenTTD exited during startup with code " + std::to_string(_hand_off.exit_code));
	}
}

void Step(uint32_t ticks)
{
	if (_hand_off.realtime) throw std::logic_error("Step() is for host-paced engines; network clients run in real time, use WaitTicks()");
	Submit(Request::Step, ticks);
}

bool IsRealtime()
{
	return _hand_off.realtime;
}

bool WaitTicks(uint32_t ticks, double timeout)
{
	auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeout);
	uint64_t target;
	{
		auto state = LockState();
		target = TimerGameTick::counter + ticks;
	}
	for (;;) {
		{
			auto state = LockState();
			if (TimerGameTick::counter >= target) return true;
		}
		if (!IsRunning()) throw std::runtime_error("OpenTTD engine is not running");
		if (std::chrono::steady_clock::now() >= deadline) return false;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

void Settle()
{
	Submit(Request::Settle);
}

void Quit()
{
	if (IsRunning()) Submit(Request::Quit);
	if (_hand_off.thread.joinable()) _hand_off.thread.join();
}

bool IsRunning()
{
	std::lock_guard lock(_hand_off.mutex);
	return _hand_off.parked;
}

uint64_t GetTick()
{
	return TimerGameTick::counter;
}

Date GetDate()
{
	TimerGameCalendar::YearMonthDay ymd = TimerGameCalendar::ConvertDateToYMD(TimerGameCalendar::date);
	return { ymd.year.base(), static_cast<uint8_t>(ymd.month + 1), ymd.day };
}

uint32_t GetMapSizeX()
{
	return Map::SizeX();
}

uint32_t GetMapSizeY()
{
	return Map::SizeY();
}

uint32_t GetTownCount()
{
	return static_cast<uint32_t>(Town::GetNumItems());
}

std::vector<CompanyInfo> GetCompanies()
{
	std::vector<CompanyInfo> out;
	for (const Company *c : Company::Iterate()) {
		out.push_back({c->index.base(), GetString(STR_COMPANY_NAME, c->index), c->is_ai && c->ai_info != nullptr ? c->ai_info->GetName() : "", static_cast<int64_t>(c->money), static_cast<int64_t>(c->current_loan), static_cast<int64_t>(CalculateCompanyValue(c))});
	}
	return out;
}

uint32_t GetIndustryCount()
{
	return static_cast<uint32_t>(Industry::GetNumItems());
}

void Connect(const std::string &server, const std::string &client_name)
{
	if (!_hand_off.realtime) throw std::logic_error("start the engine in realtime mode to join a server");
	if (_networking) throw std::logic_error("already connected");
	_settings_client.network.client_name = client_name;
	/* a "#company" suffix on the server selects the company to join; the default is a new one */
	if (!NetworkClientConnectGame(server, COMPANY_NEW_COMPANY)) throw std::runtime_error("could not start connecting to " + server);
}

ClientState GetClientState()
{
	ClientState state{};
	state.networking = _networking;
	state.in_game = _networking && _game_mode == compat::GAME_NORMAL && _switch_mode == compat::SWITCH_NONE && !HasModalProgress();
	state.company = _local_company.base();
	state.has_company = state.in_game && Company::IsValidID(_local_company);
	return state;
}

void ConsoleExec(const std::string &command)
{
	IConsoleCmdExec(command);
}

void RequestNewGame(uint32_t seed)
{
	_settings_newgame.game_creation.generation_seed = seed;
	_switch_mode = compat::SWITCH_NEW_GAME;
}

void RequestLoad(const std::string &path, bool pause_scripts)
{
	_pause_scripts_on_load = pause_scripts;
	_file_to_saveload.name = path;
	std::string extension = FS2OTTD(std::filesystem::path(OTTD2FS(path)).extension().native());
	auto [ft, _] = FiosGetSavegameListCallback(compat::FILE_LOAD, path, extension);
	if (ft == FIOS_TYPE_INVALID) std::tie(ft, _) = FiosGetScenarioListCallback(compat::FILE_LOAD, path, extension);
	if (ft == FIOS_TYPE_INVALID) throw std::runtime_error("Not a savegame or scenario: " + path);
	_file_to_saveload.SetMode(ft, compat::FILE_LOAD);
	_switch_mode = compat::SWITCH_LOAD_GAME;
}

bool Save(const std::string &path)
{
	return SaveOrLoad(path, compat::FILE_SAVE, compat::GAME_FILE, compat::NO_SUBDIRECTORY, false) == compat::SAVE_OK;
}

} // namespace pyttd_bridge
