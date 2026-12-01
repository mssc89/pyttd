/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file agent.cpp agent companies and resolution of suspended script commands */

#include "stdafx.h"
#include "command_func.h"
#include "company_cmd.h"
#include "ai/ai_config.hpp"
#include "ai/ai_info.hpp"
#include "goal_type.h"
#include "group_type.h"
#include "league_type.h"
#include "misc/endian_buffer.hpp"
#include "signs_type.h"
#include "story_type.h"
#include "ai/ai.hpp"
#include "network/network.h"
#include "script/script_cmd.h"
#include "agent.h"
#include "engine.h"
#include "compat.h"

#include <chrono>
#include <map>
#include <thread>

namespace pyttd_bridge {

/** name of the stub AI script that agent companies run; see bridge/ai/PyAgent */
static const std::string STUB_AI_NAME = "PyAgent";

static std::map<CompanyID, Agent> _agents;
static CompanyID _current_agent = CompanyID::Invalid();

CompanyID CreateAgent()
{
	if (IsRealtime()) throw std::logic_error("network clients cannot add AI companies; use CreateClientAgent()");

	CompanyID company = CompanyID::Invalid();
	{
		auto state = LockState();
		for (CompanyID c = CompanyID::Begin(); c < MAX_COMPANIES; ++c) {
			if (!Company::IsValidID(c)) {
				company = c;
				break;
			}
		}
		if (company == CompanyID::Invalid()) throw std::runtime_error("no free company slot");

		AIConfig *config = AIConfig::GetConfig(company, compat::CONFIG_FORCE_GAME);
		config->Change(STUB_AI_NAME, -1, false);
		if (config->GetInfo() == nullptr) throw std::runtime_error("stub AI '" + STUB_AI_NAME + "' not found; is ai/PyAgent next to the binary?");

		AutoRestoreBackup cur_company(_current_company, OWNER_NONE);
		CommandCost res = Command<compat::CMD_COMPANY_CONTROL>::Do(DoCommandFlag::Execute, compat::NEW_AI_COMPANY, company, compat::REMOVE_REASON_NONE, compat::CLIENT_ID_INVALID);
		if (res.Failed() || !Company::IsValidID(company)) throw std::runtime_error("creating the agent company failed");
	}

	return AttachAgent(company);
}

CompanyID AttachAgent(CompanyID company)
{
	{
		auto state = LockState();
		const Company *c = Company::GetIfValid(company);
		if (c == nullptr || !c->is_ai || c->ai_info == nullptr || c->ai_info->GetName() != STUB_AI_NAME) {
			throw std::runtime_error("company " + std::to_string(company.base()) + " is not an AI company running " + STUB_AI_NAME);
		}
	}

	/* let the stub script reach its Sleep(); only then can command callbacks safely insert results */
	auto sleeping = [company] {
		auto state = LockState();
		const Company *c = Company::GetIfValid(company);
		return c != nullptr && c->ai_instance != nullptr && c->ai_instance->IsSleeping();
	};
	for (int i = 0; i < 64 && !sleeping(); i++) Step(1);
	if (!sleeping()) throw std::runtime_error("stub AI did not start");

	auto state = LockState();
	_agents[company] = Agent{company};
	return company;
}

void ForgetAgents()
{
	auto state = LockState();
	/* open scope objects belong to script instances that die with the old game; they are leaked, not released */
	_agents.clear();
	_current_agent = CompanyID::Invalid();
}

/** a stub script instance acting for \a company, owned by the caller (like AI::StartNew, but not the company's own AI) */
static std::unique_ptr<AIInstance> NewStubInstance(CompanyID company)
{
	AIInfo *info = AI::FindInfo(STUB_AI_NAME, -1, false);
	if (info == nullptr) throw std::runtime_error("stub AI '" + STUB_AI_NAME + "' not found; is ai/PyAgent next to the binary?");

	auto instance = std::make_unique<AIInstance>();
	AutoRestoreBackup cur_company(_current_company, company);
	instance->Initialize(info);
	for (int i = 0; i < 64 && !instance->IsDead() && !instance->IsSleeping(); i++) instance->GameLoop();
	if (instance->IsDead() || !instance->IsSleeping()) throw std::runtime_error("stub AI did not start");
	return instance;
}

CompanyID CreateClientAgent()
{
	if (!_networking || _network_server) throw std::logic_error("not a network client");
	CompanyID company = _local_company;
	if (!Company::IsValidID(company)) throw std::runtime_error("this client does not play a company (spectating?)");
	if (_agents.contains(company)) return company;

	/* on clients the company is human and has no ai_instance, so the agent owns its stub instance */
	Agent agent{company};
	agent.own_instance = NewStubInstance(company);
	_agents[company] = std::move(agent);
	return company;
}

CompanyID CreateObserver(CompanyID company, bool observer)
{
	if (!Company::IsValidID(company)) throw std::runtime_error("no company " + std::to_string(company.base()));
	auto it = _agents.find(company);
	if (it != _agents.end()) {
		if (!it->second.observer || !observer) throw std::runtime_error("company " + std::to_string(company.base()) + " already has an agent");
		return company;
	}
	Agent agent{company};
	agent.own_instance = NewStubInstance(company);
	agent.observer = observer;
	_agents[company] = std::move(agent);
	return company;
}

void PauseScripts()
{
	for (Company *c : Company::Iterate()) {
		if (c->ai_instance == nullptr) continue;
		AutoRestoreBackup cur_company(_current_company, c->index);
		c->ai_instance->Pause();
	}
}

void HandOver(CompanyID company, const std::string &ai_name)
{
	if (IsRealtime()) throw std::logic_error("network clients cannot start AIs");
	Company *c = Company::GetIfValid(company);
	if (c == nullptr || !c->is_ai) throw std::runtime_error("company " + std::to_string(company.base()) + " is not an AI company");
	if (AI::FindInfo(ai_name, -1, false) == nullptr) throw std::runtime_error("AI '" + ai_name + "' not found");

	_agents.erase(company);
	if (_current_agent == company) _current_agent = CompanyID::Invalid();
	if (c->ai_instance != nullptr) AI::Stop(company);
	AIConfig::GetConfig(company, compat::CONFIG_FORCE_GAME)->Change(ai_name, -1, false);
	AI::StartNew(company);
}

/** network client: the server executed a command we sent for an agent (via CcAI) */
static void OnCommandEcho(Commands cmd, const CommandCost &result, const CommandDataBuffer &data, CommandDataBuffer result_data)
{
	auto it = _agents.find(_current_company);
	if (it == _agents.end() || !it->second.awaiting_echo) return;
	it->second.Instance().DoCommandCallback(result, data, std::move(result_data), cmd);
	it->second.awaiting_echo = false;
}

/** network client: queue an event for an agent, as AI::NewEvent does for AI companies */
static void OnEvent(CompanyID company, ScriptEvent *event)
{
	auto it = _agents.find(company);
	if (it == _agents.end() || it->second.own_instance == nullptr) return;
	AutoRestoreBackup cur_company(_current_company, company);
	it->second.own_instance->InsertEvent(event);
}

/** installs the client-side hooks into CcAI and AI::NewEvent when the module loads */
static struct InstallHooks {
	InstallHooks()
	{
		_external_ai_callback = &OnCommandEcho;
		_external_ai_event = &OnEvent;
	}
} _install_hooks;

void SetCurrentAgent(CompanyID company)
{
	_current_agent = company;
}

Agent &GetCurrentAgent()
{
	auto it = _agents.find(_current_agent);
	if (it == _agents.end()) throw std::runtime_error("no agent selected");
	const Company *c = Company::GetIfValid(it->first);
	if (c == nullptr || (it->second.own_instance == nullptr && c->ai_instance == nullptr)) {
		_agents.erase(it);
		throw std::runtime_error("agent company no longer exists (bankrupt?)");
	}
	return it->second;
}

bool IsAgentReady(CompanyID company)
{
	auto state = LockState();
	auto it = _agents.find(company);
	return it != _agents.end() && TimerGameTick::counter >= it->second.busy_until;
}

CommandDataBuffer _last_result_data;

/** extract the result a terminal callback would push onto the script's stack */
static std::optional<int64_t> TerminalResult(Script_SuspendCallbackProc *cb)
{
	auto data = [] { return ScriptAccess::GetLastCommandResData(); };
	if (cb == nullptr || cb == &ScriptInstance::DoCommandReturn) return ScriptAccess::GetLastCommandRes() ? 1 : 0;
	if (cb == &ScriptInstance::DoCommandReturnVehicleID) return EndianBufferReader::ToValue<VehicleID>(data()).base();
	if (cb == &ScriptInstance::DoCommandReturnSignID) return EndianBufferReader::ToValue<SignID>(data()).base();
	if (cb == &ScriptInstance::DoCommandReturnGroupID) return EndianBufferReader::ToValue<GroupID>(data()).base();
	if (cb == &ScriptInstance::DoCommandReturnGoalID) return EndianBufferReader::ToValue<GoalID>(data()).base();
	if (cb == &ScriptInstance::DoCommandReturnStoryPageID) return EndianBufferReader::ToValue<StoryPageID>(data()).base();
	if (cb == &ScriptInstance::DoCommandReturnStoryPageElementID) return EndianBufferReader::ToValue<StoryPageElementID>(data()).base();
	if (cb == &ScriptInstance::DoCommandReturnLeagueTableID) return EndianBufferReader::ToValue<LeagueTableID>(data()).base();
	if (cb == &ScriptInstance::DoCommandReturnLeagueTableElementID) return EndianBufferReader::ToValue<LeagueTableElementID>(data()).base();
	return std::nullopt;
}

/** seconds to wait for the server to execute a command before giving up */
static constexpr double ECHO_TIMEOUT = 60.0;

/** network client: wait, with the state lock released, until the server executed the agent's command */
static void WaitForEcho(Agent &agent, std::unique_lock<std::mutex> &state)
{
	auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(ECHO_TIMEOUT);
	while (agent.awaiting_echo) {
		state.unlock();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		bool running = IsRunning();
		state.lock();
		if (!running) throw std::runtime_error("OpenTTD engine stopped while waiting for the server");
		if (agent.awaiting_echo && std::chrono::steady_clock::now() >= deadline) {
			agent.awaiting_echo = false;
			throw std::runtime_error("the server did not execute the command in time");
		}
	}
}

/* static */ int64_t ScriptAccess::ResolveSuspend(Agent &agent, Script_Suspend suspend, std::unique_lock<std::mutex> &state, int &ticks)
{
	for (;;) {
		ticks += std::abs(suspend.GetSuspendTime());
		if (suspend.GetSuspendTime() < 0) {
			/* networked: the command was sent; CcAI delivers the result when the server executes it */
			agent.awaiting_echo = true;
			WaitForEcho(agent, state);
		}

		ScriptContext context(agent);
		Script_SuspendCallbackProc *cb = suspend.GetSuspendCallback();
		_last_result_data = ScriptAccess::GetLastCommandResData();
		if (std::optional<int64_t> result = TerminalResult(cb); result.has_value()) return *result;

		/* a chained callback (e.g. the road pieces at both ends of a road bridge). It either issues the next command, which suspends again, or ends with a terminal callback that inserts the result into the stub's stack; the stub is in Sleep() and ignores it */
		try {
			cb(agent.Instance());
			return ScriptAccess::GetLastCommandRes() ? 1 : 0;
		} catch (Script_Suspend &next) {
			suspend = next;
		}
	}
}

} // namespace pyttd_bridge
