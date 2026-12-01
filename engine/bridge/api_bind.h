/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file api_bind.h templates that turn Script API functions into Python functions. Used by api_bind.cpp and by the bindings that gen_bindings.py generates */

#ifndef PYTTD_BRIDGE_API_BIND_H
#define PYTTD_BRIDGE_API_BIND_H

#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include "agent.h"
#include "script/api/script_event.hpp"
#include "script/api/script_list.hpp"

namespace nb = nanobind;

namespace pyttd_bridge {

/** contents of a ScriptList as (item, value) pairs; pyttd.api wraps them into an AIList */
using ListPairs = std::vector<std::pair<int64_t, int64_t>>;

inline ListPairs ListToPairs(ScriptList &list)
{
	ListPairs pairs;
	pairs.reserve(list.Count());
	for (SQInteger i = list.Begin(); !list.IsEnd(); i = list.Next()) pairs.emplace_back(i, list.GetValue(i));
	return pairs;
}

/** Python-side type of a Script API result: like PyT, plus owned lists and events */
template <typename R>
auto ResultToPy(R &&r)
{
	using U = std::remove_cvref_t<R>;
	if constexpr (std::is_pointer_v<U> && std::is_base_of_v<ScriptList, std::remove_pointer_t<U>>) {
		/* returned lists are new objects the caller owns (Squirrel would take the reference) */
		ScriptObjectRef<ScriptList> ref(r);
		return r == nullptr ? ListPairs{} : ListToPairs(*r);
	} else if constexpr (std::is_pointer_v<U> && std::is_base_of_v<ScriptEvent, std::remove_pointer_t<U>>) {
		/* events come out of the queue with their reference count transferred to us */
		using E = std::remove_pointer_t<U>;
		return std::shared_ptr<E>(r, [](E *e) { if (e != nullptr) e->Release(); });
	} else {
		return ToPy<U>(r);
	}
}

/** whether a Script API function returns a list, which pyttd.api must wrap */
template <typename R>
constexpr bool RETURNS_LIST = std::is_pointer_v<R> && std::is_base_of_v<ScriptList, std::remove_pointer_t<R>>;

/** wraps a static Script API function so it runs for the current agent with Python-side types */
template <auto Fn> struct Bind;

template <typename R, typename... A, R (*Fn)(A...)>
struct Bind<Fn> {
	using Result = R;

	static auto Call(PyT<A>... args)
	{
		if constexpr (std::is_void_v<R>) {
			Invoke<void>([&]() { Fn(FromPy<A>(args)...); });
		} else if constexpr (RETURNS_LIST<R>) {
			/* read and free a returned list inside the script context: since OpenTTD 16 its memory comes from the script's allocator, which is only active there */
			return Invoke<ListPairs>([&]() { return ResultToPy(Fn(FromPy<A>(args)...)); });
		} else {
			return ResultToPy(Invoke<R>([&]() { return Fn(FromPy<A>(args)...); }));
		}
	}
};

/** (scope, name) of every function returning a list; exported as api._list_returning */
inline nb::list *_list_returning = nullptr; ///< set up by RegisterScriptAPI; never freed, it lives as long as the module

/** register a static Script API function on a Python class or module */
template <auto Fn, typename Scope>
void DefStatic(Scope &scope, const char *name)
{
	if constexpr (std::is_same_v<Scope, nb::module_>) {
		scope.def(name, &Bind<Fn>::Call);
	} else {
		scope.def_static(name, &Bind<Fn>::Call);
	}
	if constexpr (RETURNS_LIST<typename Bind<Fn>::Result>) _list_returning->append(nb::make_tuple(scope, name));
}

/** wraps a Script API method of class C (events) so it runs for the current agent */
template <typename C, auto Fn> struct BindMethod;

template <typename C, typename O, typename R, typename... A, R (O::*Fn)(A...)>
struct BindMethod<C, Fn> {
	static auto Call(C &self, PyT<A>... args)
	{
		if constexpr (std::is_void_v<R>) {
			Invoke<void>([&]() { (self.*Fn)(FromPy<A>(args)...); });
		} else {
			if constexpr (RETURNS_LIST<R>) {
				return Invoke<ListPairs>([&]() { return ResultToPy((self.*Fn)(FromPy<A>(args)...)); });
			} else {
				return ResultToPy(Invoke<R>([&]() { return (self.*Fn)(FromPy<A>(args)...); }));
			}
		}
	}
};

/* getters became const methods in OpenTTD 16 */
template <typename C, typename O, typename R, typename... A, R (O::*Fn)(A...) const>
struct BindMethod<C, Fn> {
	static auto Call(C &self, PyT<A>... args)
	{
		if constexpr (std::is_void_v<R>) {
			Invoke<void>([&]() { (self.*Fn)(FromPy<A>(args)...); });
		} else {
			if constexpr (RETURNS_LIST<R>) {
				return Invoke<ListPairs>([&]() { return ResultToPy((self.*Fn)(FromPy<A>(args)...)); });
			} else {
				return ResultToPy(Invoke<R>([&]() { return (self.*Fn)(FromPy<A>(args)...); }));
			}
		}
	}
};

/** builds a ScriptList subclass for the current agent and returns its contents */
template <typename List, typename Sig> struct ListCtor;

template <typename List, typename... A>
struct ListCtor<List, void (List::*)(A...)> {
	static ListPairs Call(PyT<A>... args)
	{
		return Invoke<ListPairs>([&]() {
			List list(FromPy<A>(args)...);
			return ListToPairs(list);
		});
	}
};

/** value of a Script API constant on the Python side */
template <typename T>
auto ConstToPy(const T &v)
{
	if constexpr (std::is_same_v<T, bool>) {
		return v;
	} else {
		return static_cast<int64_t>(ToPy<T>(v));
	}
}

void RegisterGeneratedAPI(nb::module_ &api, nb::module_ &lists);

} // namespace pyttd_bridge

#endif /* PYTTD_BRIDGE_API_BIND_H */
