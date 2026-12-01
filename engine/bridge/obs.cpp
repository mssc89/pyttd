/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * @file obs.cpp bulk observations: the whole map as numpy arrays in one call
 *
 * parity rule: every value is the result of a Script API query an AI could make for that tile (ScriptTile::IsWaterTile, ScriptRoad::IsRoadTile, ...), evaluated in the agent's script context. Doing it in C++ only saves the per-call Python overhead
 */

#include <nanobind/ndarray.h>

#include "api_bind.h"
#include "script/api/script_airport.hpp"
#include "script/api/script_bridge.hpp"
#include "script/api/script_industry.hpp"
#include "script/api/script_marine.hpp"
#include "script/api/script_tunnel.hpp"
#include "script/api/script_map.hpp"
#include "script/api/script_rail.hpp"
#include "script/api/script_road.hpp"
#include "script/api/script_tile.hpp"

using namespace pyttd_bridge;

/** channels of TileChannels(), in order */
static const char *const TILE_CHANNELS[] = {"height",    ///< ScriptTile::GetMinHeight
	"slope",     ///< ScriptTile::GetSlope (bit mask of raised corners)
	"owner",     ///< ScriptTile::GetOwner: 0 nobody, 1 the agent, 2 another company
	"buildable", ///< ScriptTile::IsBuildable
	"water",     ///< ScriptTile::IsWaterTile
	"road",      ///< ScriptRoad::IsRoadTile
	"rail",      ///< ScriptRail::IsRailTile
	"station",   ///< ScriptTile::IsStationTile
	"industry",  ///< ScriptIndustry::IsValidIndustry(ScriptIndustry::GetIndustryID)
	"house",     ///< ScriptTile::IsHouseTile
	"trees",     ///< ScriptTile::HasTreeOnTile
};
static constexpr size_t NUM_CHANNELS = std::size(TILE_CHANNELS);

using TileArray = nb::ndarray<nb::numpy, uint8_t, nb::ndim<3>, nb::c_contig>;

/** the map as a (channels, height, width) uint8 array, for the current agent */
static TileArray TileChannels()
{
	std::unique_ptr<uint8_t[]> buffer;
	size_t w = 0, h = 0;
	Invoke<void>([&] {
		w = ScriptMap::GetMapSizeX();
		h = ScriptMap::GetMapSizeY();
		buffer = std::make_unique<uint8_t[]>(NUM_CHANNELS * w * h);
		uint8_t *data = buffer.get();
		::CompanyID self = ScriptAccess::GetCompany();
		size_t plane = w * h;
		for (size_t y = 0; y < h; y++) {
			for (size_t x = 0; x < w; x++) {
				TileIndex tile = ScriptMap::GetTileIndex(static_cast<SQInteger>(x), static_cast<SQInteger>(y));
				uint8_t *p = data + y * w + x;
				ScriptCompany::CompanyID owner = ScriptTile::GetOwner(tile);
				p[0 * plane] = static_cast<uint8_t>(std::clamp<SQInteger>(ScriptTile::GetMinHeight(tile), 0, 255));
				p[1 * plane] = static_cast<uint8_t>(ScriptTile::GetSlope(tile));
				p[2 * plane] = owner == ScriptCompany::COMPANY_INVALID ? 0 : (static_cast<int>(owner) == self.base() ? 1 : 2);
				p[3 * plane] = ScriptTile::IsBuildable(tile);
				p[4 * plane] = ScriptTile::IsWaterTile(tile);
				p[5 * plane] = ScriptRoad::IsRoadTile(tile);
				p[6 * plane] = ScriptRail::IsRailTile(tile);
				p[7 * plane] = ScriptTile::IsStationTile(tile);
				p[8 * plane] = ScriptIndustry::IsValidIndustry(ScriptIndustry::GetIndustryID(tile));
				p[9 * plane] = ScriptTile::IsHouseTile(tile);
				p[10 * plane] = ScriptTile::HasTreeOnTile(tile);
			}
		}
	});
	uint8_t *data = buffer.release();
	nb::capsule owner(data, [](void *p) noexcept { delete[] static_cast<uint8_t *>(p); });
	return TileArray(data, {NUM_CHANNELS, h, w}, owner);
}

void RegisterObservations(nb::module_ &m)
{
	nb::list channels;
	for (const char *name : TILE_CHANNELS) channels.append(name);
	m.attr("TILE_CHANNELS") = channels;
	m.def("tile_channels", &TileChannels, "The map as a (channels, height, width) uint8 array of Script API tile queries for the current agent; see TILE_CHANNELS.");
}
