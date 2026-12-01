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

/** Channels of TileFeatures(), in order. Unlike TILE_CHANNELS they do not depend on the observing company. */
static const char *const TILE_FEATURES[] = {
	"height",      ///< ScriptTile::GetMinHeight
	"slope",       ///< ScriptTile::GetSlope (bit mask of raised corners, plus the steep bit)
	"owner",       ///< ScriptTile::GetOwner: the company index, 255 for none (towns, nature)
	"buildable",   ///< ScriptTile::IsBuildable
	"water",       ///< 1 ScriptTile::IsWaterTile, 2 ScriptMarine::IsCanalTile, 3 ScriptTile::IsCoastTile, 4 ScriptMarine::IsLockTile
	"road",        ///< ScriptRoad::IsRoadTile
	"road_links",  ///< ScriptRoad::AreRoadTilesConnected to the tile at x+1 (bit 0) and at y+1 (bit 1)
	"rail_tracks", ///< ScriptRail::GetRailTracks (RailTrack bits; 0 without rail)
	"signals",     ///< ScriptRail::GetSignalType towards x-1, y-1, x+1, y+1 is not SIGNALTYPE_NONE (bits 0-3)
	"depot",       ///< 1 ScriptRail::IsRailDepotTile, 2 ScriptRoad::IsRoadDepotTile, 3 ScriptMarine::IsWaterDepotTile, 4 ScriptAirport::IsHangarTile
	"station",     ///< 1/2 rail station along x/y (ScriptRail::GetRailStationDirection), 3 road stop, 4 drive-through stop, 5 airport, 6 dock, 7 buoy, 8 other station tile
	"crossing",    ///< 1 ScriptBridge::IsBridgeTile (a bridge end), 2 ScriptTunnel::IsTunnelTile (a tunnel end)
	"industry",    ///< ScriptIndustry::GetIndustryType of the tile's industry, plus 1 (0 for none)
	"house",       ///< ScriptTile::IsHouseTile
	"trees",       ///< ScriptTile::HasTreeOnTile
	"terrain",     ///< ScriptTile::GetTerrainType (0 normal, 1 desert, 2 rainforest, 3 snow)
	"town",        ///< ScriptTile::GetTownAuthority is a town
	"ground",      ///< 1 ScriptTile::IsFarmTile, 2 ScriptTile::IsRoughTile
};
static constexpr size_t NUM_FEATURES = std::size(TILE_FEATURES);

/** One tile's TILE_FEATURES. */
static void TileFeatureValues(TileIndex tile, uint8_t *p, size_t plane)
{
	auto set = [&](size_t channel, SQInteger value) { p[channel * plane] = static_cast<uint8_t>(std::clamp<SQInteger>(value, 0, 255)); };
	SQInteger x = ScriptMap::GetTileX(tile), y = ScriptMap::GetTileY(tile);
	auto neighbour = [&](int dx, int dy) { return ScriptMap::GetTileIndex(x + dx, y + dy); };

	set(0, ScriptTile::GetMinHeight(tile));
	set(1, ScriptTile::GetSlope(tile));
	ScriptCompany::CompanyID owner = ScriptTile::GetOwner(tile);
	set(2, owner == ScriptCompany::COMPANY_INVALID ? 255 : static_cast<SQInteger>(owner));
	set(3, ScriptTile::IsBuildable(tile));
	set(4, ScriptMarine::IsLockTile(tile) ? 4 : ScriptTile::IsCoastTile(tile) ? 3 : ScriptMarine::IsCanalTile(tile) ? 2 : ScriptTile::IsWaterTile(tile) ? 1 : 0);
	bool road = ScriptRoad::IsRoadTile(tile);
	set(5, road);
	if (road || ScriptBridge::IsBridgeTile(tile) || ScriptTunnel::IsTunnelTile(tile) || ScriptRoad::IsRoadStationTile(tile) || ScriptRoad::IsRoadDepotTile(tile)) {
		set(6, (ScriptRoad::AreRoadTilesConnected(tile, neighbour(1, 0)) ? 1 : 0) | (ScriptRoad::AreRoadTilesConnected(tile, neighbour(0, 1)) ? 2 : 0));
	}
	SQInteger tracks = ScriptRail::GetRailTracks(tile);
	if (tracks != ScriptRail::RAILTRACK_INVALID) {
		set(7, tracks);
		SQInteger signals = 0;
		const int dirs[4][2] = {{-1, 0}, {0, -1}, {1, 0}, {0, 1}};
		for (int d = 0; d < 4; d++) {
			if (ScriptRail::GetSignalType(tile, neighbour(dirs[d][0], dirs[d][1])) != ScriptRail::SIGNALTYPE_NONE) signals |= 1 << d;
		}
		set(8, signals);
	}
	set(9, ScriptRail::IsRailDepotTile(tile) ? 1 : ScriptRoad::IsRoadDepotTile(tile) ? 2 : ScriptMarine::IsWaterDepotTile(tile) ? 3 : ScriptAirport::IsHangarTile(tile) ? 4 : 0);
	if (ScriptTile::IsStationTile(tile)) {
		SQInteger station = 8;
		if (ScriptRail::IsRailStationTile(tile)) {
			station = ScriptRail::GetRailStationDirection(tile) == ScriptRail::RAILTRACK_NE_SW ? 1 : 2;
		} else if (ScriptRoad::IsDriveThroughRoadStationTile(tile)) {
			station = 4;
		} else if (ScriptRoad::IsRoadStationTile(tile)) {
			station = 3;
		} else if (ScriptAirport::IsAirportTile(tile)) {
			station = 5;
		} else if (ScriptMarine::IsDockTile(tile)) {
			station = 6;
		} else if (ScriptMarine::IsBuoyTile(tile)) {
			station = 7;
		}
		set(10, station);
	}
	set(11, ScriptBridge::IsBridgeTile(tile) ? 1 : ScriptTunnel::IsTunnelTile(tile) ? 2 : 0);
	IndustryID industry = ScriptIndustry::GetIndustryID(tile);
	if (ScriptIndustry::IsValidIndustry(industry)) set(12, ScriptIndustry::GetIndustryType(industry) + 1);
	set(13, ScriptTile::IsHouseTile(tile));
	set(14, ScriptTile::HasTreeOnTile(tile));
	set(15, ScriptTile::GetTerrainType(tile));
	set(16, ScriptTile::GetTownAuthority(tile) != TownID::Invalid());
	set(17, ScriptTile::IsFarmTile(tile) ? 1 : ScriptTile::IsRoughTile(tile) ? 2 : 0);
}

/** TILE_FEATURES of the tiles x0 <= x < x0+w, y0 <= y < y0+h (clipped to the map), as a (features, h, w) uint8 array. */
static TileArray TileFeatures(SQInteger x0, SQInteger y0, SQInteger w, SQInteger h)
{
	std::unique_ptr<uint8_t[]> buffer;
	Invoke<void>([&] {
		SQInteger mx = ScriptMap::GetMapSizeX(), my = ScriptMap::GetMapSizeY();
		if (w < 0) w = mx;
		if (h < 0) h = my;
		x0 = std::clamp<SQInteger>(x0, 0, mx);
		y0 = std::clamp<SQInteger>(y0, 0, my);
		w = std::clamp<SQInteger>(w, 0, mx - x0);
		h = std::clamp<SQInteger>(h, 0, my - y0);
		size_t plane = static_cast<size_t>(w * h);
		buffer = std::make_unique<uint8_t[]>(NUM_FEATURES * plane);
		std::fill_n(buffer.get(), NUM_FEATURES * plane, 0);
		/* ScriptRoad::AreRoadTilesConnected looks at the script's current road type: use plain road. */
		::RoadType road_type = ScriptAccess::GetRoadType();
		ScriptAccess::SetRoadType(ROADTYPE_ROAD);
		for (SQInteger y = 0; y < h; y++) {
			for (SQInteger x = 0; x < w; x++) {
				TileFeatureValues(ScriptMap::GetTileIndex(x0 + x, y0 + y), buffer.get() + y * w + x, plane);
			}
		}
		ScriptAccess::SetRoadType(road_type);
	});
	uint8_t *data = buffer.release();
	nb::capsule owner(data, [](void *p) noexcept { delete[] static_cast<uint8_t *>(p); });
	return TileArray(data, {NUM_FEATURES, static_cast<size_t>(h), static_cast<size_t>(w)}, owner);
}

using LabelArray = nb::ndarray<nb::numpy, int32_t, nb::ndim<3>, nb::c_contig>;

/** Disjoint sets over tile indices (path halving, union by index). */
struct TileSets {
	std::vector<int32_t> parent;
	explicit TileSets(size_t n) : parent(n) { for (size_t i = 0; i < n; i++) parent[i] = static_cast<int32_t>(i); }
	int32_t Find(int32_t i)
	{
		while (parent[i] != i) i = parent[i] = parent[parent[i]];
		return i;
	}
	void Join(int32_t a, int32_t b)
	{
		a = Find(a);
		b = Find(b);
		if (a != b) parent[std::max(a, b)] = std::min(a, b);
	}
};

/* Tile edges as bits: +x (south-west), +y (south-east), -x (north-east), -y (north-west). */
static constexpr uint8_t EDGE_PX = 1, EDGE_PY = 2, EDGE_MX = 4, EDGE_MY = 8;

/** The tile edges a rail tile's track pieces reach (ScriptRail::GetRailTracks bits). */
static uint8_t TrackEdges(SQInteger tracks)
{
	uint8_t e = 0;
	if (tracks & ScriptRail::RAILTRACK_NE_SW) e |= EDGE_MX | EDGE_PX;
	if (tracks & ScriptRail::RAILTRACK_NW_SE) e |= EDGE_MY | EDGE_PY;
	if (tracks & ScriptRail::RAILTRACK_NW_NE) e |= EDGE_MY | EDGE_MX;
	if (tracks & ScriptRail::RAILTRACK_SW_SE) e |= EDGE_PX | EDGE_PY;
	if (tracks & ScriptRail::RAILTRACK_NW_SW) e |= EDGE_MY | EDGE_PX;
	if (tracks & ScriptRail::RAILTRACK_NE_SE) e |= EDGE_MX | EDGE_PY;
	return e;
}

/** The edge of `tile` that faces `to`, a tile in a straight line from it (0 if neither). */
static uint8_t EdgeTowards(TileIndex tile, TileIndex to)
{
	SQInteger dx = ScriptMap::GetTileX(to) - ScriptMap::GetTileX(tile), dy = ScriptMap::GetTileY(to) - ScriptMap::GetTileY(tile);
	if (dy == 0 && dx != 0) return dx > 0 ? EDGE_PX : EDGE_MX;
	if (dx == 0 && dy != 0) return dy > 0 ? EDGE_PY : EDGE_MY;
	return 0;
}

/**
 * The connected pieces of the road and of the rail network, as a (2, h, w) int32 array of labels
 * (0, 1, ... per network, numbered by first tile; -1 where the tile carries no road / no rail).
 * Road tiles are joined where ScriptRoad::AreRoadTilesConnected (plain road), rail tiles where both
 * have a track piece reaching the shared edge (a depot only through its front, a bridge or tunnel
 * end only on its open side); bridge and tunnel ends are joined to their other end. Whether a train
 * can turn between two pieces on one tile is not checked: the labels say what is joined at all.
 */
static LabelArray NetworkComponents()
{
	std::unique_ptr<int32_t[]> buffer;
	size_t w = 0, h = 0;
	Invoke<void>([&] {
		w = ScriptMap::GetMapSizeX();
		h = ScriptMap::GetMapSizeY();
		size_t n = w * h;
		buffer = std::make_unique<int32_t[]>(2 * n);
		::RoadType road_type = ScriptAccess::GetRoadType();
		ScriptAccess::SetRoadType(ROADTYPE_ROAD);
		auto index = [&](TileIndex t) { return static_cast<int32_t>(ScriptMap::GetTileY(t) * w + ScriptMap::GetTileX(t)); };
		auto crossing_end = [](TileIndex t) {
			if (ScriptBridge::IsBridgeTile(t)) return ScriptBridge::GetOtherBridgeEnd(t);
			if (ScriptTunnel::IsTunnelTile(t)) return ScriptTunnel::GetOtherTunnelEnd(t);
			return TileIndex(INVALID_TILE);
		};

		/* Road. */
		std::vector<uint8_t> has(n, 0);
		TileSets road(n);
		for (size_t y = 0; y < h; y++) {
			for (size_t x = 0; x < w; x++) {
				TileIndex t = ScriptMap::GetTileIndex(x, y);
				if (!ScriptRoad::IsRoadTile(t) && !ScriptRoad::IsRoadStationTile(t) && !ScriptRoad::IsRoadDepotTile(t) &&
						!ScriptTile::HasTransportType(t, ScriptTile::TRANSPORT_ROAD)) continue;  // stops have no transport type
				size_t i = y * w + x;
				has[i] = 1;
				if (x + 1 < w && ScriptRoad::AreRoadTilesConnected(t, ScriptMap::GetTileIndex(x + 1, y))) road.Join(i, i + 1);
				if (y + 1 < h && ScriptRoad::AreRoadTilesConnected(t, ScriptMap::GetTileIndex(x, y + 1))) road.Join(i, i + w);
				TileIndex other = crossing_end(t);
				if (other != INVALID_TILE) road.Join(i, index(other));
			}
		}
		int32_t *out = buffer.get();
		std::vector<int32_t> number(n, -1);
		int32_t next = 0;
		for (size_t i = 0; i < n; i++) {
			if (!has[i]) {
				out[i] = -1;
				continue;
			}
			int32_t r = road.Find(i);
			if (number[r] < 0) number[r] = next++;
			out[i] = number[r];
		}

		/* Rail: the edges each tile's rail reaches, then joins across shared edges. */
		std::vector<uint8_t> edges(n, 0);
		std::fill(has.begin(), has.end(), 0);
		TileSets rail(n);
		for (size_t y = 0; y < h; y++) {
			for (size_t x = 0; x < w; x++) {
				TileIndex t = ScriptMap::GetTileIndex(x, y);
				if (!ScriptRail::IsRailTile(t) && !ScriptRail::IsRailStationTile(t) && !ScriptRail::IsRailDepotTile(t) &&
						!ScriptTile::HasTransportType(t, ScriptTile::TRANSPORT_RAIL)) continue;
				size_t i = y * w + x;
				has[i] = 1;
				TileIndex other = crossing_end(t);
				if (ScriptRail::IsRailDepotTile(t)) {
					edges[i] = EdgeTowards(t, ScriptRail::GetRailDepotFrontTile(t));
				} else if (other != INVALID_TILE) {
					uint8_t towards = EdgeTowards(t, other);  // the open side is the opposite one
					edges[i] = towards == EDGE_PX ? EDGE_MX : towards == EDGE_MX ? EDGE_PX : towards == EDGE_PY ? EDGE_MY : EDGE_PY;
					rail.Join(i, index(other));
				} else if (ScriptRail::IsRailStationTile(t)) {
					edges[i] = TrackEdges(ScriptRail::GetRailStationDirection(t));
				} else {
					SQInteger tracks = ScriptRail::GetRailTracks(t);
					if (tracks != ScriptRail::RAILTRACK_INVALID) edges[i] = TrackEdges(tracks);
				}
			}
		}
		for (size_t y = 0; y < h; y++) {
			for (size_t x = 0; x < w; x++) {
				size_t i = y * w + x;
				if (!has[i]) continue;
				if (x + 1 < w && has[i + 1] && (edges[i] & EDGE_PX) && (edges[i + 1] & EDGE_MX)) rail.Join(i, i + 1);
				if (y + 1 < h && has[i + w] && (edges[i] & EDGE_PY) && (edges[i + w] & EDGE_MY)) rail.Join(i, i + w);
			}
		}
		std::fill(number.begin(), number.end(), -1);
		next = 0;
		for (size_t i = 0; i < n; i++) {
			if (!has[i]) {
				out[n + i] = -1;
				continue;
			}
			int32_t r = rail.Find(i);
			if (number[r] < 0) number[r] = next++;
			out[n + i] = number[r];
		}
		ScriptAccess::SetRoadType(road_type);
	});
	int32_t *data = buffer.release();
	nb::capsule owner(data, [](void *p) noexcept { delete[] static_cast<int32_t *>(p); });
	return LabelArray(data, {2, h, w}, owner);
}

using LinkArray = nb::ndarray<nb::numpy, uint8_t, nb::ndim<3>, nb::c_contig>;

/**
 * The links between neighbouring tiles of the road and of the rail network, under NetworkComponents' rules,
 * as a (2, h, w) uint8 array of bits: LINK_HAS (the tile carries road / rail), LINK_PX (joined to the tile at
 * x + 1), LINK_PY (joined to the tile at y + 1); and the bridges and tunnels as a list of
 * (network, tile, other end) (network 0 road, 1 rail), whose ends are joined to each other.
 */
static constexpr uint8_t LINK_HAS = 1, LINK_PX = 2, LINK_PY = 4;

static nb::tuple NetworkLinks()
{
	std::unique_ptr<uint8_t[]> buffer;
	std::vector<int64_t> long_links;
	size_t w = 0, h = 0;
	Invoke<void>([&] {
		w = ScriptMap::GetMapSizeX();
		h = ScriptMap::GetMapSizeY();
		size_t n = w * h;
		buffer = std::make_unique<uint8_t[]>(2 * n);
		uint8_t *out = buffer.get();
		std::fill(out, out + 2 * n, 0);
		::RoadType road_type = ScriptAccess::GetRoadType();
		ScriptAccess::SetRoadType(ROADTYPE_ROAD);
		auto crossing_end = [](TileIndex t) {
			if (ScriptBridge::IsBridgeTile(t)) return ScriptBridge::GetOtherBridgeEnd(t);
			if (ScriptTunnel::IsTunnelTile(t)) return ScriptTunnel::GetOtherTunnelEnd(t);
			return TileIndex(INVALID_TILE);
		};

		/* Road. */
		for (size_t y = 0; y < h; y++) {
			for (size_t x = 0; x < w; x++) {
				TileIndex t = ScriptMap::GetTileIndex(x, y);
				if (!ScriptRoad::IsRoadTile(t) && !ScriptRoad::IsRoadStationTile(t) && !ScriptRoad::IsRoadDepotTile(t) &&
						!ScriptTile::HasTransportType(t, ScriptTile::TRANSPORT_ROAD)) continue;
				size_t i = y * w + x;
				out[i] |= LINK_HAS;
				if (x + 1 < w && ScriptRoad::AreRoadTilesConnected(t, ScriptMap::GetTileIndex(x + 1, y))) out[i] |= LINK_PX;
				if (y + 1 < h && ScriptRoad::AreRoadTilesConnected(t, ScriptMap::GetTileIndex(x, y + 1))) out[i] |= LINK_PY;
				TileIndex other = crossing_end(t);
				if (other != INVALID_TILE && other.base() > t.base()) {
					long_links.push_back(0);
					long_links.push_back(static_cast<int64_t>(i));
					long_links.push_back(static_cast<int64_t>(ScriptMap::GetTileY(other) * w + ScriptMap::GetTileX(other)));
				}
			}
		}

		/* Rail: the edges each tile's rail reaches; neighbours are linked across a shared edge both reach. */
		std::vector<uint8_t> edges(n, 0);
		uint8_t *rail = out + n;
		for (size_t y = 0; y < h; y++) {
			for (size_t x = 0; x < w; x++) {
				TileIndex t = ScriptMap::GetTileIndex(x, y);
				if (!ScriptRail::IsRailTile(t) && !ScriptRail::IsRailStationTile(t) && !ScriptRail::IsRailDepotTile(t) &&
						!ScriptTile::HasTransportType(t, ScriptTile::TRANSPORT_RAIL)) continue;
				size_t i = y * w + x;
				rail[i] |= LINK_HAS;
				TileIndex other = crossing_end(t);
				if (ScriptRail::IsRailDepotTile(t)) {
					edges[i] = EdgeTowards(t, ScriptRail::GetRailDepotFrontTile(t));
				} else if (other != INVALID_TILE) {
					uint8_t towards = EdgeTowards(t, other);
					edges[i] = towards == EDGE_PX ? EDGE_MX : towards == EDGE_MX ? EDGE_PX : towards == EDGE_PY ? EDGE_MY : EDGE_PY;
					if (other.base() > t.base()) {
						long_links.push_back(1);
						long_links.push_back(static_cast<int64_t>(i));
						long_links.push_back(static_cast<int64_t>(ScriptMap::GetTileY(other) * w + ScriptMap::GetTileX(other)));
					}
				} else if (ScriptRail::IsRailStationTile(t)) {
					edges[i] = TrackEdges(ScriptRail::GetRailStationDirection(t));
				} else {
					SQInteger tracks = ScriptRail::GetRailTracks(t);
					if (tracks != ScriptRail::RAILTRACK_INVALID) edges[i] = TrackEdges(tracks);
				}
			}
		}
		for (size_t y = 0; y < h; y++) {
			for (size_t x = 0; x < w; x++) {
				size_t i = y * w + x;
				if (!(rail[i] & LINK_HAS)) continue;
				if (x + 1 < w && (rail[i + 1] & LINK_HAS) && (edges[i] & EDGE_PX) && (edges[i + 1] & EDGE_MX)) rail[i] |= LINK_PX;
				if (y + 1 < h && (rail[i + w] & LINK_HAS) && (edges[i] & EDGE_PY) && (edges[i + w] & EDGE_MY)) rail[i] |= LINK_PY;
			}
		}
		ScriptAccess::SetRoadType(road_type);
	});
	uint8_t *data = buffer.release();
	nb::capsule owner(data, [](void *p) noexcept { delete[] static_cast<uint8_t *>(p); });
	nb::list longs;
	for (size_t k = 0; k + 2 < long_links.size(); k += 3) {
		longs.append(nb::make_tuple(long_links[k], long_links[k + 1], long_links[k + 2]));
	}
	return nb::make_tuple(LinkArray(data, {2, h, w}, owner), longs);
}

void RegisterObservations(nb::module_ &m)
{
	nb::list features;
	for (const char *name : TILE_FEATURES) features.append(name);
	m.attr("TILE_FEATURES") = features;
	m.def("tile_features", &TileFeatures, nb::arg("x0") = 0, nb::arg("y0") = 0, nb::arg("w") = -1, nb::arg("h") = -1, "TILE_FEATURES of a rectangle of the map (default: all of it) as a (features, h, w) uint8 array; values do not depend on the agent.");
	m.def("network_links", &NetworkLinks, "Links between neighbouring tiles of the road and rail networks (network_components' rules): a (2, h, w) uint8 array of bits 1 (has road / rail), 2 (joined to x + 1), 4 (joined to y + 1), and the bridges and tunnels as a list of (network, tile, other end tile) (network 0 road, 1 rail).");
	m.def("network_components", &NetworkComponents, "Connected pieces of the road and of the rail network as a (2, h, w) int32 array of labels (-1: no road / no rail).");

	nb::list channels;
	for (const char *name : TILE_CHANNELS) channels.append(name);
	m.attr("TILE_CHANNELS") = channels;
	m.def("tile_channels", &TileChannels, "The map as a (channels, height, width) uint8 array of Script API tile queries for the current agent; see TILE_CHANNELS.");
}
