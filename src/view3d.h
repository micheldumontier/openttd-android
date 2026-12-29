/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d.h The main map drawn in 3D. */

#ifndef VIEW3D_H
#define VIEW3D_H

#include <atomic>
#include "gfx_type.h"
#include "tile_type.h"
#include "vehicle_type.h"
#include "tilehighlight_type.h"

struct Viewport;
struct Window;

/** Seasonal weights for temperate and arctic vegetation. Month zero is January. */
struct Season3D {
	float blossom = 0, summer = 0, autumn = 0, bare = 0;

	static Season3D At(float month)
	{
		auto rise = [month](float start, float end) {
			float f = std::clamp((month-start)/(end-start), 0.f, 1.f);
			return f*f*(3-2*f);
		};
		return {
			rise(2.0f,3.2f)*(1-rise(3.9f,5.3f)),
			rise(3.9f,5.3f)*(1-rise(7.5f,9.0f)),
			rise(7.5f,9.0f)*(1-rise(10.2f,11.6f)),
			1-rise(1.3f,3.1f)+rise(9.7f,11.5f)
		};
	}
};

/** Local rendering choices. Never change the simulation clock or map climate. */
struct Scenery3D {
	enum class Season : uint8_t { Automatic, Spring, Summer, Autumn, Winter };
	enum class Time : uint8_t { Automatic, Sunrise, Day, Sunset, Night };
	enum class Weather : uint8_t { Automatic, Clear, Cloudy, Mist, Rain, Snow };

	Season season = Season::Automatic;
	Time time = Time::Automatic;
	Weather weather = Weather::Automatic;

	float Month(float calendar_month) const
	{
		switch (this->season) {
			case Season::Spring: return 3.5f;
			case Season::Summer: return 6.5f;
			case Season::Autumn: return 9.5f;
			case Season::Winter: return 0.f;
			default: return calendar_month;
		}
	}

	float Phase(float clock_phase) const
	{
		// Noon is zero. Sunrise and sunset have opposite sun directions.
		switch (this->time) {
			case Time::Sunrise: return 0.764f;
			case Time::Day: return 0.1f;
			case Time::Sunset: return 0.236f;
			case Time::Night: return 0.5f;
			default: return clock_phase;
		}
	}

	struct Conditions {
		float cloud, shower, mist, winter, wet;
	};

	Conditions Resolve(Conditions automatic) const
	{
		switch (this->weather) {
			case Weather::Clear: return {0, 0, 0, automatic.winter, 0};
			case Weather::Cloudy: return {1, 0, 0, automatic.winter, 0};
			case Weather::Mist: return {0.4f, 0, 1, automatic.winter, 0};
			case Weather::Rain: return {1, 1, 0, 0, 1};
			case Weather::Snow: return {0.85f, 1, 0, 1, 0};
			default: return automatic;
		}
	}
};

/** A point or direction. The unit is the width of a tile; x and y as on the map, z up. */
struct Vec3 {
	float x = 0, y = 0, z = 0;

	constexpr Vec3 operator+(const Vec3 &o) const { return {x + o.x, y + o.y, z + o.z}; }
	constexpr Vec3 operator-(const Vec3 &o) const { return {x - o.x, y - o.y, z - o.z}; }
	constexpr Vec3 operator*(float f) const { return {x * f, y * f, z * f}; }
	constexpr float Dot(const Vec3 &o) const { return x * o.x + y * o.y + z * o.z; }
	constexpr Vec3 Cross(const Vec3 &o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
	Vec3 Normalized() const { float l = std::sqrt(this->Dot(*this)); return l > 0 ? *this * (1 / l) : Vec3{0, 0, 1}; }
};

/** 4x4 matrix, stored by column as OpenGL wants it. */
using Mat4 = std::array<float, 16>;

/** The camera; it looks at a point on the map from some distance. */
struct Camera3D {
	static constexpr float MIN_DISTANCE = 4.5f; ///< Closest distance to the map.
	static constexpr float MAX_DISTANCE = 95; ///< Furthest distance to the map.

	Vec3 target;                ///< What is in the middle of the screen.
	float distance = 22;        ///< Distance to the target.
	float yaw = 0.7853982f;     ///< Direction in which the camera is, seen from the target; the default is that of the 2D view.
	int width = 1, height = 1;  ///< Size of the screen in pixels.

	float orbit_pitch = 0; ///< Manual pitch in radians, or zero for automatic tilt.
	void Orbit(float yaw_delta, float pitch_delta);
	void ResetOrbit();
	float tilt_offset = 0; ///< Cinematic adjustment in radians, relative to the normal map tilt.
	float Tilt() const;
	int vertical_fov = 0; ///< Vertical degrees, or zero for the automatic lens.
	float HalfHeight() const;
	float NearPlane() const { return this->distance * 0.12f; }
	float FarPlane() const { return this->distance * 5 + 60; }
	Vec3 Eye() const;
	Vec3 Ray(float x, float y) const;
	Mat4 ViewProjection() const;
	bool Project(const Vec3 &p, float &x, float &y) const;
	bool OnPlane(float x, float y, float z, Vec3 &result) const;
	void Twist(float scale, float angle, float x, float y);
	void Pan(float from_x, float from_y, float to_x, float to_y);
};

/** What a surface is, which decides how it is drawn. */
enum class Material3D : uint8_t {
	Land = 0,     ///< Something on the ground.
	Water = 1,    ///< Water, which moves.
	Track = 2,    ///< Stays visible when highlighting the tracks.
	Light = 3,    ///< Lit by itself.
	Plant = 4,    ///< Flat when highlighting the tracks.
	Building = 5, ///< Flat when highlighting the tracks.
	Vehicle = 6,  ///< Something that drives, sails or flies.
	Overlay = 7,  ///< Colour laid over the map; may be transparent.
	Ballast = 8,  ///< Crushed stone under railway sleepers.
	Steam = 9,    ///< Camera-facing translucent steam puff.
	Steel = 10,   ///< Polished rail head.
	Timber = 11,  ///< Weathered sleepers.
	Pane = 12,    ///< Train glazing.
	WindowGlass = 13, ///< Glazing that fades with buildings.
	Leaves = 14,  ///< Cutout sprays at the edges of a crown.
	GrassSpray = 15, ///< Tufts of meadow grass.
	Rock = 16, ///< Weathered stone with mineral seams.
	Fleece = 17, ///< Wool on grazing sheep.
	Lantern = 20, ///< Glass of an outdoor lamp.
	Canopy = 22, ///< Deciduous crown with a seasonal colour code in alpha.
	LeafSpray = 23, ///< Deciduous cutout foliage.
	Wildflower = 24, ///< Meadow bloom with a flowering threshold in alpha.
	Halo = 21, ///< Soft camera-facing glow.
	River = 19,   ///< Moving river surface. RGB encodes flow and depth.
	Masonry = 18, ///< Coursed retaining walls and bridge piers.
};

/** Colour of a surface. */
struct Colour3D {
	uint8_t r = 0, g = 0, b = 0, a = 255;

	constexpr Colour3D() = default;
	constexpr Colour3D(uint32_t rgb, uint8_t a = 255) : r(rgb >> 16), g(rgb >> 8), b(rgb), a(a) {}
	Colour3D Shaded(float f) const;
	Colour3D Mix(Colour3D other, float f) const;
};

/** Corner of a quad, as given to the GPU. */
struct Vertex3D {
	static constexpr float SCALE = 128; ///< Steps per tile.

	int16_t x, y, z;
	int16_t base; ///< Height of the ground below.
	int8_t nx, ny, nz;
	Material3D material;
	Colour3D colour;
};
static_assert(sizeof(Vertex3D) == 16);

/** A bunch of quads; every four vertices are one. */
using Mesh3D = std::vector<Vertex3D>;

static constexpr float BRIDGE_INSET_3D = 0.08f; ///< Distance from the tile edge to the bridge deck.
static constexpr uint CHUNK3D_SIZE = 16; ///< Tiles along the side of a piece of the map that is built at once.

/** Name to be shown on the map. */
struct Label3D {
	enum class Type : uint8_t { Town, Station, Waypoint, Sign };

	Type type;
	uint32_t id;
	std::string text;
	Colour3D background;
	Vec3 pos;
	float x = 0, y = 0;          ///< Centre on the screen.
	float width = 0, height = 0; ///< Size on the screen; 0 when it is not shown.
};

/** Everything about the 3D view. */
struct View3DState {
	bool available = false;     ///< Whether the video driver can draw it.
	bool depth_of_field = true;
	Scenery3D scenery;
	bool highlight = false;     ///< Whether tracks are highlighted.
	float fade = 0;             ///< How far the scenery is faded out for that.
	Camera3D camera;
	std::vector<Label3D> labels; ///< The names on the map as drawn last.

	uint chunks_x = 0, chunks_y = 0; ///< Number of pieces of the map.
	std::vector<uint8_t> dirty; ///< For each piece of the map, whether something on it changed.
	std::atomic<bool> all_dirty = false; ///< Whether everything may look different.
	std::atomic<bool> reset = false; ///< Whether there is another map.
};

extern View3DState _view3d;

bool IsView3D(const Viewport &vp);
bool IsMainView3D();
void ClearForView3D(int left, int top, int right, int bottom);
void View3DMarkTileDirty(TileIndex tile);
void View3DMarkAllDirty();
void View3DReset();
void View3DUpdateCamera(Window *w, uint32_t delta_ms);
Point View3DScreenToMap(int x, int y, bool clamp_to_map);
bool View3DZoom(bool in);
void View3DPan(float from_x, float from_y, float to_x, float to_y);
void View3DTwist(float scale, float angle, float x, float y);
void View3DOrbit(float yaw_delta, float pitch_delta);
void View3DTurnNorth();
Vehicle *View3DVehicleAt(int x, int y);
bool View3DClickLabel(int x, int y);

/** Map-space locations for decorative animation, rebuilt with their chunk. */
struct Activity3D {
	enum class Kind { Pavement, Platform, Waiting, Chimney, Lamp, Pasture, Traffic, Points, Deciduous, FloweringTree };
	Kind kind;
	Vec3 point;
	uint32_t seed;
	bool along_x;
};

/** Renderer-local position and optional direction of a train headlight. */
struct Light3D {
	Vec3 position;
	float heading; ///< Radians, or 10 for an omnidirectional lamp.
};

/* The models, in view3d_mesh.cpp. */
void DrawBirds3D(const Vec3 &origin, Mesh3D &mesh);
void DrawActivity3D(const std::vector<Activity3D> &activity, const Vec3 &origin, Mesh3D &mesh, Mesh3D &steam, const Season3D &season = {});
void BuildChunk3D(uint cx, uint cy, bool detailed, Mesh3D &mesh, Mesh3D &lines, std::vector<Activity3D> &activity);
void BuildVehicles3D(const Vec3 &origin, float radius, float dt, Mesh3D &mesh, Mesh3D &occupied, Mesh3D &steam, std::vector<Light3D> &lights);
void BuildHalos3D(const std::vector<Light3D> &lights, Vec3 eye, Mesh3D &steam);
void BuildSelection3D(const Vec3 &origin, int radius, Mesh3D &mesh);
void BuildSurroundings3D(const Vec3 &origin, Mesh3D &mesh);
void ResetMeshes3D();
Vec3 GetVehiclePosition3D(const Vehicle *v);

/* What the viewport code knows, in viewport.cpp. */
/** Something the game would draw on a tile, with the box it fills. */
struct CapturedSprite {
	SpriteID image;
	PaletteID pal;
	int x, y, z;
	int dx, dy, dz;
};
extern std::vector<CapturedSprite> *_sprite_capture;
/** How a tile is marked. */
enum class TileMark3D : uint8_t { None, White, Blue, Red, Point, Rail, RailRed };
TileMark3D GetTileMark3D(TileIndex tile, HighLightStyle &rail);
bool HasTileMarks3D(bool &everywhere);

#endif /* VIEW3D_H */
