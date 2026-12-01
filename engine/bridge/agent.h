/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * @file agent.h calling the Script API on behalf of an agent company
 *
 * an agent is an AI company running the stub script "PyAgent", which only sleeps. The host calls Script API functions inside that company's script context, so the agent gets the same preconditions, costs, errors and command rate as any AI. All functions here must only be called while the engine is parked
 */

#ifndef PYTTD_BRIDGE_AGENT_H
#define PYTTD_BRIDGE_AGENT_H

#include "stdafx.h"
#include "company_base.h"
#include "core/backup_type.hpp"
#include "core/convertible_through_base.hpp"
#include "ai/ai_instance.hpp"
#include "script/script_instance.hpp"
#include "script/script_suspend.hpp"
#include "script/script_fatalerror.hpp"
#include "script/api/script_object.hpp"
#include "script/api/script_text.hpp"
#include "script/squirrel_helper_type.hpp"
#include "timer/timer_game_tick.h"
#include "engine.h"

#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace pyttd_bridge {

/** thrown when an agent issues a command while still suspended by its previous one */
struct AgentBusy : std::runtime_error {
	using std::runtime_error::runtime_error;
};

/** nesting depth of scopes that forbid commands, e.g. list valuators. Process-wide: the Python process is one script, and a valuator may query through any agent */
inline int _no_commands = 0;

/** per-agent bookkeeping on the host side */
struct Agent {
	CompanyID company;
	uint64_t busy_until = 0; ///< first tick at which the agent may issue a command again
	std::vector<ScriptObject *> scopes; ///< live AITestMode/AIExecMode/AIAccounting objects, innermost last
	std::unique_ptr<AIInstance> own_instance; ///< network client: the stub script instance for our (human) company
	bool awaiting_echo = false; ///< network client: a command was sent and the server has not executed it yet
	bool observer = false; ///< read-only view of a company that something else runs: queries only, no commands

	/** @return the script instance whose context the agent's calls run in */
	ScriptInstance &Instance() const
	{
		return this->own_instance != nullptr ? *this->own_instance : *Company::Get(this->company)->ai_instance;
	}
};

/**
 * create a new AI company running the stub script and wait until its script sleeps. Must be called without holding the state lock
 * @return the company index of the agent
 */
CompanyID CreateAgent();

/**
 * register an existing AI company that runs the stub script (e.g. from a loaded savegame) as an agent. Must be called without holding the state lock
 * @return the company index of the agent
 */
CompanyID AttachAgent(CompanyID company);

/**
 * a read-only agent for any company, e.g. a Squirrel AI's in a demonstration snapshot: Script API queries answer as that company would see them, and commands are refused. It has its own stub script instance, so the company's own AI (if any) is untouched. With \a observer false the agent can also issue commands for the company (e.g. to replay a recorded game; see PauseScripts)
 * @return the company index
 */
CompanyID CreateObserver(CompanyID company, bool observer = true);

/** pause every company's own AI script (e.g. Squirrel AIs restored from a savegame), so that only agents act */
void PauseScripts();

/** hand an AI company over to the AI script \a ai_name (e.g. a teacher taking over a learner's company): the company's agent, if any, is forgotten, its own script is stopped, and \a ai_name starts in it as AI::StartNew would start it, with default settings. Must be called with the state locked */
void HandOver(CompanyID company, const std::string &ai_name);

/** forget all agents, e.g. before a new game or load replaces the companies */
void ForgetAgents();

/**
 * network client: make the company this client plays into an agent, running the stub script in an instance owned by the bridge. Commands go to the server like a player's. Must be called with the state lock held
 * @return the company index of the agent
 */
CompanyID CreateClientAgent();

/** select the agent that subsequent Script API calls act for */
void SetCurrentAgent(CompanyID company);

/** @return the selected agent; throws if none or if its company no longer exists */
Agent &GetCurrentAgent();

/** result data of the last command whose suspension was resolved (e.g. a built vehicle's ID); cleared by callers */
extern CommandDataBuffer _last_result_data;

/** @return whether the agent may issue a command now */
bool IsAgentReady(CompanyID company);

/** access to the protected parts of ScriptObject that the bridge needs */
class ScriptAccess : public ScriptObject {
public:
	using Active = ScriptObject::ActiveInstance;
	using NoCommands = ScriptObject::DisableDoCommandScope;
	using ScriptObject::GetLastCommandRes;
	using ScriptObject::GetLastCommandResData;
	using ScriptObject::GetCompany;
	using ScriptObject::GetRoadType;
	using ScriptObject::SetRoadType;

	/** @return whether commands only estimate (inside AITestMode). Needs an active instance */
	static bool EstimateOnly()
	{
		ScriptModeProc *mode = ScriptObject::GetDoCommandMode();
		return mode != nullptr && !mode();
	}

	/**
	 * resolve the result of a command that suspended the script, running any chained callbacks. On a network client this waits, with the state lock released, until the server executed each command
	 * @param agent the agent; the script context must not be active
	 * @param suspend the suspension thrown by the command
	 * @param state the held state lock
	 * @param[out] ticks total ticks the script would have been suspended
	 * @return the value the script would have received
	 */
	static int64_t ResolveSuspend(Agent &agent, Script_Suspend suspend, std::unique_lock<std::mutex> &state, int &ticks);
};

/** the script context of an agent: its instance is active and its company is current */
struct ScriptContext {
	ScriptAccess::Active active;
	AutoRestoreBackup<CompanyID> company;

	explicit ScriptContext(const Agent &agent) : active(agent.Instance()), company(_current_company, agent.company) {}
};

/** the type a Script API value has on the Python side, following squirrel_helper.hpp */
template <typename T, typename = void> struct PyType { using type = T; };
template <typename T> struct PyType<T, std::enable_if_t<std::is_enum_v<T>>> { using type = std::underlying_type_t<T>; };
template <ConvertibleThroughBase T> struct PyType<T, void> { using type = typename T::BaseType; };
/* text arguments are plain strings; ScriptText string tables are only useful to game scripts */
template <> struct PyType<Text *, void> { using type = std::string; };
/* Script API arrays (OpenTTD 16's Array<T> has its own allocator) are lists of the element's Python type */
template <typename T, typename Alloc> struct PyType<std::vector<T, Alloc>, void> { using type = std::vector<typename PyType<T>::type>; };

template <typename T> using PyT = typename PyType<std::remove_cvref_t<T>>::type;

/** convert a Python-side value to the Script API type */
template <typename T>
std::remove_cvref_t<T> FromPy(PyT<T> v)
{
	using U = std::remove_cvref_t<T>;
	if constexpr (std::is_enum_v<U>) {
		return static_cast<U>(v);
	} else if constexpr (std::is_same_v<U, Text *>) {
		return new RawText(v); // the API function takes ownership through a ScriptObjectRef
	} else if constexpr (requires { typename U::value_type; } && !std::is_same_v<U, std::string>) {
		U out;
		out.reserve(v.size());
		for (const auto &e : v) out.push_back(FromPy<typename U::value_type>(e));
		return out;
	} else if constexpr (ConvertibleThroughBase<U>) {
		return U{static_cast<typename U::BaseType>(v)};
	} else {
		return v;
	}
}

/** convert a Script API value to its Python-side type */
template <typename T>
PyT<T> ToPy(const T &v)
{
	if constexpr (std::is_enum_v<T>) {
		return static_cast<PyT<T>>(v);
	} else if constexpr (ConvertibleThroughBase<T>) {
		return v.base();
	} else {
		return v;
	}
}

/** convert the int64 result of a resolved command to the function's return type */
template <typename R>
R FromCommandResult(int64_t v)
{
	if constexpr (std::is_same_v<R, bool>) {
		return v != 0;
	} else if constexpr (std::is_enum_v<R>) {
		return static_cast<R>(v);
	} else if constexpr (ConvertibleThroughBase<R>) {
		return R{static_cast<typename R::BaseType>(v)};
	} else if constexpr (std::is_arithmetic_v<R>) {
		return static_cast<R>(v);
	} else {
		/* functions returning strings or lists never execute commands */
		throw std::logic_error("Script API function with a non-scalar result suspended");
	}
}

/**
 * call a Script API function for the current agent
 * @param f callable invoking the Script API function
 * @param chained the command continues the previous one's callback chain (e.g. the road pieces a road bridge adds at its ends): the script issues it in the same tick, so the suspension check is skipped and its ticks are added to the previous command's (replaying a recorded chain one command at a time)
 * @return its result, with commands resolved like the script would see them
 */
template <typename R, typename F>
R Invoke(F &&f, bool chained = false)
{
	std::unique_lock<std::mutex> state = LockState();
	Agent &agent = GetCurrentAgent();

	bool busy = !chained && TimerGameTick::counter < agent.busy_until;
	std::optional<Script_Suspend> suspend;
	try {
		ScriptContext context(agent);
		/* test-mode commands never suspend, so they stay allowed while the agent waits (Squirrel AIs can issue them freely from the next tick on); valuators forbid all commands */
		if ((busy && !ScriptAccess::EstimateOnly()) || _no_commands > 0 || agent.observer) {
			ScriptAccess::NoCommands no_commands;
			return f();
		}
		return f();
	} catch (Script_Suspend &s) {
		suspend.emplace(s);
	} catch (Script_FatalError &e) {
		if (agent.observer && _no_commands == 0) throw std::runtime_error("company " + std::to_string(agent.company.base()) + " is only observed: it cannot issue commands");
		if (busy && _no_commands == 0) throw AgentBusy("agent is suspended by its previous command until tick " + std::to_string(agent.busy_until));
		throw std::runtime_error(e.GetErrorMessage());
	}

	int ticks = 0;
	int64_t result = ScriptAccess::ResolveSuspend(agent, *suspend, state, ticks);
	agent.busy_until = chained ? std::max<uint64_t>(agent.busy_until, TimerGameTick::counter) + ticks
	                           : TimerGameTick::counter + std::max(ticks, 1);
	if constexpr (std::is_void_v<R>) {
		return;
	} else {
		return FromCommandResult<R>(result);
	}
}

} // namespace pyttd_bridge

#endif /* PYTTD_BRIDGE_AGENT_H */
