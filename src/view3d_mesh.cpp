/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d_mesh.cpp Builds the 3D models of the land, everything on it, and the vehicles. */

#include "stdafx.h"
#include "view3d.h"
#include "window_func.h"
#include "window_gui.h"
#include "widgets/rail_widget.h"
#include "tilehighlight_func.h"
#include "aircraft.h"
#include "bridge_map.h"
#include "clear_map.h"
#include "company_base.h"
#include "company_func.h"
#include "effectvehicle_base.h"
#include "effectvehicle_func.h"
#include "industry.h"
#include "industry_map.h"
#include "landscape.h"
#include "newgrf_cargo.h"
#include "object_map.h"
#include "palette_func.h"
#include "rail.h"
#include "rail_map.h"
#include "road_map.h"
#include "roadveh.h"
#include "settings_type.h"
#include "ship.h"
#include "elrail_func.h"
#include "spritecache.h"
#include "station_map.h"
#include "tile_cmd.h"
#include "town.h"
#include "town_map.h"
#include "timer/timer_game_tick.h"
#include "train.h"
#include "tree_map.h"
#include "tunnel_map.h"
#include "tunnelbridge_map.h"
#include "vehicle_func.h"
#include "water_map.h"
#include "spriteloader/spriteloader.hpp"

#include "table/sprites.h"

#include "table/airporttile_ids.h"

#include "bridge.h"
#include "rail_construction.h"
#include "safeguards.h"

static constexpr float LEVEL = static_cast<float>(TILE_HEIGHT) / TILE_SIZE; ///< Height of a height level.

Colour3D Colour3D::Shaded(float f) const
{
	Colour3D c = *this;
	c.r = static_cast<uint8_t>(std::min(c.r * f, 255.0f));
	c.g = static_cast<uint8_t>(std::min(c.g * f, 255.0f));
	c.b = static_cast<uint8_t>(std::min(c.b * f, 255.0f));
	return c;
}

Colour3D Colour3D::Mix(Colour3D o, float f) const
{
	Colour3D c = *this;
	c.r = static_cast<uint8_t>(r + (o.r - r) * f);
	c.g = static_cast<uint8_t>(g + (o.g - g) * f);
	c.b = static_cast<uint8_t>(b + (o.b - b) * f);
	return c;
}

static constexpr Colour3D CONCRETE{0xCFCBC0};
static constexpr Colour3D STONE{0x9C9488};
static constexpr Colour3D ASPHALT{0x596063};
static constexpr Colour3D PAVEMENT{0xB9B7AE};
static constexpr Colour3D BALLAST{0xA29A90};
static constexpr Colour3D SLEEPER{0x765844};
static constexpr Colour3D STEEL{0xD5DDE0};
static constexpr Colour3D DARK{0x2A363B};
static constexpr Colour3D GLASS{0x51707C};
static constexpr Colour3D WATER{0x3E9FC0};
static constexpr Colour3D SNOW{0xF2F6F8};
static constexpr Colour3D DESERT{0xE6CB8A};
static constexpr Colour3D SAND{0xE0CD98};
static constexpr Colour3D DIRT{0xA98D62};

/** Always the same random number for the same input. */
static uint32_t Hash(uint32_t a, uint32_t b = 0, uint32_t c = 0)
{
	uint32_t h = a * 0x9E3779B1u ^ b * 0x85EBCA77u ^ c * 0xC2B2AE3Du;
	h ^= h >> 15;
	h *= 0x2C1B3C6Du;
	h ^= h >> 12;
	h *= 0x297A2D39u;
	return h ^ (h >> 15);
}

/** The same as a number from 0 to 1. */
static float Random01(uint32_t a, uint32_t b = 0, uint32_t c = 0)
{
	return (Hash(a, b, c) & 0xFFFF) / 65535.0f;
}

static Colour3D FromPalette(PixelColour p)
{
	const Colour &c = _cur_palette.palette[p.p];
	return Colour3D{static_cast<uint32_t>(c.r << 16 | c.g << 8 | c.b)};
}

static Colour3D CompanyColour(Colours colour, Shade shade = Shade::Normal)
{
	return IsValidColours(colour) ? FromPalette(GetColourGradient(colour, shade)) : Colour3D{0x8A9499};
}

static Colour3D OwnerColour(Owner owner)
{
	const Company *c = Company::GetIfValid(owner);
	return c == nullptr ? Colour3D{0x8A9499} : CompanyColour(c->colour);
}

/* ---- Simple shapes ---- */

/** Adds shapes to a mesh. */
class Shapes {
public:
	Mesh3D *mesh;
	Vec3 origin{};       ///< Position of (0, 0, 0) of the shapes in the mesh.
	float base = 0;      ///< Height of the ground, relative to the origin of the mesh.
	Material3D material = Material3D::Land;
	float cos = 1, sin = 0; ///< Rotation around the origin.
	float pitch = 0;     ///< Rise per unit of x.

	explicit Shapes(Mesh3D &mesh) : mesh(&mesh) {}

	void Rotate(float angle)
	{
		this->cos = std::cos(angle);
		this->sin = std::sin(angle);
	}

	void Add(const Vec3 &p, const Vec3 &n, Colour3D colour)
	{
		auto pack = [](float f) { return ClampTo<int16_t>(static_cast<int>(std::lround(f * Vertex3D::SCALE))); };
		Vec3 q{p.x * cos - p.y * sin + origin.x, p.x * sin + p.y * cos + origin.y, p.z + p.x * pitch + origin.z};
		mesh->push_back({pack(q.x), pack(q.y), pack(q.z), pack(base),
				static_cast<int8_t>((n.x * cos - n.y * sin) * 127), static_cast<int8_t>((n.x * sin + n.y * cos) * 127), static_cast<int8_t>(n.z * 127),
				material, colour});
	}

	void Quad(const Vec3 &a, const Vec3 &b, const Vec3 &c, const Vec3 &d, Colour3D colour, const Vec3 &n)
	{
		this->Add(a, n, colour);
		this->Add(b, n, colour);
		this->Add(c, n, colour);
		this->Add(d, n, colour);
	}

	/** Quad with the normal to be determined; it is made to point up. */
	void Flat(const Vec3 &a, const Vec3 &b, const Vec3 &c, const Vec3 &d, Colour3D colour)
	{
		Vec3 n = (c - a).Cross(d - b);
		if (n.z < 0) n = n * -1;
		this->Quad(a, b, c, d, colour, n.Normalized());
	}

	/** Triangle facing away from \a inside. */
	void Triangle(const Vec3 &a, const Vec3 &b, const Vec3 &c, Colour3D colour, const Vec3 &inside)
	{
		Vec3 n = (b - a).Cross(c - a).Normalized();
		if (n.Dot(a - inside) < 0) n = n * -1;
		this->Quad(a, b, c, c, colour, n);
	}

	void Box(float x0, float y0, float x1, float y1, float z0, float z1, Colour3D side, Colour3D top)
	{
		this->Quad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, side, {0, -1, 0});
		this->Quad({x0, y1, z0}, {x1, y1, z0}, {x1, y1, z1}, {x0, y1, z1}, side, {0, 1, 0});
		this->Quad({x0, y0, z0}, {x0, y1, z0}, {x0, y1, z1}, {x0, y0, z1}, side, {-1, 0, 0});
		this->Quad({x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}, side, {1, 0, 0});
		this->Quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, top, {0, 0, 1});
	}

	void Box(float x0, float y0, float x1, float y1, float z0, float z1, Colour3D colour)
	{
		this->Box(x0, y0, x1, y1, z0, z1, colour, colour);
	}

	/** Round thing that may get narrower or wider towards the top; a cone when the upper radius is 0. */
	void Round(float x, float y, float z0, float z1, float r0, float r1, int sides, Colour3D colour, float turn = 0)
	{
		Vec3 last0, last1;
		float slope = (r0 - r1) / std::max(0.001f, z1 - z0);
		for (int i = 0; i <= sides; i++) {
			float a = turn + i * 6.2831853f / sides;
			Vec3 dir{std::cos(a), std::sin(a), 0};
			Vec3 p0 = Vec3{x, y, z0} + dir * r0;
			Vec3 p1 = Vec3{x, y, z1} + dir * r1;
			if (i > 0) {
				float m = a - 3.14159265f / sides;
				Vec3 n = Vec3{std::cos(m), std::sin(m), slope}.Normalized();
				this->Quad(last0, p0, p1, last1, colour, n);
				if (r1 > 0.01f) this->Quad(last1, p1, {x, y, z1}, {x, y, z1}, colour, {0, 0, 1});
			}
			last0 = p0;
			last1 = p1;
		}
	}

	/** Roof with two slanted sides; the ridge is along the longer side. */
	void Gable(float x0, float y0, float x1, float y1, float z, float height, Colour3D roof, Colour3D wall)
	{
		static constexpr float O = 0.03f; ///< How far the roof sticks out.
		Vec3 inside{(x0 + x1) / 2, (y0 + y1) / 2, z};
		if (x1 - x0 >= y1 - y0) {
			float m = inside.y;
			this->Flat({x0 - O, y0 - O, z}, {x1 + O, y0 - O, z}, {x1 + O, m, z + height}, {x0 - O, m, z + height}, roof);
			this->Flat({x0 - O, y1 + O, z}, {x1 + O, y1 + O, z}, {x1 + O, m, z + height}, {x0 - O, m, z + height}, roof);
			this->Triangle({x0, y0, z}, {x0, y1, z}, {x0, m, z + height}, wall, inside);
			this->Triangle({x1, y0, z}, {x1, y1, z}, {x1, m, z + height}, wall, inside);
		} else {
			float m = inside.x;
			this->Flat({x0 - O, y0 - O, z}, {x0 - O, y1 + O, z}, {m, y1 + O, z + height}, {m, y0 - O, z + height}, roof);
			this->Flat({x1 + O, y0 - O, z}, {x1 + O, y1 + O, z}, {m, y1 + O, z + height}, {m, y0 - O, z + height}, roof);
			this->Triangle({x0, y0, z}, {x1, y0, z}, {m, y0, z + height}, wall, inside);
			this->Triangle({x0, y1, z}, {x1, y1, z}, {m, y1, z + height}, wall, inside);
		}
	}
};

/* ---- What the 2D graphics look like ---- */

/** Properties of a sprite that say something about the building it shows. */
struct SpriteLook {
	Colour3D colour{0xB0A89C}; ///< Average colour.
	int height = 0;            ///< Height in normal pixels.
	float company = 0;         ///< Part of it that is in company colours.
	bool valid = false;
};

/** Looks at a sprite instead of preparing it for drawing. */
class SpriteLooker : public SpriteEncoder, public SpriteAllocator {
public:
	SpriteLook look;
	Sprite sprite{};

	bool Is32BppSupported() override { return true; }

	Sprite *Encode(SpriteType, const SpriteLoader::SpriteCollection &collection, SpriteAllocator &) override
	{
		const SpriteLoader::Sprite &s = collection.Root();
		uint64_t r = 0, g = 0, b = 0, n = 0, company = 0;
		size_t size = static_cast<size_t>(s.width) * s.height;
		for (size_t i = 0; i < size; i += 3) {
			const SpriteLoader::CommonPixel &p = s.data[i];
			if (p.a < 128) continue;
			n++;
			if (p.m >= 0xC6 && p.m <= 0xCD) {
				company++;
				continue;
			}
			Colour3D c{static_cast<uint32_t>(p.r << 16 | p.g << 8 | p.b)};
			if (p.m != 0 && c.r + c.g + c.b == 0) c = FromPalette(PixelColour{p.m});
			r += c.r;
			g += c.g;
			b += c.b;
		}
		this->look.height = s.height / ZOOM_BASE;
		if (n > company) {
			uint64_t d = n - company;
			this->look.colour = Colour3D{static_cast<uint32_t>((r / d) << 16 | (g / d) << 8 | (b / d))};
		}
		this->look.company = n == 0 ? 0 : static_cast<float>(company) / n;
		this->look.valid = n > 0;
		return &this->sprite;
	}

protected:
	void *AllocatePtr(size_t) override { return &this->sprite; }
};

static std::unordered_map<SpriteID, SpriteLook> _sprite_looks;

static const SpriteLook &GetSpriteLook(SpriteID image)
{
	image &= SPRITE_MASK;
	auto [it, added] = _sprite_looks.try_emplace(image);
	if (added && SpriteExists(image) && GetSpriteType(image) == SpriteType::Normal) {
		SpriteLooker looker;
		GetRawSprite(image, SpriteType::Normal, &looker, &looker);
		it->second = looker.look;
	}
	return it->second;
}

/* ---- The land ---- */

/** Render-only natural ground. Sample the same triangles that carry the
 * scenery so that small rocks, trees and animals stay on the new surface. */
struct GroundContour {
	static constexpr int N = 4;
	float height[N+1][N+1];
	Vec3 normal[N+1][N+1];

	float At(float u, float v) const
	{
		float x = Clamp(u,0.f,1.f)*N, y = Clamp(v,0.f,1.f)*N;
		int i = std::min(int(x),N-1), j = std::min(int(y),N-1);
		x -= i;
		y -= j;
		float a = height[i][j], b = height[i+1][j], c = height[i+1][j+1], d = height[i][j+1];
		return x >= y ? a+x*(b-a)+y*(c-b) : a+y*(d-a)+x*(c-d);
	}
};

/** Surface of a tile. The corners are N (0,0), W (1,0), S (1,1) and E (0,1). */
struct Surface {
	float n = 0, w = 0, s = 0, e = 0;
	Corner half = Corner::Invalid; ///< Corner that is raised by a foundation separately.
	const GroundContour *contour = nullptr;
	float half_z = 0;              ///< Height of that.

	/** Whether the tile is folded from north to south, or else from west to east. */
	bool FoldNS() const { return std::abs(n - s) <= std::abs(w - e); }

	float At(float x, float y) const
	{
		if (this->contour != nullptr) return this->contour->At(x,y);
		if (this->FoldNS()) {
			if (x >= y) return n + x * (w - n) + y * (s - w);
			return n + y * (e - n) + x * (s - e);
		}
		if (x + y <= 1) return n + x * (w - n) + y * (e - n);
		return s + (1 - x) * (e - s) + (1 - y) * (w - s);
	}

	float Low() const { return std::min({n, w, s, e}); }
	bool IsFlat() const { return n == w && w == s && s == e; }
};

static Surface GetSurface(TileIndex tile, bool foundation = true)
{
	auto [slope, z] = foundation ? GetFoundationSlope(tile) : GetTileSlopeZ(tile);
	Surface result;
	if (IsHalftileSlope(slope)) {
		result.half = GetHalftileSlopeCorner(slope);
		result.half_z = (z + 1) * LEVEL;
		if (IsSteepSlope(slope)) result.half_z += LEVEL;
		slope = RemoveHalftileSlope(slope);
	}
	result.n = (z + GetSlopeZInCorner(slope, Corner::N)) * LEVEL;
	result.w = (z + GetSlopeZInCorner(slope, Corner::W)) * LEVEL;
	result.s = (z + GetSlopeZInCorner(slope, Corner::S)) * LEVEL;
	result.e = (z + GetSlopeZInCorner(slope, Corner::E)) * LEVEL;
	return result;
}

/** Colour of grass; slightly different everywhere. */
static Colour3D GrassColour(uint x, uint y)
{
	static constexpr std::array<Colour3D, 4> grass{Colour3D{0x80A74D}, Colour3D{0x86AE5C}, Colour3D{0x9DB24B}, Colour3D{0x8FCB52}};
	float large = std::sin(x * 0.13f + 1.7f) * std::cos(y * 0.17f) + 0.5f * std::sin((x + y) * 0.31f);
	return grass[to_underlying(_settings_game.game_creation.landscape)].Shaded(1.0f + 0.05f * large + 0.05f * (Random01(x, y) - 0.5f));
}

static Colour3D SnowOrDesert()
{
	return _settings_game.game_creation.landscape == LandscapeType::Tropic ? DESERT : SNOW;
}

/** Ends of a piece of track. */
static std::pair<Vec3, Vec3> TrackEnds(Track track)
{
	switch (track) {
		case Track::X: return {{0, 0.5f, 0}, {1, 0.5f, 0}};
		case Track::Y: return {{0.5f, 0, 0}, {0.5f, 1, 0}};
		case Track::Upper: return {{0, 0.5f, 0}, {0.5f, 0, 0}};
		case Track::Lower: return {{1, 0.5f, 0}, {0.5f, 1, 0}};
		case Track::Left: return {{0.5f, 0, 0}, {1, 0.5f, 0}};
		default: return {{0, 0.5f, 0}, {0.5f, 1, 0}};
	}
}

/** A shared cubic centreline for the rails and the rolling stock.
 * Coordinates are local to the original tile, in TrackEnds order. */
struct RailCurve3D {
	Vec3 a, b, c, d;

	Vec3 Point(float t) const
	{
		float u = 1-t;
		return a*(u*u*u) + b*(3*t*u*u) + c*(3*t*t*u) + d*(t*t*t);
	}

	Vec3 Tangent(float t) const
	{
		float u = 1-t;
		return ((b-a)*(u*u) + (c-b)*(2*t*u) + (d-c)*(t*t)).Normalized();
	}
};

static Vec3 RailEdgeNormal(Vec3 p)
{
	return {(p.x-0.5f)*2,(p.y-0.5f)*2,0};
}

/** A run of alternating corner pieces is a straight diagonal. At a switch
 * the common end must instead be tangent to the through road. */
static bool ContinuesDiagonal(TileIndex tile, Track track, Vec3 edge)
{
	Vec3 n = RailEdgeNormal(edge);
	TileIndex next = TileAddWrap(tile,static_cast<int>(n.x),static_cast<int>(n.y));
	if (next == INVALID_TILE || !IsPlainRailTile(next)) return false;
	Track through = n.x != 0 ? Track::X : Track::Y;
	Track opposite = static_cast<Track>(to_underlying(track)^1);
	return HasTrack(next,opposite) && !HasTrack(next,through) && !HasTrack(tile,through);
}

/** Three alternating pieces between perpendicular tracks form a 1.5-tile
 * quarter circle. Check the same three pieces from any of the three tiles. */
static bool QuarterBend(TileIndex tile, Track track, bool start, bool end)
{
	if (!start && !end) return false;
	auto neighbour = [](TileIndex t, Vec3 edge) {
		Vec3 n = RailEdgeNormal(edge);
		return TileAddWrap(t,static_cast<int>(n.x),static_cast<int>(n.y));
	};
	auto opposite = [](Track t) { return static_cast<Track>(to_underlying(t)^1); };
	if (!start || !end) {
		auto [a,b] = TrackEnds(track);
		tile = neighbour(tile,start ? a : b);
		track = opposite(track);
	}
	if (!IsTileFlat(tile)) return false;
	auto [a,b] = TrackEnds(track);
	for (Vec3 edge : {a,b}) {
		if (!ContinuesDiagonal(tile,track,edge)) return false;
		TileIndex t = neighbour(tile,edge);
		if (!IsTileFlat(t) || ContinuesDiagonal(t,opposite(track),Vec3{1,1,0}-(a+b-edge))) return false;
	}
	return true;
}

static RailCurve3D RailCurve(TileIndex tile, Track track)
{
	auto [a,d] = TrackEnds(track);
	Vec3 chord = (d-a).Normalized();
	bool start = ContinuesDiagonal(tile,track,a), end = ContinuesDiagonal(tile,track,d);
	bool circular = QuarterBend(tile,track,start,end);
	/* Share the transition across the joint. Compute the same lateral shift
	 * from either side, leaving long diagonal runs exactly straight. */
	auto joint = [&](Vec3 p, Vec3 other, bool here, Vec3 direction, Vec3 &tangent) {
		Vec3 n = RailEdgeNormal(p);
		TileIndex next = TileAddWrap(tile,static_cast<int>(n.x),static_cast<int>(n.y));
		bool there = ContinuesDiagonal(next,static_cast<Track>(to_underlying(track)^1),Vec3{1,1,0}-other);
		if (here == there) return p;
		Vec3 lateral = direction-n*direction.Dot(n);
		if (circular) {
			/* Split at 30 and 60 degrees, with identical positions and tangents
			 * on both sides of each joint. */
			tangent = (chord-n*(0.42264973f*chord.Dot(n))).Normalized();
			return p+(lateral*0.35355339f-n*0.29903811f)*(int(there)-int(here));
		}
		/* Ease the tangent over both sides of the joint, leaving a short
		 * middle arc between the two switch leads. */
		tangent = (chord-n*(0.24f*chord.Dot(n))).Normalized();
		return p + (lateral*0.25456f-n*0.075f)*(int(there)-int(here));
	};
	Vec3 t0 = start ? chord : RailEdgeNormal(a)*-1;
	Vec3 t1 = end ? chord : RailEdgeNormal(d);
	Vec3 p = start ? joint(a,d,end,chord*-1,t0) : a;
	Vec3 q = end ? joint(d,a,start,chord,t1) : d;
	/* Cubic handle for a 30-degree arc is 4R/3 tan(pi/24). */
	float handle = circular ? 0.263305f : start || end ? std::sqrt((q-p).Dot(q-p))/3 : 0.2761424f;
	return {p,p+t0*handle,q-t1*handle,q};
}

static void DrawSaloon(Shapes &m, uint32_t seed);

/** Builds the model of a tile. */
class TileBuilder {
public:
	TileBuilder(Mesh3D &mesh, Mesh3D &lines, std::vector<Activity3D> &activity, uint cx, uint cy, bool detailed) :
		shapes(mesh), lines(lines), activity(activity), start_x(cx * CHUNK3D_SIZE), start_y(cy * CHUNK3D_SIZE), detailed(detailed)
	{
		for (uint dy = 0; dy < CHUNK3D_SIZE + 2; dy++) {
			for (uint dx = 0; dx < CHUNK3D_SIZE + 2; dx++) {
				/* Use the nearest tile at the edges of the map. */
				uint tx = Clamp<int>(static_cast<int>(start_x + dx) - 1, 1, Map::MaxX() - 1), ty = Clamp<int>(static_cast<int>(start_y + dy) - 1, 1, Map::MaxY() - 1);
				this->ground_colours[dy * (CHUNK3D_SIZE + 2) + dx] = GroundColour(TileXY(tx, ty));
			}
		}
	}

	void Build(TileIndex tile)
	{
		this->tile = tile;
		this->x = TileX(tile);
		this->y = TileY(tile);
		this->seed = Hash(x, y, 77);
		this->surface = GetSurface(tile);
		if (CanRound(tile)) this->PrepareContour();
		this->shapes.origin = this->lines.origin = {static_cast<float>(x - start_x), static_cast<float>(y - start_y), 0};
		this->shapes.base = this->lines.base = this->surface.Low();
		this->shapes.material = Material3D::Land;
		this->lines.material = Material3D::Overlay;

		switch (GetTileType(tile)) {
			case TileType::Clear: this->BuildClear(); break;
			case TileType::Trees: this->BuildTrees(); break;
			case TileType::Railway: this->BuildRail(); break;
			case TileType::Road: this->BuildRoad(); break;
			case TileType::House: this->BuildHouse(); break;
			case TileType::Station: this->BuildStation(); break;
			case TileType::Water: this->BuildWater(); break;
			case TileType::Industry: this->BuildIndustry(); break;
			case TileType::TunnelBridge: this->BuildTunnelBridge(); break;
			case TileType::Object: this->BuildObject(); break;
			default: return;
		}
		this->BuildFoundation();
		if (IsBridgeAbove(tile)) this->BuildBridgeMiddle();
	}

private:
	Shapes shapes;
	Shapes lines;
	std::vector<Activity3D> &activity;
	uint start_x, start_y;
	bool detailed;

	TileIndex tile{};
	uint x = 0, y = 0;
	uint32_t seed = 0;
	Surface surface;

	GroundContour contour;
	Vec3 offset[2][2]{};

	/** Use identical edge positions on the ground, riverbed and water surface. */
	Vec3 BankPoint(float u, float v, float z) const
	{
		return Vec3{u,v,z} + (offset[0][0]*(1-u)+offset[1][0]*u)*(1-v)
				+ (offset[0][1]*(1-u)+offset[1][1]*u)*v;
	}

	static bool CanRound(TileIndex t)
	{
		if (t == INVALID_TILE || !IsValidTile(t)) return false;
		switch (GetTileType(t)) {
			case TileType::Trees: return GetTreeGround(t) != TreeGround::Shore;
			case TileType::Clear: return GetClearGround(t) != ClearGround::Fields;
			case TileType::Water: return IsRiver(t) && IsTileFlat(t);
			default: return false;
		}
	}

	/** Uniform cubic B-spline weights. Adjacent patches share three controls,
	 * including at chunk boundaries. Positive weights prevent overshoot. */
	static std::array<float,4> Basis(float t)
	{
		float u = 1-t;
		return {u*u*u/6, (4-6*t*t+3*t*t*t)/6, (4-6*u*u+3*u*u*u)/6, t*t*t/6};
	}

	/** Derivatives of Basis. They agree on shared edges even across chunks. */
	static std::array<float,4> Gradient(float t)
	{
		float u = 1-t;
		return {-0.5f*u*u,1.5f*t*t-2*t,2*u-1.5f*u*u,0.5f*t*t};
	}

	void PrepareContour()
	{
		float control[4][4];
		bool flat = true;
		for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) {
			int cx = Clamp<int>(int(x)+i-1,0,Map::MaxX());
			int cy = Clamp<int>(int(y)+j-1,0,Map::MaxY());
			control[i][j] = TileHeight(TileXY(cx,cy))*LEVEL;
			flat &= control[i][j] == surface.n;
		}
		/* Pull the tip of a projecting bank inland, or the end of a
		 * water inlet towards the channel. All four tiles agree on the
		 * minority quadrant. Keep engineered edges and bridge spans fixed. */
		bool natural[3][3], river[3][3], anchored[3][3];
		bool nearby = false;
		for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) {
			TileIndex t = TileAddWrap(tile,i-1,j-1);
			natural[i][j] = CanRound(t);
			river[i][j] = natural[i][j] && IsTileType(t,TileType::Water);
			anchored[i][j] = !natural[i][j] || IsBridgeAbove(t);
			nearby |= river[i][j];
		}
		if (flat && !nearby) return;
		bool bent = false;
		for (int i : {0,1}) for (int j : {0,1}) {
			offset[i][j] = {};
			if (!nearby || anchored[i][j] || anchored[i+1][j] || anchored[i][j+1] || anchored[i+1][j+1]) continue;
			int a = river[i][j], b = river[i+1][j], c = river[i][j+1], d = river[i+1][j+1];
			int count = a+b+c+d;
			if (count != 1 && count != 3) continue;
			float shift = count == 3 ? -0.235f : 0.145f;
			offset[i][j] = {(b+d-a-c)*shift,(c+d-a-b)*shift,0};
			bent = true;
		}
		if (flat && !bent) return;

		float movable[2][2];
		for (int i = 0; i < 2; ++i) for (int j = 0; j < 2; ++j) {
			movable[i][j] = natural[i][j] && natural[i+1][j] && natural[i][j+1] && natural[i+1][j+1];
		}
		constexpr int N = GroundContour::N;
		for (int i = 0; i <= N; ++i) {
			float u = float(i)/N;
			auto b = Basis(u);
			auto du = Gradient(u);
			float row[4]{}, slope[4]{};
			for (int k = 0; k < 4; ++k) for (int m = 0; m < 4; ++m) {
				row[k] += b[m]*control[m][k];
				slope[k] += du[m]*control[m][k];
			}
			for (int j = 0; j <= N; ++j) {
				float v = float(j)/N;
				auto w = Basis(v);
				auto dv = Gradient(v);
				float rounded = 0, dx = 0, dy = 0;
				for (int k = 0; k < 4; ++k) {
					rounded += w[k]*row[k];
					dx += w[k]*slope[k];
					dy += dv[k]*row[k];
				}
				contour.normal[i][j] = Vec3{-dx,-dy,1}.Normalized();
				float mask = (1-v)*((1-u)*movable[0][0]+u*movable[1][0])+v*((1-u)*movable[0][1]+u*movable[1][1]);
				float base = (1-v)*((1-u)*surface.n+u*surface.w)+v*((1-u)*surface.e+u*surface.s);
				contour.height[i][j] = base+(rounded-base)*mask;
			}
		}
		surface.contour = &contour;
	}

	void DrawContour(const std::array<Colour3D,4> &colours)
	{
		constexpr int N = GroundContour::N;
		Colour3D tint[N+1][N+1];
		for (int i = 0; i <= N; ++i) for (int j = 0; j <= N; ++j) {
			float u = float(i)/N, v = float(j)/N;
			tint[i][j] = colours[0].Mix(colours[1],u).Mix(colours[3].Mix(colours[2],u),v);
		}
		auto vertex = [&](int i,int j) {
			this->shapes.Add(BankPoint(float(i)/N,float(j)/N,contour.height[i][j]),contour.normal[i][j],tint[i][j]);
		};
		for (int i = 0; i < N; ++i) for (int j = 0; j < N; ++j) {
			vertex(i,j); vertex(i+1,j); vertex(i+1,j+1); vertex(i,j+1);
		}
	}

	/** Colours of the ground of this piece of the map and the tiles around it. */
	std::array<Colour3D, (CHUNK3D_SIZE + 2) * (CHUNK3D_SIZE + 2)> ground_colours;

	/** Colour of the ground at a corner of a tile: that of the tiles around it. */
	Colour3D CornerColour(uint dx, uint dy) const
	{
		uint cx = this->x - this->start_x + dx, cy = this->y - this->start_y + dy;
		uint r = 0, g = 0, b = 0;
		for (uint i = 0; i < 4; i++) {
			const Colour3D &c = this->ground_colours[(cy + i / 2) * (CHUNK3D_SIZE + 2) + cx + i % 2];
			r += c.r;
			g += c.g;
			b += c.b;
		}
		return Colour3D{(r / 4) << 16 | (g / 4) << 8 | (b / 4)};
	}

	/** Direction of the land at a corner of a tile. */
	Vec3 CornerNormal(uint dx, uint dy) const
	{
		int cx = this->x + dx, cy = this->y + dy;
		auto height = [](int x, int y) { return TileHeight(TileXY(Clamp<int>(x, 0, Map::MaxX()), Clamp<int>(y, 0, Map::MaxY()))) * LEVEL; };
		return Vec3{(height(cx - 1, cy) - height(cx + 1, cy)) / 2, (height(cx, cy - 1) - height(cx, cy + 1)) / 2, 1}.Normalized();
	}

	/** Natural ground, that has no visible borders between tiles. */
	void Ground()
	{
		const Surface &s = this->surface;
		const std::array<Vec3, 4> p{Vec3{0, 0, s.n}, Vec3{1, 0, s.w}, Vec3{1, 1, s.s}, Vec3{0, 1, s.e}};
		std::array<Colour3D, 4> colours;
		std::array<Vec3, 4> normals;
		for (int i = 0; i < 4; i++) {
			uint dx = i == 1 || i == 2, dy = i >= 2;
			colours[i] = this->CornerColour(dx, dy);
			normals[i] = this->CornerNormal(dx, dy);
		}
		if (s.contour != nullptr) {
			this->DrawContour(colours);
			return;
		}
		auto triangle = [&](int a, int b, int c) {
			Vec3 n = (p[b] - p[a]).Cross(p[c] - p[a]).Normalized();
			for (int i : {a, b, c, c}) this->shapes.Add(p[i], (n + normals[i] * 1.5f).Normalized(), colours[i]);
		};
		if (s.FoldNS()) {
			triangle(0, 1, 2);
			triangle(0, 2, 3);
		} else {
			triangle(0, 1, 3);
			triangle(1, 2, 3);
		}
	}

	void Ground(Colour3D colour)
	{
		const Surface &s = this->surface;
		Vec3 n{0, 0, s.n}, w{1, 0, s.w}, c{1, 1, s.s}, e{0, 1, s.e};
		if (s.IsFlat()) {
			this->shapes.Flat(n, w, c, e, colour);
		} else if (s.FoldNS()) {
			this->shapes.Flat(n, w, c, c, colour);
			this->shapes.Flat(n, c, e, e, colour);
		} else {
			this->shapes.Flat(n, w, e, e, colour);
			this->shapes.Flat(w, c, e, e, colour);
		}
	}

	/** Walls below what was made level to build on. */
	void BuildFoundation()
	{
		this->shapes.material = IsTileType(tile,TileType::House) ? Material3D::Masonry : Material3D::Land;
		const Surface &s = this->surface;
		auto wall = [&](Vec3 a, Vec3 b, float za, float zb, Vec3 normal) {
			if (a.z <= za + 0.01f && b.z <= zb + 0.01f) return;
			this->shapes.Quad({a.x, a.y, std::min(a.z, za)}, {b.x, b.y, std::min(b.z, zb)}, b, a, STONE, normal);
		};
		auto neighbour = [&](int dx, int dy) {
			if (this->x + dx > Map::MaxX() || this->y + dy > Map::MaxY()) return Surface{};
			TileIndex t = TileXY(this->x + dx, this->y + dy);
			return IsTileType(t, TileType::Void) ? GetSurface(t, false) : GetSurface(t);
		};
		if (x > 0) { Surface o = neighbour(-1, 0); wall({0, 0, s.n}, {0, 1, s.e}, o.w, o.s, {-1, 0, 0}); }
		if (y > 0) { Surface o = neighbour(0, -1); wall({0, 0, s.n}, {1, 0, s.w}, o.e, o.s, {0, -1, 0}); }
		{ Surface o = neighbour(1, 0); wall({1, 0, s.w}, {1, 1, s.s}, o.n, o.e, {1, 0, 0}); }
		{ Surface o = neighbour(0, 1); wall({0, 1, s.e}, {1, 1, s.s}, o.n, o.w, {0, 1, 0}); }

		if (s.half != Corner::Invalid) {
			/* The raised corner with the two next to it, in the order W, S, E, N. */
			static constexpr float corners[4][3][2] = {{{0, 0}, {1, 0}, {1, 1}}, {{1, 0}, {1, 1}, {0, 1}}, {{1, 1}, {0, 1}, {0, 0}}, {{0, 1}, {0, 0}, {1, 0}}};
			auto p = [&](int i, bool top) {
				const auto &corner = corners[to_underlying(s.half)][i];
				float px = corner[0], py = corner[1];
				return Vec3{px, py, top ? s.half_z : std::min(s.half_z, s.At(px, py))};
			};
			this->shapes.Flat(p(0, true), p(1, true), p(2, true), p(2, true), GroundColour(tile));
			for (int i = 0; i < 3; i++) {
				int j = (i + 1) % 3;
				Vec3 d = p(j, true) - p(i, true);
				Vec3 n = Vec3{d.y, -d.x, 0}.Normalized();
				if (n.Dot(p((i + 2) % 3, true) - p(i, true)) > 0) n = n * -1;
				this->shapes.Quad(p(i, false), p(j, false), p(j, true), p(i, true), STONE, n);
			}
		}
	}

	/** Whether there are trees on a tile that make a wood together with others. */
	static bool IsWooded(int tx, int ty)
	{
		if (tx < 1 || ty < 1 || tx >= static_cast<int>(Map::MaxX()) || ty >= static_cast<int>(Map::MaxY())) return false;
		TileIndex t = TileXY(tx, ty);
		return IsTileType(t, TileType::Trees) && GetTreeType(t) != TREE_CACTUS && GetTreeGrowth(t) < TreeGrowthStage::Dying2;
	}

	/** How much a tile is inside a wood, from 0 for a lonely tree to 1 when there are trees all around. */
	static float WoodDensity(TileIndex tile)
	{
		int tx = TileX(tile), ty = TileY(tile), n = 0;
		if (!IsWooded(tx, ty)) return 0;
		for (int dy = -1; dy <= 1; dy++) {
			for (int dx = -1; dx <= 1; dx++) n += (dx != 0 || dy != 0) && IsWooded(tx + dx, ty + dy);
		}
		return Clamp((n - 1) / 5.0f, 0.0f, 1.0f);
	}

	/** Colour of the ground below whatever is on the tile. */
	static Colour3D GroundColour(TileIndex tile)
	{
		Colour3D grass = GrassColour(TileX(tile), TileY(tile));
		switch (GetTileType(tile)) {
			case TileType::Clear:
				if (IsSnowTile(tile)) return grass.Mix(SNOW, 0.25f + 0.25f * GetClearDensity(tile));
				switch (GetClearGround(tile)) {
					case ClearGround::Grass: return DIRT.Mix(grass, 0.4f + 0.2f * GetClearDensity(tile));
					case ClearGround::Rough: return grass.Shaded(0.9f);
					case ClearGround::Rocks: return grass.Mix(Colour3D{0x9A968C}, 0.35f);
					case ClearGround::Desert: return grass.Mix(DESERT, GetClearDensity(tile) >= 3 ? 1.0f : 0.5f);
					default: return grass;
				}

			case TileType::Trees:
				switch (GetTreeGround(tile)) {
					case TreeGround::SnowOrDesert:
					case TreeGround::RoughSnow: return grass.Mix(SnowOrDesert(), 0.25f + 0.25f * GetTreeDensity(tile));
					case TreeGround::Shore: return SAND;
					default: return grass.Shaded(0.94f).Mix(Colour3D{0x47602F}, 0.85f * WoodDensity(tile));
				}

			case TileType::Railway:
				if (IsSnowOrDesertRailGround(tile)) return SnowOrDesert();
				return GetRailGroundType(tile) == RailGroundType::Barren ? DIRT : grass;

			case TileType::Road:
				if (IsOnSnowOrDesert(tile)) return SnowOrDesert();
				if (IsRoadDepot(tile) || GetRoadside(tile) == Roadside::Barren) return DIRT.Mix(grass, 0.3f);
				return grass;

			case TileType::TunnelBridge:
				return HasTunnelBridgeSnowOrDesert(tile) ? SnowOrDesert() : grass;

			case TileType::Water:
				return IsRiver(tile) ? grass.Mix({0x8B8453},0.47f) : SAND;

			case TileType::House:
				return IsSnowAt(tile) ? SNOW : grass.Mix(PAVEMENT, 0.2f);

			default: return grass;
		}
	}

	/** Whether there is snow at this height. */
	static bool IsSnowAt(TileIndex tile)
	{
		return _settings_game.game_creation.landscape == LandscapeType::Arctic && GetTileZ(tile) >= GetSnowLine();
	}

	/** Surface that follows the ground, slightly above it. */
	void Patch(float x0, float y0, float x1, float y1, float dz, Colour3D colour, const Surface &s)
	{
		this->shapes.Flat({x0, y0, s.At(x0, y0) + dz}, {x1, y0, s.At(x1, y0) + dz}, {x1, y1, s.At(x1, y1) + dz}, {x0, y1, s.At(x0, y1) + dz}, colour);
	}

	/** Ground cover stays anchored to the map through chunk rebuilds and camera turns. */
	void GrassClump(float a, float b, float height, float turn, Colour3D colour)
	{
		auto saved = this->shapes.material;
		this->shapes.material = Material3D::GrassSpray;
		for (int i = 0; i < 2; ++i) {
			float angle = turn + i*1.57f;
			Vec3 edge{std::cos(angle), std::sin(angle), 0};
			Vec3 l = Vec3{a,b,0} - edge*height, r = Vec3{a,b,0} + edge*height;
			l.z = surface.At(l.x,l.y)-0.008f;
			r.z = surface.At(r.x,r.y)-0.008f;
			Vec3 tip{height*0.22f,0,height*1.38f};
			this->shapes.Quad(l,r,r+tip,l+tip,colour,{-edge.y,edge.x,0});
		}
		this->shapes.material = saved;
	}

	/** Short runs of dry stone or hawthorn on the margins of open pasture. */
	void FieldMargin(bool along_x, uint parcel)
	{
		bool stone = parcel % 4 == 0;
		auto saved = this->shapes.material;
		this->shapes.material = Material3D::Plant;
		for (int i = 0; i < 7; ++i) {
			float u = (i+0.5f)/7, v = stone ? 0.13f : 0.128f + 0.039f*Random01(seed,i,74);
			float px = along_x ? u : v, py = along_x ? v : u, z = surface.At(px,py);
			if (stone) {
				for (int j = 0; j < 3; ++j) {
					float w = 0.055f-j*0.008f+0.012f*Random01(seed,j,i), h = z+j*0.045f;
					float a = along_x ? 0.070f : w, b = along_x ? w : 0.070f;
					Colour3D rock = Colour3D{0x9F957E}.Shaded(0.73f+0.43f*Random01(seed,i,j));
					this->shapes.Box(px-a,py-b,px+a,py+b,h-0.01f,h+0.044f+0.009f*Random01(seed,i,j),rock);
				}
			} else {
				float r = 0.087f+0.069f*Random01(seed,i,75);
				Colour3D leaf = Colour3D{0x647D23}.Shaded(0.78f+0.48f*Random01(seed,i,76));
				this->shapes.Round(px,py,z-0.034f,z+r*1.33f,r,r*0.72f,6,leaf,i);
				this->LeafRing(px,py,z+r*0.32f,r,r*1.63f,i,leaf,7);
				this->LeafRing(px,py,z+r*0.88f,r*0.86f,r*1.21f,i+0.6f,leaf.Shaded(1.14f),5);
				if (parcel % 3 == 1) this->LeafRing(px,py,z+r*1.29f,r*0.55f,r*0.44f,i,{0xDBC88B},4);
			}
		}
		this->shapes.material = saved;
	}

	/** Broken, tilted ledges with a buried base, a fracture and a weathered cap. */
	void Outcrop(float x, float y, float radius, float height, uint salt)
	{
		auto saved = this->shapes.material;
		this->shapes.material = Material3D::Rock;
		float z = surface.At(x,y), turn = Random01(seed,salt,114)*6.28f;
		Vec3 centre{x,y,z+height*0.36f};
		Colour3D rock = Colour3D{0xA29A89}.Shaded(0.74f+0.44f*Random01(seed,salt,115));
		float tilt = Random01(seed,salt,116)*6.28f;
		float shear = radius*(Random01(seed,salt,117)-0.5f)*0.18f;
		float breadth = 0.55f+0.44f*Random01(seed,salt,118);
		auto corner = [&](int i, int tier) {
			i %= 7;
			float a = turn+i*0.897598f;
			float r = radius*(0.67f+0.44f*Random01(seed,salt,i));
			constexpr float span[] = {1,0.97f,0.83f,0.89f,0.58f};
			constexpr float level[] = {0,0.38f,0.45f,0.52f,0.92f};
			float u = x+r*span[tier]*std::cos(a)+shear*tier;
			float v = y+r*span[tier]*std::sin(a)*breadth;
			float h = z+height*(level[tier]+0.26f*std::cos(a+tilt)+0.21f*Random01(seed,i,salt+13));
			return Vec3{u,v,tier == 0 ? std::min(surface.At(Clamp(u,0.f,1.f),Clamp(v,0.f,1.f)),z)-0.04f : h};
		};
		for (int i = 0; i < 7; ++i) {
			for (int j = 0; j < 4; ++j) {
				Vec3 a = corner(i,j), b = corner(i+1,j), c = corner(i+1,j+1), d = corner(i,j+1);
				Colour3D tint = rock.Shaded(j == 2 && salt%3 == 1 ? 0.71f : 0.81f+0.29f*Random01(seed,i,j));
				this->shapes.Triangle(a,b,c,tint,centre);
				this->shapes.Triangle(a,c,d,tint,centre);
			}
			this->shapes.Triangle(corner(i,4),corner(i+1,4),{x,y,z+height*1.08f},rock.Shaded(1.08f),centre);
		}
		this->shapes.material = saved;
	}

	void Meadow()
	{
		float patch = 0.5f + 0.25f*std::sin(x*0.78f+y*0.33f) + 0.25f*std::cos(y*0.94f-x*0.26f);
		for (int i = 0; i < 14 + int(24*patch); ++i) {
			float a = 0.11f+0.78f*Random01(seed,i,256), b = 0.11f+0.78f*Random01(seed,i,257);
			float h = 0.046f+0.051f*Random01(seed,i,258);
			Colour3D grass = Colour3D{0x8B9939}.Mix({0xD6B656},Random01(seed,i,259)*patch*0.78f);
			this->GrassClump(a,b,h,i*2.4f,grass);
		}
		if (_settings_game.game_creation.landscape != LandscapeType::Temperate || IsBridgeAbove(tile)) return;
		auto saved = this->shapes.material;
		this->shapes.material = Material3D::Plant;
		/* Break up long boundaries with gates and gaps between parcels. */
		uint row = Hash(x/6,y,41), col = Hash(x,y/5,57);
		if (surface.IsFlat() && Random01(seed,58) > 0.09f) {
			if (row % 9 == 0) this->FieldMargin(true,row/9);
			else if (col % 11 == 0) this->FieldMargin(false,col/11);
		}
		float a = 0.31f+0.38f*Random01(seed,77), b = 0.31f+0.38f*Random01(seed,78);
		bool wooded = IsWooded(x-1,y) || IsWooded(x+1,y) || IsWooded(x,y-1) || IsWooded(x,y+1);
		if (Random01(seed,76) < (wooded ? 0.78f : 0.09f+0.39f*patch)) {
			this->Thicket(a-0.14f,b+0.12f,0.145f,81);
			this->Thicket(a+0.13f,b-0.12f,0.123f,82);
			if (Random01(seed,79) < (wooded ? 0.88f : 0.61f)) {
				static constexpr std::array<Colour3D,7> colours{0x698625,0x59771E,0x99A538,0x77922E,0x456F29,0x648C3B,0x9BAB40};
				float size = 0.58f+0.62f*Random01(seed,80);
				this->Broadleaf(a,b,surface.At(a,b),size,colours[Hash(seed,79,1)%colours.size()]);
			}
		} else if (surface.IsFlat() && Random01(seed,151) < 0.105f) {
			this->AddActivity(Activity3D::Kind::Pasture,{0.5f,0.5f,surface.n},false,152);
		} else if (Random01(seed,55) < 0.79f) {
			static constexpr std::array<Colour3D,4> blooms{0xFFF9DC,0xF5C336,0xFFE599,0xD77849};
			Colour3D bloom = blooms[Hash(x/3,y/3,88)%blooms.size()];
			for (int i = 0; i < 16; ++i) {
				float u = a+0.52f*(Random01(seed,i,7)-0.5f), v = b+0.31f*(Random01(seed,i,8)-0.5f);
				float h = 0.079f+0.057f*Random01(seed,i,9), z = surface.At(u,v);
				this->GrassClump(u,v,h,i,{0x96A73C});
				Vec3 stem{0.005f,0.005f,0}, root{u,v,z}, head{u,v,z+h*0.8f};
				this->shapes.Quad(root-stem,root+stem,head+stem,head-stem,{0x52632B},{0,0,1});
				this->shapes.material = Material3D::Wildflower;
				bloom.a = Hash(seed,i,129)%255;
				this->shapes.Round(u,v,z+h*0.68f,z+h,0.009f,0.032f,5,bloom);
				this->shapes.material = Material3D::Plant;
			}
		}
		this->shapes.material = saved;
	}

	void BuildClear()
	{
		if (!IsSnowTile(tile) && GetClearGround(tile) == ClearGround::Fields) {
			static constexpr std::array<Colour3D, 9> crops{0xE2C35B, 0xC9A64A, 0x9FBF4C, 0xB88B52, 0xD8B24E, 0x8FAE46, 0xE9D27A, 0xA67B4B, 0xBFC45A};
			Colour3D crop = crops[GetFieldType(tile) % crops.size()].Shaded(0.97f + 0.06f * Random01(x, y));
			this->Ground(crop);
			if (this->detailed) {
				for (int row = 0; row < 9; ++row) {
					float a = (row+0.16f)/9;
					this->Patch(0,a,1,a+0.068f,0.013f,crop.Shaded(0.83f+0.12f*Random01(seed,row)),this->surface);
				}
				if (GetFence(tile, DiagDirection::SW) != 0) this->Hedge(0.97f, 0, 1, 1);
				if (GetFence(tile, DiagDirection::SE) != 0) this->Hedge(0, 0.97f, 1, 1);
			}
			return;
		}

		this->Ground();
		if (!this->detailed) return;
		ClearGround ground = GetClearGround(tile);
		if (ground == ClearGround::Grass && !IsSnowTile(tile) && !IsBridgeAbove(tile) &&
				_settings_game.game_creation.landscape == LandscapeType::Temperate) {
			/* Group reeds, low brush and exposed rock on sloping river banks. */
			for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) {
				if (std::abs(dx)+std::abs(dy) != 1) continue;
				TileIndex t = TileAddWrap(tile,dx,dy);
				if (t == INVALID_TILE || !IsTileType(t,TileType::Water) || !IsRiver(t)) continue;
				for (int k = 0; k < 10; ++k) {
					float a = 0.5f+0.28f*dx+(Random01(seed,k,413)-0.5f)*(dx ? 0.22f : 0.78f);
					float b = 0.5f+0.28f*dy+(Random01(seed,k,414)-0.5f)*(dy ? 0.22f : 0.78f);
					if (k < 4) this->Outcrop(a,b,0.08f+0.09f*Random01(seed,k,415),0.17f,k);
					else if (k < 6) this->Thicket(a,b,0.17f,k);
					else this->GrassClump(a,b,0.162f,k,{0x8B9A39});
				}
				if (!IsBridgeAbove(t) && Random01(seed,418) < 0.32f) {
					/* A low, leaning tree with hanging sprays over the water. */
					float u = 0.5f+0.34f*dx, v = 0.5f+0.34f*dy;
					Vec3 root = BankPoint(u,v,surface.At(u,v)-0.055f);
					Vec3 lean{0.32f*dx,0.32f*dy,0};
					this->Broadleaf(root.x,root.y,root.z,1.05f,{0x739331},lean);
					/* Pendulous willow shoots start in the canopy and taper
					 * towards the water. Stagger the tips around each bough. */
					auto &m = this->shapes;
					auto saved = m.material;
					m.material = Material3D::Leaves;
					for (int k = 0; k < 32; ++k) {
						float a = k*2.399963f;
						Vec3 axis{std::cos(a),std::sin(a),0};
						Vec3 side{-axis.y,axis.x,0};
						Vec3 start = root+lean+axis*0.18f+Vec3{0,0,0.44f+0.22f*Random01(seed,k,419)};
						float drop = 0.23f+0.29f*Random01(seed,k,420);
						Vec3 bow = start+axis*0.135f-Vec3{0,0,drop*0.35f};
						Vec3 tip = start+axis*0.16f-Vec3{0,0,drop};
						Vec3 width = side*(0.059f+0.046f*Random01(seed,k,421));
						Colour3D tint = Colour3D{0x91A645}.Shaded(0.78f+0.33f*Random01(seed,k,422));
						m.Quad(bow-width,bow+width,start+width,start-width,tint,(axis+Vec3{0,0,1}).Normalized());
						m.Quad(tip-width*0.42f,tip+width*0.42f,bow+width,bow-width,tint.Shaded(0.89f),axis);
					}
					m.material = saved;
				} else if (Random01(seed,416) < 0.39f) {
					this->shapes.material = Material3D::Plant;
					this->Broadleaf(0.5f,0.5f,surface.At(0.5f,0.5f),0.79f+0.48f*Random01(seed,417),{0x66852F});
					this->shapes.material = Material3D::Land;
				}
				return;
			}
		}
		if (ground == ClearGround::Grass && !IsSnowTile(tile) && GetClearDensity(tile) == 3) {
			this->Meadow();
		} else if (ground == ClearGround::Rocks) {
			float scale = IsBridgeAbove(tile) ? 0.38f : 1.f;
			float turn = Random01(seed,35)*6.28f;
			float radius = 0.185f+0.145f*Random01(seed,37);
			this->Outcrop(0.5f+0.1f*std::cos(turn),0.5f+0.1f*std::sin(turn),radius,scale*(0.12f+0.25f*Random01(seed,33)),10);
			if (!IsSnowTile(tile) && !IsBridgeAbove(tile)) {
				this->Thicket(0.5f-0.31f*std::cos(turn),0.5f-0.31f*std::sin(turn),0.132f,73);
			}
			for (int i = 0; i < 9; ++i) {
				float a = turn+i*2.4f, r = 0.036f+0.13f*Random01(seed,i,15);
				float spread = 0.18f+0.14f*Random01(seed,i,39);
				float px = 0.5f+spread*std::cos(a), py = 0.5f+spread*std::sin(a);
				this->Outcrop(px,py,r,r*scale*(0.62f+Random01(seed,i,17)),i);
				if (!IsSnowTile(tile) && i%2 == 0) this->GrassClump(0.5f+0.38f*std::cos(a),0.5f+0.38f*std::sin(a),0.109f,a,{0x8B953B});
			}
		} else if (ground == ClearGround::Rough && !IsSnowTile(tile)) {
			for (int i = 0; i < 3; i++) {
				float px = 0.1f + 0.8f * Random01(seed, i), py = 0.1f + 0.8f * Random01(seed, i, 1);
				this->shapes.Round(px, py, surface.At(px, py), surface.At(px, py) + 0.07f, 0.06f, 0, 4, GrassColour(x, y).Shaded(0.75f));
			}
		}
	}

	void Hedge(float x0, float y0, float x1, float y1)
	{
		Colour3D c{0x5E8F43};
		float a = surface.At(x0, y0), b = surface.At(x1, y1);
		bool along_x = x1 - x0 > y1 - y0;
		Vec3 n = along_x ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
		this->shapes.Quad({x0, y0, a}, {along_x ? x1 : x0, along_x ? y0 : y1, b}, {along_x ? x1 : x0, along_x ? y0 : y1, b + 0.07f}, {x0, y0, a + 0.07f}, c, n);
		for (int j = 0; j < 7; ++j) {
			float t = (j+0.5f)/7;
			float px = along_x ? t : x0, py = along_x ? y0 : t;
			float z = surface.At(px,py);
			this->LeafRing(px,py,z+0.032f,0.072f,0.10f+0.055f*Random01(seed,j,7),t*7,c.Shaded(0.83f),5);
		}
		this->shapes.Flat({x0, y0, a + 0.07f}, {x1, along_x ? y0 : y0, along_x ? b + 0.07f : a + 0.07f}, {x1, y1, b + 0.07f}, {x0, y1, along_x ? a + 0.07f : b + 0.07f}, c);
	}

	/** Cutout foliage around a stem or a tier of a conifer. */
	void LeafRing(float x, float y, float z, float radius, float height, float turn, Colour3D colour, int count)
	{
		auto material = this->shapes.material;
		this->shapes.material = Material3D::Leaves;
		for (int k = 0; k < count; ++k) {
			float angle = turn + k * 6.283185f / count;
			Vec3 axis{std::cos(angle), std::sin(angle), 0};
			float spread = 0.8f+0.53f*Random01(seed,k,311);
			Vec3 edge = Vec3{-axis.y, axis.x, 0} * (radius * 0.92f);
			Vec3 drift = edge*(0.52f*std::sin(angle*3.0f));
			Vec3 foot = Vec3{x, y, z - height * 0.17f} + axis * (radius * 1.15f);
			Vec3 peak = Vec3{x, y, z + height*spread} + axis * (radius * 0.48f) + drift;
			Vec3 normal = (axis + Vec3{0, 0, 0.62f}).Normalized();
			this->shapes.Quad(foot-edge, foot+edge, peak+edge*0.93f, peak-edge*0.93f, colour.Shaded(0.86f+0.25f*spread), normal);
		}
		this->shapes.material = material;
	}

	/** A small thicket built out of overlapping sprays, without filling adjacent track tiles. */
	void Thicket(float px, float py, float radius, uint salt)
	{
		auto material = this->shapes.material;
		this->shapes.material = Material3D::Plant;
		static constexpr std::array<Colour3D, 4> greens{0x506923, 0x739331, 0x455F29, 0x88983B};
		for (uint j = 0; j < 4; ++j) {
			float angle = j * 2.4f + px * 6;
			float x = px + std::cos(angle) * radius * 0.52f;
			float y = py + std::sin(angle) * radius * 0.52f;
			float z = surface.At(x, y);
			float r = radius * (0.50f + 0.24f * Random01(seed, salt, j));
			Colour3D c = greens[Hash(seed, salt, j) % greens.size()];
			this->shapes.Round(x, y, z - 0.025f, z + r * 0.99f, r, r * 0.68f, 6, c, angle);
			this->LeafRing(x,y,z+r*0.86f,r*0.78f,r*1.13f,angle+0.7f,c.Shaded(1.13f),5);
			this->LeafRing(x, y, z + r * 0.36f, r, r * 1.43f, angle, c, 4);
		}
		this->shapes.material = material;
	}

	void Conifer(float px, float py, float z, float size, Colour3D c)
	{
		if (!this->detailed) {
			this->shapes.Round(px, py, z, z + 0.85f * size, 0.2f * size, 0, 4, c, px);
			return;
		}
		this->shapes.Round(px, py, z, z + 0.16f * size, 0.035f * size, 0.03f * size, 4, {0x7A5538});
		/* A narrow core supports alternating whorls of drooping branches. */
		this->shapes.Round(px,py,z+0.11f*size,z+size,0.162f*size,0,8,c.Shaded(0.76f),px);
		for (int j = 0; j < 7; ++j) {
			float h = z + (0.11f + j*0.111f)*size;
			float r = size*(0.274f-0.032f*j);
			Colour3D tint = c.Shaded(0.77f+0.068f*j);
			this->LeafRing(px,py,h,r,size*0.237f,px+j*1.17f,tint,10);
			this->shapes.Round(px,py,h+0.02f*size,h+0.22f*size,r*0.76f,0,7,tint,py+j);
		}
	}

	/** A small shaded core anchors the open outer layers of leaves. */
	void Crown(Vec3 centre, float radius, float height, float turn, Colour3D colour)
	{
		auto material = this->shapes.material;
		this->shapes.material = Material3D::Canopy;
		auto vertex = [&](float angle, float level) {
			float span = std::sqrt(std::max(0.f, 1-level*level));
			Vec3 dir{std::cos(angle)*span, std::sin(angle)*span, level};
			float core = 0.71f+0.095f*std::sin(3*angle+level*4)*span;
			Vec3 pos = centre + Vec3{dir.x*radius, dir.y*radius, dir.z*height}*core;
			this->shapes.Add(pos, dir, colour.Shaded(0.77f + level*0.16f));
		};
		constexpr float levels[] = {-1, -0.48f, 0.26f, 0.76f, 1};
		for (int k = 0; k < 7; ++k) {
			float a = turn + k*0.897598f, b = a + 0.897598f;
			for (int j = 0; j < 4; ++j) {
				vertex(a, levels[j]);
				vertex(b, levels[j]);
				vertex(b, levels[j+1]);
				vertex(a, levels[j+1]);
			}
		}
		this->shapes.material = Material3D::LeafSpray;
		for (int k = 0; k < 29; ++k) {
			float angle = turn + k*2.399963f;
			float h = (k+0.5f)/17.0f - 0.71f;
			float span = std::sqrt(std::max(0.f, 1-h*h));
			Vec3 radial{std::cos(angle), std::sin(angle), 0};
			Vec3 across{-radial.y, radial.x, 0};
			Vec3 n = radial*span + Vec3{0,0,h};
			Vec3 mid = centre + radial*(span*radius*(0.79f+0.46f*Random01(seed,k,102))) + Vec3{0,0,h*height};
			float extent = radius*(0.59f+0.41f*Random01(seed,k,99));
			float roll = angle*1.39f;
			Vec3 u = (across*std::cos(roll) + n.Cross(across)*std::sin(roll))*extent;
			Vec3 v = n.Cross(u);
			Colour3D tint = colour.Shaded(0.98f + 0.22f*h);
			this->shapes.Quad(mid-u-v,mid+u-v,mid+u+v,mid-u+v,tint,n);
		}
		this->shapes.material = material;
	}

	void Broadleaf(float px, float py, float z, float size, Colour3D c, Vec3 lean = {})
	{
		/* Stable through camera motion and chunk rebuilds. */
		c.a = Hash(seed,int(px*127),int(py*127))%256;
		if (!this->detailed) {
			auto saved = this->shapes.material;
			this->shapes.material = Material3D::Plant;
			this->shapes.Round(px,py,z,z+size*0.52f,0.038f*size,0.014f*size,4,{0x60432E});
			this->shapes.material = Material3D::Canopy;
			this->shapes.Round(px,py,z+0.1f*size,z+0.72f*size,0.26f*size,0.13f*size,6,c,px);
			this->shapes.material = saved;
			return;
		}
		Colour3D bark{0x60432E};
		Vec3 root{px,py,z};
		auto kind = c.a >= 176 ? Activity3D::Kind::FloweringTree : Activity3D::Kind::Deciduous;
		this->AddActivity(kind,root+lean+Vec3{0,0,size*0.54f},false,c.a);
		float turn = px*19 + py*7;
		this->shapes.Round(px,py,z,z+size*0.48f,0.042f*size,0.018f*size,7,bark);
		/* Unequal forks avoid repeating the same silhouette across a stand. */
		for (int j = 0; j < 6; ++j) {
			float a = turn + j*2.399963f;
			Vec3 axis{std::cos(a), std::sin(a), 0};
			float spread = (0.128f + 0.139f*Random01(seed,j,5))*size;
			float h = (0.32f + 0.046f*j + 0.116f*Random01(seed,j,6))*size;
			float r = size*(0.143f+0.065f*Random01(seed,j,8));
			Vec3 centre = root + lean + axis*spread + Vec3{0,0,h};
			Vec3 fork = root + Vec3{0,0,0.18f*size};
			Vec3 side{-axis.y,axis.x,0};
			Vec3 u = side*(0.018f*size);
			Vec3 v = (centre-fork).Normalized().Cross(u);
			this->shapes.Quad(fork-u, fork+u, centre+u*0.4f, centre-u*0.4f, bark, v.Normalized());
			this->shapes.Quad(fork-v, fork+v, centre+v*0.4f, centre-v*0.4f, bark, side);
			/* Extend the scaffold beyond the forks so winter silhouettes still
			 * have fine branches after the canopy has shed its leaves. */
			for (float sign : {-1.f,1.f}) {
				Vec3 twig = centre + (axis*0.43f+side*(sign*0.59f)+Vec3{0,0,0.83f})*r;
				Vec3 edge = (axis+side*sign)*(0.006f*size);
				Vec3 vertical{0,0,0.009f*size};
				this->shapes.Flat(centre-edge,centre+edge,twig+edge*0.52f,twig-edge*0.52f,bark);
				this->shapes.Flat(centre-vertical,centre+vertical,twig+vertical*0.5f,twig-vertical*0.5f,bark);
				Vec3 lateral = centre+(axis*0.95f+side*(sign*0.38f)+Vec3{0,0,0.23f})*r;
				this->shapes.Flat(centre-vertical,centre+vertical,lateral,lateral,bark);
				Vec3 spur = twig + (side*sign+Vec3{0,0,0.44f})*r*0.47f;
				this->shapes.Flat(twig-vertical*0.54f,twig+vertical*0.54f,spur,spur,bark);
				Vec3 bud = twig+(axis*0.41f-side*(sign*0.22f)+Vec3{0,0,0.22f})*r;
				this->shapes.Flat(twig-edge*0.58f,twig+edge*0.58f,bud,bud,bark);
			}
			Colour3D tint = c.Shaded(0.78f+0.054f*j);
			tint.a = (c.a & 0xF0) | (Hash(seed,j,183) & 15);
			this->Crown(centre,r,r*1.14f,a,tint);
		}
		this->Crown(root+lean*0.67f+Vec3{0,0,size*0.68f},size*0.21f,size*0.22f,turn,c.Shaded(1.1f));
	}

	void BuildTrees()
	{
		if (GetTreeGround(tile) == TreeGround::Shore) {
			this->BuildShore();
		} else {
			this->Ground();
		}
		this->shapes.material = Material3D::Plant;

		static constexpr std::array<Point, 8> places{{{24, 26}, {72, 70}, {74, 24}, {27, 74}, {50, 48}, {50, 10}, {10, 50}, {92, 48}}};
		TreeType type = GetTreeType(tile);
		TreeGrowthStage growth = GetTreeGrowth(tile);
		uint count = GetTreeCount(tile);
		float wood = WoodDensity(tile);
		/* The game has at most four trees on a tile; that is not enough for a wood. */
		uint shown = count;
		if (wood > 0 && count > 1) shown += static_cast<uint>(wood * (this->detailed ? 4 : 2) + 0.5f);
		/* Trees may hang over the edge of the tile when there are trees next to it, but not over a track or road. */
		float min_x = IsWooded(x - 1, y) ? 0.04f : 0.24f, max_x = IsWooded(x + 1, y) ? 0.96f : 0.76f;
		float min_y = IsWooded(x, y - 1) ? 0.04f : 0.24f, max_y = IsWooded(x, y + 1) ? 0.96f : 0.76f;
		/* Parts of a wood are lighter or darker. */
		float stand = 1.0f + 0.1f * std::sin(x * 0.37f + 0.8f * std::sin(y * 0.23f)) * std::cos(y * 0.41f);
		for (uint i = 0; i < shown; i++) {
			float px = Clamp(places[i].x / 100.0f + 0.24f * (Random01(seed, i) - 0.5f), min_x, max_x);
			float py = Clamp(places[i].y / 100.0f + 0.24f * (Random01(seed, i, 1) - 0.5f), min_y, max_y);
			float z = surface.At(px, py);
			float size = (0.75f + 0.45f * Random01(seed, i, 2)) * (1.0f + 0.4f * wood);
			if (i + 1 == count && growth < TreeGrowthStage::Grown) size *= 0.4f + 0.2f * to_underlying(growth);
			if (i >= count) size *= 0.8f;
			float tint = stand * (0.9f + 0.2f * Random01(seed, i, 3));
			if (growth >= TreeGrowthStage::Dying2) {
				this->shapes.Round(px, py, z, z + 0.4f * size, 0.04f, 0.01f, 4, {0x8A7258});
				continue;
			}
			if (type >= TREE_TOYLAND) {
				static constexpr std::array<Colour3D, 4> sweets{0xF07C9A, 0xF5C542, 0x6CC6C0, 0xB58AE0};
				this->shapes.Round(px, py, z, z + 0.45f * size, 0.03f, 0.03f, 4, {0xFFFFFF});
				this->shapes.Round(px, py, z + 0.4f * size, z + 0.75f * size, 0.2f * size, 0.12f * size, 6, sweets[(type + i) % 4]);
			} else if (type == TREE_CACTUS) {
				this->shapes.Round(px, py, z, z + 0.45f * size, 0.05f, 0.045f, 5, {0x5E9A56});
				this->shapes.Box(px - 0.12f, py - 0.02f, px + 0.12f, py + 0.02f, z + 0.2f, z + 0.25f, {0x5E9A56});
			} else if (type >= TREE_SUB_TROPICAL || (type >= TREE_RAINFOREST && type % 3 == 0)) {
				Colour3D c = Colour3D{0x4FA04A}.Shaded(tint);
				this->shapes.Round(px, py, z, z + 0.6f * size, 0.035f, 0.025f, 4, {0x9A7A50});
				this->shapes.Round(px, py, z + 0.5f * size, z + 0.64f * size, 0.3f * size, 0, 5, c, px * 7);
			} else if (type >= TREE_RAINFOREST) {
				this->Broadleaf(px, py, z, size * 1.2f, Colour3D{0x3D8F45}.Shaded(tint));
			} else if (type >= TREE_SUB_ARCTIC) {
				Colour3D c = Colour3D{0x3A7F55}.Shaded(tint);
				if (GetTreeGround(tile) == TreeGround::SnowOrDesert || GetTreeGround(tile) == TreeGround::RoughSnow) c = c.Mix(SNOW, 0.35f);
				this->Conifer(px, py, z, size * 1.1f, c);
			} else if (type % 3 == 0) {
				this->Conifer(px, py, z, size * 1.1f, Colour3D{0x326634}.Shaded(tint));
			} else {
				static constexpr std::array<Colour3D, 4> leaves{0x587C2B, 0x70933B, 0x3D6F34, 0x799638};
				Colour3D c = leaves[Hash(type, 3) % 4];
				this->Broadleaf(px, py, z, size, c.Shaded(tint));
			}
		}

		/* Understorey fills the gaps around trunks on sparse tree tiles. */
		if (this->detailed && wood < 0.7f && type < TREE_SUB_ARCTIC && GetTreeGround(tile) == TreeGround::Grass) {
			for (uint j = 0; j < 3; ++j) {
				float a = j * 2.0944f + 6.28f * Random01(seed, 61);
				this->Thicket(0.5f + 0.30f * std::cos(a), 0.5f + 0.30f * std::sin(a), 0.15f, j + 62);
			}
		}

		/* Bushes at the edge of a wood. */
		if (!this->detailed || wood <= 0.1f || wood >= 0.95f || type >= TREE_TOYLAND) return;
		for (uint i = 0; i < 3; i++) {
			float px = 0.15f + 0.7f * Random01(seed, i, 5), py = 0.15f + 0.7f * Random01(seed, i, 6);
			float z = surface.At(px, py), size = 0.07f + 0.06f * Random01(seed, i, 7);
			this->shapes.Round(px, py, z, z + size * 1.3f, size, size * 0.4f, 6, Colour3D{0x4F8A3E}.Shaded(0.9f + 0.25f * Random01(seed, i, 8)), px);
		}
	}

	/* -- Water -- */

	void Sea(float z)
	{
		/* High enough to cover the edge of the beach. */
		z += 0.04f;
		this->shapes.material = Material3D::Water;
		this->shapes.Flat({0, 0, z}, {1, 0, z}, {1, 1, z}, {0, 1, z}, WATER);
		this->shapes.material = Material3D::Land;
	}

	void BuildShore()
	{
		this->Ground();
		if (surface.Low() < 0.01f) this->Sea(0);
	}

	/** Flat river reaches share their bank profile and current at tile boundaries. */
	void RiverReach()
	{
		auto wet = [&](int dx, int dy) {
			TileIndex t = TileAddWrap(tile,dx,dy);
			return t != INVALID_TILE && (IsTileType(t,TileType::Water) || (IsTileType(t,TileType::Station) && IsTileOnWater(t)));
		};
		bool water[5][5];
		for (int i = 0; i < 5; ++i) for (int j = 0; j < 5; ++j) water[i][j] = wet(i-2,j-2);
		/* Estimate the channel axis from the nearby water footprint. Flat reaches
		 * have no simulated velocity, so use a consistent downstream direction. */
		Vec3 flow[2][2];
		for (int u : {0,1}) for (int v : {0,1}) {
			float xx = 0, yy = 0, xy = 0;
			for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) {
				if (!water[u+i][v+j]) continue;
				float a = i-1.5f, b = j-1.5f;
				xx += a*a; yy += b*b; xy += a*b;
			}
			float angle = 0.5f*std::atan2(2*xy,yy-xx+0.001f);
			flow[u][v] = {std::sin(angle),std::cos(angle),0};
		}
		/* Long deposits broken up by shorter scallops, in map coordinates. */
		auto gravel = [&](float u, float v) {
			float a = x+u, b = y+v;
			float ridge = 0.56f*std::sin(1.37f*a+0.93f*b)+0.44f*std::cos(2.13f*b-0.8f*a);
			return Clamp((ridge+0.06f)*1.62f,0.f,1.f);
		};
		auto bank = [&](float u, float v) {
			float nearest = 1;
			for (int i = -1; i <= 1; ++i) for (int j = -1; j <= 1; ++j) {
				if (water[i+2][j+2]) continue;
				float a = std::max(0.f,std::abs(u-i-0.5f)-0.5f);
				float b = std::max(0.f,std::abs(v-j-0.5f)-0.5f);
				nearest = std::min(nearest,a*a+b*b);
			}
			/* Filter the water mask across corners, then taper back to the
			 * adjoining land elevation at the edge of the navigable grid. */
			float sum = 0, total = 0;
			for (int i = -2; i <= 2; ++i) for (int j = -2; j <= 2; ++j) {
				float a = u-i-0.5f, b = v-j-0.5f;
				float w = std::max(0.f,1.f-(a*a+b*b)*0.205f);
				w *= w*w;
				total += w;
				if (water[i+2][j+2]) sum += w;
			}
			float a = x+u, b = y+v;
			float distance = std::sqrt(nearest);
			float noise = 0.068f*std::sin(a*4.2f+b*3.1f)+0.032f*std::sin(a*12.7f-b*9.7f);
			float d = 1.95f*(sum/total-0.598f)+noise;
			/* Smooth maximum keeps a navigable core even on narrow bends.
			 * Fade deposits out before the centre of a one-tile channel. */
			float core = 0.88f*(distance-0.43f);
			float k = std::max(0.f,0.28f-std::abs(d-core));
			d = std::max(d,core)+k*k/1.12f;
			float limit = distance-0.115f+noise*0.68f;
			float h = std::max(0.f,0.36f-std::abs(limit-d));
			float bar = gravel(u,v)*Clamp(1.7f-distance*3.4f,0.f,1.f);
			return std::min(d,limit)-h*h/1.44f-0.22f*bar;
		};
		auto &m = this->shapes;
		const float z = surface.n;
		const int steps = this->detailed ? 12 : 4;
		struct Sample { Vec3 bed; float level; Colour3D tint, current; };
		Sample grid[13][13];
		for (int i = 0; i <= steps; ++i) for (int j = 0; j <= steps; ++j) {
			float u = float(i)/steps, v = float(j)/steps;
			Vec3 dir = (flow[0][0]*(1-u)+flow[1][0]*u)*(1-v)+(flow[0][1]*(1-u)+flow[1][1]*u)*v;
			float d = bank(u,v);
			bool edge = (i == 0 && !water[1][2]) || (i == steps && !water[3][2]) ||
					(j == 0 && !water[2][1]) || (j == steps && !water[2][3]);
			if ((i == 0 || i == steps) && (j == 0 || j == steps)) edge |= !water[i == 0 ? 1 : 3][j == 0 ? 1 : 3];
			Colour3D current;
			current.r = static_cast<uint8_t>(128+dir.x*126);
			current.g = static_cast<uint8_t>(128+dir.y*126);
			current.b = static_cast<uint8_t>(255*Clamp(d*(1.34f-0.48f*gravel(u,v)),0.f,1.f));
			Colour3D tint = Colour3D{0xAC9272}.Mix({0x697933},Clamp(-d*5.f,0.f,1.f));
			tint = tint.Mix({0xCBB894},gravel(u,v)*0.92f);
			if (edge) tint = CornerColour(0,0).Mix(CornerColour(1,0),u).Mix(CornerColour(0,1).Mix(CornerColour(1,1),u),v);
			float blend = Clamp(-d*6.4f,0.f,1.f);
			float bed = Clamp(0.026f-0.32f*d,-0.05f,0.064f);
			float shore = surface.At(u,v)-z;
			bed += (0.037f+shore-bed)*blend*blend*(3-2*blend);
			grid[i][j] = {BankPoint(u,v,edge ? z+shore : z+bed),z+(edge ? -0.015f : 0.024f),tint,current};
		}
		Vec3 shoreNormals[13][13];
		for (int i = 0; i <= steps; ++i) for (int j = 0; j <= steps; ++j) {
			Vec3 dx = grid[std::min(i+1,steps)][j].bed-grid[std::max(i-1,0)][j].bed;
			Vec3 dy = grid[i][std::min(j+1,steps)].bed-grid[i][std::max(j-1,0)].bed;
			shoreNormals[i][j] = dx.Cross(dy).Normalized();
			if (grid[i][j].level < z && surface.contour != nullptr) {
				int a = i*GroundContour::N/steps, b = j*GroundContour::N/steps;
				shoreNormals[i][j] = contour.normal[a][b];
			}
		}
		for (int i = 0; i < steps; ++i) for (int j = 0; j < steps; ++j) {
			auto &a = grid[i][j], &b = grid[i+1][j], &c = grid[i+1][j+1], &d = grid[i][j+1];
			m.material = Material3D::River;
			for (auto *p : {&a,&b,&c,&d}) m.Add({p->bed.x,p->bed.y,p->level},{0,0,1},p->current);
			if (std::max({a.bed.z,b.bed.z,c.bed.z,d.bed.z}) < z) continue;
			m.material = Material3D::Land;
			m.Add(a.bed,shoreNormals[i][j],a.tint);
			m.Add(b.bed,shoreNormals[i+1][j],b.tint);
			m.Add(c.bed,shoreNormals[i+1][j+1],c.tint);
			m.Add(d.bed,shoreNormals[i][j+1],d.tint);
		}
		m.material = Material3D::Land;
		if (!this->detailed) return;
		int shrubs = 0;
		for (int k = 0; k < 87; ++k) {
			float u = 0.047f+0.906f*Random01(seed,k,401), v = 0.047f+0.906f*Random01(seed,k,402);
			float d = bank(u,v);
			if (d < -0.51f || d > 0.095f) continue;
			Vec3 point = BankPoint(u,v,z);
			if (gravel(u,v) > 0.48f) {
				float radius = 0.018f+0.039f*Random01(seed,k,406);
				m.material = Material3D::Rock;
				float floor = grid[int(u*steps+0.5f)][int(v*steps+0.5f)].bed.z;
				m.Round(point.x,point.y,z-0.01f,std::max(z+0.014f,floor)+radius*0.42f,radius,radius*0.54f,5,
						Colour3D{0xB6A998}.Shaded(0.61f+0.68f*Random01(seed,k,407)),u*6);
				m.material = Material3D::Land;
				continue;
			}
			u = Clamp(point.x,0.f,1.f);
			v = Clamp(point.y,0.f,1.f);
			float r = 0.033f+0.081f*Random01(seed,k,403);
			if (k%3 != 0) this->Outcrop(u,v,r,r*0.86f+0.034f,k);
			else if (d < 0) this->GrassClump(u,v,0.13f+0.05f*Random01(seed,k,404),k,{0x9CA143});
			if (shrubs < 2 && d < -0.056f && !IsBridgeAbove(tile) && u > 0.11f && v > 0.11f && u < 0.89f && v < 0.89f) {
				this->Thicket(u,v,0.145f,k);
				++shrubs;
			}
		}
	}

	void BuildWater()
	{
		switch (GetWaterTileType(tile)) {
			case WaterTileType::Coast:
			case WaterTileType::CoastRocks:
				this->BuildShore();
				break;

			case WaterTileType::Lock: {
				this->Ground(CONCRETE);
				this->shapes.material = Material3D::Water;
				Axis axis = DiagDirToAxis(GetLockDirection(tile));
				float a = 0.18f, b = 0.82f;
				if (axis == Axis::X) this->Patch(0, a, 1, b, 0.02f, WATER, surface); else this->Patch(a, 0, b, 1, 0.02f, WATER, surface);
				this->shapes.material = Material3D::Land;
				break;
			}

			case WaterTileType::Depot:
				this->Sea(surface.Low());
				this->BuildCaptured(OwnerColour(GetTileOwner(tile)), 0.5f);
				break;

			default:
				if (!surface.IsFlat()) {
					/* River going down. */
					this->shapes.material = Material3D::Water;
					this->Ground(WATER.Mix({0xFFFFFF}, 0.35f));
					this->shapes.material = Material3D::Land;
					break;
				}
				if (IsRiver(tile)) { this->RiverReach(); break; }
				this->Sea(surface.n);
				if (IsCanal(tile)) this->BuildCanalEdges();
				break;
		}
	}

	void BuildCanalEdges()
	{
		static constexpr std::array<std::array<float, 4>, 4> edges{{{0, 0, 0.08f, 1}, {0, 0.92f, 1, 1}, {0.92f, 0, 1, 1}, {0, 0, 1, 0.08f}}};
		for (DiagDirection d = DiagDirection::Begin; d < DiagDirection::End; d++) {
			TileIndex t = TileAddByDiagDir(tile, d);
			if (IsValidTile(t) && (IsTileType(t, TileType::Water) || (IsTileType(t, TileType::Station) && IsTileOnWater(t)))) continue;
			auto &e = edges[to_underlying(d)];
			this->shapes.Box(e[0], e[1], e[2], e[3], surface.n - 0.02f, surface.n + 0.05f, CONCRETE);
		}
	}

	/* -- Tracks -- */

	/** Strip along a line from \a a to \a b, sideways from \a from to \a to. */
	static void Strip(Shapes &out, const Vec3 &a, const Vec3 &b, float from, float to, float dz, Colour3D colour, float extend = 0)
	{
		Vec3 d = b - a;
		float l = std::sqrt(d.x * d.x + d.y * d.y);
		Vec3 along{d.x / l, d.y / l, d.z / l}, side{-d.y / l, d.x / l, 0}, up{0, 0, dz};
		Vec3 p = a - along * extend, q = b + along * extend;
		out.Flat(p + side * from + up, q + side * from + up, q + side * to + up, p + side * to + up, colour);
	}

	/** Rectangular truss member in the plane normal to the supplied side vector. */
	void Girder(Vec3 a, Vec3 b, Vec3 side, float depth, float width, Colour3D paint)
	{
		Vec3 n = (b-a).Cross(side).Normalized();
		Vec3 u = side*depth, v = n*width;
		Vec3 along = (b-a).Normalized();
		this->shapes.Quad(a-u-v,a+u-v,a+u+v,a-u+v,paint,along*-1);
		this->shapes.Quad(b-u-v,b+u-v,b+u+v,b-u+v,paint,along);
		for (float sign : {-1.f,1.f}) {
			Vec3 p = a+u*sign, q = b+u*sign;
			this->shapes.Quad(p-v,q-v,q+v,p+v,paint,side*sign);
			p = a+v*sign;
			q = b+v*sign;
			this->shapes.Quad(p-u,q-u,q+u,p+u,paint.Shaded(1.09f),n*sign);
		}
	}

	/** One long bearer supports both roads until their sleepers clear. */
	void SwitchBearers(Vec3 centre, Vec3 along, Vec3 side, Vec3 &lo, Vec3 &hi)
	{
		for (Track track : GetTrackBits(tile)) {
			if (track < Track::Upper) continue;
			auto curve = RailCurve(tile,track);
			float start = (curve.a-centre).Dot(along), end = (curve.d-centre).Dot(along);
			/* Continue the common timbers a little beyond the first
			 * 30-degree segment, where the second piece still overlaps. */
			if (start*end > 0) {
				auto [p,q] = TrackEnds(track);
				if (!QuarterBend(tile,track,ContinuesDiagonal(tile,track,p),ContinuesDiagonal(tile,track,q))) continue;
				Vec3 toe = std::abs(RailEdgeNormal(p).Dot(along)) > 0 ? p : q;
				float x = (centre-toe).Dot(along);
				float shift = 1.5f-std::sqrt(2.25f-x*x);
				if (shift > 0.34f) continue;
				if ((p+q-centre*2).Dot(side) < 0) lo = centre-side*(shift+0.17f);
				else hi = centre+side*(shift+0.17f);
				continue;
			}
			float a = 0, b = 1;
			for (int k = 0; k < 7; ++k) {
				float t = (a+b)*0.5f;
				if ((curve.Point(t)-centre).Dot(along)*start > 0) a = t; else b = t;
			}
			float shift = (curve.Point((a+b)*0.5f)-centre).Dot(side);
			if (std::abs(shift) > 0.33f) continue;
			if (shift < 0) lo = centre+side*(shift-0.17f);
			else hi = centre+side*(shift+0.17f);
		}
	}

	/** Two half-spans meet at a cantilever. The contact wire stays level
	 * relative to the rail, while the messenger sags between supports. */
	void Catenary(auto point, Vec3 lateral, bool support, bool bridge)
	{
		auto saved = this->shapes.material;
		this->shapes.material = Material3D::Track;
		Vec3 up{0,0,1}, along{lateral.y,-lateral.x,0};
		Colour3D zinc{0x748487}, porcelain{0xBFD5CA}, cable{0x403E34};
		auto contact = [&](float t) { return point(t)+up*0.49f; };
		auto messenger = [&](float t) {
			float d = std::min(t,1-t);
			return contact(t)+up*(0.058f+0.32f*d*d);
		};
		for (int i = 0; i < 6; ++i) {
			float a = i/6.f, b = (i+1)/6.f;
			Vec3 dir = (point(b)-point(a)).Normalized();
			Vec3 across = up.Cross(dir).Normalized();
			this->Girder(contact(a),contact(b),across,0.005f,0.005f,cable);
			this->Girder(messenger(a),messenger(b),across,0.005f,0.005f,zinc);
			if (i%2 == 0) this->Girder(contact(a),messenger(a),across,0.004f,0.004f,cable);
		}
		if (support) {
			/* Keep the mast behind platform passengers, clear of the ticket office. */
			bool station = !bridge && IsRailStationTile(tile);
			if (station && lateral.x < 0) lateral = lateral*-1;
			Vec3 base = point(0.5f)+lateral*(station ? 0.415f : bridge ? 0.308f : 0.32f);
			this->Girder(base,base+up*0.68f,lateral,0.014f,0.019f,zinc);
			this->Girder(base,base+up*0.081f,lateral,0.038f,0.043f,CONCRETE);
			this->Girder(base+up*0.63f,messenger(0.5f)-lateral*0.045f,along,0.011f,0.009f,zinc);
			this->Girder(base+up*(station ? 0.571f : 0.43f),messenger(0.5f)+lateral*0.067f,along,0.008f,0.008f,zinc);
			this->Girder(contact(0.5f),base+up*(station ? 0.59f : 0.545f),along,0.006f,0.006f,cable);
			for (int k = 0; k < 3; ++k) {
				Vec3 insulator = base+up*0.63f-lateral*(0.042f+0.019f*k);
				this->Girder(insulator,insulator-lateral*0.011f,along,0.021f,0.023f,porcelain);
			}
		}
		this->shapes.material = saved;
	}

	void TrackLine(Vec3 a, Vec3 b, RailType railtype, bool ballast = true, bool bridge = false)
	{
		Vec3 d = b - a;
		float l = std::sqrt(d.x * d.x + d.y * d.y);
		this->shapes.material = Material3D::Land;
		if (ballast) {
			this->shapes.material = Material3D::Ballast;
			Strip(this->shapes, a, b, -0.22f, 0.22f, 0.016f, BALLAST, 0.02f);
			if (this->detailed) {
				Vec3 side{-d.y / l, d.x / l, 0};
				for (float sign : {-1.f,1.f}) {
					Vec3 inner = side * (0.22f * sign) + Vec3{0,0,0.016f};
					Vec3 outer = side * (0.266f * sign);
					this->shapes.Flat(a+inner,b+inner,b+outer,a+outer,BALLAST.Shaded(0.82f));
				}
			}
		}
		this->shapes.material = Material3D::Land;
		if (railtype == RAILTYPE_MONO || railtype == RAILTYPE_MAGLEV) {
			this->shapes.material = Material3D::Track;
			Strip(this->shapes, a, b, -0.08f, 0.08f, 0.055f, railtype == RAILTYPE_MONO ? CONCRETE : Colour3D{0x8C9AA5}, 0.02f);
		} else {
			if (this->detailed) {
				Vec3 side{-d.y / l, d.x / l, 0};
				this->shapes.material = Material3D::Timber;
				bool junction = !bridge && IsPlainRailTile(tile) && surface.IsFlat() && GetTrackBits(tile).Count() > 1;
				int n = static_cast<int>(std::lround(l * 8));
				for (int i = 0; i < n; i++) {
					Vec3 c = a + d * ((i + 0.5f) / n);
					Vec3 half = side * 0.164f, edge = d * (0.024f / l);
					Colour3D timber = SLEEPER.Shaded(0.8f + Random01(seed,i)*0.4f);
					Vec3 lo = c-half, hi = c+half;
					if (junction) {
						if (d.y != 0 && HasTrack(tile,Track::X) && std::abs(c.y-0.5f) < 0.16f) continue;
						this->SwitchBearers(c,d,side,lo,hi);
					}
					Strip(this->shapes,lo,hi,-0.024f,0.024f,0.032f,timber);
					for (float sign : {-1.f,1.f}) {
						/* The chair and outside clip sit just below the rail head. */
						Vec3 chair = c+side*(sign*0.084f);
						Strip(this->shapes,chair-edge,chair+edge,-0.037f,0.037f,0.041f,{0x544B44});
						Vec3 clip = chair+side*(sign*0.031f);
						Strip(this->shapes,clip-edge*0.47f,clip+edge*0.47f,-0.008f,0.008f,0.049f,{0xA88969});
						Vec3 start = c + edge*sign + Vec3{0,0,0.015f};
						Vec3 end = start + Vec3{0,0,0.017f};
						this->shapes.Quad(start+(lo-c),start+(hi-c),end+(hi-c),end+(lo-c),timber.Shaded(0.7f),Vec3{d.x,d.y,0}*(sign/l));
					}
				}
			}
			this->shapes.material = Material3D::Track;
			for (float offset : {-0.084f,0.084f}) {
				if (this->detailed) {
					Vec3 side{-d.y/l,d.x/l,0};
					Strip(this->shapes,a,b,offset-0.022f,offset+0.022f,0.039f,{0x473A32});
					for (float sign : {-1.f,1.f}) {
						Vec3 foot = side*(offset+sign*0.011f)+Vec3{0,0,0.023f};
						Vec3 head = foot + Vec3{0,0,0.032f};
						this->shapes.Quad(a+foot,b+foot,b+head,a+head,{0x6E5548},side*sign);
					}
				}
				this->shapes.material = Material3D::Steel;
				Strip(this->shapes,a,b,offset-0.012f,offset+0.012f,0.055f,STEEL,0.012f);
				this->shapes.material = Material3D::Track;
			}
		}
		this->shapes.material = Material3D::Land;
		if (this->detailed && HasRailCatenaryDrawn(railtype) && (bridge || (!IsRailDepotTile(tile) && !IsTunnelTile(tile)))) {
			bool support = bridge || (ballast && (!IsPlainRailTile(tile) || (GetTrackBits(tile).Count() == 1 && !HasSignals(tile))));
			Vec3 side{-d.y/l,d.x/l,0};
			this->Catenary([&](float t) { return a+d*t; },side,support,bridge);
		}
		Strip(this->lines, a, b, -0.2f, 0.2f, 0.06f, Colour3D{0x0A78D6}, 0.08f);
	}

	/** Sweep constant-gauge rails across a bend, with radial sleepers. */
	void CurvedTrack(Track track, RailType railtype, float z0, float z1)
	{
		auto curve = RailCurve(tile,track);
		auto point = [&](float t) {
			Vec3 p = curve.Point(t);
			p.z = z0+(z1-z0)*t;
			return p;
		};
		auto side = [&](float t) {
			Vec3 d = curve.Tangent(t);
			return Vec3{-d.y,d.x,0};
		};
		bool beam = railtype == RAILTYPE_MONO || railtype == RAILTYPE_MAGLEV;
		auto [entry,exit] = TrackEnds(track);
		bool first = ContinuesDiagonal(tile,track,entry), last = ContinuesDiagonal(tile,track,exit);
		bool arc = QuarterBend(tile,track,first,last);
		bool sharedX = surface.IsFlat() && HasTrack(tile,Track::X);
		bool sharedY = surface.IsFlat() && HasTrack(tile,Track::Y);
		if (arc && this->detailed && !beam && (sharedX || sharedY)) {
			/* A check rail opposite the crossing nose, with flared ends, and
			 * a low point motor beside the toe of the switch. */
			Vec3 toe = first ? exit : entry;
			Vec3 along = RailEdgeNormal(toe)*-1;
			Vec3 out = RailEdgeNormal(first ? entry : exit)*-1;
			auto guard = [&](float x,float y) { return toe+along*x+out*y+Vec3{0,0,z0+0.048f}; };
			this->shapes.material = Material3D::Steel;
			this->Girder(guard(0.52f,0.049f),guard(0.87f,0.049f),out,0.008f,0.006f,{0x978B7E});
			this->Girder(guard(0.46f,0.028f),guard(0.52f,0.049f),out,0.008f,0.006f,{0x978B7E});
			this->Girder(guard(0.87f,0.049f),guard(0.93f,0.028f),out,0.008f,0.006f,{0x978B7E});
			this->shapes.material = Material3D::Track;
			this->Girder(guard(0.18f,0.13f),guard(0.18f,0.277f),along,0.011f,0.009f,DARK);
			this->Girder(guard(0.105f,0.27f),guard(0.259f,0.27f),out,0.046f,0.041f,{0x535553});
			this->Girder(guard(0.13f,0.27f)+Vec3{0,0,0.043f},guard(0.23f,0.27f)+Vec3{0,0,0.043f},out,0.037f,0.006f,{0xB49B5D});
		}
		int steps = this->detailed ? 16 : 6;
		for (int i = 0; i < steps; ++i) {
			float t = float(i)/steps, u = float(i+1)/steps;
			Vec3 a = point(t), b = point(u), left = side(t), right = side(u);
			auto ribbon = [&](Shapes &mesh, float from, float to, float low, float high, Colour3D colour) {
				Vec3 h{0,0,low}, k{0,0,high};
				mesh.Flat(a+left*from+h,b+right*from+h,b+right*to+k,a+left*to+k,colour);
			};
			this->shapes.material = Material3D::Ballast;
			ribbon(this->shapes,-0.22f,0.22f,0.016f,0.016f,BALLAST);
			ribbon(this->lines,-0.20f,0.20f,0.06f,0.06f,{0x0A78D6});
			for (float sign : {-1.f,1.f}) {
				this->shapes.material = Material3D::Ballast;
				ribbon(this->shapes,sign*0.22f,sign*0.266f,0.016f,0,BALLAST.Shaded(0.82f));
				if (beam) continue;
				float r = sign*0.084f;
				this->shapes.material = Material3D::Track;
				ribbon(this->shapes,r-0.019f,r+0.019f,0.039f,0.039f,{0x614A3C});
				for (float f : {-0.01f,0.01f}) ribbon(this->shapes,r+f,r+f,0.026f,0.055f,{0x684D3D});
				this->shapes.material = Material3D::Steel;
				/* Thin switch blades open away from the straight stock rails. */
				auto blade = [&](Vec3 p) {
					float gap = 1;
					if (sharedX) gap = std::min(gap,std::abs(p.y-0.5f));
					if (sharedY) gap = std::min(gap,std::abs(p.x-0.5f));
					return Clamp(gap*0.18f,0.002f,0.012f);
				};
				float wa = blade(a), wb = blade(b);
				Vec3 lift{0,0,0.055f};
				this->shapes.Flat(a+left*(r-wa)+lift,b+right*(r-wb)+lift,b+right*(r+wb)+lift,a+left*(r+wa)+lift,STEEL);
			}
			this->shapes.material = Material3D::Track;
			if (beam) ribbon(this->shapes,-0.08f,0.08f,0.055f,0.055f,CONCRETE);
		}
		if (this->detailed && HasRailCatenaryDrawn(railtype)) {
			this->Catenary(point,side(0.5f),!sharedX && !sharedY && !HasSignals(tile),false);
		}
		if (this->detailed && !beam) {
			this->shapes.material = Material3D::Timber;
			float length = 0;
			for (int i = 0; i < steps; ++i) {
				Vec3 d = point(float(i+1)/steps)-point(float(i)/steps);
				length += std::sqrt(d.Dot(d));
			}
			int count = std::max(3,int(std::round(8*length)));
			for (int i = 0; i < count; ++i) {
				float t = (i+0.5f)/count;
				Vec3 c = point(t), half = side(t)*0.16f;
				if (arc && first && last && (i == 0 || i+1 == count)) {
					Vec3 n = RailEdgeNormal(i == 0 ? entry : exit);
					TileIndex approach = TileAddWrap(tile,int(n.x),int(n.y));
					if (HasTrack(approach,n.x != 0 ? Track::Y : Track::X)) continue;
				}
				if ((sharedX && std::abs(c.y-0.5f) < 0.33f) || (sharedY && std::abs(c.x-0.5f) < 0.33f)) continue;
				for (float sign : {-1.f,1.f}) {
					Vec3 chair = c+side(t)*(sign*0.084f);
					Vec3 edge = curve.Tangent(t)*0.024f;
					Strip(this->shapes,chair-edge,chair+edge,-0.035f,0.035f,0.041f,{0x544B44});
				}
				this->Girder(c-half+Vec3{0,0,0.023f},c+half+Vec3{0,0,0.023f},curve.Tangent(t),0.022f,0.009f,SLEEPER.Shaded(0.82f+0.34f*Random01(seed,i)));
			}
		}
		this->shapes.material = Material3D::Land;
	}

	void BuildTrack(Track track, RailType railtype)
	{
		auto [a, b] = TrackEnds(track);
		static constexpr CornerIndexArray<Track> tracks{Track::Left, Track::Lower, Track::Right, Track::Upper};
		if (surface.half != Corner::Invalid && tracks[surface.half] == track) {
			a.z = b.z = surface.half_z;
		} else {
			a.z = surface.At(a.x, a.y);
			b.z = surface.At(b.x, b.y);
		}
		if (track >= Track::Upper && IsPlainRailTile(tile)) {
			this->CurvedTrack(track,railtype,a.z,b.z);
		} else {
			this->TrackLine(a,b,railtype);
		}
	}

	void BuildSignals()
	{
		for (Track track = Track::Begin; track < Track::End; track = static_cast<Track>(to_underlying(track) + 1)) {
			if (!HasTrack(tile, track) || !HasSignalOnTrack(tile, track)) continue;
			auto [a, b] = TrackEnds(track);
			for (Trackdir td : {TrackToTrackdir(track), ReverseTrackdir(TrackToTrackdir(track))}) {
				if (!HasSignalOnTrackdir(tile, td)) continue;
				/* Trackdirs along the first half of the tracks go to the south or east. */
				DiagDirection exit = TrackdirToExitdir(td);
				static constexpr DiagDirectionIndexArray<Point> exits{Point{0, 50}, Point{50, 100}, Point{100, 50}, Point{50, 0}};
				Vec3 to{exits[exit].x / 100.0f, exits[exit].y / 100.0f, 0};
				Vec3 from = std::abs(to.x - a.x) + std::abs(to.y - a.y) < 0.01f ? b : a;
				Vec3 d = (to - from).Normalized();
				bool left = _settings_game.construction.train_signal_side == TrainSignalSide::Left ||
						(_settings_game.construction.train_signal_side == TrainSignalSide::RoadVehicleDrivingSide && _settings_game.vehicle.road_side == RoadVehicleDrivingSide::Left);
				Vec3 side = Vec3{-d.y, d.x, 0} * (left ? 0.25f : -0.25f);
				Vec3 p = from + (to - from) * 0.5f + side;
				float z = surface.At(Clamp(p.x, 0.0f, 1.0f), Clamp(p.y, 0.0f, 1.0f));
				this->shapes.material = Material3D::Track;
				this->shapes.Box(p.x - 0.015f, p.y - 0.015f, p.x + 0.015f, p.y + 0.015f, z, z + 0.36f, {0x59656A});
				Vec3 tangent{-d.y,d.x,0};
				Vec3 mast{p.x,p.y,z};
				bool green = GetSignalStateByTrackdir(tile, td) == SignalState::Green;
				bool semaphore = GetSignalVariant(tile,track) == SignalVariant::Semaphore;
				if (this->detailed) {
					Vec3 up{0,0,1}, rear = mast+d*0.057f;
					for (float sign : {-1.f,1.f}) {
						Vec3 rail = rear+tangent*(sign*0.031f);
						this->Girder(rail,rail+up*0.35f,tangent,0.005f,0.006f,DARK);
					}
					for (int k = 1; k < 8; ++k) {
						Vec3 rung = rear+up*(0.044f*k);
						this->Girder(rung-tangent*0.031f,rung+tangent*0.031f,d,0.005f,0.005f,{0x96948A});
					}
					this->Girder(rear+up*0.325f,mast+up*0.325f,tangent,0.052f,0.008f,DARK);
				}
				if (semaphore) {
					Vec3 up{0,0,1}, pivot = mast+up*0.474f;
					Vec3 arm = side.Normalized()*(green ? 0.7071f : 1.f)+up*(green ? 0.7071f : 0.f);
					this->Girder(mast+up*0.33f,pivot+up*0.049f,tangent,0.02f,0.02f,{0xE4DFC6});
					this->Girder(pivot,pivot+arm*0.205f,d,0.013f,0.029f,{0xBF3022});
					this->Girder(pivot+arm*0.131f,pivot+arm*0.167f,d,0.015f,0.031f,{0xFFF4DC});
					this->Girder(pivot,pivot-arm*0.056f,d,0.018f,0.033f,DARK);
					this->Girder(pivot-arm*0.049f,mast+up*0.118f-side*0.17f,d,0.005f,0.005f,DARK);
					this->Girder(pivot-d*0.032f,pivot+d*0.032f,tangent,0.026f,0.026f,{0xB69251});
					this->shapes.material = Material3D::Light;
					Vec3 lamp = mast+up*0.389f-d*0.044f;
					this->Girder(lamp,lamp-d*0.015f,tangent,0.024f,0.024f,green ? Colour3D{0x3DDC6A} : Colour3D{0xFF4A36});
					this->shapes.material = Material3D::Land;
					continue;
				}
				this->Girder(mast+Vec3{0,0,0.34f},mast+Vec3{0,0,0.514f},tangent,0.044f,0.036f,DARK);
				if (this->detailed) {
					for (float h : {0.392f,0.462f}) {
						Vec3 face = mast+Vec3{0,0,h};
						/* Inactive lens, metal rim and a visor over each aspect. */
						for (int k = 0; k < 12; ++k) {
							auto radial = [&](int j) {
								float a = j*0.523599f;
								return tangent*std::cos(a)+Vec3{0,0,std::sin(a)};
							};
							Vec3 u = radial(k), v = radial(k+1), f = face-d*0.043f;
							this->shapes.Quad(f+u*0.032f,f+v*0.032f,f,f,{0x11151A},d*-1);
							this->shapes.Quad(f+u*0.032f,f+v*0.032f,f+v*0.039f,f+u*0.039f,{0x70716A},d*-1);
							if (k < 6) {
								Vec3 a = face+u*0.039f, b = face+v*0.039f;
								this->shapes.Quad(a,b,b-d*0.058f,a-d*0.058f,DARK,(u+v).Normalized());
							}
						}
					}
					for (float h : {0.135f,0.218f,0.301f}) this->shapes.Round(p.x,p.y,z+h,z+h+0.036f,0.021f,0.021f,8,{0xE2DFCF});
					Vec3 box = mast+d*0.131f+side*0.26f;
					this->shapes.Box(box.x-0.044f,box.y-0.039f,box.x+0.044f,box.y+0.039f,z,z+0.119f,{0x8A918D});
					this->shapes.Box(box.x-0.05f,box.y-0.045f,box.x+0.05f,box.y+0.045f,z+0.119f,z+0.134f,{0x555F60});
				}
				Vec3 l = p - d * 0.05f;
				this->shapes.material = Material3D::Light;
				float lz = z + (green ? 0.36f : 0.43f);
				Vec3 centre{l.x,l.y,lz+0.032f};
				auto rim = [&](int i) {
					float a = i * 0.628319f;
					return centre + tangent*(0.032f*std::cos(a)) + Vec3{0,0,0.032f*std::sin(a)};
				};
				Vec3 lens = centre - d*0.022f;
				for (int i = 0; i < 10; ++i) this->shapes.Quad(rim(i),rim(i+1),lens,lens,green ? Colour3D{0x3DDC6A} : Colour3D{0xFF4A36},d*-1);
				this->shapes.material = Material3D::Track;
				this->shapes.Box(p.x-0.034f,p.y-0.034f,p.x+0.034f,p.y+0.034f,z,z+0.068f,{0x78776B});
				this->shapes.material = Material3D::Land;
			}
		}
	}

	/** Shed with a door. */
	void BuildShed(DiagDirection dir, Colour3D colour)
	{
		static constexpr float A = 0.12f, B = 0.88f, H = 0.42f;
		float z = surface.Low();
		this->shapes.material = Material3D::Building;
		float x0 = A, y0 = A, x1 = B, y1 = B;
		switch (dir) {
			case DiagDirection::NE: x0 = 0.2f; x1 = 0.97f; break;
			case DiagDirection::SW: x0 = 0.03f; x1 = 0.8f; break;
			case DiagDirection::NW: y0 = 0.2f; y1 = 0.97f; break;
			default: y0 = 0.03f; y1 = 0.8f; break;
		}
		Colour3D brick{0xA4523A}, roof{0x49515A};
		this->shapes.Box(x0,y0,x1,y1,z,z+H,brick);
		this->shapes.Gable(x0,y0,x1,y1,z+H,0.21f,roof,brick);
		if (this->detailed) {
			this->shapes.Box(x0-0.012f,y0-0.012f,x1+0.012f,y1+0.012f,z,z+0.06f,{0x796E61});
			this->shapes.Box(x0-0.014f,y0-0.014f,x1+0.014f,y1+0.014f,z+0.37f,z+0.405f,colour);
			bool along_x = DiagDirToAxis(dir) == Axis::X;
			for (float at : {0.32f,0.5f,0.68f}) {
				auto band = [&](float r, float d, float low, float high, Colour3D paint) {
					if (along_x) this->shapes.Box(at-r,y0-d,at+r,y1+d,z+low,z+high,paint);
					else this->shapes.Box(x0-d,at-r,x1+d,at+r,z+low,z+high,paint);
				};
				band(0.068f,0.012f,0.136f,0.304f,{0xEBDAC1});
				band(0.055f,0.021f,0.15f,0.288f,{0x304551});
				band(0.007f,0.03f,0.15f,0.288f,{0xEEE0CA});
				band(0.055f,0.03f,0.23f,0.243f,{0xEEE0CA});
				band(0.076f,0.034f,0.123f,0.14f,{0xCCAE84});
			}
			for (float u : {x0,x1}) for (float v : {y0,y1}) {
				this->shapes.Box(u-0.02f,v-0.02f,u+0.02f,v+0.02f,z,z+H,brick.Shaded(0.77f));
			}
			for (int i = 0; i < 4; ++i) {
				float a = (along_x ? x0 : y0)+0.144f+i*0.125f;
				if (along_x) this->shapes.Box(a,0.421f,a+0.104f,0.579f,z+0.608f,z+0.65f,{0x344653});
				else this->shapes.Box(0.421f,a,0.579f,a+0.104f,z+0.608f,z+0.65f,{0x344653});
			}
			if (along_x) this->shapes.Box(x0+0.12f,0.434f,x1-0.12f,0.566f,z+0.58f,z+0.668f,brick,roof);
			else this->shapes.Box(0.434f,y0+0.12f,0.566f,y1-0.12f,z+0.58f,z+0.668f,brick,roof);
		}
		float d = 0.024f;
		switch (dir) {
			case DiagDirection::NE: this->shapes.Quad({x0 - d, 0.3f, z}, {x0 - d, 0.7f, z}, {x0 - d, 0.7f, z + 0.36f}, {x0 - d, 0.3f, z + 0.36f}, DARK, {-1, 0, 0}); break;
			case DiagDirection::SW: this->shapes.Quad({x1 + d, 0.3f, z}, {x1 + d, 0.7f, z}, {x1 + d, 0.7f, z + 0.36f}, {x1 + d, 0.3f, z + 0.36f}, DARK, {1, 0, 0}); break;
			case DiagDirection::NW: this->shapes.Quad({0.3f, y0 - d, z}, {0.7f, y0 - d, z}, {0.7f, y0 - d, z + 0.36f}, {0.3f, y0 - d, z + 0.36f}, DARK, {0, -1, 0}); break;
			default: this->shapes.Quad({0.3f, y1 + d, z}, {0.7f, y1 + d, z}, {0.7f, y1 + d, z + 0.36f}, {0.3f, y1 + d, z + 0.36f}, DARK, {0, 1, 0}); break;
		}
		this->shapes.material = Material3D::Land;
	}

	void BuildRail()
	{
		this->Ground();
		if (IsRailDepot(tile)) {
			this->BuildTrack(GetRailDepotTrack(tile), GetRailType(tile));
			this->BuildShed(GetRailDepotDirection(tile), OwnerColour(GetTileOwner(tile)));
			return;
		}
		for (Track track : GetTrackBits(tile)) this->BuildTrack(track, GetRailType(tile));
		/* Check rails and flangeways on the four approaches to a diamond. */
		if (this->detailed && HasTrack(tile,Track::X) && HasTrack(tile,Track::Y) &&
				GetRailType(tile) != RAILTYPE_MONO && GetRailType(tile) != RAILTYPE_MAGLEV) {
			this->shapes.material = Material3D::Steel;
			for (Track track : {Track::X,Track::Y}) {
				auto [a,b] = TrackEnds(track);
				Vec3 d = b-a;
				Vec3 lateral{-d.y,d.x,0};
				a.z = b.z = surface.Low()+0.051f;
				for (float end : {-1.f,1.f}) for (float sign : {-1.f,1.f}) {
					Vec3 edge = (a+b)*0.5f+lateral*(sign*0.049f);
					Vec3 p = edge+d*(end*0.113f), q = edge+d*(end*0.275f);
					this->Girder(p,q,lateral,0.008f,0.006f,{0x8B8780});
					this->Girder(q,q+d*(end*0.044f)-lateral*(sign*0.017f),lateral,0.008f,0.006f,{0x8B8780});
				}
			}
			this->shapes.material = Material3D::Land;
		}
		if (HasSignals(tile)) this->BuildSignals();
		if (this->detailed && surface.IsFlat() && GetTrackBits(tile).Count() > 1 &&
				GetTrackBits(tile) != TRACK_BIT_CROSS && GetRailType(tile) != RAILTYPE_MONO && GetRailType(tile) != RAILTYPE_MAGLEV) {
			this->AddActivity(Activity3D::Kind::Points,{0.5f,0.5f,surface.n},false,940);
		}
		if (!this->detailed || !surface.IsFlat()) return;
		bool along_x = GetTrackBits(tile) == TrackBits{Track::X};
		if (!along_x && GetTrackBits(tile) != TrackBits{Track::Y}) return;
		/* Boundary fences only where the railway meets open country. */
		for (int sign : {-1,1}) {
			TileIndex neighbour = TileAddWrap(tile,along_x ? 0 : sign,along_x ? sign : 0);
			if (neighbour >= Map::Size() || !IsValidTile(neighbour) || !IsTileType(neighbour,TileType::Clear)) continue;
			float y0 = 0.5f + 0.455f*sign, z = surface.Low();
			if (!HasSignals(tile) && Random01(seed, sign + 25) < 0.78f) {
				for (uint j = 0; j < 3; ++j) {
					float a = 0.15f + j * 0.28f + 0.11f * Random01(seed, j, 74);
					float px = along_x ? a : 0.5f+0.37f*sign, py = along_x ? 0.5f+0.37f*sign : a;
					this->Thicket(px,py,0.099f,j+32);
					this->GrassClump(px,py,0.112f,j,{0xBDAD4F});
					for (int k = 0; k < 7; ++k) {
						float t = (k-3)*0.03f;
						float h = 0.066f+0.055f*Random01(seed,j,k);
						this->shapes.Round(px+(along_x?t:0),py+(along_x?0:t),z+h,z+h+0.013f,0.005f,0.016f,4,k%3 ? Colour3D{0xFFF9E5} : Colour3D{0xFFCA42});
					}
				}
			}
			auto timber = [&](float a, float b, float w, float low, float high) {
				if (along_x) this->shapes.Box(a,y0-w,b,y0+w,z+low,z+high,{0x825637},{0xBC9969});
				else this->shapes.Box(y0-w,a,y0+w,b,z+low,z+high,{0x825637},{0xBC9969});
			};
			for (float a : {0.02f,0.35f,0.68f}) timber(a-0.016f,a+0.016f,0.015f,0,0.138f);
			for (float h : {0.045f,0.098f}) timber(0,1,0.009f,h,h+0.019f);
		}
	}

	/* -- Roads -- */

	void RoadPieces(RoadBits bits, bool paved, bool tram, const Surface &s)
	{
		static constexpr float W = 0.27f, P = 0.42f;
		auto pieces = [&](float w, float dz, Colour3D c) {
			this->Patch(0.5f - w, 0.5f - w, 0.5f + w, 0.5f + w, dz, c, s);
			if (bits.Test(RoadBit::NE)) this->Patch(0, 0.5f - w, 0.5f - w, 0.5f + w, dz, c, s);
			if (bits.Test(RoadBit::SW)) this->Patch(0.5f + w, 0.5f - w, 1, 0.5f + w, dz, c, s);
			if (bits.Test(RoadBit::NW)) this->Patch(0.5f - w, 0, 0.5f + w, 0.5f - w, dz, c, s);
			if (bits.Test(RoadBit::SE)) this->Patch(0.5f - w, 0.5f + w, 0.5f + w, 1, dz, c, s);
		};
		if (paved) pieces(P, 0.012f, PAVEMENT);
		pieces(W, 0.022f, ASPHALT);
		if (this->detailed && !tram && (bits == ROAD_X || bits == ROAD_Y)) {
			for (float a = 0.1f; a < 0.95f; a += 0.33f) {
				if (bits == ROAD_X) this->Patch(a, 0.49f, a + 0.16f, 0.51f, 0.03f, {0xE8E6DA}, s); else this->Patch(0.49f, a, 0.51f, a + 0.16f, 0.03f, {0xE8E6DA}, s);
			}
		}
		if (tram) {
			auto rail = [&](Vec3 a, Vec3 b) {
				a.z = s.At(a.x, a.y);
				b.z = s.At(b.x, b.y);
				for (float o : {-0.17f, -0.09f, 0.09f, 0.17f}) Strip(this->shapes, a, b, o - 0.009f, o + 0.009f, 0.032f, STEEL);
			};
			Vec3 m{0.5f, 0.5f, 0};
			if (bits.Test(RoadBit::NE)) rail({0, 0.5f, 0}, m);
			if (bits.Test(RoadBit::SW)) rail(m, {1, 0.5f, 0});
			if (bits.Test(RoadBit::NW)) rail({0.5f, 0, 0}, m);
			if (bits.Test(RoadBit::SE)) rail(m, {0.5f, 1, 0});
		}
	}

	void AddActivity(Activity3D::Kind kind, Vec3 point, bool along_x, uint salt)
	{
		this->activity.push_back({kind,point+Vec3{float(x),float(y),0},Hash(seed,salt,818),along_x});
	}

	/** A saloon parked in a recessed bay, clear of the two traffic lanes. */
	void ParkedCar(bool along_x)
	{
		auto &m = this->shapes;
		Vec3 saved = m.origin;
		m.origin = saved + Vec3{along_x ? 0.5f : 0.143f,along_x ? 0.143f : 0.5f,surface.n+0.024f};
		m.Rotate((along_x ? 0.f : 1.570796f)+(seed%2)*3.141593f);
		DrawSaloon(m,seed);
		m.Rotate(0);
		m.origin = saved;
	}

	/** Cast-iron lantern with a fluted base and a vented cap. */
	void Lantern(float x, float y, float z)
	{
		auto &m = this->shapes;
		auto saved = m.material;
		Colour3D iron{0x283D39};
		m.material = Material3D::Building;
		auto tier = [&](float h, float top, float r, float end, Colour3D colour) {
			m.Round(x,y,z+h,z+top,r,end,6,colour);
		};
		tier(0,0.07f,0.027f,0.019f,iron);
		tier(0.07f,0.31f,0.014f,0.009f,iron);
		tier(0.3f,0.32f,0.021f,0.024f,{0xB49456});
		this->AddActivity(Activity3D::Kind::Lamp,{x,y,z+0.355f},false,911);
		m.material = Material3D::Lantern;
		tier(0.32f,0.388f,0.023f,0.038f,{0xFFE1A4});
		m.material = Material3D::Building;
		tier(0.388f,0.427f,0.05f,0.009f,iron);
		tier(0.427f,0.446f,0.009f,0,iron);
		m.material = saved;
	}

	bool Beside(int dx, int dy, TileType type) const
	{
		TileIndex t = TileAddWrap(tile,dx,dy);
		return t != INVALID_TILE && IsTileType(t,type);
	}

	/** Lay the kerbs only along closed sides of the street. Open arms
	 * retain the full width of the carriageway, including at T junctions. */
	void VillageStreet(RoadBits bits, Roadside side)
	{
		auto &m = this->shapes;
		float z = surface.n;
		m.material = Material3D::Building;
		/* Join the two perpendicular pavements around each open corner. */
		for (bool east : {false,true}) for (bool south : {false,true}) {
			if (!bits.Test(east ? RoadBit::SW : RoadBit::NE) || !bits.Test(south ? RoadBit::SE : RoadBit::NW)) continue;
			float a = east ? 0.77f : 0, b = south ? 0.77f : 0;
			m.Box(a,b,a+0.23f,b+0.23f,z,z+0.032f,{0xB9AA98});
			float u = a+(east ? 0 : 0.207f), v = b+(south ? 0 : 0.207f);
			m.Box(u,b,u+0.023f,b+0.23f,z+0.032f,z+0.041f,{0xD6C9B2});
			m.Box(a,v,a+0.23f,v+0.023f,z+0.032f,z+0.041f,{0xD6C9B2});
		}
		bool street = (bits == ROAD_X || bits == ROAD_Y) && !IsBridgeAbove(tile) && side != Roadside::PavedRoadWorks;
		bool parked = street && seed%3 == 0;
		for (bool along : {true,false}) for (bool far : {false,true}) {
			RoadBit arm = along ? (far ? RoadBit::SE : RoadBit::NW) : (far ? RoadBit::SW : RoadBit::NE);
			if (bits.Test(arm)) continue;
			auto slab = [&](float a,float b,float c,float d,float h,Colour3D paint) {
				if (far) { float old = c; c = 1-d; d = 1-old; }
				if (along) m.Box(a,c,b,d,z,z+h,paint);
				else m.Box(c,a,d,b,z,z+h,paint);
			};
			RoadBit start = along ? RoadBit::NE : RoadBit::NW;
			RoadBit end = along ? RoadBit::SW : RoadBit::SE;
			float a = bits.Test(start) ? 0 : 0.23f, b = bits.Test(end) ? 1 : 0.77f;
			for (int k = 0; k < 6; ++k) {
				float u = a+(b-a)*k/6, v = a+(b-a)*(k+1)/6;
				if (parked && !far && k >= 2 && k <= 3) {
					slab(u,v,0.024f,0.055f,0.041f,{0xD6C9B2});
					slab(u,v,0.055f,0.231f,0.024f,ASPHALT);
					continue;
				}
				slab(u,v,0.024f,0.207f,0.032f,Colour3D{0xBFB29D}.Shaded(0.87f+0.14f*Random01(seed,k,613)));
				slab(u,v,0.207f,0.23f,0.041f,{0xD6C9B2});
			}
			slab(a,b,0.23f,0.251f,0.025f,{0x504E49});
		}
		if (street) {
			bool along = bits == ROAD_X;
			if (parked) this->ParkedCar(along);
			for (int k = parked ? 1 : 0; k < 2; ++k) {
				if (Random01(seed,k,811) > 0.78f) continue;
				float c = k ? 0.837f : 0.163f;
				this->AddActivity(Activity3D::Kind::Pavement,{along ? 0.5f : c,along ? c : 0.5f,z+0.032f},along,k);
			}
		}
		if (!IsBridgeAbove(tile)) {
			if (side == Roadside::Trees) {
				m.material = Material3D::Plant;
				this->Broadleaf(0.115f,0.885f,z+0.028f,0.56f,{0x67812F});
			} else if (side == Roadside::StreetLights || (x+y)%2 == 0) {
				this->Lantern(0.13f,0.87f,z+0.032f);
			}
			if (seed%7 == 0) {
				/* Pillar box with a brass letter slot. */
				m.material = Material3D::Building;
				m.Round(0.87f,0.13f,z,z+0.07f,0.049f,0.044f,8,DARK);
				m.Round(0.87f,0.13f,z+0.07f,z+0.206f,0.04f,0.04f,8,{0xAB3927});
				m.Round(0.87f,0.13f,z+0.206f,z+0.237f,0.053f,0.016f,8,{0x922E23});
				m.Box(0.846f,0.164f,0.894f,0.178f,z+0.164f,z+0.177f,{0xD2AD6F});
			}
		}
		m.material = Material3D::Land;
	}

	void BuildRoad()
	{
		this->Ground();
		if (IsRoadDepot(tile)) {
			DiagDirection dir = GetRoadDepotDirection(tile);
			this->RoadPieces(DiagDirToRoadBits(dir), false, false, surface);
			this->BuildShed(dir, OwnerColour(GetTileOwner(tile)));
			return;
		}
		if (IsLevelCrossing(tile)) {
			this->RoadPieces(GetCrossingRoadBits(tile), false, HasRoadTypeTram(tile), surface);
			auto [a, b] = TrackEnds(GetCrossingRailTrack(tile));
			a.z = surface.At(a.x, a.y) + 0.012f;
			b.z = surface.At(b.x, b.y) + 0.012f;
			this->TrackLine(a, b, GetRailType(tile), false);
			this->shapes.material = Material3D::Light;
			Colour3D light = IsCrossingBarred(tile) ? Colour3D{0xFF4A36} : Colour3D{0xF4F1E6};
			for (float c : {0.16f, 0.84f}) this->shapes.Box(c - 0.03f, c - 0.03f, c + 0.03f, c + 0.03f, surface.At(c, c), surface.At(c, c) + 0.22f, light);
			return;
		}

		RoadBits bits = GetAllRoadBits(tile);
		Roadside side = GetRoadside(tile);
		bool paved = side == Roadside::Paved || side == Roadside::StreetLights || side == Roadside::Trees || side == Roadside::PavedRoadWorks;
		bool village = this->Beside(1,0,TileType::House) || this->Beside(-1,0,TileType::House) ||
				this->Beside(0,1,TileType::House) || this->Beside(0,-1,TileType::House) ||
				this->Beside(1,1,TileType::House) || this->Beside(-1,1,TileType::House) ||
				this->Beside(1,-1,TileType::House) || this->Beside(-1,-1,TileType::House);
		this->RoadPieces(bits,paved || village,HasRoadTypeTram(tile),surface);
		if (this->detailed && surface.IsFlat()) {
			if (paved || village) this->VillageStreet(bits,side);
			/* Assign junctions to the through street, never to both routes. */
			RoadBits road = GetRoadBits(tile,RoadTramType::Road);
			bool along = road.Test(RoadBit::SW) && road.Test(RoadBit::NE);
			if (along || (road.Test(RoadBit::NW) && road.Test(RoadBit::SE))) {
				this->AddActivity(Activity3D::Kind::Traffic,{0.5f,0.5f,surface.n+0.024f},along,812);
			}
		}
	}

	/* -- Buildings -- */

	/** Let the game tell what it would draw here. */
	std::vector<CapturedSprite> Capture()
	{
		std::vector<CapturedSprite> result;
		TileInfo ti;
		ti.x = this->x * TILE_SIZE;
		ti.y = this->y * TILE_SIZE;
		ti.tile = this->tile;
		std::tie(ti.tileh, ti.z) = GetTilePixelSlope(this->tile);
		_sprite_capture = &result;
		_tile_type_procs[GetTileType(this->tile)]->draw_tile_proc(&ti);
		_sprite_capture = nullptr;
		return result;
	}

	/** Shape of what was captured, in tiles; empty when it is just something flat. */
	struct Body {
		float x0, y0, x1, y1, z, height;
		Colour3D colour;
	};

	Body GetBody(const CapturedSprite &c, Colour3D company)
	{
		const SpriteLook &look = GetSpriteLook(c.image);
		Body b;
		b.x0 = static_cast<float>(c.x) / TILE_SIZE - this->x;
		b.y0 = static_cast<float>(c.y) / TILE_SIZE - this->y;
		b.x1 = b.x0 + static_cast<float>(c.dx) / TILE_SIZE;
		b.y1 = b.y0 + static_cast<float>(c.dy) / TILE_SIZE;
		b.z = static_cast<float>(c.z) / TILE_SIZE;
		/* The boxes are often higher than what is drawn. The drawing also covers the ground of the building. */
		float height = look.valid ? std::min(c.dz * 1.3f, look.height - (c.dx + c.dy) * 0.55f) : c.dz;
		b.height = std::max(0.0f, height / TILE_SIZE);
		/* Averages are dull. */
		float grey = (look.colour.r + look.colour.g + look.colour.b) / 3.0f;
		auto lively = [&](uint8_t v) { return static_cast<uint32_t>(Clamp(grey * 1.25f + (v - grey) * 1.7f + 18, 40.0f, 245.0f)); };
		b.colour = Colour3D{lively(look.colour.r) << 16 | lively(look.colour.g) << 8 | lively(look.colour.b)};
		if (look.company > 0.12f) b.colour = b.colour.Mix(company, std::min(1.0f, look.company * 1.5f));
		return b;
	}

	void Windows(const Body &b, float floor)
	{
		if (!this->detailed) return;
		static constexpr float D = 0.008f;
		int floors = std::min(40, static_cast<int>((b.height + 0.04f) / floor));
		for (int i = 0; i < floors; i++) {
			float z0 = b.z + i * floor + floor * 0.35f, z1 = z0 + floor * 0.42f;
			auto row = [&](bool along_x, float fixed, Vec3 normal, float from, float to) {
				int n = std::max(1, static_cast<int>((to - from) / 0.2f));
				/* High buildings have continuous rows of windows. */
				if (floors > 6) n = 1;
				float step = (to - from) / n, margin = step * (floors > 6 ? 0.06f : 0.24f);
				for (int j = 0; j < n; j++) {
					float a = from + j * step + margin, e = from + (j + 1) * step - margin;
					Colour3D glass = GLASS.Shaded(0.8f + 0.3f * Random01(seed, i * 16 + j, static_cast<uint32_t>(fixed * 100)));
					if (floors <= 6 && e-a > 0.06f) {
						auto frame = [&](float left, float right, float low, float high, float depth, Colour3D colour) {
							auto point = [&](float u, float z) {
								return (along_x ? Vec3{u,fixed,z} : Vec3{fixed,u,z}) + normal*depth;
							};
							this->shapes.Quad(point(left,low),point(right,low),point(right,high),point(left,high),colour,normal);
						};
						if (floors <= 3 && margin > 0.036f) {
							for (float u : {a-0.023f,e+0.023f}) frame(u-0.016f,u+0.016f,z0,z1,0.009f,{0x386058});
						}
						frame(a-0.012f,e+0.012f,z0-0.014f,z0,0.008f,{0xFFF0CF});
						frame(a-0.009f,e+0.009f,z1,z1+0.012f,0.008f,{0xF0D8B5});
						if (floors <= 3) frame(a,e,z0+floor*0.23f,z0+floor*0.27f,0.013f,{0xF5E9CF});
						frame((a+e)*0.5f-0.005f,(a+e)*0.5f+0.005f,z0,z1,0.012f,{0xE7D5B4});
					}
					if (floors <= 6 && Random01(seed,i*32+j,821+int(fixed*100)) < 0.27f) glass = {0xFFBB65};
					auto material = this->shapes.material;
					this->shapes.material = Material3D::WindowGlass;
					if (along_x) {
						this->shapes.Quad({a, fixed, z0}, {e, fixed, z0}, {e, fixed, z1}, {a, fixed, z1}, glass, normal);
					} else {
						this->shapes.Quad({fixed, a, z0}, {fixed, e, z0}, {fixed, e, z1}, {fixed, a, z1}, glass, normal);
					}
					this->shapes.material = material;
				}
			};
			row(true, b.y0 - D, {0, -1, 0}, b.x0, b.x1);
			row(true, b.y1 + D, {0, 1, 0}, b.x0, b.x1);
			row(false, b.x0 - D, {-1, 0, 0}, b.y0, b.y1);
			row(false, b.x1 + D, {1, 0, 0}, b.y0, b.y1);
		}
	}

	/** Low wall around a flat roof. */
	void RoofEdge(const Body &b, Colour3D colour)
	{
		static constexpr float W = 0.03f;
		float z0 = b.z + b.height, z1 = z0 + 0.05f;
		this->shapes.Box(b.x0, b.y0, b.x1, b.y0 + W, z0, z1, colour);
		this->shapes.Box(b.x0, b.y1 - W, b.x1, b.y1, z0, z1, colour);
		this->shapes.Box(b.x0, b.y0, b.x0 + W, b.y1, z0, z1, colour);
		this->shapes.Box(b.x1 - W, b.y0, b.x1, b.y1, z0, z1, colour);
	}

	/** Coloured awnings above the street, on the sides that are near a road. */
	void Shopfront(const Body &b, uint32_t look)
	{
		static constexpr std::array<Colour3D, 5> awnings{0xD8453A, 0x2F7DC4, 0x3E9B57, 0xE8A52C, 0xF1EEE4};
		Colour3D colour = awnings[look / 256 % awnings.size()];
		auto is_road = [&](int dx, int dy) {
			uint nx = x + dx, ny = y + dy;
			return nx < Map::SizeX() && ny < Map::SizeY() && IsTileType(TileXY(nx, ny), TileType::Road);
		};
		auto storefront = [&](bool along_x, float side, float fixed, float start, float end) {
			if (end-start < 0.32f) return;
			auto panel = [&](float a, float e, float offset, float depth, float low, float high, Colour3D c) {
				float v = fixed+side*offset;
				if (along_x) this->shapes.Box(a,v-depth,e,v+depth,b.z+low,b.z+high,c);
				else this->shapes.Box(v-depth,a,v+depth,e,b.z+low,b.z+high,c);
			};
			panel(start+0.035f,end-0.035f,0.025f,0.009f,0,0.19f,{0x29414A});
			float step = (end-start-0.06f)/11;
			for (int i = 0; i < 11; ++i) {
				float a = start+0.03f+i*step;
				if (i%2 == 0) panel(a,a+0.013f,0.038f,0.008f,0,0.18f,{0xE2C79F});
				panel(a,a+step,0.046f,0.046f,0.175f,0.21f,i%2 ? Colour3D{0xFFEBCC} : colour);
			}
		};
		if (is_road(0,-1)) storefront(true,-1,b.y0,b.x0,b.x1);
		if (is_road(0,1)) storefront(true,1,b.y1,b.x0,b.x1);
		if (is_road(-1,0)) storefront(false,-1,b.x0,b.y0,b.y1);
		if (is_road(1,0)) storefront(false,1,b.x1,b.y0,b.y1);
	}

	/** Ridge-relative details shared by cottages and older apartment blocks. */
	void VillageRoof(const Body &b, float rise, Colour3D roof, Colour3D wall)
	{
		float z = b.z + b.height;
		auto &m = this->shapes;
		m.Gable(b.x0,b.y0,b.x1,b.y1,z,rise,roof,wall);
		if (!this->detailed) return;

		bool along_x = b.x1-b.x0 >= b.y1-b.y0;
		float a = along_x ? b.x0 : b.y0, e = along_x ? b.x1 : b.y1;
		float low = along_x ? b.y0 : b.x0, high = along_x ? b.y1 : b.x1;
		float mid = (low+high)*0.5f;
		auto box = [&](float u, float v, float r, float d, float bottom, float top, Colour3D c) {
			if (along_x) m.Box(u-r,v-d,u+r,v+d,z+bottom,z+top,c);
			else m.Box(v-d,u-r,v+d,u+r,z+bottom,z+top,c);
		};
		Colour3D stone{0xF5DFBB}, slate{0x40525B};
		box((a+e)/2,mid,(e-a)/2+0.03f,0.021f,rise-0.016f,rise+0.014f,roof.Shaded(1.13f));
		for (float side : {-1.f,1.f}) {
			float edge = mid+side*(high-low)/2;
			box((a+e)/2,edge+side*0.013f,(e-a)/2+0.026f,0.016f,-0.032f,0,stone);
			for (float u : {a+0.023f,e-0.023f}) box(u,edge+side*0.011f,0.011f,0.011f,-b.height,-0.02f,slate);
			if (high-low < 0.41f || e-a < 0.47f) continue;
			int count = e-a > 0.65f && seed%3 != 0 ? 2 : 1;
			for (int i = 0; i < count; ++i) {
				float u = a + (e-a)*(i+1)/(count+1);
				float v = edge-side*0.054f, d = (high-low)*0.136f;
				float sill = rise*0.39f, cap = sill+0.084f;
				box(u,v+side*0.008f,0.064f,0.013f,sill-0.018f,sill,stone);
				box(u,v-side*d,0.061f,d,0.032f,cap,stone);
				box(u,v,0.042f,0.011f,sill,cap-0.012f,slate);
				box(u,v+side*0.015f,0.006f,0.007f,sill,cap,stone);
				float c = v-side*d;
				if (along_x) m.Gable(u-0.061f,c-d,u+0.061f,c+d,z+cap,0.054f,roof,wall);
				else m.Gable(c-d,u-0.061f,c+d,u+0.061f,z+cap,0.054f,roof,wall);
			}
		}
		if (e-a < 0.36f) return;
		float u = e-0.086f;
		if (seed%5 != 1 && !IsBridgeAbove(tile)) {
			this->AddActivity(Activity3D::Kind::Chimney,{along_x ? u : mid,along_x ? mid : u,z+rise+0.156f},along_x,810);
		}
		box(u,mid,0.043f,0.052f,0,rise+0.095f,{0x944931});
		box(u,mid,0.056f,0.062f,rise+0.08f,rise+0.106f,stone);
		for (float v : {mid-0.026f, mid+0.026f}) {
			m.Round(along_x ? u : v,along_x ? v : u,z+rise+0.106f,z+rise+0.157f,0.019f,0.016f,8,{0xB55D3D});
		}
	}

	/** Local coordinates run along the frontage and from the road to the rear. */
	void VillageHouse(uint32_t look, Colour3D roof, bool shop, bool attached)
	{
		auto &m = this->shapes;
		float z = surface.Low();
		/* Prefer an entrance at street level on a corner plot. */
		bool along = true, reverse = false;
		float drop = 0;
		float best = 100;
		for (int axis : {0,1}) for (int sign : {1,-1}) {
			int dx = axis*sign, dy = (1-axis)*sign;
			if (!this->Beside(dx,dy,TileType::Road)) continue;
			Surface road = GetSurface(TileAddWrap(tile,dx,dy));
			float step = z-road.At(0.5f-0.5f*dx,0.5f-0.5f*dy);
			if (std::abs(step) >= best) continue;
			best = std::abs(step);
			drop = step;
			along = axis == 0;
			reverse = sign > 0;
		}
		auto point = [&](float u,float v) {
			if (reverse) v = 1-v;
			return along ? Vec3{u,v,z} : Vec3{v,u,z};
		};
		auto bounds = [&](float a,float b,float c,float d,float low,float high) {
			Vec3 p = point(a,b), q = point(c,d);
			return Body{std::min(p.x,q.x),std::min(p.y,q.y),std::max(p.x,q.x),std::max(p.y,q.y),z+low,high-low,{}};
		};
		auto box = [&](float a,float b,float c,float d,float low,float high,Colour3D colour) {
			Body r = bounds(a,b,c,d,low,high);
			m.Box(r.x0,r.y0,r.x1,r.y1,r.z,z+high,colour);
		};
		static constexpr std::array<Colour3D,6> bricks{0xA45339,0xBB6846,0x934734,0xBD7353,0xDCC692,0x9E5544};
		static constexpr std::array<Colour3D,4> doors{0x21413C,0x75392B,0x2A4254,0x42552D};
		Colour3D brick = bricks[look%bricks.size()], cream{0xEEDDBE}, door = doors[(look/7)%doors.size()];
		float edge = attached ? 0.037f : 0.135f;
		float front = shop ? 0.11f : 0.228f+0.05f*Random01(seed,624);
		float height = shop ? 0.69f : attached ? 0.49f : 0.45f;
		Body house = bounds(edge,front,1-edge,front+0.52f,0,height);
		this->Ground(shop ? PAVEMENT : GrassColour(x,y));
		m.material = Material3D::Building;
		box(edge,front,1-edge,front+0.52f,0,height,brick);
		this->VillageRoof(house,0.183f+0.062f*Random01(seed,625),roof,brick);
		if (!this->detailed) return;
		box(edge-0.012f,front-0.012f,1-edge+0.012f,front+0.532f,0,0.043f,{0x776557});
		box(edge-0.009f,front-0.009f,1-edge+0.009f,front+0.529f,0.222f,0.239f,cream);
		this->Windows(house,shop ? 0.222f : 0.219f);
		if (shop) {
			this->Shopfront(house,look);
			box(0.435f,front-0.05f,0.565f,front,0,0.182f,door);
			box(0.452f,front-0.06f,0.548f,front-0.05f,0.07f,0.166f,GLASS);
		} else {
			/* Fanlight, stone surround, stoop and a path to the gate. */
			box(0.412f,front-0.039f,0.588f,front,0,0.208f,cream);
			box(0.439f,front-0.048f,0.561f,front-0.039f,0.022f,0.172f,door);
			box(0.439f,front-0.051f,0.561f,front-0.039f,0.174f,0.196f,GLASS);
			box(0.393f,front-0.086f,0.607f,front,0.203f,0.223f,cream);
			box(0.416f,front-0.095f,0.584f,front,0,0.027f,{0xAC9A82});
			if (drop > 0.06f) {
				/* Rail off a raised garden above a retaining wall. */
				for (int k = 0; k < 7; ++k) {
					float a = 0.41f+0.03f*k;
					box(a,0.021f,a+0.009f,0.032f,0,0.104f,DARK);
				}
				box(0.39f,0.016f,0.61f,0.038f,0.092f,0.107f,DARK);
			} else {
				box(0.439f,0,0.561f,front-0.09f,0,0.012f,{0xC5B59F});
			}
			for (float a : {0.015f,0.603f}) {
				box(a,0.016f,a+0.382f,0.049f,0,0.071f,brick);
				box(a,0.013f,a+0.382f,0.052f,0.071f,0.085f,cream);
				box(a,0.069f,a+0.382f,0.157f,0,0.014f,{0x66513C});
				for (int k = 0; k < 7; ++k) {
					Vec3 p = point(a+0.029f+k*0.053f,0.118f);
					this->GrassClump(p.x,p.y,0.091f,k,{0x678031});
					m.Round(p.x,p.y,z+0.05f,z+0.085f+0.04f*Random01(seed,k,614),0.012f,0.028f,5,
							k%3 ? Colour3D{0xF4C457} : Colour3D{0xCB564A});
				}
			}
			for (float u : {0.391f,0.609f}) {
				box(u-0.026f,0.009f,u+0.026f,0.061f,0,0.126f,brick);
				box(u-0.031f,0.004f,u+0.031f,0.066f,0.126f,0.142f,cream);
			}
		}
		for (int i = 0; i < 6; ++i) {
			Vec3 p = point(0.082f+i/6.f,0.911f);
			this->Thicket(p.x,p.y,0.075f,i);
		}
		if (!attached || shop) {
			Vec3 p = point(0.19f,0.852f);
			this->Broadleaf(p.x,p.y,z,0.56f,HasBit(look,4) ? Colour3D{0x88A04F} : Colour3D{0x648337});
		}
	}

	void BuildHouse()
	{
		bool snow = IsSnowAt(tile);
		static constexpr std::array<Colour3D, 7> walls{0xE6D2B0, 0xAA6145, 0xAF624A, 0xF1E6CA, 0xBF7A53, 0xD9B687, 0x934E38};
		static constexpr std::array<Colour3D, 5> roofs{0xBC4A32, 0x8F4034, 0x5C6B78, 0xA85A3A, 0x6E4B3E};
		const HouseSpec *spec = HouseSpec::Get(GetHouseType(tile));
		uint32_t look = Hash(GetHouseType(tile), GetTownIndex(tile).base(), TileHash2Bit(x, y));

		/* Keep large landmarks, modern blocks and multi-tile buildings on
		 * their captured footprints. Render small period homes at street scale. */
		if (spec->building_flags.Test(BuildingFlag::Size1x1) && !spec->building_flags.Test(BuildingFlag::IsChurch) &&
				!spec->building_flags.Test(BuildingFlag::IsStadium) && spec->population > 0 && spec->population <= 100 &&
				spec->min_year < 1960 && IsHouseCompleted(tile) && surface.IsFlat() && !snow &&
				_settings_game.game_creation.landscape == LandscapeType::Temperate) {
			static constexpr std::array<Colour3D,5> tiles{0xB55637,0x95442E,0xAF593B,0x984E36,0x50545A};
			this->VillageHouse(look^seed,tiles[(seed/16)%tiles.size()],spec->population > 55,spec->population >= 30);
			return;
		}
		auto parts = this->Capture();
		bool tall = false;
		for (const CapturedSprite &c : parts) tall |= c.dz > 22;
		if (tall) this->Ground(PAVEMENT); else this->Ground();
		this->shapes.material = Material3D::Building;
		for (const CapturedSprite &c : parts) {
			Body b = this->GetBody(c, {0xFFFFFF});
			if (b.height < 0.08f) continue;
			float inset = 0.05f;
			b.x0 = std::max(b.x0, 0.0f) + inset;
			b.y0 = std::max(b.y0, 0.0f) + inset;
			b.x1 = std::min(b.x1, 1.0f) - inset;
			b.y1 = std::min(b.y1, 1.0f) - inset;
			if (b.x1 - b.x0 < 0.1f || b.y1 - b.y0 < 0.1f) continue;

			if (!IsHouseCompleted(tile)) {
				/* Under construction. */
				this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, b.z + b.height, {0xB99B72}, {0x8C7350});
				if (this->detailed) {
					for (float px : {b.x0 - 0.02f, b.x1 + 0.02f}) for (float py : {b.y0 - 0.02f, b.y1 + 0.02f}) this->shapes.Box(px - 0.01f, py - 0.01f, px + 0.01f, py + 0.01f, b.z, b.z + b.height + 0.15f, {0xD9A441});
				}
				continue;
			}

			Colour3D wall = b.colour.Mix(walls[look % walls.size()], 0.8f);
			Colour3D roof = snow ? SNOW : roofs[look / 16 % roofs.size()];
			if (spec->building_flags.Test(BuildingFlag::IsStadium)) {
				this->Patch(0.02f, 0.02f, 0.98f, 0.98f, 0.01f, {0x5FA848}, surface);
				continue;
			}
			if (spec->building_flags.Test(BuildingFlag::IsChurch)) {
				auto &m = this->shapes;
				Colour3D brick{0x9C5742}, stone{0xD8BD90}, slate = snow ? SNOW : Colour3D{0x49555C};
				float tower = b.x0+0.14f;
				m.Box(b.x0,0.3f,b.x1,0.7f,b.z,b.z+0.4f,brick);
				m.Gable(b.x0,0.3f,b.x1,0.7f,b.z+0.4f,0.3f,slate,brick);
				m.Box(b.x0,0.36f,b.x0+0.28f,0.64f,b.z,b.z+0.85f,brick);
				m.Round(tower,0.5f,b.z+0.85f,b.z+1.4f,0.22f,0,4,slate,0.7853982f);
				if (this->detailed) {
					for (float h : {0.62f,0.835f}) m.Box(b.x0-0.017f,0.34f,b.x0+0.297f,0.66f,b.z+h,b.z+h+0.026f,stone);
					for (float u : {tower-0.045f,tower+0.045f}) {
						m.Box(u-0.024f,0.351f,u+0.024f,0.649f,b.z+0.687f,b.z+0.797f,DARK);
						m.Box(b.x0-0.011f,0.5f+u-tower-0.024f,b.x0+0.291f,0.5f+u-tower+0.024f,b.z+0.687f,b.z+0.797f,DARK);
					}
					for (int k = 0; k < 4; ++k) {
						float a = b.x0+0.023f+(b.x1-b.x0-0.046f)*k/3;
						m.Box(a-0.018f,0.268f,a+0.018f,0.732f,b.z,b.z+0.348f,brick,stone);
						if (k == 3) break;
						float u = a+(b.x1-b.x0-0.046f)/6;
						m.Box(u-0.048f,0.292f,u+0.048f,0.708f,b.z+0.114f,b.z+0.32f,stone);
						m.Box(u-0.037f,0.283f,u+0.037f,0.717f,b.z+0.129f,b.z+0.305f,{0x354A58});
						m.Box(u-0.006f,0.275f,u+0.006f,0.725f,b.z+0.128f,b.z+0.307f,stone);
					}
					m.Box(b.x1,0.428f,b.x1+0.024f,0.572f,b.z,b.z+0.235f,{0x533523});
					m.Box(tower-0.009f,0.491f,tower+0.009f,0.509f,b.z+1.36f,b.z+1.505f,{0xD9AA4F});
					m.Box(tower-0.041f,0.49f,tower+0.041f,0.51f,b.z+1.45f,b.z+1.465f,{0xD9AA4F});
				}
				continue;
			}

			if (b.height > 1.25f) {
				/* Tower on a base. */
				float base_height = 0.3f;
				this->shapes.Box(b.x0 - 0.02f, b.y0 - 0.02f, b.x1 + 0.02f, b.y1 + 0.02f, b.z, b.z + base_height, wall.Shaded(0.82f));
				if (this->detailed) this->Shopfront(b, look);
				Body top = b;
				if (b.height > 2.0f && HasBit(look, 7)) {
					/* Narrower towards the top. */
					float lower = b.height * 0.55f;
					Body low = b;
					low.z += base_height;
					low.height = lower - base_height;
					low.x0 += 0.02f; low.y0 += 0.02f; low.x1 -= 0.02f; low.y1 -= 0.02f;
					this->shapes.Box(low.x0, low.y0, low.x1, low.y1, low.z, low.z + low.height, wall, roofs[2]);
					this->Windows(low, 0.2f);
					base_height = lower;
					top.x0 += 0.08f; top.y0 += 0.08f; top.x1 -= 0.08f; top.y1 -= 0.08f;
				}
				top.x0 += 0.05f; top.y0 += 0.05f; top.x1 -= 0.05f; top.y1 -= 0.05f;
				top.z += base_height;
				top.height -= base_height;
				this->shapes.Box(top.x0, top.y0, top.x1, top.y1, top.z, top.z + top.height, wall, roofs[2]);
				this->Windows(top, 0.2f);
				if (b.height < 1.8f && top.x1-top.x0 > 0.4f && top.y1-top.y0 > 0.4f) {
					this->VillageRoof(top, 0.27f, snow ? SNOW : Colour3D{0x485965}, wall);
					continue;
				}
				this->RoofEdge(top, {0xCDBFAE});
				float mx = (top.x0 + top.x1) / 2, my = (top.y0 + top.y1) / 2;
				this->shapes.Box(mx - 0.14f, my - 0.12f, mx + 0.1f, my + 0.12f, top.z + top.height, top.z + top.height + 0.1f, {0x7C878C});
				if (b.height > 2.6f) this->shapes.Box(mx - 0.012f, my - 0.012f, mx + 0.012f, my + 0.012f, top.z + top.height, top.z + top.height + 0.5f, {0x7C878C});
			} else if (b.height > 0.75f || spec->population > 60) {
				/* Block of flats, offices. */
				float top = b.z + b.height;
				this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, top, wall, roof.Mix({0x8B8F8C}, 0.6f));
				if (this->detailed) {
					this->shapes.Box(b.x0-0.014f,b.y0-0.014f,b.x1+0.014f,b.y1+0.014f,top-0.045f,top,{0xE2D3BB});
					this->shapes.Box(b.x0-0.009f,b.y0-0.009f,b.x1+0.009f,b.y1+0.009f,b.z,b.z+0.053f,{0x7B7067});
				}
				this->Windows(b, 0.2f);
				if (this->detailed) this->Shopfront(b, look);
				switch (look / 64 % 3) {
					case 0:
						/* Tiled roof. */
						this->VillageRoof(b, 0.26f, roof, wall);
						break;

					case 1:
						/* Garden on the roof. */
						if (b.height <= 1.25f && b.x1-b.x0 > 0.6f && b.y1-b.y0 > 0.6f) {
							this->VillageRoof(b, 0.24f, snow ? SNOW : Colour3D{0xA64E34}, wall);
							break;
						}
						this->RoofEdge(b, wall.Shaded(1.06f));
						if (!snow) this->shapes.Box(b.x0 + 0.1f, b.y0 + 0.1f, b.x1 - 0.1f, b.y1 - 0.1f, top, top + 0.02f, {0x78B052});
						break;

					default:
						this->RoofEdge(b, wall.Shaded(1.06f));
						this->shapes.Box(b.x0 + 0.15f, b.y0 + 0.15f, b.x0 + 0.35f, b.y0 + 0.4f, top, top + 0.09f, {0x9AA3A5});
						if (this->detailed) this->shapes.Round(b.x1 - 0.2f, b.y1 - 0.2f, top, top + 0.16f, 0.07f, 0.07f, 8, {0x8C6A4E});
						break;
				}
			} else {
				/* Houses with a garden. */
				b.x0 += 0.08f; b.y0 += 0.08f; b.x1 -= 0.08f; b.y1 -= 0.08f;
				if (HasBit(look, 9)) { b.x0 += 0.08f; b.x1 -= 0.06f; } else { b.y0 += 0.08f; b.y1 -= 0.06f; }
				if (b.x1-b.x0 < 0.18f || b.y1-b.y0 < 0.18f) {
					/* Preserve small outbuildings even when there is no room for trim. */
					this->shapes.Box(b.x0-0.15f,b.y0-0.15f,b.x1+0.15f,b.y1+0.15f,b.z,b.z+0.18f,wall,roof);
					continue;
				}
				float h = Clamp(b.height * 0.7f, 0.25f, 0.46f);
				b.height = h;
				this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, b.z + h, wall);
				this->VillageRoof(b, 0.2f + 0.06f * Random01(look), roof, wall);
				this->Windows(b, 0.2f);
				if (this->detailed) {
					float door = (b.x0+b.x1)*0.5f;
					this->shapes.Box(door-0.052f,b.y1,door+0.052f,b.y1+0.028f,b.z,b.z+0.17f,{0x24463C});
					this->shapes.Box(door-0.075f,b.y1,door+0.075f,b.y1+0.07f,b.z+0.17f,b.z+0.19f,{0xE2D6BA});
					this->shapes.Box(door-0.07f,b.y1,door+0.07f,b.y1+0.085f,b.z,b.z+0.024f,{0xB7A58B});
					if (HasBit(look, 11)) {
						this->shapes.material = Material3D::Plant;
						this->Broadleaf(0.12f, 0.88f, surface.At(0.12f, 0.88f), 0.45f, {0x5AA34A});
						this->shapes.material = Material3D::Building;
					}
				}
			}
		}
	}

	/** Buildings as the 2D graphics have them, for everything without a model of its own. */
	void BuildCaptured(Colour3D company, float mix = 0, float scale = 1)
	{
		this->shapes.material = Material3D::Building;
		for (const CapturedSprite &c : this->Capture()) {
			Body b = this->GetBody(c, company);
			float w = b.x1 - b.x0, d = b.y1 - b.y0;
			b.height *= scale;
			if (b.height < 0.05f || w < 0.03f || d < 0.03f) continue;
			if (std::min(w, d) < 0.15f && std::max(w, d) > 0.6f) {
				/* Fences and walls. */
				this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, b.z + std::min(b.height, 0.13f), {0xB9C0C2});
				continue;
			}
			Colour3D wall = b.colour.Mix(company, mix);
			/* Large walls in bright colours hurt the eyes. */
			if (IsTileType(tile, TileType::Industry)) wall = wall.Mix(Colour3D{0xCFC8BA}, 0.5f);
			if (b.height > 1.1f && w < 0.75f && d < 0.75f) {
				/* Chimneys and masts. */
				float mx = (b.x0 + b.x1) / 2, my = (b.y0 + b.y1) / 2, r = std::min(w, d) * 0.36f;
				this->shapes.Round(mx, my, b.z, b.z + b.height, r, r * 0.65f, this->detailed ? 10 : 5, wall);
				if (this->detailed) this->shapes.Round(mx, my, b.z + b.height * 0.86f, b.z + b.height * 0.93f, r * 0.76f, r * 0.74f, 10, {0xC0432F});
				continue;
			}
			float inset = std::min({0.05f, w / 6, d / 6});
			b.x0 += inset; b.y0 += inset; b.x1 -= inset; b.y1 -= inset;
			this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, b.z + b.height, wall, wall.Shaded(0.8f));
			if (b.height < 0.16f || w < 0.4f || d < 0.4f) continue;
			if (b.height < 0.65f) {
				/* Workshops have slanted roofs. */
				this->shapes.Gable(b.x0, b.y0, b.x1, b.y1, b.z + b.height, 0.13f, wall.Mix({0x6B767A}, 0.55f), wall);
			} else {
				this->Windows(b, 0.3f);
				this->shapes.Box(b.x0 + 0.1f, b.y0 + 0.1f, b.x0 + 0.3f, b.y0 + 0.3f, b.z + b.height, b.z + b.height + 0.12f, {0x8E989B});
			}
		}
		this->shapes.material = Material3D::Land;
	}

	static constexpr Colour3D WOOD{0xB98A58};
	static constexpr Colour3D METAL{0xB9C2C4};
	static constexpr Colour3D RUST{0xA4553A};
	static constexpr Colour3D BRICK{0xB5654A};
	static constexpr Colour3D CREAM{0xEFE7D3};

	/** Hall with a slanted roof, a gate and windows. */
	void Hall(float x0, float y0, float x1, float y1, float height, Colour3D wall, Colour3D roof)
	{
		float z = surface.Low();
		if (IsSnowAt(tile)) roof = SNOW;
		this->shapes.Box(x0, y0, x1, y1, z, z + height, wall);
		this->shapes.Gable(x0, y0, x1, y1, z + height, 0.45f * std::min(x1 - x0, y1 - y0), roof, wall);
		if (!this->detailed) return;
		float my = (y0 + y1) / 2, mx = (x0 + x1) / 2, door = std::min(0.26f, height * 0.75f);
		if (x1 - x0 >= y1 - y0) {
			this->shapes.Quad({x1 + 0.006f, my - 0.12f, z}, {x1 + 0.006f, my + 0.12f, z}, {x1 + 0.006f, my + 0.12f, z + door}, {x1 + 0.006f, my - 0.12f, z + door}, wall.Shaded(0.5f), {1, 0, 0});
		} else {
			this->shapes.Quad({mx - 0.12f, y1 + 0.006f, z}, {mx + 0.12f, y1 + 0.006f, z}, {mx + 0.12f, y1 + 0.006f, z + door}, {mx - 0.12f, y1 + 0.006f, z + door}, wall.Shaded(0.5f), {0, 1, 0});
		}
	}

	/** Factory hall; its roof looks like the teeth of a saw. */
	void SawtoothHall(float height, Colour3D wall, Colour3D roof)
	{
		float z = surface.Low();
		if (IsSnowAt(tile)) roof = SNOW;
		static constexpr float A = 0.03f, B = 0.97f;
		this->shapes.Box(A, A, B, B, z, z + height, wall);
		this->Windows({A, A, B, B, z, height, wall}, 0.3f);
		float top = z + height;
		for (int i = 0; i < 3; i++) {
			float a = A + i * (B - A) / 3, b = A + (i + 1) * (B - A) / 3;
			this->shapes.Flat({a, A, top}, {a, B, top}, {b, B, top + 0.17f}, {b, A, top + 0.17f}, roof);
			this->shapes.Quad({b, A, top}, {b, B, top}, {b, B, top + 0.17f}, {b, A, top + 0.17f}, GLASS, {1, 0, 0});
			Vec3 inside{(a + b) / 2, 0.5f, top};
			this->shapes.Triangle({a, A, top}, {b, A, top}, {b, A, top + 0.17f}, wall, inside);
			this->shapes.Triangle({a, B, top}, {b, B, top}, {b, B, top + 0.17f}, wall, inside);
		}
	}

	void Chimney(float px, float py, float height, float r, Colour3D colour)
	{
		float z = surface.Low();
		int sides = this->detailed ? 10 : 5;
		this->shapes.Round(px, py, z, z + height, r, r * 0.65f, sides, colour);
		if (this->detailed) this->shapes.Round(px, py, z + height * 0.86f, z + height * 0.94f, r * 0.76f, r * 0.74f, sides, {0xC0432F});
	}

	void Tank(float px, float py, float r, float height, Colour3D colour)
	{
		float z = surface.Low();
		int sides = this->detailed ? 14 : 7;
		this->shapes.Round(px, py, z, z + height, r, r, sides, colour);
		this->shapes.Round(px, py, z + height, z + height + r * 0.25f, r, r * 0.2f, sides, colour.Shaded(1.06f));
	}

	/** Heap of coal, ore and the like. */
	void Heap(float px, float py, float r, Colour3D colour)
	{
		float z = surface.Low();
		this->shapes.Round(px, py, z, z + r * 0.75f, r, r * 0.12f, this->detailed ? 8 : 5, colour, px * 9);
	}

	/** Trunks that wait for transport. */
	void Logs(float x0, float y0, int n, Colour3D colour)
	{
		float z = surface.Low();
		static constexpr float R = 0.045f;
		for (int row = 0; row < 2; row++) {
			for (int i = 0; i < n - row; i++) {
				float a = y0 + (i + row * 0.5f) * R * 2.1f, b = z + row * R * 1.9f;
				this->shapes.Box(x0, a, x0 + 0.5f, a + R * 2, b, b + R * 2, colour.Shaded(0.9f + 0.2f * Random01(seed, i, row)));
			}
		}
	}

	/** Tower with the wheel above the shaft of a mine. */
	void Headframe(Colour3D colour)
	{
		float z = surface.Low();
		static constexpr float H = 1.15f;
		this->shapes.Box(0.25f, 0.3f, 0.75f, 0.7f, z, z + 0.25f, CREAM, {0x7C878C});
		for (float px : {0.32f, 0.68f}) for (float py : {0.36f, 0.64f}) this->shapes.Box(px - 0.03f, py - 0.03f, px + 0.03f, py + 0.03f, z, z + H, colour);
		for (float h : {0.5f, 0.8f}) this->shapes.Box(0.3f, 0.34f, 0.7f, 0.66f, z + h, z + h + 0.04f, colour);
		this->shapes.Box(0.24f, 0.3f, 0.76f, 0.7f, z + H, z + H + 0.05f, colour);
		/* The wheel. */
		static constexpr int N = 10;
		for (int i = 0; i < N; i++) {
			float a = 6.2831853f * i / N, b = 6.2831853f * (i + 1) / N, r = 0.2f, m = z + H + 0.2f;
			this->shapes.Flat({0.5f + r * std::cos(a), 0.47f, m + r * std::sin(a)}, {0.5f + r * std::cos(b), 0.47f, m + r * std::sin(b)}, {0.5f + r * std::cos(b), 0.53f, m + r * std::sin(b)}, {0.5f + r * std::cos(a), 0.53f, m + r * std::sin(a)}, colour);
			for (float side : {0.47f, 0.53f}) {
				float q = r * 0.78f;
				this->shapes.Flat({0.5f + q * std::cos(a), side, m + q * std::sin(a)}, {0.5f + q * std::cos(b), side, m + q * std::sin(b)}, {0.5f + r * std::cos(b), side, m + r * std::sin(b)}, {0.5f + r * std::cos(a), side, m + r * std::sin(a)}, DARK);
			}
		}
		/* Its spokes. */
		this->shapes.Box(0.31f, 0.49f, 0.69f, 0.51f, z + H + 0.19f, z + H + 0.21f, DARK);
		this->shapes.Box(0.49f, 0.49f, 0.51f, 0.51f, z + H + 0.02f, z + H + 0.38f, DARK);
	}

	/** Pump that nods. */
	void Pumpjack()
	{
		float z = surface.Low();
		this->shapes.Box(0.15f, 0.4f, 0.85f, 0.6f, z, z + 0.05f, CONCRETE);
		for (float py : {0.43f, 0.55f}) this->shapes.Box(0.46f, py, 0.52f, py + 0.03f, z, z + 0.5f, RUST);
		this->shapes.Box(0.2f, 0.47f, 0.8f, 0.53f, z + 0.48f, z + 0.55f, {0xE0A030});
		this->shapes.Box(0.16f, 0.46f, 0.24f, 0.54f, z + 0.36f, z + 0.58f, {0xE0A030});
		this->shapes.Box(0.18f, 0.49f, 0.2f, 0.51f, z, z + 0.4f, DARK);
		this->shapes.Box(0.7f, 0.43f, 0.82f, 0.57f, z + 0.05f, z + 0.3f, DARK);
	}

	/** Rows of plants that all look the same. */
	void Plantation(int rows, float size, Colour3D leaves, Colour3D fruit)
	{
		this->shapes.material = Material3D::Plant;
		for (int i = 0; i < rows; i++) {
			for (int j = 0; j < rows; j++) {
				float px = (i + 0.5f) / rows, py = (j + 0.5f) / rows, z = surface.At(px, py);
				float s = size * (0.9f + 0.2f * Random01(seed, i, j));
				this->Broadleaf(px, py, z, s, leaves.Shaded(0.92f + 0.16f * Random01(seed, i, j + 9)));
				if (!this->detailed) continue;
				for (int k = 0; k < 3; k++) {
					float a = k * 2.1f + i + j, r = 0.24f * s;
					this->shapes.Box(px + r * std::cos(a) - 0.02f, py + r * std::sin(a) - 0.02f, px + r * std::cos(a) + 0.02f, py + r * std::sin(a) + 0.02f, z + 0.4f * s, z + 0.4f * s + 0.04f, fruit);
				}
			}
		}
	}

	/** Where trees grow for their wood: dense, with some trunks that were cut. */
	void LoggingForest(bool sweets, bool cut)
	{
		static constexpr std::array<Colour3D, 4> candy{0xF5A3C0, 0xF7C6DA, 0xF08FB4, 0xFBE0EA};
		uint stage = IsIndustryCompleted(tile) ? 3 : GetIndustryConstructionStage(tile);
		/* The edges of the forest are where the work is done. */
		const Industry *ind = Industry::GetByTile(tile);
		auto inside = [&](int dx, int dy) {
			TileIndex t = TileXY(Clamp<int>(x + dx, 0, Map::MaxX()), Clamp<int>(y + dy, 0, Map::MaxY()));
			return ind->TileBelongsToIndustry(t);
		};
		bool work = !sweets && (cut || (!inside(1, 0) && (y % 3) == 0));
		if (cut) stage = 0;
		this->shapes.material = Material3D::Plant;
		int n = this->detailed ? 4 : 3;
		for (int i = 0; i < n; i++) {
			for (int j = 0; j < n; j++) {
				float px = (i + 0.5f + 0.7f * (Random01(seed, i, j) - 0.5f)) / n, py = (j + 0.5f + 0.7f * (Random01(seed, i, j + 5) - 0.5f)) / n;
				if (work && px > 0.4f) continue;
				float z = surface.At(px, py), size = (0.85f + 0.45f * Random01(seed, i, j + 10)) * (0.4f + 0.2f * stage);
				float tint = 0.86f + 0.26f * Random01(seed, i, j + 15);
				if (sweets) {
					this->shapes.Round(px, py, z, z + 0.4f * size, 0.02f, 0.02f, 4, {0xFFFFFF});
					this->shapes.Round(px, py, z + 0.3f * size, z + 0.55f * size, 0.08f * size, 0.2f * size, 6, candy[(i + j) % 4].Shaded(tint));
					this->shapes.Round(px, py, z + 0.55f * size, z + 0.8f * size, 0.2f * size, 0.05f * size, 6, candy[(i + j) % 4].Shaded(tint * 1.05f));
				} else if (Hash(seed, i, j) % 5 == 0) {
					this->Broadleaf(px, py, z, size, Colour3D{0x4C8F45}.Shaded(tint));
				} else {
					Colour3D c = Colour3D{0x35784A}.Shaded(tint);
					if (IsSnowAt(tile)) c = c.Mix(SNOW, 0.35f);
					this->Conifer(px, py, z, size * 1.15f, c);
				}
			}
		}
		this->shapes.material = Material3D::Building;
		if (!work) return;
		this->Logs(0.45f, 0.1f, 4, {0x9A6B43});
		if (!this->detailed) return;
		for (int i = 0; i < 3; i++) {
			float px = 0.5f + 0.4f * Random01(seed, i, 20), py = 0.62f + 0.3f * Random01(seed, i, 21);
			this->shapes.Round(px, py, surface.At(px, py), surface.At(px, py) + 0.07f, 0.05f, 0.045f, 6, {0xC79A66});
		}
	}

	/** Bank with columns. */
	void Bank()
	{
		float z = surface.Low();
		static constexpr Colour3D WALL{0xE9E2CF};
		this->shapes.Box(0, 0, 1, 1, z, z + 0.08f, {0xD5CDB8});
		this->shapes.Box(0.1f, 0.1f, 0.9f, 0.9f, z + 0.08f, z + 0.72f, WALL);
		for (int i = 0; i < 5; i++) {
			float a = 0.08f + i * 0.21f;
			this->shapes.Round(a, 0.95f, z + 0.08f, z + 0.68f, 0.035f, 0.03f, 8, WALL);
			this->shapes.Round(0.95f, a, z + 0.08f, z + 0.68f, 0.035f, 0.03f, 8, WALL);
		}
		this->shapes.Box(0, 0, 1, 1, z + 0.68f, z + 0.78f, WALL.Shaded(1.04f));
		this->shapes.Gable(0.04f, 0.04f, 0.96f, 0.96f, z + 0.78f, 0.2f, {0x6F9A86}, WALL);
	}

	/** Crates, barrels and vehicles in the yard. */
	void Yard(Colour3D goods)
	{
		if (!this->detailed) return;
		float z = surface.Low();
		for (int i = 0; i < 5; i++) {
			float px = 0.15f + 0.65f * Random01(seed, i, 30), py = 0.15f + 0.65f * Random01(seed, i, 31), h = 0.08f + 0.07f * Random01(seed, i, 32);
			this->shapes.Box(px, py, px + 0.13f, py + 0.13f, z, z + h, goods.Shaded(0.85f + 0.3f * Random01(seed, i, 33)));
		}
	}

	/** Open mine: steps down to a dark floor, with heaps on the sides. */
	void OpenPit(Colour3D rock, Colour3D ore)
	{
		const Industry *ind = Industry::GetByTile(tile);
		uint px = x - TileX(ind->location.tile), py = y - TileY(ind->location.tile);
		bool edge = px == 0 || py == 0 || px + 1 >= ind->location.w || py + 1 >= ind->location.h;
		if (px == 0 && py == 0) {
			this->Headframe(RUST);
		} else if (px == 0 && py + 1 >= ind->location.h) {
			this->Hall(0.1f, 0.15f, 0.9f, 0.85f, 0.35f, METAL, RUST);
		} else if (edge) {
			for (int i = 0; i < 3; i++) this->Heap(0.22f + 0.28f * i, 0.3f + 0.4f * Random01(seed, i), 0.16f + 0.12f * Random01(seed, i, 1), (Hash(seed, i) % 2 == 0 ? rock : ore).Shaded(0.9f + 0.2f * Random01(seed, i, 2)));
		} else {
			this->Patch(0, 0, 1, 1, 0.005f, rock.Shaded(0.55f), surface);
			this->Patch(0.15f, 0.15f, 0.85f, 0.85f, 0.01f, rock.Shaded(0.4f), surface);
			if (Hash(seed) % 2 == 0) {
				/* Digger. */
				float z = surface.Low();
				this->shapes.Box(0.35f, 0.4f, 0.65f, 0.6f, z + 0.05f, z + 0.22f, {0xE8B62C});
				this->shapes.Box(0.33f, 0.36f, 0.67f, 0.64f, z, z + 0.06f, DARK);
				this->shapes.Box(0.62f, 0.47f, 0.9f, 0.53f, z + 0.2f, z + 0.25f, {0xE8B62C});
			} else {
				this->Heap(0.5f, 0.5f, 0.2f, ore);
			}
		}
	}

	/** What the industry has on this tile. */
	void IndustryModel(IndustryGfx gfx)
	{
		static constexpr Colour3D COAL{0x33373A};
		float z = surface.Low();
		switch (gfx) {
			/* Coal mine. */
			case 0: case 1: this->Headframe(RUST); break;
			case 2: this->Hall(0.1f, 0.15f, 0.9f, 0.85f, 0.4f, BRICK, {0x5C6B78}); break;
			case 3: this->SawtoothHall(0.35f, BRICK, {0x5C6B78}); break;
			case 4: case 5: case 6:
				this->Heap(0.35f, 0.4f, 0.3f, COAL);
				this->Heap(0.7f, 0.65f, 0.24f, COAL.Shaded(1.2f));
				break;

			/* Power station. */
			case 7: {
				/* Cooling tower. */
				int sides = this->detailed ? 16 : 8;
				this->shapes.Round(0.5f, 0.5f, z, z + 0.75f, 0.45f, 0.29f, sides, {0xDDDAD0});
				this->shapes.Round(0.5f, 0.5f, z + 0.75f, z + 1.15f, 0.29f, 0.33f, sides, {0xDDDAD0});
				this->shapes.Round(0.5f, 0.5f, z + 1.15f, z + 1.152f, 0.28f, 0.28f, sides, {0x6B7478});
				break;
			}
			case 8:
				this->Chimney(0.5f, 0.35f, 1.9f, 0.14f, {0xD8CFC0});
				this->shapes.Box(0.1f, 0.6f, 0.9f, 0.95f, z, z + 0.4f, BRICK);
				break;
			case 9: this->SawtoothHall(0.55f, BRICK, {0x5C6B78}); break;
			case 10:
				/* Transformers. */
				for (float a : {0.25f, 0.7f}) {
					this->shapes.Box(a - 0.12f, 0.3f, a + 0.12f, 0.7f, z, z + 0.25f, {0x7C9A8A});
					for (float b : {0.38f, 0.5f, 0.62f}) this->shapes.Round(a, b, z + 0.25f, z + 0.42f, 0.025f, 0.02f, 5, {0xC0432F});
				}
				break;

			/* Sawmill and lumber mill. */
			case 11: case 12: case 125: case 126: this->Hall(0.05f, 0.12f, 0.95f, 0.88f, 0.35f, WOOD, {0x8F4034}); break;
			case 13: case 14: case 127:
				this->Logs(0.1f, 0.1f, 4, {0x9A6B43});
				this->Logs(0.35f, 0.58f, 3, {0xC79A66});
				break;
			case 15: case 128:
				for (float a : {0.12f, 0.55f}) for (float b : {0.15f, 0.55f}) this->shapes.Box(a, b, a + 0.33f, b + 0.28f, z, z + 0.12f + 0.12f * Random01(seed, a * 9, b * 9), {0xDDB57C});
				break;

			case 16: case 17: this->LoggingForest(false, gfx == 17); break;
			case 129: case 130: this->LoggingForest(true, gfx == 130); break;

			/* Oil refinery. */
			case 18: this->Tank(0.5f, 0.5f, 0.4f, 0.42f, {0xF1F1EC}); break;
			case 19:
				for (float a : {0.25f, 0.5f, 0.75f}) this->shapes.Round(a, 0.4f, z, z + 0.7f + a * 0.6f, 0.08f, 0.08f, 8, METAL);
				this->shapes.Box(0.1f, 0.62f, 0.9f, 0.68f, z + 0.2f, z + 0.26f, {0xD9A441});
				this->shapes.Box(0.1f, 0.74f, 0.9f, 0.8f, z + 0.12f, z + 0.18f, {0x5A8FB0});
				break;
			case 20:
				for (float a : {0.27f, 0.73f}) for (float b : {0.27f, 0.73f}) this->Tank(a, b, 0.18f, 0.3f, {0xDCE1E1});
				break;
			case 21:
				this->Chimney(0.5f, 0.5f, 1.5f, 0.08f, METAL);
				this->shapes.Box(0.2f, 0.2f, 0.4f, 0.8f, z, z + 0.3f, {0xE9D9B0});
				break;
			case 22: this->Hall(0.1f, 0.15f, 0.9f, 0.85f, 0.35f, CREAM, {0x5C6B78}); break;
			case 23:
				for (float a : {0.2f, 0.4f, 0.6f, 0.8f}) this->shapes.Box(0.05f, a - 0.03f, 0.95f, a + 0.03f, z + 0.1f, z + 0.16f, a < 0.5f ? Colour3D{0xD9A441} : METAL);
				break;

			case 29: case 30: case 31: case 32: this->Pumpjack(); break;

			/* Farms. */
			case 33:
				this->Hall(0.15f, 0.2f, 0.85f, 0.75f, 0.32f, CREAM, {0xBC4A32});
				break;
			case 34: this->Hall(0.08f, 0.15f, 0.92f, 0.85f, 0.38f, {0xB5402F}, {0x6E4B3E}); break;
			case 35:
				for (float a : {0.28f, 0.68f}) {
					this->shapes.Round(a, 0.5f, z, z + 0.8f, 0.17f, 0.17f, this->detailed ? 12 : 6, {0xDCE1E1});
					this->shapes.Round(a, 0.5f, z + 0.8f, z + 0.92f, 0.17f, 0.03f, this->detailed ? 12 : 6, RUST);
				}
				break;
			case 36: this->Hall(0.2f, 0.1f, 0.8f, 0.9f, 0.25f, WOOD, {0x8F4034}); break;
			case 37: case 38:
				/* Bales of straw. */
				for (int i = 0; i < 6; i++) {
					float px = 0.2f + 0.3f * (i % 3), py = 0.3f + 0.4f * (i / 3);
					this->shapes.Round(px, py, z, z + 0.13f, 0.09f, 0.09f, 8, {0xE2C35B});
				}
				break;

			/* Factories; also those of the tropics and of toyland. */
			case 39: case 42: case 121: case 124: this->SawtoothHall(0.42f, BRICK, {0x5C6B78}); break;
			case 40: case 122:
				this->SawtoothHall(0.42f, CREAM, {0x5C6B78});
				break;
			case 41: case 123:
				this->Hall(0.05f, 0.4f, 0.95f, 0.95f, 0.36f, BRICK, {0x5C6B78});
				this->Chimney(0.3f, 0.2f, 1.35f, 0.1f, BRICK);
				this->Tank(0.72f, 0.2f, 0.14f, 0.32f, METAL);
				break;

			/* Printing works. */
			case 43: case 46: this->SawtoothHall(0.45f, {0xD9DFE0}, {0x3F6E8F}); break;
			case 44: this->Hall(0.05f, 0.1f, 0.95f, 0.9f, 0.45f, {0xD9DFE0}, {0x3F6E8F}); break;
			case 45:
				/* Rolls of paper. */
				for (float a : {0.2f, 0.5f, 0.8f}) for (float b : {0.3f, 0.7f}) this->shapes.Round(a, b, z, z + 0.18f, 0.1f, 0.1f, 10, {0xF6F4EC});
				break;

			case 47: case 48: this->Headframe({0xB87440}); break;
			case 49:
				this->Chimney(0.5f, 0.4f, 1.4f, 0.11f, {0xC98B5A});
				this->shapes.Box(0.15f, 0.6f, 0.85f, 0.92f, z, z + 0.3f, CREAM, RUST);
				break;
			case 50: this->Hall(0.08f, 0.15f, 0.92f, 0.85f, 0.35f, {0xC98B5A}, {0x6E7F72}); break;
			case 51:
				this->Heap(0.35f, 0.4f, 0.28f, {0xB9703E});
				this->Heap(0.72f, 0.66f, 0.2f, {0x6F9A7F});
				break;

			/* Steel mill. */
			case 52: case 53:
				/* Blast furnace. */
				this->shapes.Round(0.5f, 0.5f, z, z + 0.5f, 0.24f, 0.32f, 10, {0x6B5A52});
				this->shapes.Round(0.5f, 0.5f, z + 0.5f, z + 1.3f, 0.32f, 0.16f, 10, {0x7C6A60});
				this->shapes.Box(0.46f, 0.7f, 0.54f, 0.95f, z, z + 0.9f, RUST);
				break;
			case 54: case 55:
				this->SawtoothHall(0.45f, {0x8FA0A8}, {0x4F5F69});
				break;
			case 56: this->Hall(0.02f, 0.12f, 0.98f, 0.88f, 0.42f, {0x8FA0A8}, {0x4F5F69}); break;
			case 57:
				/* Coils and beams of steel. */
				for (float b : {0.15f, 0.3f, 0.45f}) this->shapes.Box(0.1f, b, 0.9f, b + 0.08f, z, z + 0.1f, {0x9FB0B8});
				for (float a : {0.25f, 0.55f, 0.82f}) this->shapes.Round(a, 0.75f, z, z + 0.16f, 0.11f, 0.11f, 10, {0x7F95A0});
				break;

			case 58: case 59: case 89: case 90: this->Bank(); break;

			/* Food processing plant. */
			case 60: this->SawtoothHall(0.38f, {0xF3EBDD}, {0x5E9A72}); break;
			case 61: this->Hall(0.05f, 0.1f, 0.95f, 0.9f, 0.4f, {0xF3EBDD}, {0x5E9A72}); break;
			case 62:
				for (float a : {0.25f, 0.72f}) for (float b : {0.28f, 0.72f}) this->Tank(a, b, 0.17f, 0.65f, METAL);
				break;
			case 63: this->Yard({0xD98E4A}); break;

			/* Paper mill. */
			case 64: case 65: case 69: this->SawtoothHall(0.42f, {0xD8D2C0}, {0x6B7A66}); break;
			case 66: this->Logs(0.15f, 0.1f, 4, {0x9A6B43}); this->Logs(0.3f, 0.58f, 3, {0x9A6B43}); break;
			case 67: this->Tank(0.5f, 0.5f, 0.32f, 0.5f, METAL); break;
			case 68: this->Chimney(0.5f, 0.45f, 1.5f, 0.12f, {0xD8CFC0}); break;
			case 70: case 71:
				for (float a : {0.2f, 0.5f, 0.8f}) for (float b : {0.3f, 0.7f}) this->shapes.Round(a, b, z, z + 0.18f, 0.1f, 0.1f, 10, {0xF6F4EC});
				break;

			case 118: case 119:
				/* Water supply. */
				this->shapes.Round(0.5f, 0.5f, z, z + 0.12f, 0.45f, 0.45f, 16, CONCRETE);
				this->shapes.Round(0.5f, 0.5f, z + 0.12f, z + 0.125f, 0.38f, 0.38f, 16, WATER);
				if (gfx == 119) this->shapes.Box(0.46f, 0.05f, 0.54f, 0.95f, z + 0.16f, z + 0.2f, METAL);
				break;
			case 120:
				/* Water tower. */
				for (float a : {0.3f, 0.7f}) for (float b : {0.3f, 0.7f}) this->shapes.Box(a - 0.03f, b - 0.03f, a + 0.03f, b + 0.03f, z, z + 0.8f, METAL);
				this->shapes.Round(0.5f, 0.5f, z + 0.8f, z + 1.25f, 0.35f, 0.35f, 12, {0x5A9FC0});
				this->shapes.Round(0.5f, 0.5f, z + 1.25f, z + 1.42f, 0.38f, 0.02f, 12, {0xE4E8E7});
				break;

			case 116: this->Plantation(3, 0.6f, {0x4F9A3E}, {0xE8762C}); break;
			case 117: this->Plantation(3, 0.85f, {0x3B7F48}, {0xE9E2CF}); break;

			case 135: case 136:
				/* Batteries that grow. */
				for (float a : {0.25f, 0.75f}) for (float b : {0.25f, 0.75f}) {
					this->shapes.Round(a, b, z, z + 0.3f, 0.12f, 0.12f, 10, {0x2F7DC4});
					this->shapes.Round(a, b, z + 0.3f, z + 0.42f, 0.12f, 0.12f, 10, {0xE8B62C});
					this->shapes.Round(a, b, z + 0.42f, z + 0.47f, 0.04f, 0.04f, 6, METAL);
				}
				break;
			case 137:
				this->shapes.Round(0.5f, 0.5f, z, z + 0.4f, 0.25f, 0.25f, 12, {0xC0302F});
				this->shapes.Round(0.5f, 0.5f, z + 0.4f, z + 0.6f, 0.25f, 0.08f, 12, {0xC0302F});
				this->shapes.Round(0.5f, 0.5f, z + 0.6f, z + 0.72f, 0.09f, 0.09f, 8, {0xF1EEE4});
				break;

			case 148: case 149: case 150: case 151: case 152: case 153: case 154: case 155: {
				static constexpr std::array<Colour3D, 3> plastic{0xE8453A, 0x3E9BE0, 0xF2C530};
				Colour3D c = plastic[(gfx - 148) / 3 % 3];
				this->shapes.Round(0.5f, 0.5f, z, z + 0.15f, 0.42f, 0.42f, 14, {0xF1EEE4});
				this->shapes.Round(0.5f, 0.5f, z + 0.15f, z + 0.8f, 0.1f, 0.05f, 8, c);
				this->shapes.Round(0.5f, 0.5f, z + 0.8f, z + 0.95f, 0.26f, 0.04f, 10, c.Shaded(1.1f));
				break;
			}

			default:
				if (gfx >= 72 && gfx <= 88) {
					this->OpenPit({0xB08D5B}, {0xE8B93A});
				} else if (gfx >= 91 && gfx <= 99) {
					this->OpenPit({0x9A8468}, {0xBFE6F0});
				} else if (gfx >= 100 && gfx <= 115) {
					this->OpenPit({0xA0694B}, {0x8E4A34});
				} else if (gfx >= 164 && gfx <= 166) {
					this->Heap(0.4f, 0.45f, 0.36f, {0xC98B3C});
					this->Heap(0.75f, 0.72f, 0.2f, {0xE0A860});
				} else if (gfx >= 167 && gfx <= 174) {
					if (gfx % 2 == 1) this->Heap(0.5f, 0.5f, 0.4f, {0xF8F6F2}); else this->Hall(0.1f, 0.15f, 0.9f, 0.85f, 0.35f, {0xF7C6DA}, {0xD85A8A});
				} else {
					/* The other industries of toyland: halls in bright colours. */
					static constexpr std::array<Colour3D, 4> walls{0xF7D9A0, 0xF5B7CC, 0xBFE3E8, 0xD9CCF0};
					static constexpr std::array<Colour3D, 4> roofs{0xE8453A, 0x3E9BE0, 0x58B368, 0xF0A030};
					uint32_t h = Hash(gfx);
					if (gfx % 2 == 0) this->SawtoothHall(0.42f, walls[h % 4], roofs[h / 8 % 4]); else this->Hall(0.05f, 0.1f, 0.95f, 0.9f, 0.42f, walls[h % 4], roofs[h / 8 % 4]);
				}
				break;
		}
	}

	void BuildIndustry()
	{
		const Industry *i = Industry::GetByTile(tile);
		if (IsTileOnWater(tile)) {
			this->Sea(surface.Low());
			this->shapes.material = Material3D::Building;
			for (float px : {0.1f, 0.9f}) for (float py : {0.1f, 0.9f}) this->shapes.Box(px - 0.03f, py - 0.03f, px + 0.03f, py + 0.03f, surface.Low(), surface.Low() + 0.3f, {0xD9A441});
			this->BuildRig();
			return;
		}

		IndustryGfx gfx = GetIndustryGfx(tile);
		bool plants = gfx == 16 || gfx == 17 || gfx == 129 || gfx == 130 || gfx == 116 || gfx == 117;
		if (plants) {
			this->Ground(IsSnowAt(tile) ? SNOW.Shaded(0.94f) : gfx <= 17 ? Colour3D{0x47602F} : GrassColour(x, y).Shaded(0.88f));
		} else {
			this->Ground(Colour3D{0xB7AE9C}.Mix(GrassColour(x, y), 0.2f).Shaded(0.96f + 0.06f * Random01(x, y)));
		}
		if (gfx >= NEW_INDUSTRYTILEOFFSET) {
			/* From an add-on; its graphics tell the size and colour. */
			this->BuildCaptured(FromPalette(GetIndustrySpec(i->type)->map_colour), 0.12f);
			return;
		}

		this->shapes.material = Material3D::Building;
		if (IsIndustryCompleted(tile) || plants) {
			this->IndustryModel(gfx);
		} else {
			/* Under construction. */
			float z = surface.Low(), h = 0.12f + 0.12f * GetIndustryConstructionStage(tile);
			this->shapes.Box(0.12f, 0.12f, 0.88f, 0.88f, z, z + h, {0xB99B72}, {0x8C7350});
			if (this->detailed) for (float px : {0.1f, 0.9f}) for (float py : {0.1f, 0.9f}) this->shapes.Box(px - 0.012f, py - 0.012f, px + 0.012f, py + 0.012f, z, z + h + 0.2f, {0xD9A441});
		}
		this->shapes.material = Material3D::Land;
	}

	/** Part of an oil rig: a deck on legs, with something else on it on each tile. */
	void BuildRig()
	{
		float z = surface.Low();
		this->shapes.material = Material3D::Building;
		for (float px : {0.1f, 0.9f}) for (float py : {0.1f, 0.9f}) this->shapes.Box(px - 0.035f, py - 0.035f, px + 0.035f, py + 0.035f, z, z + 0.42f, {0xD9A441});
		z += 0.42f;
		this->shapes.Box(0, 0, 1, 1, z, z + 0.08f, {0xE0B04A}, {0x8E989B});
		z += 0.08f;
		if ((x + y) % 2 == 0) {
			/* Derrick. */
			this->shapes.Round(0.5f, 0.5f, z, z + 1.5f, 0.3f, 0.06f, 4, {0xC0432F}, 0.7853982f);
			this->shapes.Box(0.42f, 0.42f, 0.58f, 0.58f, z + 1.5f, z + 1.58f, {0xF1EEE4});
		} else if (x % 2 == 0) {
			/* Where the workers live. */
			this->shapes.Box(0.12f, 0.15f, 0.88f, 0.6f, z, z + 0.5f, {0xF1EEE4}, {0xC9C4B6});
			this->Windows({0.12f, 0.15f, 0.88f, 0.6f, z, 0.5f, {0xF1EEE4}}, 0.24f);
			this->shapes.Box(0.55f, 0.65f, 0.95f, 0.95f, z, z + 0.06f, {0x4F7F52});
		} else {
			this->shapes.Round(0.3f, 0.3f, z, z + 0.36f, 0.17f, 0.17f, 8, {0xDCE1E1});
			this->shapes.Round(0.7f, 0.65f, z, z + 0.36f, 0.17f, 0.17f, 8, {0xDCE1E1});
			this->shapes.Box(0.7f, 0.1f, 0.78f, 0.18f, z, z + 0.95f, {0x9AA3A5});
		}
		this->shapes.material = Material3D::Land;
	}

	void BuildObject()
	{
		if (IsTileOnWater(tile)) {
			this->Sea(surface.Low());
		} else {
			this->Ground(IsObjectType(tile, OBJECT_OWNED_LAND) ? GrassColour(x, y).Mix(OwnerColour(GetTileOwner(tile)), 0.35f) : GrassColour(x, y));
		}
		this->BuildCaptured(OwnerColour(GetTileOwner(tile)));
	}

	/* -- Stations -- */

	void BuildRailStation()
	{
		Axis axis = GetRailStationAxis(tile);
		Colour3D company = OwnerColour(GetTileOwner(tile));
		this->Ground(BALLAST.Mix(GrassColour(x, y), IsRailWaypoint(tile) ? 0.6f : 0.0f));
		this->BuildTrack(GetRailStationTrack(tile), GetRailType(tile));
		float z = surface.Low();
		this->shapes.material = Material3D::Building;
		/* Give the coordinates along and across the track. */
		auto box = [&](float a0, float c0, float a1, float c1, float z0, float z1, Colour3D side, Colour3D top) {
			if (axis == Axis::X) this->shapes.Box(a0, c0, a1, c1, z + z0, z + z1, side, top); else this->shapes.Box(c0, a0, c1, a1, z + z0, z + z1, side, top);
		};
		if (IsRailWaypoint(tile)) {
			box(0.3f, 0.02f, 0.7f, 0.2f, 0, 0.32f, {0xF1EEE4}, company);
			this->shapes.material = Material3D::Land;
			return;
		}
		this->shapes.material = Material3D::Masonry;
		for (float c : {0.f,0.8f}) {
			box(0,c,1,c+0.2f,0,0.077f,{0x885B46},CONCRETE);
			box(0,c,1,c+0.2f,0.077f,0.09f,{0xBBB19F},{0xDCD8CC});
		}
		this->shapes.material = Material3D::Track;
		if (this->detailed) {
			for (int i = 1; i < 8; ++i) {
				float a = i*0.125f;
				for (float c : {0.f,0.825f}) box(a,c,a+0.008f,c+0.175f,0.09f,0.099f,CONCRETE,{0xB9B2A6});
			}
			box(0, 0.175f, 1, 0.2f, 0.09f, 0.10f, {0xF5E9A8}, {0xF5E9A8});
			box(0, 0.8f, 1, 0.825f, 0.09f, 0.10f, {0xF5E9A8}, {0xF5E9A8});
		}
		this->shapes.material = Material3D::Building;
		StationGfx gfx = GetStationGfx(tile) & ~1;
		/* Keep the middle 0.42 tiles clear for passing trains and wires.
		 * Reflect the same roof section onto the opposite platform. */
		auto point = [&](float a,float c,float h) {
			return axis == Axis::X ? Vec3{a,c,z+h} : Vec3{c,a,z+h};
		};
		if (this->detailed) {
			/* Keep people behind the coping and out of the ticket office. */
			bool along = axis == Axis::X;
			if (gfx == 2 && !IsBridgeAbove(tile)) {
				this->AddActivity(Activity3D::Kind::Chimney,point(0.712f,0.083f,0.61f),along,829);
			}
			this->AddActivity(Activity3D::Kind::Platform,point(0.5f,0.844f,0.1f),along,820);
			if (gfx != 2) {
				this->AddActivity(Activity3D::Kind::Waiting,point(0.39f,0.151f,0.1f),along,822);
				this->AddActivity(Activity3D::Kind::Waiting,point(0.67f,0.151f,0.1f),along,823);
			}
		}
		auto canopy = [&](float start,float end,bool far) {
			auto &m = this->shapes;
			Colour3D iron{0x234B46}, cream{0xF5DFB2}, slate{0x415B5C};
			auto cross = [&](float c) { return far ? 1-c : c; };
			auto p = [&](float a,float c,float h) { return point(a,cross(c),h); };
			auto trim = [&](float a,float b,float c,float d,float h,float top,Colour3D colour) {
				box(a,cross(far ? d : c),b,cross(far ? c : d),h,top,colour,colour);
			};
			Vec3 along = point(1,0,0)-point(0,0,0);
			for (float a : {start+0.07f,end-0.07f}) {
				trim(a-0.014f,a+0.014f,0.07f,0.098f,0.09f,0.46f,iron);
				if (!this->detailed) continue;
				trim(a-0.024f,a+0.024f,0.06f,0.108f,0.09f,0.165f,iron);
				trim(a-0.023f,a+0.023f,0.061f,0.107f,0.36f,0.381f,cream);
				this->Girder(p(a,0.086f,0.335f),p(a,0.25f,0.446f),along,0.009f,0.009f,iron);
				trim(a-0.014f,a+0.014f,0.012f,0.277f,0.436f,0.457f,iron);
			}
			auto height = [](float c) { return 0.526f-std::abs(c-0.15f)*0.46f; };
			auto panel = [&](float c,float d,Colour3D colour) {
				m.Flat(p(start,c,height(c)),p(end,c,height(c)),p(end,d,height(d)),p(start,d,height(d)),colour);
			};
			panel(0.01f,0.15f,slate);
			panel(0.15f,0.205f,{0x93ADB0});
			panel(0.205f,0.29f,slate);
			trim(start,end,0.14f,0.16f,0.518f,0.54f,iron);
			for (float c : {0.016f,0.281f}) trim(start,end,c-0.008f,c+0.008f,0.429f,0.47f,cream);
			if (!this->detailed) return;
			float centre = (start+end)*0.5f;
			trim(centre-0.01f,centre+0.01f,0.14f,0.16f,0.413f,0.524f,iron);
			m.material = Material3D::Lantern;
			trim(centre-0.061f,centre+0.061f,0.126f,0.174f,0.386f,0.418f,{0xFFDA91});
			m.material = Material3D::Building;
			this->AddActivity(Activity3D::Kind::Lamp,p(centre,0.15f,0.399f),false,912);
			int bays = std::max(2,int(std::round((end-start)*8)));
			for (int k = 0; k < bays; ++k) {
				float a = start+(end-start)*k/bays;
				for (float c : {0.01f,0.29f}) this->Girder(p(a+0.005f,c,0.468f),p(a+0.005f,0.15f,0.531f),along,0.005f,0.005f,iron);
				trim(a,a+0.063f,0.276f,0.29f,0.41f,0.431f,cream);
			}
			trim(start,end,0.274f,0.29f,0.443f,0.456f,iron);
		};
		if (gfx >= 4) {
			canopy(0,1,false);
			canopy(0,1,true);
		} else if (gfx == 2) {
			canopy(0,1,true);
			Colour3D brick{0xB96545}, fascia{0xF5E9CD}, roof{0x39554F};
			box(0.12f,0.015f,0.88f,0.17f,0.09f,0.40f,brick,brick);
			box(0.10f,0,0.90f,0.19f,0.375f,0.41f,fascia,fascia);
			if (axis == Axis::X) this->shapes.Gable(0.1f,0,0.9f,0.2f,z+0.41f,0.105f,roof,brick);
			else this->shapes.Gable(0,0.1f,0.2f,0.9f,z+0.41f,0.105f,roof,brick);
			if (this->detailed) {
				box(0.08f,0.086f,0.92f,0.114f,0.505f,0.527f,roof,roof);
				this->AddActivity(Activity3D::Kind::Lamp,point(0.5f,0.236f,0.313f),false,913);
				box(0.36f,0.16f,0.64f,0.28f,0.346f,0.369f,fascia,roof);
				for (float a : {0.38f,0.62f}) box(a-0.009f,0.244f,a+0.009f,0.262f,0.09f,0.346f,roof,roof);
				box(0.43f,0.003f,0.57f,0.185f,0.09f,0.31f,roof,roof);
				box(0.414f,0,0.586f,0.195f,0.31f,0.354f,company,company);
				for (float a : {0.26f,0.74f}) {
					box(a-0.084f,0.004f,a+0.084f,0.182f,0.155f,0.313f,fascia,fascia);
					this->shapes.material = Material3D::Lantern;
					box(a-0.07f,-0.005f,a+0.07f,0.19f,0.17f,0.298f,{0x2F4857},DARK);
					this->shapes.material = Material3D::Building;
					box(a-0.007f,-0.013f,a+0.007f,0.198f,0.17f,0.298f,fascia,fascia);
				}
				box(0.42f,0.035f,0.58f,0.176f,0.423f,0.56f,brick,fascia);
				if (axis == Axis::X) this->shapes.Gable(0.42f,0.018f,0.58f,0.19f,z+0.56f,0.065f,roof,fascia);
				else this->shapes.Gable(0.018f,0.42f,0.19f,0.58f,z+0.56f,0.065f,roof,fascia);
				box(0.454f,0.016f,0.546f,0.19f,0.458f,0.55f,fascia,fascia);
				box(0.494f,0.008f,0.506f,0.018f,0.50f,0.54f,DARK,DARK);
				box(0.47f,0.008f,0.506f,0.018f,0.496f,0.508f,DARK,DARK);
				for (float u : {0.26f,0.74f}) {
					box(u-0.07f,-0.014f,u+0.07f,0.199f,0.243f,0.254f,fascia,fascia);
					box(u-0.092f,-0.018f,u+0.092f,0.202f,0.148f,0.161f,fascia,fascia);
				}
				box(0.452f,-0.007f,0.548f,0.184f,0.198f,0.284f,GLASS,GLASS);
				box(0.494f,-0.018f,0.506f,0.193f,0.094f,0.303f,fascia,fascia);
				box(0.494f,0.19f,0.506f,0.202f,0.50f,0.54f,DARK,DARK);
				box(0.5f,0.19f,0.531f,0.202f,0.496f,0.508f,DARK,DARK);
				box(0.68f,0.05f,0.746f,0.116f,0.45f,0.595f,brick,DARK);
				box(0.67f,0.04f,0.756f,0.126f,0.585f,0.609f,fascia,DARK);
			}
		} else {
			auto connects = [&](int direction) {
				TileIndex t = TileAddWrap(tile,axis == Axis::X ? direction : 0,axis == Axis::Y ? direction : 0);
				return t != INVALID_TILE && IsCompatibleTrainStationTile(t,tile);
			};
			bool before = connects(-1), after = connects(1);
			if (before || after) canopy(before ? 0 : 0.46f,after ? 1 : 0.54f,true);
			if (this->detailed) {
				for (float a : {0.27f,0.73f}) {
					for (float c : {0.04f,0.068f,0.096f}) box(a-0.115f,c,a+0.115f,c+0.021f,0.14f,0.155f,{0x765034},{0xBB8755});
					for (float h : {0.166f,0.199f}) box(a-0.115f,0.033f,a+0.115f,0.047f,h,h+0.023f,{0x905330},{0xB67447});
					for (float u : {a-0.084f,a+0.084f}) {
						box(u-0.009f,0.036f,u+0.009f,0.10f,0.09f,0.14f,DARK,DARK);
						box(u-0.009f,0.024f,u+0.009f,0.036f,0.14f,0.22f,DARK,DARK);
					}
				}
				Vec3 light = point(0.5f,0.081f,0.09f);
				this->Lantern(light.x,light.y,light.z);
				if (!before || !after) {
					float a = before ? 0.79f : 0.21f;
					for (float u : {a-0.092f,a+0.092f}) box(u-0.009f,0.92f,u+0.009f,0.94f,0.09f,0.351f,DARK,DARK);
					box(a-0.136f,0.913f,a+0.136f,0.947f,0.265f,0.356f,{0xECDBB9},DARK);
					box(a-0.122f,0.904f,a+0.122f,0.956f,0.277f,0.344f,{0x204745},company);
					box(a-0.086f,0.896f,a+0.086f,0.964f,0.305f,0.317f,{0xFFEAC3},company);
					box(a-0.018f,0.895f,a+0.018f,0.965f,0.29f,0.332f,company,company);
					box(a-0.09f,0.867f,a+0.09f,0.977f,0.094f,0.146f,{0x84472B},{0x4C6630});
					for (int k = 0; k < 5; ++k) {
						Vec3 flower = point(a-0.07f+k*0.035f,0.9f,0.145f);
						this->shapes.Round(flower.x,flower.y,flower.z,flower.z+0.047f,0.013f,0.025f,5,k%2 ? Colour3D{0xDF6242} : Colour3D{0xF2CB5D});
					}
				}
			}
		}
		this->shapes.material = Material3D::Land;
	}

	/** A low fence along one side of the tile. */
	void Fence(DiagDirection side)
	{
		if (!this->detailed) return;
		float z = surface.Low();
		static constexpr Colour3D RAIL{0xDDE2E3};
		bool along_x = DiagDirToAxis(side) == Axis::Y;
		float at = side == DiagDirection::NE || side == DiagDirection::NW ? 0.02f : 0.98f;
		if (along_x) this->shapes.Box(0, at - 0.008f, 1, at + 0.008f, z + 0.07f, z + 0.09f, RAIL); else this->shapes.Box(at - 0.008f, 0, at + 0.008f, 1, z + 0.07f, z + 0.09f, RAIL);
		for (float a : {0.05f, 0.35f, 0.65f, 0.95f}) {
			float px = along_x ? a : at, py = along_x ? at : a;
			this->shapes.Box(px - 0.01f, py - 0.01f, px + 0.01f, py + 0.01f, z, z + 0.1f, RAIL);
		}
	}

	/** Runway along the X axis. */
	void Runway(float y0, float y1, bool end, bool far_end)
	{
		static constexpr Colour3D PAINT{0xF1F4F4};
		this->Patch(0, y0, 1, y1, 0.006f, {0x4A5054}, surface);
		if (!this->detailed) return;
		for (float py : {y0 + 0.04f, y1 - 0.06f}) this->Patch(0, py, 1, py + 0.02f, 0.012f, PAINT, surface);
		if (end) {
			/* The stripes where planes touch down. */
			float x0 = far_end ? 0.12f : 0.6f;
			for (int i = 0; i < 6; i++) {
				float py = y0 + 0.1f + (y1 - y0 - 0.24f) * i / 5;
				this->Patch(x0, py, x0 + 0.28f, py + 0.045f, 0.012f, PAINT, surface);
			}
		} else {
			float m = (y0 + y1) / 2;
			for (float px : {0.1f, 0.6f}) this->Patch(px, m - 0.015f, px + 0.3f, m + 0.015f, 0.012f, PAINT, surface);
		}
		this->shapes.material = Material3D::Light;
		for (float px : {0.25f, 0.75f}) for (float py : {y0 + 0.01f, y1 - 0.01f}) this->shapes.Box(px - 0.012f, py - 0.012f, px + 0.012f, py + 0.012f, surface.Low(), surface.Low() + 0.03f, {0xFFE9A8});
		this->shapes.material = Material3D::Building;
	}

	/** Terminal with a glass front. */
	void Terminal(float height, Colour3D company)
	{
		float z = surface.Low();
		this->shapes.Box(0.06f, 0, 0.94f, 1, z, z + height, {0xEEF1F0});
		this->shapes.Box(0.05f, 0, 0.95f, 1, z + height * 0.3f, z + height * 0.75f, GLASS);
		this->shapes.Box(0.02f, 0, 0.98f, 1, z + height, z + height + 0.05f, company, {0xD9DFE0});
		if (this->detailed) this->shapes.Box(0.35f, 0.3f, 0.65f, 0.6f, z + height + 0.05f, z + height + 0.13f, {0x9AA3A5});
	}

	/** Hangar for planes, open to the south-east. */
	void Hangar(Colour3D company)
	{
		float z = surface.Low();
		static constexpr int STEPS = 8;
		static constexpr float Y0 = 0.05f, Y1 = 0.85f, WALL = 0.2f, ARCH = 0.34f;
		float last_x = 0.04f, last_z = z + WALL;
		this->shapes.Box(0.04f, Y0, 0.96f, Y1, z, z + WALL, {0xD9DFE0});
		for (int i = 1; i <= STEPS; i++) {
			float a = 3.1415927f * i / STEPS;
			float nx = 0.5f - 0.46f * std::cos(a), nz = z + WALL + ARCH * std::sin(a);
			this->shapes.Flat({last_x, Y0, last_z}, {last_x, Y1, last_z}, {nx, Y1, nz}, {nx, Y0, nz}, company.Mix({0xDDE2E3}, 0.35f));
			for (float py : {Y0, Y1}) this->shapes.Triangle({last_x, py, last_z}, {nx, py, nz}, {0.5f, py, z + WALL}, {0xC8D0D2}, {0.5f, 0.45f, z});
			last_x = nx;
			last_z = nz;
		}
		this->shapes.Quad({0.14f, Y1 + 0.006f, z}, {0.86f, Y1 + 0.006f, z}, {0.86f, Y1 + 0.006f, z + 0.32f}, {0.14f, Y1 + 0.006f, z + 0.32f}, DARK, {0, 1, 0});
	}

	/** Control tower. */
	void ControlTower(Colour3D company)
	{
		float z = surface.Low();
		int sides = this->detailed ? 12 : 6;
		this->shapes.Box(0.2f, 0.2f, 0.8f, 0.8f, z, z + 0.22f, {0xE4E8E7});
		this->shapes.Round(0.5f, 0.5f, z, z + 1.05f, 0.14f, 0.1f, sides, {0xF1EEE4});
		this->shapes.Round(0.5f, 0.5f, z + 1.05f, z + 1.12f, 0.12f, 0.22f, sides, {0xD9DFE0});
		this->shapes.Round(0.5f, 0.5f, z + 1.12f, z + 1.28f, 0.2f, 0.24f, sides, GLASS);
		this->shapes.Round(0.5f, 0.5f, z + 1.28f, z + 1.34f, 0.26f, 0.2f, sides, company);
		if (this->detailed) this->shapes.Box(0.492f, 0.492f, 0.508f, 0.508f, z + 1.34f, z + 1.6f, {0xC0432F});
	}

	/** Dish that looks for planes. */
	void Radar()
	{
		float z = surface.Low();
		this->shapes.Box(0.35f, 0.35f, 0.65f, 0.65f, z, z + 0.15f, {0xD9DFE0});
		this->shapes.Round(0.5f, 0.5f, z + 0.15f, z + 0.5f, 0.05f, 0.04f, 6, {0x9AA3A5});
		this->shapes.Box(0.2f, 0.47f, 0.8f, 0.53f, z + 0.5f, z + 0.72f, {0xE0482F});
	}

	/** One tile of an airport. */
	void BuildAirport(Colour3D company)
	{
		static constexpr Colour3D APRON{0xA3A9A9};
		static constexpr Colour3D YELLOW{0xE8B62C};
		StationGfx gfx = GetAirportGfx(tile);
		if (gfx >= NEW_AIRPORTTILE_OFFSET) {
			this->Ground(APRON);
			this->BuildCaptured(company, 0, 0.55f);
			return;
		}

		bool grass = (gfx >= APT_RADAR_GRASS_FENCE_SW && gfx <= APT_SMALL_DEPOT_SE) || gfx == APT_GRASS_FENCE_NE_FLAG_2;
		if (grass) this->Ground(); else this->Ground(APRON.Shaded(0.985f + 0.03f * Random01(x, y)));
		this->shapes.material = Material3D::Building;
		float z = surface.Low();

		switch (gfx) {
			case APT_APRON_FENCE_NW: case APT_RUNWAY_END_FENCE_NW: case APT_RUNWAY_FENCE_NW: case APT_HELIPAD_2_FENCE_NW:
			case APT_HELIPAD_3_FENCE_NW: case APT_LOW_BUILDING_FENCE_NW: case APT_RUNWAY_END_FENCE_NE_NW: case APT_RUNWAY_END_FENCE_NW_SW: case APT_HELIPAD_3_FENCE_NW_SW:
				this->Fence(DiagDirection::NW);
				break;
			case APT_RUNWAY_END_FENCE_SE: case APT_APRON_FENCE_SE: case APT_RUNWAY_END_FENCE_SE_SW: case APT_APRON_FENCE_SE_SW: case APT_HELIPAD_3_FENCE_SE_SW:
			case APT_RUNWAY_END_FENCE_NE_SE: case APT_HELIPAD_2_FENCE_NE_SE: case APT_APRON_FENCE_NE_SE:
				this->Fence(DiagDirection::SE);
				break;
			default: break;
		}
		switch (gfx) {
			case APT_APRON_FENCE_NE: case APT_EMPTY_FENCE_NE: case APT_RADIO_TOWER_FENCE_NE: case APT_GRASS_FENCE_NE_FLAG: case APT_GRASS_FENCE_NE_FLAG_2: case APT_RADAR_FENCE_NE:
			case APT_APRON_FENCE_NE_SW: case APT_RUNWAY_END_FENCE_NE_NW: case APT_RUNWAY_END_FENCE_NE_SE: case APT_HELIPAD_2_FENCE_NE_SE: case APT_APRON_FENCE_NE_SE:
				this->Fence(DiagDirection::NE);
				break;
			default: break;
		}
		switch (gfx) {
			case APT_APRON_FENCE_SW: case APT_APRON_N_FENCE_SW: case APT_TOWER_FENCE_SW: case APT_RADAR_GRASS_FENCE_SW: case APT_GRASS_FENCE_SW: case APT_RADAR_FENCE_SW:
			case APT_APRON_FENCE_NE_SW: case APT_RUNWAY_END_FENCE_NW_SW: case APT_RUNWAY_END_FENCE_SE_SW: case APT_APRON_FENCE_SE_SW: case APT_HELIPAD_3_FENCE_SE_SW: case APT_HELIPAD_3_FENCE_NW_SW:
				this->Fence(DiagDirection::SW);
				break;
			default: break;
		}

		/* The runway starts at the edge of the airport, or just next to a runway that crosses. */
		bool far_end = x == 0 || !IsTileType(TileXY(x - 1, y), TileType::Station) || GetStationIndex(TileXY(x - 1, y)) != GetStationIndex(tile);
		switch (gfx) {
			case APT_RUNWAY_1: case APT_RUNWAY_2: case APT_RUNWAY_3: case APT_RUNWAY_4: case APT_RUNWAY_5: case APT_RUNWAY_FENCE_NW:
				this->Runway(0.08f, 0.92f, false, false);
				break;

			case APT_RUNWAY_END: case APT_RUNWAY_END_FENCE_SE: case APT_RUNWAY_END_FENCE_NW: case APT_RUNWAY_END_FENCE_NW_SW:
			case APT_RUNWAY_END_FENCE_SE_SW: case APT_RUNWAY_END_FENCE_NE_NW: case APT_RUNWAY_END_FENCE_NE_SE:
				this->Runway(0.08f, 0.92f, true, far_end);
				break;

			case APT_RUNWAY_SMALL_MIDDLE: this->Runway(0.2f, 0.8f, false, false); break;
			case APT_RUNWAY_SMALL_FAR_END: this->Runway(0.2f, 0.8f, true, true); break;
			case APT_RUNWAY_SMALL_NEAR_END: this->Runway(0.2f, 0.8f, true, false); break;

			case APT_STAND: case APT_STAND_1: case APT_STAND_PIER_NE:
				/* Where planes stop for passengers. */
				this->Patch(0.1f, 0.48f, 0.9f, 0.52f, 0.008f, YELLOW, surface);
				this->Patch(0.48f, 0.3f, 0.52f, 0.7f, 0.008f, YELLOW, surface);
				if (gfx == APT_STAND_PIER_NE) this->shapes.Box(0, 0, 0.14f, 1, z + 0.14f, z + 0.3f, GLASS, {0xEEF1F0});
				break;

			case APT_PIER: this->shapes.Box(0.3f, 0, 0.7f, 1, z + 0.1f, z + 0.32f, GLASS, {0xEEF1F0}); break;
			case APT_PIER_NW_NE:
				this->shapes.Box(0.3f, 0, 0.7f, 0.7f, z + 0.1f, z + 0.32f, GLASS, {0xEEF1F0});
				this->shapes.Box(0, 0.3f, 0.3f, 0.7f, z + 0.1f, z + 0.32f, GLASS, {0xEEF1F0});
				break;

			case APT_BUILDING_1: case APT_BUILDING_2: this->Terminal(0.55f, company); break;
			case APT_BUILDING_3: this->Terminal(0.75f, company); break;
			case APT_LOW_BUILDING: case APT_LOW_BUILDING_FENCE_N: case APT_LOW_BUILDING_FENCE_NW: this->Terminal(0.32f, company); break;

			case APT_ROUND_TERMINAL: {
				int sides = this->detailed ? 16 : 8;
				this->shapes.Round(0.5f, 0.5f, z, z + 0.15f, 0.45f, 0.45f, sides, {0xEEF1F0});
				this->shapes.Round(0.5f, 0.5f, z + 0.15f, z + 0.42f, 0.44f, 0.46f, sides, GLASS);
				this->shapes.Round(0.5f, 0.5f, z + 0.42f, z + 0.56f, 0.48f, 0.2f, sides, company);
				break;
			}

			case APT_TOWER: case APT_TOWER_FENCE_SW: this->ControlTower(company); break;
			case APT_DEPOT_SE: case APT_SMALL_DEPOT_SE: this->Hangar(company); break;
			case APT_RADAR_GRASS_FENCE_SW: case APT_RADAR_FENCE_SW: case APT_RADAR_FENCE_NE: this->Radar(); break;

			case APT_RADIO_TOWER_FENCE_NE:
				this->shapes.Round(0.5f, 0.5f, z, z + 1.3f, 0.09f, 0.02f, 4, {0xE0482F});
				break;

			case APT_SMALL_BUILDING_1: case APT_SMALL_BUILDING_2: case APT_SMALL_BUILDING_3:
				this->shapes.Box(0.04f, 0.15f, 0.96f, 0.7f, z, z + 0.28f, {0xF1EEE4});
				this->Windows({0.04f, 0.15f, 0.96f, 0.7f, z, 0.28f, {0xF1EEE4}}, 0.24f);
				this->shapes.Gable(0.04f, 0.15f, 0.96f, 0.7f, z + 0.28f, 0.18f, company, {0xF1EEE4});
				if (gfx == APT_SMALL_BUILDING_2) this->shapes.Box(0.36f, 0.3f, 0.64f, 0.56f, z + 0.28f, z + 0.72f, GLASS, company);
				break;

			case APT_GRASS_FENCE_NE_FLAG: case APT_GRASS_FENCE_NE_FLAG_2:
				this->shapes.Box(0.49f, 0.49f, 0.51f, 0.51f, z, z + 0.45f, {0xDDE2E3});
				this->shapes.Box(0.51f, 0.495f, 0.72f, 0.505f, z + 0.32f, z + 0.44f, {0xE8762C});
				break;

			case APT_HELIPORT: case APT_HELIPAD_1: case APT_HELIPAD_2: case APT_HELIPAD_2_FENCE_NW: case APT_HELIPAD_2_FENCE_NE_SE:
			case APT_HELIPAD_3_FENCE_SE_SW: case APT_HELIPAD_3_FENCE_NW_SW: case APT_HELIPAD_3_FENCE_NW: {
				float top = z + 0.01f;
				if (gfx == APT_HELIPORT) {
					/* This one is on a roof; helicopters land that high. */
					top = z + 60.0f / TILE_SIZE;
					this->shapes.Box(0.15f, 0.15f, 0.85f, 0.85f, z, top - 0.08f, {0xEEF1F0});
					this->Windows({0.15f, 0.15f, 0.85f, 0.85f, z, top - z - 0.08f, {0xEEF1F0}}, 0.3f);
					this->shapes.Box(0.05f, 0.05f, 0.95f, 0.95f, top - 0.08f, top, company, {0x6B7478});
				}
				static constexpr Colour3D PAINT{0xF1F4F4};
				this->shapes.Round(0.5f, 0.5f, top, top + 0.006f, 0.4f, 0.4f, 16, YELLOW);
				this->shapes.Round(0.5f, 0.5f, top + 0.006f, top + 0.012f, 0.35f, 0.35f, 16, {0x59656A});
				for (float px : {0.36f, 0.58f}) this->shapes.Box(px, 0.32f, px + 0.06f, 0.68f, top + 0.012f, top + 0.018f, PAINT);
				this->shapes.Box(0.42f, 0.47f, 0.58f, 0.53f, top + 0.012f, top + 0.018f, PAINT);
				break;
			}

			default: break;
		}
		this->shapes.material = Material3D::Land;
	}

	void BuildStation()
	{
		if (HasStationRail(tile)) {
			this->BuildRailStation();
			return;
		}
		Colour3D company = OwnerColour(GetTileOwner(tile));
		if (IsAnyRoadStop(tile)) {
			this->Ground(PAVEMENT);
			RoadBits bits = IsDriveThroughStopTile(tile) ? AxisToRoadBits(GetDriveThroughStopAxis(tile)) : DiagDirToRoadBits(GetBayRoadStopDir(tile));
			this->RoadPieces(bits, false, HasRoadTypeTram(tile), surface);
			this->shapes.material = Material3D::Building;
			float z = surface.Low();
			bool along_x = bits.Any(ROAD_X);
			for (float c : {0.05f, 0.95f}) {
				float c0 = c - 0.05f, c1 = c + 0.05f;
				if (along_x) this->shapes.Box(0.2f, c0, 0.8f, c1, z + 0.3f, z + 0.33f, company); else this->shapes.Box(c0, 0.2f, c1, 0.8f, z + 0.3f, z + 0.33f, company);
				for (float a : {0.25f, 0.75f}) {
					float px = along_x ? a : c, py = along_x ? c : a;
					this->shapes.Box(px - 0.012f, py - 0.012f, px + 0.012f, py + 0.012f, z, z + 0.3f, DARK);
				}
			}
			this->shapes.material = Material3D::Land;
			return;
		}
		if (IsBuoy(tile)) {
			this->Sea(surface.Low());
			this->shapes.Round(0.5f, 0.5f, surface.Low(), surface.Low() + 0.3f, 0.13f, 0.04f, 8, {0xE0482F});
			return;
		}
		if (IsAirport(tile)) {
			this->BuildAirport(company);
			return;
		}
		if (IsDock(tile)) {
			if (surface.IsFlat()) this->Sea(surface.Low()); else this->BuildShore();
			this->shapes.material = Material3D::Building;
			float z = surface.Low();
			bool along_x = surface.IsFlat() ? (GetStationGfx(tile) - GFX_DOCK_BASE_WATER_PART) % 2 == 0 : DiagDirToAxis(GetDockDirection(tile)) == Axis::X;
			float top = z + (surface.IsFlat() ? 0.14f : 0.5f);
			if (along_x) this->shapes.Box(0, 0.25f, 1, 0.75f, z, top, {0xA98660}, {0xC09A70}); else this->shapes.Box(0.25f, 0, 0.75f, 1, z, top, {0xA98660}, {0xC09A70});
			if (!surface.IsFlat()) this->shapes.Box(0.35f, 0.35f, 0.65f, 0.65f, top, top + 0.3f, {0xF1EEE4}, company);
			this->shapes.material = Material3D::Land;
			return;
		}
		if (IsOilRig(tile)) {
			this->Sea(surface.Low());
			this->BuildRig();
			return;
		}
		if (IsTileOnWater(tile)) this->Sea(surface.Low()); else this->Ground(CONCRETE);
		this->BuildCaptured(company);
	}

	/* -- Bridges and tunnels -- */

	/** Piece of bridge from the northern to the southern side of the tile. */
	void BridgeDeck(Axis axis, float z0, float z1, TileIndex end, BridgeType type)
	{
		static constexpr float A = BRIDGE_INSET_3D, B = 1 - A, T = 0.09f;
		static constexpr std::array<Colour3D, 5> colours{0xB0543C, 0x6F7F88, 0xC9C4B6, 0x8C5A3C, 0x5E7F9A};
		Colour3D c = type == 0 ? Colour3D{0x9A7048} : colours[type % colours.size()];
		auto p = [&](float a, float side, float dz) {
			float z = z0 + (z1 - z0) * a + dz;
			return axis == Axis::X ? Vec3{a, side, z} : Vec3{side, a, z};
		};
		Vec3 out = axis == Axis::X ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
		this->shapes.Flat(p(0, A, 0), p(1, A, 0), p(1, B, 0), p(0, B, 0), CONCRETE);
		this->shapes.Quad(p(0, A, -T), p(1, A, -T), p(1, A, 0.09f), p(0, A, 0.09f), c, out * -1);
		this->shapes.Quad(p(0, B, -T), p(1, B, -T), p(1, B, 0.09f), p(0, B, 0.09f), c, out);
		if (this->detailed) {
			this->shapes.Quad(p(0, A, -T), p(1, A, -T), p(1, B, -T), p(0, B, -T), c.Shaded(0.7f), {0, 0, -1});
			bool rail = GetTunnelBridgeTransportType(end) == TransportType::Rail;
			/* Standard bridge families follow the order in table/bridge_land.h.
			 * Use distance from the abutment to keep adjacent panels continuous. */
			bool middle = tile != end;
			if (rail && middle && type != 0) {
				Vec3 along = axis == Axis::X ? Vec3{1,0,0} : Vec3{0,1,0};
				TileIndex north = GetNorthernBridgeEnd(tile);
				uint span = DistanceManhattan(north,end)-1;
				uint index = DistanceManhattan(north,tile)-1;
				bool suspension = type >= 3 && type <= 5;
				bool cantilever = type >= 6 && type <= 8;
				bool tube = type >= 10;
				if (type == 1) c = {0xC5BEAA};
				if (suspension) c = type == 3 ? Colour3D{0xD3CAB6} : Colour3D{0xA04434};
				if (tube) c = {0x53788B};
				for (float side : {A,B}) {
					auto member = [&](float a,float h,float b,float k,float r,Colour3D paint) {
						this->Girder(p(a,side,h),p(b,side,k),out,r,r,paint);
					};
					member(0,-0.062f,1,-0.062f,0.053f,c.Shaded(0.8f));
					member(0,0.102f,1,0.102f,0.027f,c);
					if (suspension) {
						/* End towers bear on the bank seats and support a parabolic cable. */
						auto height = [&](float x) {
							float t = 2*(index+x)/span-1;
							return 0.289f+0.706f*t*t;
						};
						for (int i = 0; i < 8; ++i) {
							float a = i/8.f, b = (i+1)/8.f;
							member(a,height(a),b,height(b),0.015f,c);
							if (i%2 == 1) member(a,0.099f,a,height(a),0.006f,DARK);
						}
						for (float u : {0.f,1.f}) {
							if ((u == 0 && index != 0) || (u == 1 && index+1 != span)) continue;
							member(u,-0.092f,u,1.072f,0.054f,c);
							member(u,0.02f,u,0.17f,0.079f,c.Shaded(0.73f));
							Vec3 lamp = p(u,side,1.12f);
							this->shapes.Round(lamp.x,lamp.y,lamp.z-0.05f,lamp.z-0.026f,0.063f,0.035f,8,DARK);
							auto saved = this->shapes.material;
							this->shapes.material = Material3D::Lantern;
							this->shapes.Round(lamp.x,lamp.y,lamp.z-0.026f,lamp.z+0.026f,0.029f,0.033f,8,{0xFFE2A4});
							this->shapes.material = saved;
							this->shapes.Round(lamp.x,lamp.y,lamp.z+0.026f,lamp.z+0.056f,0.046f,0.006f,8,DARK);
							this->AddActivity(Activity3D::Kind::Lamp,lamp,false,915);
							member(u,0.988f,u+(u == 0 ? -0.84f : 0.84f),0.03f,0.017f,c);
							if (side == A) {
								for (float h : {0.815f,0.962f}) this->Girder(p(u,A,h),p(u,B,h),along,0.042f,0.038f,c);
							}
						}
					} else if (cantilever || tube) {
						auto height = [&](float u) {
							if (tube) return 0.815f;
							float nearest = std::min(index+u,span-index-u);
							for (uint pier = 4; pier+2 <= span; pier += 4) nearest = std::min(nearest,std::abs(index+u-pier));
							return 0.29f+0.52f*std::max(0.f,1-nearest/2.f);
						};
						for (int j = 0; j < 2; ++j) {
							float a = j*0.5f, b = a+0.5f;
							member(a,height(a),b,height(b),0.031f,c);
							member(a,0.1f,a,height(a),0.023f,c);
							member(a,0.1f,b,height(b),0.016f,c);
							member(a,height(a),b,0.1f,0.016f,c);
							if (tube && side == A) this->Girder(p(a,A,height(a)),p(a,B,height(a)),along,0.032f,0.034f,c);
						}
						if (index+1 == span) member(1,0.1f,1,height(1),0.025f,c);
					} else {
						/* Concrete parapets or stiffened plate girders with flanges. */
						float top = type == 1 ? 0.166f : 0.245f;
						this->Girder(p(0,side,top*0.5f),p(1,side,top*0.5f),out,0.024f,top*0.5f,c);
						member(0,top,1,top,0.033f,c.Shaded(1.13f));
						if (type != 1) for (int j = 0; j < 5; ++j) {
							float u = j/5.f;
							this->Girder(p(u,side,-0.067f),p(u,side,top),out,0.04f,0.012f,c.Shaded(0.76f));
						}
					}
				}
			} else if ((!rail && type >= 3) || (rail && middle && type == 0)) {
				/* Timber braces on wooden rail spans and steel trusses on later designs. */
				if (type == 0) {
					c = {0x9E5031};
					this->shapes.material = Material3D::Timber;
				}
				if (rail) {
					Vec3 along = axis == Axis::X ? Vec3{1,0,0} : Vec3{0,1,0};
					for (float panel : {0.f,0.5f}) this->Girder(p(panel,A,-0.092f),p(panel,B,-0.092f),along,0.027f,0.036f,c.Shaded(0.73f));
					for (float side : {A,B}) this->Girder(p(0,side,-0.071f),p(1,side,-0.071f),out,0.033f,0.043f,c.Shaded(0.83f));
				}
				for (float side : {A, B}) {
					if (rail) {
						Vec3 lamp = p(0.5f,side,0.526f);
						auto saved = this->shapes.material;
						this->shapes.Round(lamp.x,lamp.y,lamp.z-0.083f,lamp.z-0.025f,0.035f,0.024f,8,DARK);
						this->shapes.material = Material3D::Lantern;
						this->shapes.Round(lamp.x,lamp.y,lamp.z-0.025f,lamp.z+0.025f,0.024f,0.028f,8,{0xFFE2A4});
						this->shapes.material = saved;
						this->shapes.Round(lamp.x,lamp.y,lamp.z+0.025f,lamp.z+0.053f,0.037f,0.006f,8,DARK);
						this->AddActivity(Activity3D::Kind::Lamp,lamp,false,914);
					}
					/* Top and bottom chords with paired diagonals and gusset plates. */
					this->Girder(p(0,side,0.44f),p(1,side,0.44f),out,0.029f,0.023f,c);
					this->Girder(p(0,side,0.074f),p(1,side,0.074f),out,0.033f,0.025f,c);
					this->Girder(p(1,side,0.072f),p(1,side,0.44f),out,0.021f,0.018f,c);
					for (int bay = 0; bay < 2; ++bay) {
						float a = 0.5f*bay;
						this->Girder(p(a,side,0.072f),p(a,side,0.44f),out,0.021f,0.018f,c.Shaded(0.85f));
						this->Girder(p(a,side,0.074f),p(a+0.25f,side,0.44f),out,0.016f,0.018f,c);
						this->Girder(p(a+0.25f,side,0.44f),p(a+0.5f,side,0.074f),out,0.016f,0.018f,c);
						for (float h : {0.08f,0.434f}) {
							float u = a+(h > 0.2f ? 0.25f : 0.f);
							this->Girder(p(u-0.042f,side,h),p(u+0.042f,side,h),out,0.035f,0.037f,c.Shaded(0.88f));
							if (rail) for (float dx : {-0.022f,0.022f}) {
								Vec3 pin = p(u+dx,side,h);
								this->Girder(pin-out*0.043f,pin+out*0.043f,Vec3{out.y,out.x,0},0.008f,0.008f,DARK);
							}
						}
					}
				}
			}
		}
		switch (GetTunnelBridgeTransportType(end)) {
			case TransportType::Rail: this->TrackLine(p(0, 0.5f, 0.005f), p(1, 0.5f, 0.005f), GetRailType(end),true,true); break;
			case TransportType::Road: this->shapes.Flat(p(0, 0.23f, 0.015f), p(1, 0.23f, 0.015f), p(1, 0.77f, 0.015f), p(0, 0.77f, 0.015f), ASPHALT); break;
			default:
				this->shapes.material = Material3D::Water;
				this->shapes.Flat(p(0, 0.2f, 0.02f), p(1, 0.2f, 0.02f), p(1, 0.8f, 0.02f), p(0, 0.8f, 0.02f), WATER);
				this->shapes.material = Material3D::Land;
				break;
		}
	}

	void BuildBridgeMiddle()
	{
		TileIndex end = GetSouthernBridgeEnd(tile);
		Axis axis = GetBridgeAxis(tile);
		float z = static_cast<float>(GetBridgePixelHeight(end)) / TILE_SIZE;
		this->BridgeDeck(axis, z, z, end, GetBridgeType(end));
		/* Short rail spans bear directly on the abutments. Locate intermediate
		 * piers relative to the span, independent of the map grid parity. */
		bool rail = GetTunnelBridgeTransportType(end) == TransportType::Rail;
		TileIndex north = GetNorthernBridgeEnd(tile);
		uint span = DistanceManhattan(north,end)-1;
		uint index = DistanceManhattan(north,tile)-1;
		if (rail ? index > 0 && index % 4 == 0 && span-index >= 2 : (axis == Axis::X ? x : y) % 2 == 0) {
			float ground = surface.At(0.5f, 0.5f);
			for (float side : {0.16f, 0.84f}) {
				if (rail) side = side < 0.5f ? BRIDGE_INSET_3D : 1-BRIDGE_INSET_3D;
				float along = rail ? 0.f : 0.5f;
				float px = axis == Axis::X ? along : side, py = axis == Axis::X ? side : along;
				this->shapes.material = Material3D::Masonry;
				if (this->detailed && z-ground > 0.2f) {
					this->shapes.Box(px-0.099f,py-0.099f,px+0.099f,py+0.099f,ground-0.1f,ground+0.065f,STONE);
					for (float h = z-0.15f; h > ground; h -= 0.083f) {
						float r = 0.069f+0.009f*std::min(1.f,z-h);
						this->shapes.Box(px-r,py-r,px+r,py+r,h-0.085f,h,STONE.Shaded(0.78f+0.20f*std::sin(35*h)));
					}
					this->shapes.Box(px-0.108f,py-0.108f,px+0.108f,py+0.108f,z-0.157f,z-0.081f,{0xBCAB90});
				} else {
					this->shapes.Box(px-0.05f,py-0.05f,px+0.05f,py+0.05f,ground-0.1f,z-0.08f,STONE);
				}
			}
		}
	}

	void BuildTunnelBridge()
	{
		DiagDirection dir = GetTunnelBridgeDirection(tile);
		Axis axis = DiagDirToAxis(dir);
		if (IsBridge(tile)) {
			this->Ground();
			float z = static_cast<float>(GetBridgePixelHeight(tile)) / TILE_SIZE;
			/* On a slope the bridge is level, otherwise there is a ramp. */
			float low = surface.IsFlat() ? surface.n + 0.012f : z;
			bool to_south = dir == DiagDirection::SW || dir == DiagDirection::SE;
			this->BridgeDeck(axis, to_south ? low : z, to_south ? z : low, tile, GetBridgeType(tile));
			if (GetTunnelBridgeTransportType(tile) == TransportType::Rail) {
				/* Bank, retaining walls and bearing seat under the ends of the chords. */
				auto bank = [&](float t, float side, float h) {
					float a = to_south ? t : 1-t;
					return axis == Axis::X ? Vec3{a,side,h} : Vec3{side,a,h};
				};
				float base = surface.Low()-0.025f;
				this->shapes.material = Material3D::Masonry;
				for (float side : {0.08f,0.92f}) {
					Vec3 n = axis == Axis::X ? Vec3{0,1,0} : Vec3{1,0,0};
					this->shapes.Quad(bank(0,side,base),bank(1,side,base),bank(1,side,z-0.077f),bank(0,side,std::max(base,low-0.077f)),STONE,n*(side < 0.5f ? -1.f : 1.f));
				}
				Vec3 a = bank(0.81f,0.033f,0), b = bank(1,0.967f,0);
				auto seat = [&](float bottom,float top,float margin,Colour3D paint) {
					this->shapes.Box(std::min(a.x,b.x)-margin,std::min(a.y,b.y)-margin,std::max(a.x,b.x)+margin,std::max(a.y,b.y)+margin,bottom,top,paint);
				};
				seat(base,z-0.145f,0,{0xA39580});
				seat(z-0.145f,z-0.087f,0.023f,{0xC0AD90});
				this->shapes.material = Material3D::Land;
			} else {
				this->shapes.Box(0.08f, 0.08f, 0.92f, 0.92f, surface.Low() - 0.02f, std::max(surface.Low(), low - 0.09f), STONE);
			}
			return;
		}

		/* Tunnel: a cut into the slope up to a wall with the entrance. Coordinates are from the entrance into the hill. */
		float low = surface.Low();
		auto p = [&](float a, float side, float z) {
			switch (dir) {
				case DiagDirection::NE: return Vec3{1 - a, side, z};
				case DiagDirection::SW: return Vec3{a, side, z};
				case DiagDirection::NW: return Vec3{side, 1 - a, z};
				default: return Vec3{side, a, z};
			}
		};
		auto top = [&](float a, float side) { Vec3 q = p(a, side, 0); return p(a, side, surface.At(q.x, q.y)); };
		static constexpr float A = 0.2f, B = 0.8f, E = 0.7f;
		Colour3D ground = GroundColour(tile);
		this->shapes.Flat(top(0, 0), top(1, 0), top(1, A), top(0, A), ground);
		this->shapes.Flat(top(0, B), top(1, B), top(1, 1), top(0, 1), ground);
		this->shapes.Flat(top(E, A), top(1, A), top(1, B), top(E, B), ground);
		this->shapes.Flat(p(0, A, low), p(E, A, low), p(E, B, low), p(0, B, low), BALLAST);
		Vec3 across = p(0, 1, 0) - p(0, 0, 0), in = p(1, 0, 0) - p(0, 0, 0);
		this->shapes.material = Material3D::Masonry;
		this->shapes.Quad(p(0, A, low), p(E, A, low), top(E, A), top(0, A), STONE, across);
		this->shapes.Quad(p(0, B, low), p(E, B, low), top(E, B), top(0, B), STONE, across * -1);
		auto masonry = [&](float a, float b, float left, float right, float bottom, float height, Colour3D block) {
			Vec3 u = p(a,left,low), v = p(b,right,low);
			this->shapes.Box(std::min(u.x,v.x),std::min(u.y,v.y),std::max(u.x,v.x),std::max(u.y,v.y),low+bottom,low+height,block);
		};
		masonry(E,E+0.16f,0.135f,0.865f,0,0.556f,{0xAD9E86});
		masonry(E-0.032f,E+0.18f,0.103f,0.897f,0.556f,0.593f,{0xD4C1A1});
		for (float side : {0.146f,0.854f}) {
			masonry(E-0.06f,E+0.10f,side-0.049f,side+0.049f,0,0.556f,{0x988771});
			masonry(E-0.076f,E+0.12f,side-0.068f,side+0.068f,0.531f,0.58f,{0xC0AC8D});
		}
		this->shapes.material = Material3D::Land;
		/* Recessed arch and individual wedge stones above the spring line. */
		float spring = low+0.235f;
		Vec3 centre = p(E-0.016f,0.5f,spring);
		Colour3D shade{0x121619};
		this->shapes.Quad(p(E-0.016f,0.28f,low),p(E-0.016f,0.72f,low),centre+across*0.22f,centre-across*0.22f,shade,in*-1);
		for (int i = 0; i < 15; ++i) {
			auto radial = [&](int j) {
				float a = j*3.141593f/15;
				return across*std::cos(a)+Vec3{0,0,std::sin(a)};
			};
			Vec3 a = radial(i), b = radial(i+1);
			this->shapes.Quad(centre,centre+a*0.22f,centre+b*0.22f,centre,shade,in*-1);
			Vec3 front = centre-in*(i == 7 ? 0.073f : 0.05f);
			float r = i == 7 ? 0.308f : 0.282f;
			Colour3D block = Colour3D{0xB7A58C}.Shaded(0.79f+0.34f*Random01(seed,i,66));
			this->shapes.Quad(front+a*0.22f,front+b*0.22f,front+b*r,front+a*r,block,in*-1);
			this->shapes.Quad(front+a*r,front+b*r,centre+b*r,centre+a*r,block,(a+b).Normalized());
			this->shapes.Quad(front+a*0.22f,front+b*0.22f,centre+b*0.22f,centre+a*0.22f,block.Shaded(0.55f),(a+b).Normalized()*-1);
		}
		if (this->detailed) for (float side : {0.25f,0.75f}) {
			for (int i = 0; i < 4; ++i) {
				float h = low+0.059f*i;
				this->Girder(p(E-0.034f,side,h),p(E-0.034f,side,h+0.059f),across,0.032f,0.034f,Colour3D{0xAA9A7F}.Shaded(i%2 ? 0.89f : 1.05f));
			}
			for (int i = 0; i < 4; ++i) {
				Vec3 q = p(0.19f+0.13f*i,side < 0.5f ? 0.096f : 0.904f,0);
				this->Outcrop(q.x,q.y,0.092f,0.038f+0.065f*Random01(seed,i,87),i);
				if (!IsSnowAt(tile) && i%2 == 0) this->Thicket(q.x,q.y,0.097f,i+61);
			}
		}
		if (GetTunnelBridgeTransportType(tile) == TransportType::Rail) {
			this->TrackLine(p(0, 0.5f, low), p(E, 0.5f, low), GetRailType(tile));
		} else {
			this->shapes.Flat(p(0, 0.23f, low + 0.015f), p(E, 0.23f, low + 0.015f), p(E, 0.77f, low + 0.015f), p(0, 0.77f, low + 0.015f), ASPHALT);
		}
	}
};

/**
 * Build the model of a piece of the map.
 * @param cx Horizontal number of the piece.
 * @param cy Vertical number of the piece.
 * @param detailed Whether to add things that are only visible from close by.
 * @param[out] mesh The model, relative to the northern corner of the piece.
 * @param[out] lines The highlighted tracks.
 * @param[out] activity Animation locations for this chunk.
 */
void BuildChunk3D(uint cx, uint cy, bool detailed, Mesh3D &mesh, Mesh3D &lines, std::vector<Activity3D> &activity)
{
	activity.clear();
	mesh.clear();
	lines.clear();
	TileBuilder builder(mesh, lines, activity, cx, cy, detailed);
	for (uint y = cy * CHUNK3D_SIZE; y < (cy + 1) * CHUNK3D_SIZE; y++) {
		for (uint x = cx * CHUNK3D_SIZE; x < (cx + 1) * CHUNK3D_SIZE; x++) {
			if (x > Map::MaxX() || y > Map::MaxY()) continue;
			builder.Build(TileXY(x, y));
		}
	}
}

static void DrawSaloon(Shapes &m, uint32_t seed)
{
	static constexpr std::array<Colour3D,5> palette{0x71322C,0x315456,0x324059,0xD4BA85,0x475641};
	Colour3D paint = palette[seed%palette.size()], chrome{0xD2C9B5};
	m.Box(-0.15f,-0.062f,0.15f,0.062f,0.029f,0.081f,paint);
	m.Box(-0.096f,-0.056f,0.06f,0.056f,0.08f,0.125f,{0x31414A});
	m.Box(-0.092f,-0.058f,0.059f,0.058f,0.122f,0.14f,paint);
	m.Box(-0.084f,-0.046f,0.05f,0.046f,0.135f,0.148f,paint);
	m.Box(-0.03f,-0.059f,-0.019f,0.059f,0.079f,0.127f,paint);
	m.Box(0.052f,-0.047f,0.157f,0.047f,0.074f,0.093f,paint);
	m.Box(0.154f,-0.028f,0.162f,0.028f,0.045f,0.091f,chrome);
	for (float end : {-1.f,1.f}) {
		float a = end*0.154f;
		m.Box(a-0.01f,-0.068f,a+0.01f,0.068f,0.029f,0.042f,chrome);
		float b = end*0.049f;
		m.Box(0.149f,b-0.011f,0.166f,b+0.011f,0.058f,0.079f,{0xFFF0C3});
		m.Box(-0.154f,b-0.011f,-0.143f,b+0.011f,0.056f,0.073f,{0xBD3020});
		for (float axle : {-0.096f,0.093f}) {
			Vec3 centre{axle,end*0.069f,0.035f}, n{0,end,0};
			for (int k = 0; k < 10; ++k) {
				auto rim = [&](int i) { return Vec3{std::cos(i*0.628319f),0,std::sin(i*0.628319f)}; };
				Vec3 a = rim(k), b = rim(k+1);
				m.Quad(centre+a*0.035f,centre+b*0.035f,centre+b*0.014f,centre+a*0.014f,DARK,n);
				m.Quad(centre+a*0.014f,centre+b*0.014f,centre,centre,chrome,n);
			}
		}
	}
}

/** Each animal alternates between cropping grass and looking around. */
static void Graze(Shapes &m, Vec3 foot, float heading, float size, uint32_t seed)
{
	int period = 204+seed%168;
	float phase = ((TimerGameTick::counter+seed)%period)*(6.2831853f/period);
	float graze = Clamp(0.94f+1.54f*std::sin(phase),0.f,1.f);
	graze = graze*graze*(3-2*graze)*(0.94f+0.06f*std::cos(phase*9));
	heading += 0.21f*std::sin(phase+0.5f);
	Vec3 forward{std::cos(heading),std::sin(heading),0};
	Vec3 side{-forward.y,forward.x,0}, up{0,0,1};
	auto point = [&](float u, float v, float h) { return foot+(forward*u+side*v+up*h)*size; };
	auto oval = [&](Vec3 centre, float length, float width, float height, Colour3D colour, int slices) {
		auto vertex = [&](float a, float h) {
			float r = std::sqrt(std::max(0.f,1-h*h));
			Vec3 u = forward*(std::cos(a)*r), v = side*(std::sin(a)*r);
			m.Add(centre+(u*length+v*width+up*(height*h))*size, u+v+up*h, colour);
		};
		constexpr float levels[] = {-1,-0.55f,0.38f,1};
		for (int i = 0; i < slices; ++i) {
			float a = i*6.283185f/slices, b = (i+1)*6.283185f/slices;
			for (int j = 0; j < 3; ++j) {
				vertex(a,levels[j]); vertex(b,levels[j]);
				vertex(b,levels[j+1]); vertex(a,levels[j+1]);
			}
		}
	};
	Colour3D wool{0xFFF2D4}, face{0x47372D};
	m.material = Material3D::Plant;
	for (float end : {-1.f,1.f}) for (float sign : {-1.f,1.f}) {
		Vec3 p = point(end*0.052f,sign*0.033f,0);
		m.Round(p.x,p.y,p.z,p.z+0.067f*size,0.009f*size,0.014f*size,4,face);
	}
	m.material = Material3D::Fleece;
	oval(point(0,0,0.083f),0.099f,0.065f,0.062f,wool,9);
	oval(point(0.068f,0,0.111f-0.033f*graze),0.048f,0.051f,0.05f,wool,6);
	m.material = Material3D::Plant;
	float h = 0.127f-0.082f*graze;
	oval(point(0.102f+0.013f*graze,0,h),0.038f,0.032f,0.039f,face,7);
	for (float sign : {-1.f,1.f}) {
		Vec3 ear = point(0.093f,sign*0.053f,h+0.018f);
		m.Flat(point(0.08f,0,h+0.02f),point(0.114f,0,h+0.019f),ear,ear,face);
	}
}

/** Use one continuous two-lane circuit per flat stretch of village street.
 * Recheck the road on the game thread so edits never leave a stale route. */
static void DrawTraffic(Shapes &m, const Activity3D &item, const Vec3 &origin)
{
	bool x = item.along_x;
	TileIndex tile = TileXY(uint(item.point.x),uint(item.point.y));
	auto road = [&](int i) {
		TileIndex t = TileAddWrap(tile,x ? i : 0,x ? 0 : i);
		if (t == INVALID_TILE || !IsNormalRoadTile(t) || HasRoadWorks(t) || IsBridgeAbove(t) ||
				GetDisallowedRoadDirections(t).Any() || !IsTileFlat(t) || TileHeight(t) != TileHeight(tile)) return false;
		RoadBits bits = GetRoadBits(t,RoadTramType::Road);
		if (bits.Test(RoadBit::SW) && bits.Test(RoadBit::NE)) return x;
		return !x && bits.Test(RoadBit::NW) && bits.Test(RoadBit::SE);
	};
	if (!road(0)) return;
	int last = 0;
	/* Keep the entire route in the same cached chunk as its anchor. */
	constexpr int span = CHUNK3D_SIZE/2;
	int block = (x ? TileX(tile) : TileY(tile))%span;
	if (block > 0 && road(-1)) return;
	while (last < span-1-block && road(last+1)) ++last;
	if (last == 0) return;
	uint32_t seed = item.seed;
	constexpr float lane = 0.127f, bend = lane*3.14159265f;
	float length = last+0.26f;
	int period = int(2*(length+bend)*(47+seed%23));
	float phase = ((TimerGameTick::counter+seed)%period)*(2.f/period);
	bool back = phase >= 1;
	float travel = (phase-int(back))*(length+bend);
	float angle = std::max(0.f,travel-length)/lane;
	float along = std::min(length,travel)+lane*std::sin(angle);
	float lateral = lane*std::cos(angle);
	if (back) {
		along = length-along;
		lateral = -lateral;
		angle += 3.14159265f;
	}
	along -= 0.13f;
	int index = int(along+0.5f);
	TileIndex current = TileAddWrap(tile,x ? index : 0,x ? 0 : index);
	if (HasVehicleOnTile(current,[](const Vehicle *v) { return v->type == VehicleType::Road; })) return;
	float side = _settings_game.vehicle.road_side == RoadVehicleDrivingSide::Right ? 1.f : -1.f;
	Vec3 offset = x ? Vec3{along,side*lateral,0} : Vec3{-side*lateral,along,0};
	m.origin = item.point+offset-origin;
	m.base = m.origin.z;
	m.Rotate((x ? 0.f : 1.5707963f)-angle*side);
	m.material = Material3D::Vehicle;
	DrawSaloon(m,seed);
	m.Rotate(0);
}

/** Local +X is forward. Plant the feet on the pavement and swing opposing
 * limbs in phase with distance travelled. */
static void DrawPedestrian(Shapes &m, uint32_t seed, float swing, float pace, bool luggage, float wave)
{
	static constexpr std::array<Colour3D,8> coats{0x324658,0x96402F,0xC19B5F,0x426356,0x7B4658,0x49516B,0x594537,0xB67536};
	static constexpr std::array<Colour3D,4> skin{0xE2B284,0xAC724A,0xCB946C,0x885735};
	Colour3D coat = coats[seed%coats.size()], face = skin[(seed/13)%skin.size()], trousers{0x303841};
	float h = 0.94f+0.12f*Random01(seed,71);
	auto limb = [&](Vec3 a,Vec3 b,float r,Colour3D colour) {
		Vec3 across{0,r,0}, edge = (b-a).Cross(across).Normalized()*r;
		for (float sign : {-1.f,1.f}) {
			Vec3 u = across*sign, v = edge*sign;
			m.Quad(a+u-edge,b+u-edge,b+u+edge,a+u+edge,colour,u.Normalized());
			m.Quad(a+v-across,b+v-across,b+v+across,a+v+across,colour,v.Normalized());
		}
	};
	float hip = 0.079f*h+0.004f*std::abs(swing);
	for (float side : {-1.f,1.f}) {
		float stride = swing*side, foot = stride*0.035f;
		float y = 0.012f*side, lift = std::max(0.f,-side*pace)*0.013f;
		Vec3 knee{0.018f*stride+lift,y,hip*0.55f};
		limb({0,y,hip},knee,0.01f,trousers);
		limb(knee,{foot,y,0.009f+lift},0.009f,trousers);
		m.Box(foot-0.01f,y-0.01f,foot+0.018f,y+0.01f,lift,lift+0.013f,DARK);
		float hand = luggage && side > 0 ? 0 : -stride*0.029f;
		if (side < 0 && wave > 0) {
			Vec3 elbow{0.013f,-0.052f,hip+0.025f+wave*0.036f};
			Vec3 palm{0.017f,-0.052f-wave*0.016f,hip-0.006f+wave*0.102f};
			limb({0,-0.024f,hip+0.048f},elbow,0.009f,coat);
			limb(elbow,palm,0.008f,coat);
			m.Box(palm.x-0.009f,palm.y-0.009f,palm.x+0.009f,palm.y+0.009f,palm.z-0.009f,palm.z+0.009f,face);
			continue;
		}
		limb({0,side*0.024f,hip+0.048f},{hand,side*0.032f,hip-0.002f},0.009f,coat);
		m.Box(hand-0.008f,side*0.032f-0.008f,hand+0.008f,side*0.032f+0.008f,hip-0.012f,hip,face);
	}
	m.Round(0,0,hip-0.012f,hip+0.052f,0.027f,0.026f,7,coat);
	m.Round(0.004f,0,hip+0.054f,hip+0.092f,0.018f,0.021f,7,face);
	m.Round(0,0,hip+0.082f,hip+0.105f,0.022f,0.016f,7,seed%2 ? DARK : Colour3D{0x65402D});
	if (seed%3 != 0) m.Round(0,0,hip+0.084f,hip+0.092f,0.033f,0.029f,8,seed%2 ? DARK : Colour3D{0xC9AB76});
	if (luggage) {
		m.Box(-0.027f,0.027f,0.027f,0.053f,hip-0.053f,hip-0.012f,{0x79422A});
		for (float a : {-0.015f,0.015f}) m.Box(a-0.004f,0.023f,a+0.004f,0.056f,hip-0.053f,hip-0.009f,{0xBF965E});
	}
}

/** The throw bar moves the two tapered tongues together. A train already on
 * the turnout holds its route even after the reservation has been released. */
static void DrawPoints(Shapes &m, const Activity3D &item, const Vec3 &origin)
{
	TileIndex t = TileXY(uint(item.point.x),uint(item.point.y));
	if (!IsPlainRailTile(t)) return;
	TrackBits route = GetRailReservationTrackBits(t);
	for (const Vehicle *v : VehiclesOnTile(t)) {
		if (v->type == VehicleType::Train) route |= Train::From(v)->track;
	}
	m.origin = item.point-origin-Vec3{0.5f,0.5f,0};
	m.base = m.origin.z;
	m.Rotate(0);
	for (Track track : GetTrackBits(t)) {
		if (track < Track::Upper) continue;
		auto [a,b] = TrackEnds(track);
		for (Vec3 toe : {a,b}) {
			Vec3 along = RailEdgeNormal(toe)*-1;
			if (!HasTrack(t,along.x != 0 ? Track::X : Track::Y)) continue;
			Vec3 across = RailEdgeNormal((toe.x == a.x && toe.y == a.y) ? b : a);
			float shift = route.Test(track) ? -0.013f : 0.013f;
			auto pos = [&](float u,float v,float z) { return toe+along*u+across*v+Vec3{0,0,z}; };
			m.material = Material3D::Track;
			m.Flat(pos(0.108f,-0.14f+shift,0.044f),pos(0.133f,-0.14f+shift,0.044f),
					pos(0.133f,0.14f+shift,0.044f),pos(0.108f,0.14f+shift,0.044f),DARK);
			m.material = Material3D::Steel;
			for (float sign : {-1.f,1.f}) {
				float tip = sign*0.055f+shift;
				float heel = sign*0.067f+0.025f;
				m.Flat(pos(0.055f,tip-0.003f,0.059f),pos(0.31f,heel-0.009f,0.059f),
						pos(0.31f,heel+0.009f,0.059f),pos(0.055f,tip+0.003f,0.059f),STEEL);
			}
		}
	}
	m.material = Material3D::Vehicle;
}

/** These figures have no effect on orders, passenger counts or pathfinding. */
void DrawActivity3D(const std::vector<Activity3D> &activity, const Vec3 &origin, Mesh3D &mesh, Mesh3D &steam, const Season3D &season)
{
	using Kind = Activity3D::Kind;
	Shapes m(mesh), smoke(steam);
	m.material = Material3D::Vehicle;
	smoke.material = Material3D::Steam;
	const Vec3 eye = _view3d.camera.Eye();
	for (const auto &item : activity) {
		if (item.kind == Kind::Lamp) continue;
		Vec3 delta = item.point-eye;
		if (delta.Dot(delta) > (item.kind == Kind::Traffic ? 35*35 : 24*24)) continue;
		uint32_t seed = item.seed;
		if (item.kind == Kind::Deciduous || item.kind == Kind::FloweringTree) {
			float bloom = item.kind == Kind::FloweringTree ? season.blossom : 0;
			float intensity = bloom+season.autumn*(1-season.bare);
			if (intensity < 0.02f || delta.Dot(delta) > 16*16) continue;
			/* The seasonal source is attached to the crown in world space.
			 * Stagger the release, flutter, and landing of individual leaves. */
			m.Rotate(0);
			m.origin = item.point-origin;
			m.base = m.origin.z;
			for (int k = 0; k < 6; ++k) {
				uint32_t h = Hash(seed,k,674);
				int period = 115+h%82;
				float age = ((TimerGameTick::counter+h)%period)/float(period);
				float phase = age*16+float(h%91);
				float radius = (bloom > 0 ? 0.021f : 0.033f)*intensity*std::sin(age*3.141593f);
				Vec3 p{0.33f*(Random01(h,1)-0.5f)+0.51f*age+0.065f*std::sin(phase),
						0.53f*(Random01(h,2)-0.5f)+0.14f*age+0.07f*std::cos(phase),-age*0.58f};
				Vec3 a{std::cos(phase)*radius,std::sin(phase)*radius,0};
				Vec3 b{-a.y*0.52f,a.x*0.52f,radius*std::sin(phase*1.41f)};
				Colour3D tint = bloom > 0 ? Colour3D{0xFFD8E1} : Colour3D{h%2 ? 0xDB5720u : 0xF9B831u};
				m.Flat(p-a,p-b,p+a,p+b,tint);
			}
			continue;
		}
		if (item.kind == Kind::Points) {
			DrawPoints(m,item,origin);
			continue;
		}
		if (item.kind == Kind::Traffic) {
			DrawTraffic(m,item,origin);
			continue;
		}
		if (item.kind == Kind::Pasture) {
			m.Rotate(0);
			m.origin = item.point-origin;
			m.base = m.origin.z;
			float heading = Random01(seed,152)*6.283185f;
			Graze(m,{-0.11f,-0.08f,0},heading,1.f,seed);
			Graze(m,{0.28f,0.03f,0},heading+1.23f,0.92f,Hash(seed,2));
			if (Random01(seed,153) < 0.71f) Graze(m,{-0.04f,0.29f,0},heading-0.83f,0.72f,Hash(seed,3));
			m.material = Material3D::Vehicle;
			continue;
		}
		if (item.kind == Kind::Chimney) {
			Vec3 view = delta.Normalized()*-1;
			Vec3 side = Vec3{-view.y,view.x,0}.Normalized();
			for (int k = 0; k < 6; ++k) {
				float age = ((TimerGameTick::counter+seed+24*k)%144)/144.f;
				float wind = age*age*0.36f;
				float radius = 0.058f+age*0.177f;
				smoke.origin = item.point-origin+Vec3{wind+0.023f*std::sin(age*12),0.38f*wind,age*0.62f};
				Vec3 right = side*radius, up = view.Cross(right);
				uint32_t alpha = 64+uint32_t(191*age);
				smoke.Add(right*-1-up,view,{alpha});
				smoke.Add(right-up,view,{0xFF0000u|alpha});
				smoke.Add(right+up,view,{0xFFFF00u|alpha});
				smoke.Add(up-right,view,{0x00FF00u|alpha});
			}
			continue;
		}
		bool waiting = item.kind == Kind::Waiting;
		int period = 216+int(seed%72);
		float phase = ((TimerGameTick::counter+seed)%period)*6.2831853f/period;
		float base = item.along_x ? 0 : 1.570796f;
		float range = 0.253f;
		float wave = 0;
		if (item.kind == Kind::Platform || waiting) {
			TileIndex tile = TileXY(uint(item.point.x),uint(item.point.y));
			if (!IsRailStationTile(tile)) continue;
			if (waiting) {
				bool train = HasVehicleOnTile(tile,[](const Vehicle *v) { return v->type == VehicleType::Train; });
				float position = item.along_x ? item.point.x : item.point.y;
				if (train && position-std::floor(position) < 0.5f) wave = 0.79f+0.21f*std::sin(phase*8);
				range = 0;
			} else {
				/* Stagger walkers along connected platforms across chunk boundaries. */
				auto connected = [&](int i) {
					TileIndex t = TileAddWrap(tile,item.along_x ? i : 0,item.along_x ? 0 : i);
					return t != INVALID_TILE && IsCompatibleTrainStationTile(t,tile) && IsTileFlat(t) && TileHeight(t) == TileHeight(tile);
				};
				int left = 0, right = 0;
				while (left < 12 && connected(-left-1)) ++left;
				while (right < 12 && connected(right+1)) ++right;
				range = (left+right == 0 ? 0.22f : 0.11f)+0.5f*(left+right);
				period = int(1060*range);
				phase = ((TimerGameTick::counter+uint64_t(left)*period/(left+right+1))%period)*6.2831853f/period;
				float centre = (right-left)*0.5f;
				m.origin = item.point-origin+(item.along_x ? Vec3{centre,0,0} : Vec3{0,centre,0});
			}
		}
		float offset = range*std::sin(phase);
		if (item.kind == Kind::Platform) {
			float passing = 0.029f*Clamp(std::cos(phase)*5,-1.f,1.f);
			m.origin = m.origin+(item.along_x ? Vec3{0,passing,0} : Vec3{passing,0,0});
		}
		if (item.kind != Kind::Platform) m.origin = item.point-origin;
		m.origin = m.origin+(item.along_x ? Vec3{offset,0,0} : Vec3{0,offset,0});
		m.base = m.origin.z;
		float speed = std::cos(phase);
		float turn = waiting ? (item.along_x ? 1.570796f : 0)+0.23f*std::sin(phase) :
				base+1.570796f*(1-Clamp(speed*5,-1.f,1.f));
		m.Rotate(turn);
		float walk = offset*44.f*(speed < 0 ? -1 : 1);
		float stride = waiting ? 0 : std::min(1.f,std::abs(speed)*3);
		DrawPedestrian(m,seed,std::sin(walk)*stride,std::cos(walk)*stride,(waiting || item.kind == Kind::Platform) && seed%2 == 0,wave);
	}
}

/** Small formations cross the map on staggered, world-anchored flight paths.
 * Each wing has a shoulder and a trailing tip that lags the downstroke. */
void DrawBirds3D(const Vec3 &origin, Mesh3D &mesh)
{
	const Vec3 target = _view3d.camera.target;
	Shapes m(mesh);
	m.material = Material3D::Vehicle;
	float clock = (TimerGameTick::counter%240000)*(MILLISECONDS_PER_TICK*0.001f);
	for (int row = int(target.y/10)-2; row <= int(target.y/10)+2; ++row) {
		uint32_t seed = Hash(row,74);
		float drift = (TimerGameTick::counter%720)/30.f+Random01(seed,21)*24;
		bool reverse = seed%2;
		float lead = (reverse ? -drift : drift);
		int column = int(std::floor((target.x-lead)/24));
		for (int i = column-1; i <= column+1; ++i) {
			float x = i*24+lead;
			float y = row*10+2+2.1f*std::sin(0.31f*x+row);
			if (std::abs(x-target.x)>16 || std::abs(y-target.y)>16) continue;
			auto ground = [&](int a) {
				return GetSlopePixelZOutsideMap(a*TILE_SIZE,int((row*10+2+2.1f*std::sin(0.31f*a+row))*TILE_SIZE))/float(TILE_SIZE);
			};
			int a = int(std::floor(x/3))*3;
			float t = (x-a)/3;
			t = t*t*(3-2*t);
			float z = 2.45f+ground(a)*(1-t)+ground(a+3)*t+0.19f*std::sin(x*1.1f);
			float heading = std::atan(0.651f*std::cos(0.31f*x+row))+(reverse ? 3.141593f : 0);
			m.Rotate(heading);
			for (int k = 0; k < 3+int(seed%3); ++k) {
				float back = -0.36f*((k+1)/2), side = (k%2 ? -1 : 1)*back*0.91f;
				m.origin = Vec3{x+back*m.cos-side*m.sin,y+back*m.sin+side*m.cos,z+0.09f*std::sin(clock*2+k)}-origin;
				m.base = m.origin.z;
				float phase = clock*15.1f+k*1.7f;
				float beat = Clamp(0.55f+std::sin(clock*1.3f+k*0.41f),0.f,1.f);
				Colour3D belly{0xE2DFCF}, wing{0x525562}, tip{0x232A32};
				m.Box(-0.06f,-0.017f,0.07f,0.017f,-0.014f,0.014f,belly);
				m.Box(0.054f,-0.014f,0.088f,0.014f,0,0.026f,wing);
				m.Flat({-0.1f,-0.04f,0.012f},{-0.1f,0.04f,0.012f},{-0.029f,0,0},{-0.029f,0,0},tip);
				for (float sign : {-1.f,1.f}) {
					float lift = 0.18f+beat*0.86f*std::sin(phase);
					float sweep = -0.15f+beat*0.96f*std::sin(phase-0.94f);
					Vec3 elbow{0.018f,sign*0.105f*std::cos(lift),0.105f*std::sin(lift)};
					Vec3 end = elbow+Vec3{-0.084f,sign*0.12f*std::cos(sweep),0.12f*std::sin(sweep)};
					Vec3 edge = elbow-Vec3{0.063f,0,0};
					m.Flat({0.048f,0,0},elbow,edge,{-0.039f,0,0},wing);
					m.Flat(elbow,end,end,edge,tip);
				}
			}
		}
	}
}

/* ---- Vehicles ---- */

/** Where a vehicle is shown; it moves there smoothly. */
struct ShownVehicle {
	Vec3 pos;
	float angle;
	uint32_t seen;
	float wheel_angle = 0;
	Vec3 filtered = pos; ///< Before drawbar constraints.
	float heading = angle;
	float curvature = 0;
	int neighbours = 0;
	float last_shift = 0;
	float speed = 0;
	float pitch = 0;
	float bounce = 0;
	float travel = 0;
	float shift = 0; ///< Distance along the rail in the direction of travel.

};

static std::unordered_map<uint32_t, ShownVehicle> _shown_vehicles;
static uint32_t _vehicle_frame = 0;

/** Angle of a direction; 0 is along the x axis. */
static float DirectionAngle(Direction dir)
{
	/* South-west is along x, south-east along y. */
	return (to_underlying(Direction::SW) - to_underlying(dir)) * 0.7853982f;
}

/** Get where a vehicle is shown. */
Vec3 GetVehiclePosition3D(const Vehicle *v)
{
	if (auto it = _shown_vehicles.find(v->index.base()); it != _shown_vehicles.end()) return it->second.pos;
	return {static_cast<float>(v->x_pos) / TILE_SIZE, static_cast<float>(v->y_pos) / TILE_SIZE, static_cast<float>(v->z_pos) / TILE_SIZE};
}

/** Fit the visible part of each consist to the curved track. The simulation
 * steps in tile coordinates, so a curved segment can cover more rail than
 * the same number of steps on a straight. Never feed corrections back into
 * the position filter or a stationary train will creep. */
static void FitCarriages(const std::vector<const Train *> &cars, float dt)
{
	struct Joint {
		ShownVehicle *a, *b;
		float excess; ///< Signed spacing error in the direction of travel.
	};
	std::vector<Joint> joints;
	joints.reserve(cars.size());
	for (const Train *car : cars) {
		const Train *next = car->Next();
		if (next == nullptr || car->vehstatus.Test(VehState::Crashed)) continue;
		auto it = _shown_vehicles.find(next->index.base());
		if (it == _shown_vehicles.end() || it->second.seen != _vehicle_frame) continue;
		auto &a = _shown_vehicles.at(car->index.base());
		auto &b = it->second;
		Vec3 d = a.filtered-b.filtered;
		float distance = std::hypot(d.x,d.y);
		float spacing = (car->gcache.cached_veh_length+next->gcache.cached_veh_length)/32.f;
		if (distance < spacing*0.65f || distance > spacing*1.85f || std::abs(d.z) > 0.35f) continue;
		float turn = std::remainder(a.heading-b.heading,6.2831853f);
		if (std::abs(turn) > 1.5f) continue;
		/* Estimate signed curvature at each bogie from adjacent tangents.
		 * Leave clearance for the buffers on the inside of a bend. */
		float along = d.x*std::cos(a.heading)+d.y*std::sin(a.heading);
		if (std::abs(along) < distance*0.5f) continue;
		float direction = std::copysign(1.f,along);
		float bend = Clamp(direction*turn/distance,-2.f,2.f);
		for (auto *pose : {&a,&b}) {
			pose->curvature += bend;
			++pose->neighbours;
		}
		float clearance = std::max(0.f,0.11f*std::abs(turn)-0.02f);
		joints.push_back({&a,&b,direction*(distance-spacing-clearance)});
	}

	/* Share the error between neighbours. Bound displacement on long trains
	 * so the last car stays near its actual track and tunnel portal. */
	for (int pass = 0; pass < 6; ++pass) {
		for (const auto &j : joints) {
			float correction = (j.excess+j.a->shift-j.b->shift)*0.5f;
			j.a->shift = Clamp(j.a->shift-correction,-0.32f,0.32f);
			j.b->shift = Clamp(j.b->shift+correction,-0.32f,0.32f);
		}
	}
	for (const Train *car : cars) {
		auto &p = _shown_vehicles.at(car->index.base());
		if (p.neighbours) p.curvature /= p.neighbours;
		/* Move along the local arc using its midpoint tangent. */
		float turn = p.curvature*p.shift;
		float mid = p.heading+turn*0.5f;
		p.angle = p.heading+turn;
		p.pos = p.filtered+Vec3{std::cos(mid),std::sin(mid),0}*p.shift;
		float distance = p.travel+p.shift-p.last_shift;
		p.last_shift = p.shift;
		p.wheel_angle = std::remainder(p.wheel_angle+distance/0.058f,6.2831853f);
		float speed = dt > 0 ? std::min(1.f,std::abs(distance)/dt) : 0;
		p.speed += (speed-p.speed)*(1-std::exp(-dt*12));
		p.bounce = 0.005f*p.speed*std::sin(p.wheel_angle);
	}
}

/** Draws a vehicle; x is forward. */
class VehicleBuilder {
public:
	explicit VehicleBuilder(Mesh3D &mesh) : s(mesh) { s.material = Material3D::Vehicle; }

	Shapes s;
	const Vec3 eye = _view3d.camera.Eye();
	Colour3D colour, second;

	void Wheels(float l, float w, float z)
	{
		s.Box(-l * 0.8f, -w * 0.7f, l * 0.8f, w * 0.7f, 0.02f, z, DARK);
	}

	void Cargo(const Vehicle *v, float l, float w, float z0, float z1)
	{
		const CargoSpec *cargo = CargoSpec::Get(v->cargo_type);
		float full = v->cargo_cap == 0 ? 0 : static_cast<float>(v->cargo.StoredCount()) / v->cargo_cap;
		if (cargo->classes.Any({CargoClass::Passengers, CargoClass::Mail})) {
			Colour3D body = cargo->classes.Test(CargoClass::Mail) ? colour : Colour3D{0xF6EEDC};
			s.Box(-l, -w, l, w, z0, z1, body, second.Mix(DARK, 0.4f));
			s.Box(-l * 1.004f, -w * 1.02f, l * 1.004f, w * 1.02f, z0, z0 + 0.045f, colour);
			if (cargo->classes.Test(CargoClass::Passengers)) s.Box(-l * 0.92f, -w * 1.02f, l * 0.92f, w * 1.02f, z0 + 0.075f, z0 + 0.14f, DARK.Mix(GLASS, 0.35f));
		} else if (cargo->classes.Test(CargoClass::Liquid)) {
			Colour3D c = colour.Mix({0xD5DDE0}, 0.5f);
			s.Box(-l, -w * 0.75f, l, w * 0.75f, z0, z1 - 0.03f, c);
			s.Box(-l * 0.95f, -w * 0.95f, l * 0.95f, w * 0.95f, z0 + 0.03f, z1 - 0.065f, c);
			s.Box(-0.05f, -0.04f, 0.05f, 0.04f, z1 - 0.03f, z1, DARK);
		} else if (cargo->classes.Any({CargoClass::Express, CargoClass::Armoured, CargoClass::Refrigerated, CargoClass::Covered})) {
			s.Box(-l, -w, l, w, z0, z1, colour.Mix({0xE8DCC6}, 0.4f), colour.Shaded(0.75f));
			s.Box(-0.06f, -w * 1.02f, 0.06f, w * 1.02f, z0 + 0.02f, z1 - 0.03f, colour.Shaded(0.7f));
		} else {
			/* Open wagon with what is in it. */
			float rim = z0 + (z1 - z0) * 0.55f;
			s.Box(-l, -w, l, w, z0, rim, colour.Shaded(0.85f), DARK);
			if (full > 0) {
				Colour3D load = FromPalette(cargo->legend_colour).Mix(DARK, 0.15f);
				float h = rim - 0.02f + full * 0.09f;
				s.Box(-l * 0.9f, -w * 0.85f, l * 0.9f, w * 0.85f, rim - 0.02f, h, load);
				s.Box(-l * 0.6f, -w * 0.5f, l * 0.6f, w * 0.5f, h, h + full * 0.04f, load.Shaded(1.1f));
			}
		}
	}

	/* Extrude a circular section along the vehicle. Restrict roof sections to
	 * the upper arc so the eaves meet the sides of the coach. */
	void Barrel(float a, float b, float z, float w, float h, Colour3D paint, bool roof)
	{
		int steps = roof ? 10 : 20;
		auto point = [&](int i) {
			float angle = (roof ? 3.141593f : 6.283185f) * i / steps;
			return Vec3{0, w * std::cos(angle), z + h * std::sin(angle)};
		};
		for (int i = 0; i < steps; ++i) {
			Vec3 p = point(i), q = point(i + 1);
			auto normal = [&](Vec3 v) { return Vec3{0, v.y/(w*w), (v.z-z)/(h*h)}.Normalized(); };
			Vec3 x{a, 0, 0}, y{b, 0, 0};
			s.Add(x+p, normal(p), paint);
			s.Add(y+p, normal(p), paint);
			s.Add(y+q, normal(q), paint);
			s.Add(x+q, normal(q), paint);
			s.Quad(x+p, x+q, {a,0,z}, {a,0,z}, paint, {-1,0,0});
			s.Quad(y+p, y+q, {b,0,z}, {b,0,z}, paint, {1,0,0});
		}
	}

	/** Quartered steam drivers with a shared coupling rod on each side. */
	void Drivers(float spacing, float angle)
	{
		const Colour3D steel{0xC5BBAD}, red{0xA03726};
		for (float side : {-1.f, 1.f}) {
			Vec3 n{0, side, 0};
			float phase = -angle + (side > 0 ? 1.570796f : 0);
			float dx = 0.032f * std::cos(phase), z = 0.112f + 0.032f * std::sin(phase);
			float y = side * 0.134f;
			for (float x : {-spacing, 0.f, spacing}) {
				Vec3 centre{x, side * 0.109f, 0.112f};
				auto radial = [&](float a) { return Vec3{std::cos(a), 0, std::sin(a)}; };
				for (int i = 0; i < 16; ++i) {
					Vec3 a = radial(i*0.392699f), b = radial((i+1)*0.392699f);
					Vec3 tread = n*0.036f;
					s.Quad(centre+a*0.058f,centre+b*0.058f,centre+b*0.058f-tread,centre+a*0.058f-tread,{0x686360},(a+b).Normalized());
					s.Quad(centre+a*0.058f, centre+b*0.058f, centre+b*0.047f, centre+a*0.047f, steel, n);
					s.Quad(centre+a*0.047f, centre+b*0.047f, centre, centre, DARK, n);
					if (i % 2 == 0) {
						Vec3 u = radial(phase+i*0.392699f), t{-u.z*0.006f, 0, u.x*0.006f};
						Vec3 p = centre + n*0.011f, q = p + u*0.048f;
						s.Quad(p-t, p+t, q+t, q-t, red, n);
					}
				}
				s.Box(x-0.014f,y-0.009f,x+0.014f,y+0.009f,0.098f,0.126f,red);
				s.Box(x+dx-0.011f,y-0.014f,x+dx+0.011f,y+0.014f,z-0.012f,z+0.012f,{0xC38A47});
			}
			s.Box(dx-spacing,y-0.008f,dx+spacing,y+0.008f,z-0.007f,z+0.007f,steel);
			/* Slider crank: constrain the crosshead to the cylinder axis while
			 * preserving the length of the main rod through the whole stroke. */
			float rod = spacing*0.91f;
			float rise = z-0.112f;
			float slider = dx+std::sqrt(rod*rod-rise*rise);
			Vec3 pin{dx,y+side*0.013f,z}, head{slider,pin.y,0.112f};
			Vec3 edge = n.Cross(head-pin).Normalized()*0.008f;
			s.Quad(pin-edge,head-edge,head+edge,pin+edge,{0xE2DFD3},n);
			s.Box(slider-0.012f,pin.y-0.007f,slider+0.012f,pin.y+0.007f,0.1f,0.124f,steel);
			s.Box(slider,pin.y-0.004f,spacing*1.43f,pin.y+0.004f,0.108f,0.116f,steel);
		}
	}

	/** A cab with a raked two-pane screen and rolled shoulders. The end
	 * sections narrow towards the nose, leaving room for the buffers. */
	void PoweredCab(float l, float w, Colour3D paint, bool electric, bool close)
	{
		Colour3D slate{0x414953}, cream{0xFFF0CB}, glass{0x203C49};
		struct Section { float x, width, sill, roof; };
		Section body{-l,w,0.184f,0.292f}, shoulder{0.58f*l,w,0.184f,0.292f};
		Section brow{0.80f*l,w*0.91f,0.184f,0.276f}, nose{l,w*0.76f,0.184f,0.19f};
		auto ring = [](Section t) {
			float x = t.x, w = t.width, z = t.roof, h = (z-t.sill)*0.27f;
			return std::array<Vec3,10>{{
				{x,-w*0.87f,0.11f},{x,-w,0.137f},{x,-w,t.sill},{x,-w*0.95f,z},
				{x,-w*0.68f,z+h},{x,0,z+h*1.35f},{x,w*0.68f,z+h},
				{x,w*0.95f,z},{x,w,t.sill},{x,w,0.137f}}};
		};
		Vec3 inside{0,0,0.17f};
		auto skin = [&](Section a, Section b, bool front) {
			auto u = ring(a), v = ring(b);
			for (uint j = 0; j < u.size(); ++j) {
				uint k = (j+1)%u.size();
				Vec3 n = (v[j]-u[j]).Cross(u[k]-u[j]).Normalized();
				if (n.Dot(u[j]-inside) < 0) n = n * -1;
				bool roof = j >= 3 && j <= 6;
				bool screen = front && (j == 4 || j == 5);
				if (screen) s.material = Material3D::Pane;
				s.Quad(u[j],v[j],v[k],u[k],screen ? glass : roof && !front ? slate : j == 9 ? DARK : paint,n);
				s.material = Material3D::Vehicle;
			}
		};
		skin(body,shoulder,false);
		skin(shoulder,brow,false);
		skin(brow,nose,true);
		for (Section end : {body,nose}) {
			auto v = ring(end);
			for (uint j = 0; j < v.size(); ++j) s.Triangle(v[j],v[(j+1)%v.size()],{end.x,0,0.16f},paint,inside);
		}
		s.Box(-l,-w-0.004f,l*0.56f,w+0.004f,0.15f,0.17f,cream);
		s.Box(0.92f*l,-0.096f,l,0.096f,0.104f,0.13f,slate);
		if (!close) return;
		auto a = ring(brow)[5], b = ring(nose)[5];
		Vec3 strip{0,0.006f,0}, lift{0,0,0.007f};
		s.Flat(a-strip+lift,a+strip+lift,b+strip+lift,b-strip+lift,cream);
		for (float side : {-1.f,1.f}) {
			float y = side*(w+0.009f);
			s.material = Material3D::Pane;
			s.Quad({0.21f*l,y,0.194f},{0.64f*l,y,0.194f},{0.57f*l,y,0.274f},{0.21f*l,y,0.274f},glass,{0,side,0});
			s.material = Material3D::Vehicle;
			for (int i = 0; i < 5; ++i) {
				float z = 0.188f+i*0.018f;
				s.Box(-0.77f*l,y-0.008f,0.03f*l,y+0.008f,z,z+0.011f,slate);
			}
		}
		if (electric) {
			s.Box(-0.7f*l,-0.056f,0.31f*l,0.056f,0.32f,0.344f,DARK);
			for (float y : {-0.039f,0.039f}) {
				Vec3 foot{-0.57f*l,y,0.34f}, hinge{0.33f*l,y,0.391f}, shoe{-0.35f*l,y,0.474f};
				Vec3 d{0,0,0.012f};
				s.Quad(foot,hinge,hinge+d,foot+d,{0xB44A33},{0,1,0});
				s.Quad(hinge,shoe,shoe+d,hinge+d,{0xB44A33},{0,1,0});
			}
			s.Box(-0.4f*l,-0.094f,-0.3f*l,0.094f,0.474f,0.49f,DARK);
		} else {
			for (float x : {-0.56f*l,0.f}) s.Round(x,0,0.32f,0.353f,0.051f,0.045f,12,DARK);
		}
	}

	void RailFreight(const Train *v, float l, float w, bool close)
	{
		const CargoSpec *cargo = CargoSpec::Get(v->cargo_type);
		Colour3D paint = colour.Mix({0x633B2B},0.68f);
		if (cargo->classes.Test(CargoClass::Liquid)) {
			Barrel(-l*0.94f,l*0.94f,0.225f,0.106f,0.106f,colour.Mix({0xB6B7AF},0.84f),false);
			s.Round(0,0,0.32f,0.353f,0.043f,0.043f,12,DARK);
			if (close) {
				for (float end : {-1.f,1.f}) {
					float x = l*0.64f*end;
					s.Box(x-0.032f,-w,x+0.032f,w,0.12f,0.162f,DARK);
					Barrel(x-0.01f,x+0.01f,0.225f,0.113f,0.113f,DARK,false);
				}
				for (float x : {-0.033f,0.033f}) s.Box(x-0.005f,-0.122f,x+0.005f,-0.111f,0.12f,0.35f,DARK);
				for (int i = 0; i < 6; ++i) {
					float z = 0.14f+i*0.039f;
					s.Box(-0.034f,-0.13f,0.034f,-0.12f,z,z+0.009f,{0x888983});
				}
			}
			return;
		}

		bool van = cargo->classes.Any({CargoClass::Mail,CargoClass::Express,CargoClass::Armoured,CargoClass::Refrigerated,CargoClass::Covered});
		float rim = van ? 0.29f : 0.225f;
		if (van) {
			if (cargo->classes.Test(CargoClass::Refrigerated)) paint = {0xD6CEBA};
			s.Box(-l,-w,l,w,0.115f,rim,paint);
			Barrel(-l,l,rim,w+0.01f,0.038f,{0x53504C},true);
			if (close) s.Box(-l*0.31f,-w-0.008f,l*0.31f,w+0.008f,0.124f,0.278f,paint.Shaded(0.82f));
		} else {
			s.Box(-l,-w,l,w,0.115f,0.135f,DARK);
			for (float sign : {-1.f,1.f}) {
				float x = sign*l*0.95f, y = sign*(w-0.009f);
				s.Box(-l,y-0.009f,l,y+0.009f,0.13f,rim,paint);
				s.Box(x-l*0.05f,-w+0.018f,x+l*0.05f,w-0.018f,0.13f,rim,paint);
			}
			if (v->cargo_cap && v->cargo.StoredCount()) {
				float full = std::min(1.f,float(v->cargo.StoredCount())/v->cargo_cap);
				Colour3D load = FromPalette(cargo->legend_colour).Mix(DARK,0.38f);
				float z = 0.136f+0.081f*full;
				s.Box(-l*0.9f,-0.10f,l*0.9f,0.10f,0.13f,z,load);
				if (close) for (float i : {-0.55f,0.f,0.55f}) {
					s.Round(i*l,0,z-0.006f,z+full*(0.052f-0.025f*std::abs(i)),std::min(l*0.45f,0.093f),0.025f,9,load);
				}
			}
		}
		if (close) for (float side : {-1.f,1.f}) {
			float y = side*(w+0.008f);
			s.Box(-l,y-0.01f,l,y+0.01f,rim-0.012f,rim,DARK);
			for (float i : {-0.94f,-0.32f,0.32f,0.94f}) s.Box(i*l-0.009f,y-0.009f,i*l+0.009f,y+0.009f,0.115f,rim,DARK);
		}
	}

	void DrawTrain(const Train *v, const ShownVehicle &pose)
	{
		float l = std::max(0.01f, v->gcache.cached_veh_length / 32.0f - 0.016f);
		constexpr float w = 0.118f;
		bool engine = v->IsEngine() || v->IsMultiheaded();
		auto propulsion = Engine::Get(v->engine_type)->VehInfo<RailVehicleInfo>().engclass;
		bool steam = engine && propulsion == EngineClass::Steam;
		bool passenger = !engine && CargoSpec::Get(v->cargo_type)->classes.Test(CargoClass::Passengers);
		Vec3 delta = GetVehiclePosition3D(v) - eye;
		bool close = delta.Dot(delta) < 27 * 27 && l > 0.08f;
		Colour3D paint = colour.Mix(steam ? Colour3D{0x102F29} : Colour3D{0x24394E},steam ? 0.74f : 0.42f);
		Colour3D glass{0x213B47}, trim{0xFFF0CB}, slate{0x414953};
		Shapes chassis = s;
		s.origin.z += pose.bounce;
		s.Box(-l, -0.10f, l, 0.10f, 0.086f, 0.12f, {0x302E2B});
		if (close) for (float end : {-1.f,1.f}) {
			float x = end*(l-0.007f);
			s.Box(x-0.009f,-w,x+0.009f,w,0.088f,0.123f,engine ? Colour3D{0x992C21} : DARK);
			for (float y : {-0.076f,0.076f}) {
				s.Box(x-0.021f,y-0.016f,x+0.021f,y+0.016f,0.092f,0.116f,DARK);
			}
		}
		bool drivers = steam && l > 0.18f && delta.Dot(delta) < 16 * 16;
		/* Keep the wheelsets on the rail while the sprung body moves. */
		Shapes body = s;
		s = chassis;
		if (drivers) this->Drivers(0.65f*l, pose.wheel_angle);
		for (float end : {-1.f, 1.f}) {
			float pivot = end*l*0.63f;
			float yaw = steam ? 0.f : pose.curvature*pivot;
			float offset = 0.5f*yaw*pivot;
			s.origin = chassis.origin+Vec3{chassis.cos*pivot-chassis.sin*offset,
					chassis.sin*pivot+chassis.cos*offset,chassis.pitch*pivot};
			s.Rotate(pose.angle+yaw);
			s.Box(-l*0.29f, -0.082f, l*0.29f, 0.082f, 0.052f, 0.095f, DARK);
			if (!close || drivers) continue;
			for (float axle : {-l*0.18f, l*0.18f}) {
				for (float side : {-1.f, 1.f}) {
					Vec3 centre{axle,side*0.094f,0.095f};
					auto rim = [&](float angle) { return centre + Vec3{0.04f*std::cos(angle),0,0.04f*std::sin(angle)}; };
					for (int i = 0; i < 16; ++i) {
						Vec3 a = rim(i*0.392699f), b = rim((i+1)*0.392699f);
						Vec3 tread{0,side*0.022f,0};
						s.Quad(a,b,b-tread,a-tread,{0x807970},((a+b)*0.5f-centre).Normalized());
						s.Quad(a,b,centre,centre,{0x242528},{0,side,0});
					}
					s.Box(axle-0.013f,centre.y-0.01f,axle+0.013f,centre.y+0.01f,0.084f,0.106f,{0x80776B});
				}
			}
		}
		s = body;
		if (!engine && !passenger) {
			this->RailFreight(v,l,w,close);
			return;
		}
		auto pane = [&](float x0, float x1, float bottom, float top, Colour3D c) {
			for (float side : {-1.f, 1.f}) {
				float y = (w+0.009f)*side;
				if (bottom >= 0.19f) s.material = Material3D::Pane;
				s.Quad({x0,y,bottom},{x1,y,bottom},{x1,y,top},{x0,y,top},c,{0,side,0});
				s.material = Material3D::Vehicle;
			}
		};
		if (steam) {
			s.Box(-l,-w,-l*0.25f,w,0.115f,0.194f,paint);
			s.Box(-l,-w+0.012f,-l*0.25f,w-0.012f,0.194f,0.331f,paint);
			s.Box(-l,-w-0.008f,-l*0.18f,w+0.008f,0.315f,0.331f,{0x493930});
			Barrel(-l,-l*0.15f,0.331f,w+0.019f,0.044f,slate,true);
			pane(-l*0.88f,-l*0.39f,0.203f,0.302f,glass);
			if (close) {
				pane(-l*0.88f,-l*0.39f,0.185f,0.201f,trim);
				s.Box(-l*0.28f,-0.113f,l,0.113f,0.118f,0.132f,{0x363434});
				for (float side : {-1.f,1.f}) {
					float y = side*0.115f;
					if (!drivers) s.Box(-l*0.81f,y-0.008f,l*0.82f,y+0.008f,0.078f,0.096f,{0xA8A296});
					s.Box(l*0.84f,y-0.037f,l,y+0.037f,0.08f,0.14f,slate);
					/* Side tank with a lined edge and recessed builder's plate. */
					s.Box(-l*0.24f,y-0.016f,l*0.51f,y+0.016f,0.15f,0.221f,paint);
					s.Box(-l*0.24f,y-0.021f,l*0.51f,y+0.021f,0.209f,0.22f,{0xC59453});
					s.Box(-l*0.03f,y-0.022f,l*0.28f,y+0.022f,0.168f,0.198f,{0x802C1E});
					s.Round(l*0.38f,side*0.108f,0.22f,0.233f,0.021f,0.022f,10,DARK);
					/* Boiler handrails, stanchions and a two-step cab ladder. */
					float rail = side*0.099f;
					s.Box(-l*0.25f,rail-0.004f,l*0.89f,rail+0.004f,0.238f,0.246f,{0xDBBA79});
					for (float x : {-0.20f*l,0.33f*l,0.81f*l}) {
						s.Box(x-0.005f,rail-0.018f,x+0.005f,rail+0.018f,0.235f,0.246f,DARK);
					}
					for (float z : {0.068f,0.105f}) s.Box(-l,y-0.022f,-l*0.79f,y+0.022f,z,z+0.009f,{0x837060});
					s.Box(-l*0.23f,y-0.006f,l*0.93f,y+0.006f,0.172f,0.184f,{0xD4A24B});
					for (float x : {0.f,0.71f*l}) s.Box(x-0.006f,y-0.006f,x+0.006f,y+0.006f,0.13f,0.18f,DARK);
					s.Box(-l*0.65f,y-0.019f,-l*0.59f,y+0.019f,0.20f,0.31f,paint);
					for (float x : {-0.93f*l,-0.34f*l}) s.Box(x-0.008f,y-0.016f,x+0.008f,y+0.016f,0.19f,0.319f,paint);
					s.Box(-l*0.28f,y-0.013f,-l*0.207f,y+0.006f,0.242f,0.307f,glass);
					s.Box(-l,y-0.008f,-l+0.012f,y+0.008f,0.07f,0.145f,slate);
					s.Box(l-0.01f,side*0.075f-0.017f,l+0.021f,side*0.075f+0.017f,0.097f,0.119f,DARK);
					s.Box(-l*0.25f,y-0.01f,l*0.94f,y+0.01f,0.133f,0.148f,slate);
				}
				Barrel(l,l+0.008f,0.211f,0.074f,0.074f,{0xA99063},false);
				Barrel(l+0.008f,l+0.018f,0.211f,0.062f,0.062f,slate,false);
				/* Smokebox dogs, hinges, dart handle and lamp bracket. */
				for (int k = 0; k < 8; ++k) {
					float a = k*0.785398f, y = 0.053f*std::cos(a), z = 0.211f+0.053f*std::sin(a);
					s.Box(l+0.018f,y-0.004f,l+0.025f,y+0.004f,z-0.004f,z+0.004f,{0xBAA07B});
				}
				for (float z : {0.19f,0.23f}) s.Box(l+0.018f,0.013f,l+0.025f,0.06f,z,z+0.007f,DARK);
				s.Box(l+0.018f,-0.026f,l+0.028f,0.026f,0.207f,0.215f,{0xBD935A});
				s.Box(l+0.02f,-0.004f,l+0.029f,0.004f,0.188f,0.216f,{0xBD935A});
				s.Box(l-0.045f,-0.02f,l+0.006f,0.02f,0.294f,0.33f,DARK);
				s.material = Material3D::Light;
				s.Box(l+0.006f,-0.014f,l+0.012f,0.014f,0.301f,0.324f,{0xFFECB3});
				s.material = Material3D::Vehicle;
				s.Round(-0.13f*l,0.037f,0.28f,0.357f,0.011f,0.014f,8,{0xEEB94C});
			}
			Barrel(-l*0.25f,l*0.79f,0.211f,0.087f,0.089f,paint.Mix({0x382F29},0.24f),false);
			Barrel(l*0.79f,l,0.211f,0.091f,0.092f,DARK,false);
			if (close) for (float a : {-0.09f,0.29f,0.72f}) Barrel(l*a,l*(a+0.042f),0.211f,0.092f,0.093f,{0xB78A4B},false);
			/* Flared chimney, rolled lip and stepped brass steam dome. */
			float stack = l*0.69f;
			s.Round(stack,0,0.276f,0.311f,0.054f,0.029f,12,DARK);
			s.Round(stack,0,0.311f,0.372f,0.026f,0.031f,12,DARK);
			s.Round(stack,0,0.372f,0.397f,0.031f,0.046f,12,DARK);
			s.Round(stack,0,0.397f,0.408f,0.047f,0.047f,16,{0x9E7038});
			s.Round(stack,0,0.408f,0.416f,0.034f,0.034f,16,{0x110F0D});
			float dome = l*0.15f;
			s.Round(dome,0,0.276f,0.307f,0.052f,0.037f,12,{0xA5722B});
			s.Round(dome,0,0.307f,0.344f,0.037f,0.035f,12,{0xD5A445});
			s.Round(dome,0,0.344f,0.361f,0.035f,0.018f,12,{0xE2B453});
			s.Box(l*0.88f,-w,l,w,0.09f,0.138f,{0xA03729});
		} else if (engine) {
			this->PoweredCab(l,w,paint,propulsion == EngineClass::Electric,close);
		} else {
			Colour3D lake = colour.Mix({0x631D24},0.8f);
			s.Box(-l,-w,l,w,0.117f,0.188f,lake);
			s.Box(-l,-w,l,w,0.188f,0.292f,{0xECD8AA});
			Barrel(-l,l,0.292f,w+0.012f,0.044f,{0x67696A},true);
			s.Box(-l-0.011f,-0.051f,l+0.011f,0.051f,0.12f,0.276f,DARK);
			int count = close ? std::max(2,int(l*23)) : 1;
			float step = 1.52f*l/count;
			for (int i = 0; i < count; ++i) {
				float x = -0.76f*l+i*step;
				pane(x+step*0.10f,x+step*0.90f,0.201f,0.271f,glass);
				if (close) pane(x+step*0.10f,x+step*0.90f,0.259f,0.271f,{0x728F97});
			}
			if (!close) return;
			s.Box(-l*0.35f,-0.086f,l*0.35f,0.086f,0.059f,0.099f,DARK);
			for (float i : {-0.6f,-0.2f,0.2f,0.6f}) {
				s.Round(i*l,0,0.33f,0.348f,0.014f,0.014f,8,DARK);
				s.Round(i*l,0,0.348f,0.358f,0.024f,0.015f,8,slate);
			}
			for (float side : {-1.f,1.f}) {
				float y = side*0.123f;
				s.Box(-l,y-0.009f,l,y+0.009f,0.28f,0.294f,lake);
				s.Box(-l,y-0.006f,l,y+0.006f,0.17f,0.18f,{0xD6AA60});
				for (float end : {-1.f,1.f}) {
					float x = end*l*0.87f;
					s.Box(x-0.11f*l,y-0.008f,x+0.11f*l,y+0.008f,0.12f,0.279f,lake);
					s.Box(x-0.13f*l,y-0.017f,x+0.13f*l,y+0.017f,0.084f,0.096f,slate);
					s.Box(x-0.07f*l,y-0.015f,x+0.07f*l,y+0.015f,0.202f,0.266f,glass);
					float hand = end*l*0.76f;
					s.Box(hand-0.005f,y-0.019f,hand+0.005f,y+0.019f,0.136f,0.207f,{0xE2B965});
				}
			}
		}
		if (v->IsFrontEngine()) {
			s.material = Material3D::Light;
			for (float y : {-0.072f,0.072f}) s.Box(l-0.01f,y-0.014f,l+0.014f,y+0.014f,0.14f,0.168f,{0xFFF2C0});
			s.material = Material3D::Vehicle;
		}
	}

	void DrawRoadVehicle(const RoadVehicle *v)
	{
		float l = v->gcache.cached_veh_length / 32.0f * 0.92f, w = 0.065f;
		this->Wheels(l, w, 0.05f);
		bool bus = CargoSpec::Get(v->cargo_type)->classes.Test(CargoClass::Passengers);
		Colour3D cream{0xEDDEB9}, chrome{0xC2B9A7};
		float cab = bus ? -l : l*0.55f;
		s.Box(cab,-w,l,w,0.045f,0.109f,colour);
		s.Box(cab,-w,l,w,0.109f,0.183f,cream);
		s.Box(cab,-w,l,w,0.183f,0.194f,colour);
		Barrel(cab,l,0.194f,w,0.021f,cream,true);
		s.Box(l,-0.055f,l+0.007f,0.055f,0.119f,0.172f,GLASS);
		s.Box(l,-0.005f,l+0.012f,0.005f,0.119f,0.172f,cream);
		s.Box(l,-0.036f,l+0.009f,0.036f,0.063f,0.104f,DARK);
		s.Box(l,-0.073f,l+0.017f,0.073f,0.043f,0.056f,chrome);
		int panes = bus ? std::max(2,int(l*28)) : 1;
		float step = (l-cab)/panes;
		for (float side : {-1.f,1.f}) {
			float y = side*w;
			for (int i = 0; i < panes; ++i) {
				float a = cab+i*step;
				s.Box(a+step*0.1f,y-0.005f,a+step*0.9f,y+0.005f,0.118f,0.173f,{0x29414D});
			}
			s.Box(l,side*0.052f-0.011f,l+0.012f,side*0.052f+0.011f,0.076f,0.095f,{0xFFF1B6});
			for (float axle : {-0.62f*l,0.68f*l}) {
				Vec3 hub{axle,side*0.071f,0.057f}, n{0,side,0};
				for (int k = 0; k < 10; ++k) {
					auto rim = [&](int i) { return hub+Vec3{std::cos(i*0.628319f),0,std::sin(i*0.628319f)}*0.037f; };
					s.Quad(rim(k),rim(k+1),hub,hub,DARK,n);
				}
				s.Box(axle-0.012f,hub.y-0.006f,axle+0.012f,hub.y+0.006f,0.046f,0.069f,chrome);
			}
		}
		if (bus) return;
		s.origin.x -= s.cos * l * 0.22f;
		s.origin.y -= s.sin * l * 0.22f;
		this->Cargo(v, l * 0.75f, w, 0.05f, 0.2f);
	}

	void DrawShip(const Ship *v)
	{
		float l = 0.48f, w = 0.13f;
		Colour3D hull = colour.Shaded(0.8f);
		s.Box(-l, -w, l * 0.5f, w, -0.02f, 0.12f, hull, {0xC9A877});
		s.Quad({l * 0.5f, -w, -0.02f}, {l, 0, 0.0f}, {l * 1.05f, 0, 0.14f}, {l * 0.5f, -w, 0.12f}, hull, Vec3{0.3f, -0.9f, 0}.Normalized());
		s.Quad({l * 0.5f, w, -0.02f}, {l, 0, 0.0f}, {l * 1.05f, 0, 0.14f}, {l * 0.5f, w, 0.12f}, hull, Vec3{0.3f, 0.9f, 0}.Normalized());
		s.Flat({l * 0.5f, -w, 0.12f}, {l * 1.05f, 0, 0.14f}, {l * 0.5f, w, 0.12f}, {l * 0.5f, w, 0.12f}, {0xC9A877});
		s.Box(-l * 0.85f, -w * 0.75f, -l * 0.35f, w * 0.75f, 0.12f, 0.3f, {0xF6F2E8});
		s.Box(-l * 0.36f, -w * 0.7f, -l * 0.33f, w * 0.7f, 0.2f, 0.26f, DARK);
		s.Box(-l * 0.7f, -0.035f, -l * 0.52f, 0.035f, 0.3f, 0.42f, colour);
		if (v->cargo.StoredCount() > 0) s.Box(-l * 0.25f, -w * 0.7f, l * 0.42f, w * 0.7f, 0.12f, 0.18f, FromPalette(CargoSpec::Get(v->cargo_type)->legend_colour));
	}

	void DrawAircraft(const Aircraft *v)
	{
		Colour3D white{0xF7F6F1};
		if (v->subtype == AIR_HELICOPTER) {
			s.Box(-0.12f, -0.07f, 0.14f, 0.07f, 0.03f, 0.17f, colour, white);
			s.Box(0.06f, -0.06f, 0.15f, 0.06f, 0.08f, 0.15f, DARK);
			s.Box(-0.34f, -0.02f, -0.12f, 0.02f, 0.11f, 0.15f, colour);
			s.Box(-0.36f, -0.01f, -0.31f, 0.01f, 0.1f, 0.24f, colour);
			float a = _vehicle_frame * 0.9f;
			for (int i = 0; i < 2; i++, a += 1.5707963f) {
				Vec3 d{std::cos(a) * 0.3f, std::sin(a) * 0.3f, 0}, n{-std::sin(a) * 0.015f, std::cos(a) * 0.015f, 0}, up{0, 0, 0.2f};
				s.Flat(d + n + up, d - n + up, d * -1 - n + up, d * -1 + n + up, DARK);
			}
			return;
		}
		float k = AircraftVehInfo(v->engine_type)->subtype & AIR_FAST ? 1.15f : 1.0f;
		float l = 0.4f * k, w = 0.05f;
		s.Box(-l, -w, l * 0.8f, w, 0.05f, 0.15f, white);
		s.Box(-l * 0.98f, -w * 1.03f, l * 0.7f, w * 1.03f, 0.085f, 0.105f, colour);
		s.Box(l * 0.8f, -w * 0.65f, l, w * 0.65f, 0.06f, 0.125f, white, DARK);
		for (float side : {-1.0f, 1.0f}) {
			s.Flat({0.1f, side * w, 0.075f}, {-0.04f, side * w, 0.075f}, {-0.15f, side * l * 0.95f, 0.095f}, {-0.09f, side * l * 0.95f, 0.095f}, {0xDADFE0});
			s.Flat({-l * 0.78f, side * w, 0.13f}, {-l * 0.95f, side * w, 0.13f}, {-l * 1.05f, side * 0.17f, 0.14f}, {-l * 0.98f, side * 0.17f, 0.14f}, {0xDADFE0});
			s.Box(-0.03f, side * 0.17f - 0.02f, 0.07f, side * 0.17f + 0.02f, 0.04f, 0.08f, colour);
		}
		s.Quad({-l * 0.75f, 0.004f, 0.15f}, {-l, 0.004f, 0.15f}, {-l * 1.08f, 0.004f, 0.29f}, {-l * 0.95f, 0.004f, 0.29f}, colour, {0, 1, 0});
		s.Quad({-l * 0.75f, -0.004f, 0.15f}, {-l, -0.004f, 0.15f}, {-l * 1.08f, -0.004f, 0.29f}, {-l * 0.95f, -0.004f, 0.29f}, colour, {0, -1, 0});
	}

	void DrawEffect(const Vehicle *v)
	{
		Colour3D c{0xF4F6F6};
		float size = 0.09f;
		switch (v->subtype) {
			case EV_STEAM_SMOKE: {
				/* Pass local puff coordinates and age in the colour channels. */
				float age = std::min(1.0f,EffectVehicle::From(v)->progress/68.0f);
				float radius = 0.095f + age*0.17f;
				Vec3 view = (eye-GetVehiclePosition3D(v)).Normalized();
				Vec3 right = Vec3{-view.y,view.x,0}.Normalized()*radius;
				Vec3 up = view.Cross(right);
				uint8_t t = static_cast<uint8_t>(age*255);
				s.material = Material3D::Steam;
				s.Add(right * -1 - up,view,{0x000000u | t});
				s.Add(right - up,view,{0xFF0000u | t});
				s.Add(right + up,view,{0xFFFF00u | t});
				s.Add(up - right,view,{0x00FF00u | t});
				s.material = Material3D::Vehicle;
				return;
			}
			case EV_DIESEL_SMOKE: c = {0x6E7678}; size = 0.05f; break;
			case EV_ELECTRIC_SPARK: c = {0xBFE6FF}; size = 0.03f; s.material = Material3D::Light; break;
			case EV_BREAKDOWN_SMOKE:
			case EV_BREAKDOWN_SMOKE_AIRCRAFT:
			case EV_CRASH_SMOKE: c = {0x4A4F52}; break;
			case EV_EXPLOSION_LARGE:
			case EV_EXPLOSION_SMALL: c = {0xFF9A3D}; size = 0.2f; s.material = Material3D::Light; break;
			case EV_CHIMNEY_SMOKE:
			case EV_COPPER_MINE_SMOKE: size = 0.17f; break;
			case EV_BULLDOZER:
				s.Box(-0.08f, -0.05f, 0.08f, 0.05f, 0.02f, 0.13f, {0xE8B23A});
				return;
			default: break;
		}
		size *= 0.7f + 0.06f * (EffectVehicle::From(v)->animation_state & 7);
		s.Round(0, 0, -size, 0, size * 0.6f, size, 6, c.Shaded(0.92f));
		s.Round(0, 0, 0, size * 0.8f, size, size * 0.35f, 6, c);
		s.material = Material3D::Vehicle;
	}
};

/**
 * Build the models of all vehicles in sight.
 * @param origin What the positions are relative to.
 * @param radius How far vehicles are visible.
 * @param dt Seconds since the last time.
 * @param[out] mesh The vehicles.
 * @param[out] occupied Pieces of highlighted track that trains are on.
 * @param[out] steam Translucent puffs, drawn after the opaque vehicles.
 * @param[out] lights Active locomotive headlights, relative to the renderer origin.
 */
void BuildVehicles3D(const Vec3 &origin, float radius, float dt, Mesh3D &mesh, Mesh3D &occupied, Mesh3D &steam, std::vector<Light3D> &lights)
{
	lights.clear();
	steam.clear();
	mesh.clear();
	occupied.clear();
	_vehicle_frame++;
	float ease = 1 - std::exp(-dt * 22);
	VehicleBuilder builder(mesh);
	std::vector<const Train *> cars;
	std::vector<const Vehicle *> visible;
	Shapes strip(occupied);
	strip.material = Material3D::Overlay;

	for (const Vehicle *v : Vehicle::Iterate()) {
		if (v->vehstatus.Test(VehState::Hidden) || v->type == VehicleType::Disaster) continue;
		Vec3 pos{static_cast<float>(v->x_pos) / TILE_SIZE, static_cast<float>(v->y_pos) / TILE_SIZE, static_cast<float>(v->z_pos) / TILE_SIZE};
		if (std::abs(pos.x - origin.x) > radius || std::abs(pos.y - origin.y) > radius) continue;
		/* Shadows of aircraft and rotors are vehicles too. */
		if (v->type == VehicleType::Aircraft && !Aircraft::From(v)->IsNormalAircraft()) continue;

		float angle = v->type == VehicleType::Effect ? 0 : DirectionAngle(v->direction);
		if (v->type == VehicleType::Train && IsPlainRailTile(v->tile)) {
			const auto *train = Train::From(v);
			Track track = FindFirstTrack(train->track);
			if (track >= Track::Upper && track < Track::End && HasTrack(v->tile,track)) {
				auto [a,b] = TrackEnds(track);
				Vec3 base{float(TileX(v->tile)),float(TileY(v->tile)),pos.z};
				Vec3 chord = b-a;
				float t = Clamp((pos-base-a).Dot(chord)/chord.Dot(chord),0.f,1.f);
				auto curve = RailCurve(v->tile,track);
				pos = base+curve.Point(t);
				Vec3 tangent = curve.Tangent(t);
				if (chord.x*std::cos(angle)+chord.y*std::sin(angle) < 0) tangent = tangent*-1;
				angle = std::atan2(tangent.y,tangent.x);
			}
		}
		auto [it, added] = _shown_vehicles.try_emplace(v->index.base(), ShownVehicle{pos, angle, _vehicle_frame});
		ShownVehicle &shown = it->second;
		Vec3 d = pos-shown.filtered;
		bool train = v->type == VehicleType::Train;
		bool reset = added || shown.seen+1 < _vehicle_frame || d.Dot(d) > 1;
		if (reset) {
			shown = ShownVehicle{pos,angle,_vehicle_frame};
		} else {
			shown.travel = ease*(d.x*std::cos(shown.heading)+d.y*std::sin(shown.heading));
			shown.filtered = shown.filtered+d*ease;
			float turn = train ? ease : ease*0.7f;
			shown.heading += std::remainder(angle-shown.heading,6.2831853f)*turn;
		}
		shown.pos = shown.filtered;
		shown.angle = shown.heading;
		shown.seen = _vehicle_frame;
		if (train) {
			shown.shift = shown.curvature = 0;
			shown.neighbours = 0;
			cars.push_back(Train::From(v));
		}
		visible.push_back(v);
	}

	FitCarriages(cars,dt);
	for (const Vehicle *v : visible) {
		auto &shown = _shown_vehicles.at(v->index.base());
		float angle = shown.angle;
		Shapes &s = builder.s;
		s.origin = shown.pos - origin;
		s.base = s.origin.z;
		s.Rotate(shown.angle);
		s.pitch = 0;
		if (v->type == VehicleType::Aircraft) {
			int x = Clamp<int>(v->x_pos, 0, Map::MaxX() * TILE_SIZE - 1), y = Clamp<int>(v->y_pos, 0, Map::MaxY() * TILE_SIZE - 1);
			s.base = static_cast<float>(GetSlopePixelZ(x, y)) / TILE_SIZE - origin.z;
		}
		if (v->type == VehicleType::Effect) {
			if (v->subtype == EV_STEAM_SMOKE) s.mesh = &steam;
			builder.DrawEffect(v);
			s.mesh = &mesh;
			continue;
		}

		if (v->type == VehicleType::Train || v->type == VehicleType::Road) {
			/* The slope along the direction of travel. */
			float reach = 3;
			int fx = static_cast<int>(v->x_pos + std::cos(angle) * reach), fy = static_cast<int>(v->y_pos + std::sin(angle) * reach);
			int bx = static_cast<int>(v->x_pos - std::cos(angle) * reach), by = static_cast<int>(v->y_pos - std::sin(angle) * reach);
			TileIndex tile = TileVirtXY(v->x_pos, v->y_pos);
			/* Vehicles on a span follow its level deck, not the terrain
			 * underneath. Bridge ramps use the ground vehicle slope. */
			if (IsValidTile(tile) && !IsTunnelTile(tile) && (!IsBridgeAbove(tile) || v->tile == tile) &&
					TileVirtXY(fx, fy) == tile && TileVirtXY(bx, by) == tile) {
				int rise = GetSlopePixelZ(fx, fy, true) - GetSlopePixelZ(bx, by, true);
				s.pitch = Clamp(rise / (2 * reach), -0.5f, 0.5f);
			}
		}

		const Livery *livery = Company::IsValidID(v->owner) ? GetEngineLivery(v->engine_type, v->owner, EngineID::Invalid(), v, LIT_ALL) : nullptr;
		builder.colour = livery == nullptr ? Colour3D{0x8A9499} : CompanyColour(livery->colour1);
		builder.second = livery == nullptr ? DARK : CompanyColour(livery->colour2);
		if (v->vehstatus.Test(VehState::Crashed)) builder.colour = builder.second = {0x4A4F52};
		switch (v->type) {
			case VehicleType::Train: {
				const Train *t = Train::From(v);
				shown.pitch = s.pitch;
				shown.pos.z += shown.shift*s.pitch;
				s.origin.z = shown.pos.z-origin.z;
				s.base = s.origin.z;
				builder.DrawTrain(t, shown);
				if (t->IsFrontEngine() && !t->vehstatus.Test(VehState::Crashed)) {
					float nose = t->gcache.cached_veh_length/32.f+0.012f;
					lights.push_back({s.origin+Vec3{s.cos*nose,s.sin*nose,0.17f+s.pitch*nose},std::atan2(s.sin,s.cos)});
				}
				strip.origin = shown.pos - origin;
				strip.Rotate(shown.angle);
				strip.pitch = s.pitch;
				float l = t->gcache.cached_veh_length / 32.0f + 0.03f;
				strip.Flat({-l, -0.2f, 0.065f}, {l, -0.2f, 0.065f}, {l, 0.2f, 0.065f}, {-l, 0.2f, 0.065f}, {0xF0512D});
				break;
			}
			case VehicleType::Road: builder.DrawRoadVehicle(RoadVehicle::From(v)); break;
			case VehicleType::Ship: builder.DrawShip(Ship::From(v)); break;
			case VehicleType::Aircraft: builder.DrawAircraft(Aircraft::From(v)); break;
			default: break;
		}
	}

	/* Both displayed poses are current now, independent of vehicle pool order. */
	Shapes link(mesh);
	link.material = Material3D::Vehicle;
	for (const Train *a : cars) {
		if (a->Next() == nullptr) continue;
		const Train *b = a->Next();
		const auto &front = _shown_vehicles.at(a->index.base());
		auto it = _shown_vehicles.find(b->index.base());
		if (it == _shown_vehicles.end() || it->second.seen != _vehicle_frame) continue;
		const auto &rear = it->second;
		auto anchor = [](const Train *car, const ShownVehicle &pose, Vec3 towards) {
			Vec3 axis{std::cos(pose.angle),std::sin(pose.angle),pose.pitch};
			float reach = car->gcache.cached_veh_length/32.f-0.03f;
			return pose.pos+Vec3{0,0,pose.bounce}+axis*std::copysign(reach,axis.Dot(towards));
		};
		Vec3 start = anchor(a,front,rear.pos-front.pos);
		Vec3 d = anchor(b,rear,front.pos-rear.pos)-start;
		float span = std::hypot(d.x,d.y);
		if (span < 0.008f || span > 0.36f || std::abs(d.z) > 0.18f) continue;
		link.origin = start-origin;
		link.base = link.origin.z;
		link.Rotate(std::atan2(d.y,d.x));
		link.pitch = d.z/span;
		link.Box(0,-0.014f,span,0.014f,0.081f,0.106f,DARK);
		link.Box(span*0.35f,-0.023f,span*0.65f,0.023f,0.073f,0.111f,{0x716255});
	}

	if (_vehicle_frame % 256 == 0) {
		std::erase_if(_shown_vehicles, [](const auto &i) { return i.second.seen + 64 < _vehicle_frame; });
	}
}

/** Draw glows with the smoke pass so buildings and trains occlude them. */
void BuildHalos3D(const std::vector<Light3D> &lights, Vec3 eye, Mesh3D &steam)
{
	Shapes m(steam);
	m.material = Material3D::Halo;
	for (const Light3D &light : lights) {
		Vec3 n = (eye-light.position).Normalized();
		bool train = light.heading < 4;
		if (train && n.Dot({std::cos(light.heading),std::sin(light.heading),0}) < -0.15f) continue;
		Vec3 side = Vec3{-n.y,n.x,0}.Normalized()*(train ? 0.235f : 0.195f);
		Vec3 up = n.Cross(side);
		m.origin = light.position+n*0.044f;
		m.Quad((side+up)*-1,side-up,side+up,up-side,train ? Colour3D{0xFFF2C8} : Colour3D{0xFFAE54},n);
	}
}

/* ---- Selections ---- */

/**
 * Build what marks tiles, like where something is going to be built.
 * @param origin What the positions are relative to.
 * @param radius How far to look, in tiles.
 * @param[out] mesh The marks.
 */
void BuildSelection3D(const Vec3 &origin, int radius, Mesh3D &mesh)
{
	mesh.clear();
	const auto &plan = Diorama::ConstructionPreview();
	if (plan.start != INVALID_TILE && plan.end != INVALID_TILE && IsValidTile(plan.start) && IsValidTile(plan.end)) {
		Shapes ghost(mesh);
		ghost.material = Material3D::Overlay;
		const Colour3D tint = plan.blocked ? Colour3D{0xF04D39,188} : Colour3D{0x35E3B2,172};
		const Colour3D edge = plan.blocked ? Colour3D{0xFF9378,240} : Colour3D{0xCEFFF4,235};
		auto at = [&](TileIndex tile) {
			ghost.origin = Vec3{TileX(tile)+0.5f,TileY(tile)+0.5f,GetSurface(tile).At(0.5f,0.5f)}-origin;
			ghost.base = ghost.origin.z;
		};
		at(plan.start);
		if (plan.tool == WID_RAT_BUILD_STATION && plan.joining) {
			float width = int(TileX(plan.end))-int(TileX(plan.start))+1;
			float length = int(TileY(plan.end))-int(TileY(plan.start))+1;
			ghost.Box(-0.49f,-0.49f,width-0.51f,length-0.51f,0.08f,0.17f,tint);
			return;
		}
		if (plan.tool == WID_RAT_BUILD_DEPOT) {
			ghost.Rotate(3.141593f-plan.direction*1.5707963f);
			ghost.Box(-0.41f,-0.27f,0.26f,0.27f,0.05f,0.41f,tint);
			for (float side : {-1.f,1.f}) {
				float y = side*0.31f;
				ghost.Flat({-0.46f,y,0.41f},{0.32f,y,0.41f},{0.32f,0,0.58f},{-0.46f,0,0.58f},edge);
				ghost.Box(0.24f,y*0.6f-0.018f,0.31f,y*0.6f+0.018f,0.07f,0.43f,edge);
				ghost.Box(0.28f,side*0.08f-0.015f,0.69f,side*0.08f+0.015f,0.08f,0.11f,edge);
			}
			ghost.Flat({0.52f,-0.17f,0.13f},{0.81f,0,0.13f},{0.52f,0.17f,0.13f},{0.52f,0.17f,0.13f},edge);
		} else if (plan.tool == WID_RAT_BUILD_SIGNALS) {
			for (TileIndex tile : {plan.start,plan.end}) {
				at(tile);
				Track track = static_cast<Track>(plan.direction);
				if (IsValidTrack(track)) {
					auto [a,b] = TrackEnds(track);
					ghost.origin = ghost.origin+(a+b)*0.5f-Vec3{0.5f,0.5f,0};
					ghost.Rotate(std::atan2(b.y-a.y,b.x-a.x));
				}
				ghost.Round(0,0.24f,0.05f,0.64f,0.033f,0.023f,8,edge);
				if (plan.semaphore) ghost.Box(-0.026f,0.15f,0.026f,0.48f,0.52f,0.61f,tint);
				else {
					ghost.Box(-0.06f,0.16f,0.06f,0.32f,0.42f,0.70f,tint);
					ghost.Box(-0.069f,0.2f,0.069f,0.28f,0.56f,0.64f,edge);
				}
				if (plan.start == plan.end) break;
			}
		} else if (plan.tool == WID_RAT_BUILD_BRIDGE && plan.start != plan.end) {
			int dx = int(TileX(plan.end))-int(TileX(plan.start));
			int dy = int(TileY(plan.end))-int(TileY(plan.start));
			float length = std::hypot(float(dx),float(dy));
			auto [slope,height] = GetTileSlopeZ(plan.start);
			float deck = (height+1+ApplyFoundationToSlope(GetBridgeFoundation(slope,dx ? Axis::X : Axis::Y),slope))*LEVEL+0.08f;
			ghost.origin.z = deck-origin.z;
			ghost.Rotate(std::atan2(float(dy),float(dx)));
			ghost.Box(0,-0.25f,length,0.25f,0,0.08f,tint);
			bool cable = plan.direction >= 3 && plan.direction <= 5;
			for (float y : {-0.25f,0.25f}) {
				ghost.Box(0,y-0.014f,length,y+0.014f,0.08f,0.14f,edge);
				for (float x : {0.4f,length-0.4f}) ghost.Box(x-0.05f,y-0.04f,x+0.05f,y+0.04f,-0.35f,cable ? 0.81f : 0.23f,tint);
				if (plan.direction == 0) continue;
				auto point = [&](int i) {
					float t = i/16.f;
					float z = i%2 ? 0.36f : 0.12f;
					if (cable) z = 0.23f+2.32f*(t-0.5f)*(t-0.5f);
					if (plan.direction >= 6 && plan.direction <= 8) z = 0.14f+0.48f*std::max(0.f,1.f-std::abs(std::abs(t-0.5f)-0.25f)*4.f);
					if (plan.direction >= 10) z = 0.16f+0.39f*std::min({1.f,t*8,(1-t)*8});
					return Vec3{0.4f+(length-0.8f)*t,y,z};
				};
				for (int i = 0; i < 16; ++i) {
					Vec3 a = point(i), b = point(i+1), up{0,0,0.042f};
					ghost.Quad(a,b,b+up,a+up,edge,{0,1,0});
					if ((cable || plan.direction >= 6) && i%2 == 0) ghost.Box(a.x-0.014f,y-0.018f,a.x+0.014f,y+0.018f,0.12f,a.z,tint);
				}
			}
			return; // The span stays fixed while the pointer browses designs.
		} else if (plan.tool == WID_RAT_BUILD_TUNNEL) {
			for (TileIndex tile : {plan.start,plan.end}) {
				at(tile);
				if (TileX(plan.start) == TileX(plan.end)) ghost.Rotate(1.5707963f);
				for (float side : {-0.22f,0.22f}) ghost.Box(-0.08f,side-0.04f,0.08f,side+0.04f,0,0.44f,tint);
				ghost.Box(-0.08f,-0.26f,0.08f,0.26f,0.44f,0.51f,edge);
				if (plan.start == plan.end) break;
			}
		}
	}
	bool everywhere;
	if (!HasTileMarks3D(everywhere)) return;
	const Window *picker = FindWindowById(WindowClass::BuildStation, TransportType::Rail);
	const Window *railbar = FindWindowById(WindowClass::BuildToolbar, TransportType::Rail);
	bool preview = picker && railbar && railbar->IsWidgetLowered(WID_RAT_BUILD_STATION) && !railbar->IsWidgetLowered(WID_RAT_REMOVE);

	int x0 = static_cast<int>(origin.x) - radius, y0 = static_cast<int>(origin.y) - radius;
	int x1 = static_cast<int>(origin.x) + radius, y1 = static_cast<int>(origin.y) + radius;
	if (!everywhere) {
		int ox = std::min(0, _thd.offs.x), oy = std::min(0, _thd.offs.y);
		if (!_thd.diagonal) {
			x0 = std::max(x0, (_thd.pos.x + ox) / static_cast<int>(TILE_SIZE) - 1);
			y0 = std::max(y0, (_thd.pos.y + oy) / static_cast<int>(TILE_SIZE) - 1);
			x1 = std::min(x1, (_thd.pos.x + ox + _thd.size.x + _thd.outersize.x) / static_cast<int>(TILE_SIZE) + 1);
			y1 = std::min(y1, (_thd.pos.y + oy + _thd.size.y + _thd.outersize.y) / static_cast<int>(TILE_SIZE) + 1);
		}
	}
	x0 = std::max(x0, 0);
	y0 = std::max(y0, 0);
	x1 = std::min<int>(x1, Map::MaxX() - 1);
	y1 = std::min<int>(y1, Map::MaxY() - 1);

	Shapes s(mesh);
	s.material = Material3D::Overlay;
	for (int y = y0; y <= y1; y++) {
		for (int x = x0; x <= x1; x++) {
			TileIndex tile = TileXY(x, y);
			HighLightStyle rail{};
			TileMark3D mark = GetTileMark3D(tile, rail);
			if (mark == TileMark3D::None) continue;
			if (plan.blocked && mark == TileMark3D::White) mark = TileMark3D::Red;
			if (plan.blocked && mark == TileMark3D::Rail) mark = TileMark3D::RailRed;

			Surface f = GetSurface(tile);
			s.origin = Vec3{static_cast<float>(x), static_cast<float>(y), 0} - origin;
			s.base = s.origin.z;
			if (mark == TileMark3D::Point) {
				s.Round(0, 0, f.n, f.n + 0.5f, 0.02f, 0.14f, 8, Colour3D{0xF0512D, 235});
				continue;
			}
			if (mark == TileMark3D::Rail || mark == TileMark3D::RailRed) {
				static constexpr std::array<std::array<float, 4>, 6> ends{{{0, 0.5f, 1, 0.5f}, {0.5f, 0, 0.5f, 1}, {0, 0.5f, 0.5f, 0}, {1, 0.5f, 0.5f, 1}, {0.5f, 0, 1, 0.5f}, {0, 0.5f, 0.5f, 1}}};
				auto &e = ends[rail];
				Vec3 a{e[0], e[1], f.At(e[0], e[1])}, b{e[2], e[3], f.At(e[2], e[3])};
				Vec3 d = b - a;
				float l = std::sqrt(d.x * d.x + d.y * d.y);
				Vec3 side = Vec3{-d.y / l, d.x / l, 0} * 0.2f, up{0, 0, 0.08f};
				s.Flat(a - side + up, b - side + up, b + side + up, a + side + up, mark == TileMark3D::Rail ? Colour3D{0x11B58F, 235} : Colour3D{0xE2362A, 235});
				continue;
			}
			if (preview && mark == TileMark3D::White) {
				bool along_x = picker->IsWidgetLowered(WID_BRAS_PLATFORM_DIR_X);
				float base_z = f.At(0.5f, 0.5f);
				auto part = [&](float a, float b, float l, float r, float low, float high, Colour3D colour) {
					if (along_x) s.Box(a,l,b,r,base_z+low,base_z+high,colour);
					else s.Box(l,a,r,b,base_z+low,base_z+high,colour);
				};
				for (float side : {0.02f, 0.78f}) {
					part(0,1,side,side+0.20f,0.08f,0.12f,{0xCAFFF1,185});
					part(0,1,side,side+0.20f,0.46f,0.50f,{0x44E7BC,150});
					part(0.48f,0.52f,side+0.08f,side+0.12f,0.12f,0.46f,{0xF5FFF9,220});
				}
			}
			Colour3D c = mark == TileMark3D::White ? Colour3D{0x63F4C0, 155} : mark == TileMark3D::Blue ? Colour3D{0x2E8BE6, 80} : Colour3D{0xE2362A, 150};
			static constexpr float I = 0.03f, Z = 0.07f;
			auto p = [&](float px, float py) { return Vec3{px, py, f.At(px, py) + Z}; };
			if (f.FoldNS()) {
				s.Flat(p(I, I), p(1 - I, I), p(1 - I, 1 - I), p(1 - I, 1 - I), c);
				s.Flat(p(I, I), p(1 - I, 1 - I), p(I, 1 - I), p(I, 1 - I), c);
			} else {
				s.Flat(p(I, I), p(1 - I, I), p(I, 1 - I), p(I, 1 - I), c);
				s.Flat(p(1 - I, I), p(1 - I, 1 - I), p(I, 1 - I), p(I, 1 - I), c);
			}
		}
	}
}

/**
 * Let the sea continue outside of the map.
 * @param origin What the positions are relative to.
 * @param[out] mesh The sea.
 */
void BuildSurroundings3D(const Vec3 &origin, Mesh3D &mesh)
{
	static constexpr float REACH = 250; ///< As far as positions can be stored.
	mesh.clear();
	Shapes s(mesh);
	s.material = Material3D::Water;
	float x0 = Clamp(1 - origin.x, -REACH, REACH), y0 = Clamp(1 - origin.y, -REACH, REACH), z = 0.04f - origin.z;
	if (!_settings_game.construction.freeform_edges) x0 = Clamp(-origin.x, -REACH, REACH), y0 = Clamp(-origin.y, -REACH, REACH);
	float x1 = Clamp(Map::MaxX() - origin.x, -REACH, REACH), y1 = Clamp(Map::MaxY() - origin.y, -REACH, REACH);
	auto sea = [&](float ax, float ay, float bx, float by) {
		if (ax < bx && ay < by) s.Flat({ax, ay, z}, {bx, ay, z}, {bx, by, z}, {ax, by, z}, WATER);
	};
	sea(-REACH, -REACH, REACH, y0);
	sea(-REACH, y1, REACH, REACH);
	sea(-REACH, y0, x0, y1);
	sea(x1, y0, REACH, y1);
}

/** Forget everything that depends on the game or the graphics that were loaded. */
void ResetMeshes3D()
{
	_shown_vehicles.clear();
	_sprite_looks.clear();
}
