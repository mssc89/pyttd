/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/** @file command_args.h command arguments between OpenTTD and Python, both ways: recorded commands are decoded with ToArg, and agents' raw commands are built with FromArg, so a recorded command can be issued again as it is */

#ifndef PYTTD_BRIDGE_COMMAND_ARGS_H
#define PYTTD_BRIDGE_COMMAND_ARGS_H

#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/variant.h>
#include <nanobind/stl/vector.h>

#include "stdafx.h"
#include "command_func.h"
#include "autoreplace_cmd.h"
#include "company_cmd.h"
#include "depot_cmd.h"
#include "economy_cmd.h"
#include "engine_cmd.h"
#include "goal_cmd.h"
#include "group_cmd.h"
#include "industry_cmd.h"
#include "league_cmd.h"
#include "landscape_cmd.h"
#include "misc_cmd.h"
#include "news_cmd.h"
#include "object_cmd.h"
#include "order_cmd.h"
#include "rail_cmd.h"
#include "road_cmd.h"
#include "roadveh_cmd.h"
#include "settings_cmd.h"
#include "signs_cmd.h"
#include "station_cmd.h"
#include "story_cmd.h"
#include "subsidy_cmd.h"
#include "terraform_cmd.h"
#include "timetable_cmd.h"
#include "town_cmd.h"
#include "train_cmd.h"
#include "tree_cmd.h"
#include "tunnelbridge_cmd.h"
#include "vehicle_cmd.h"
#include "viewport_cmd.h"
#include "water_cmd.h"
#include "waypoint_cmd.h"
#include "misc/endian_buffer.hpp"
#include "order_base.h"
#include "vehiclelist.h"
#include "script/api/script_object.hpp"
#include "script/api/script_error.hpp"

#include <stdexcept>
#include <variant>

namespace pyttd_bridge {

/** a command argument as Python sees it: a number (tiles, IDs, enums, flags), a string, or the fields of a structured argument (an order, a vehicle list) */
using Arg = std::variant<int64_t, std::string, std::vector<int64_t>>;

/** any number-like value (integers, enums, bit sets, strong IDs) as an int64 */
template <class T>
static int64_t ToInt(const T &v)
{
	if constexpr (std::is_enum_v<T>) {
		return static_cast<int64_t>(to_underlying(v));
	} else if constexpr (std::is_integral_v<T>) {
		return static_cast<int64_t>(v);
	} else if constexpr (requires { v.base(); }) {
		return static_cast<int64_t>(v.base());
	} else {
		return static_cast<int64_t>(v);
	}
}

template <class T>
static Arg ToArg(const T &v)
{
	if constexpr (std::is_same_v<T, std::string>) {
		return v;
	} else if constexpr (std::is_same_v<T, Order>) {
		/* type, destination, non-stop flags, stop location, load, unload, depot order, depot action, refit cargo */
		return std::vector<int64_t>{ToInt(v.GetType()), ToInt(v.GetDestination().value), ToInt(v.GetNonStopType()), ToInt(v.GetStopLocation()), ToInt(v.GetLoadType()), ToInt(v.GetUnloadType()), ToInt(v.GetDepotOrderType()), ToInt(v.GetDepotActionType()), ToInt(v.GetRefitCargo())};
	} else if constexpr (std::is_same_v<T, VehicleListIdentifier>) {
		return std::vector<int64_t>{ToInt(v.type), ToInt(v.vtype), ToInt(v.company), ToInt(v.index)};
	} else if constexpr (std::is_enum_v<T> || std::is_integral_v<T> || requires { v.base(); } || std::is_convertible_v<T, int64_t>) {
		return ToInt(v);
	} else {
		return std::string("?"); // a type without a plain value (e.g. encoded text)
	}
}

/** an Order from the fields ToArg gives it: type, destination, non-stop flags, stop location, load, unload, depot order, depot action, refit cargo */
inline Order OrderFromFields(const std::vector<int64_t> &f)
{
	if (f.size() != 9) throw std::invalid_argument("an order has 9 fields");
	Order o;
	switch (static_cast<OrderType>(f[0])) {
		case OT_GOTO_STATION:
			o.MakeGoToStation(StationID(static_cast<StationID::BaseType>(f[1])));
			o.SetNonStopType(OrderNonStopFlags(static_cast<uint8_t>(f[2])));
			o.SetStopLocation(static_cast<OrderStopLocation>(f[3]));
			o.SetLoadType(static_cast<OrderLoadType>(f[4]));
			o.SetUnloadType(static_cast<OrderUnloadType>(f[5]));
			if (f[8] != CARGO_NO_REFIT) o.SetRefit(static_cast<CargoType>(f[8]));
			break;
		case OT_GOTO_DEPOT:
			o.MakeGoToDepot(DestinationID(static_cast<size_t>(f[1])), OrderDepotTypeFlags(static_cast<uint8_t>(f[6])), OrderNonStopFlags(static_cast<uint8_t>(f[2])), OrderDepotActionFlags(static_cast<uint8_t>(f[7])), static_cast<CargoType>(f[8]));
			break;
		case OT_GOTO_WAYPOINT:
			o.MakeGoToWaypoint(StationID(static_cast<StationID::BaseType>(f[1])));
			o.SetNonStopType(OrderNonStopFlags(static_cast<uint8_t>(f[2])));
			break;
		case OT_CONDITIONAL: {
			/* the condition lives in the raw type and flags bytes, which the fields cover except flags bit 7 */
			uint8_t flags = static_cast<uint8_t>(f[5] | (f[7] << 3) | (f[4] << 4));
			o.MakeConditional(static_cast<VehicleOrderID>(flags));
			o.SetDestination(DestinationID(static_cast<size_t>(f[1])));
			o.SetConditionComparator(static_cast<OrderConditionComparator>(((f[3] >> 1) & 1) | (f[2] << 1)));
			break;
		}
		default:
			throw std::invalid_argument("orders of type " + std::to_string(f[0]) + " cannot be given");
	}
	return o;
}

/** a command argument of type T from Python (the inverse of ToArg) */
template <class T>
static T FromArg(nanobind::handle h)
{
	namespace nb = nanobind;
	if constexpr (std::is_same_v<T, std::string>) {
		return nb::cast<std::string>(h);
	} else if constexpr (std::is_same_v<T, Order>) {
		return OrderFromFields(nb::cast<std::vector<int64_t>>(h));
	} else if constexpr (std::is_same_v<T, VehicleListIdentifier>) {
		auto f = nb::cast<std::vector<int64_t>>(h);
		if (f.size() != 4) throw std::invalid_argument("a vehicle list has 4 fields");
		VehicleListIdentifier v;
		v.type = static_cast<VehicleListType>(f[0]);
		v.vtype = static_cast<VehicleType>(f[1]);
		v.company = CompanyID(static_cast<CompanyID::BaseType>(f[2]));
		v.index = static_cast<uint32_t>(f[3]);
		return v;
	} else if constexpr (std::is_same_v<T, bool>) {
		return nb::cast<int64_t>(h) != 0;
	} else if constexpr (std::is_enum_v<T> || std::is_integral_v<T>) {
		return static_cast<T>(nb::cast<int64_t>(h));
	} else if constexpr (requires(T t) { T(static_cast<std::remove_cvref_t<decltype(t.base())>>(0)); }) {
		using Base = std::remove_cvref_t<decltype(std::declval<T>().base())>;
		return T(static_cast<Base>(nb::cast<int64_t>(h)));
	} else if constexpr (std::is_constructible_v<T, int64_t>) {
		return T(nb::cast<int64_t>(h));
	} else {
		throw std::invalid_argument("this command takes an argument that cannot be given from Python");
	}
}

} // namespace pyttd_bridge

#endif /* PYTTD_BRIDGE_COMMAND_ARGS_H */
