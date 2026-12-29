/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d.cpp The main map drawn in 3D: the camera, and finding out what is where on the screen. */

#include "stdafx.h"
#include "blitter/factory.hpp"
#include "view3d.h"
#include "bridge_map.h"
#include "tunnelbridge_map.h"
#include "company_func.h"
#include "landscape.h"
#include "openttd.h"
#include "progress.h"
#include "settings_type.h"
#include "signs_base.h"
#include "signs_func.h"
#include "station_base.h"
#include "station_func.h"
#include "town.h"
#include "vehicle_base.h"
#include "vehicle_func.h"
#include "viewport_func.h"
#include "waypoint_base.h"
#include "waypoint_func.h"
#include "window_func.h"
#include "window_gui.h"

#include "video/cocoa/diorama.h"
#include "safeguards.h"

View3DState _view3d;

static constexpr float UNITS = TILE_SIZE; ///< Map units per tile.

/** Angle between the ground and the direction to the camera: steeper from further away, as buildings hide less then. */
float Camera3D::Tilt() const
{
	if (this->orbit_pitch > 0) return this->orbit_pitch;
	float f = Clamp((this->distance - MIN_DISTANCE) / (MAX_DISTANCE - MIN_DISTANCE), 0.0f, 1.0f);
	return 0.53f + 0.51f * std::sqrt(f) + this->tilt_offset;
}

/** Half of the height of the screen, at a distance of 1. */
float Camera3D::HalfHeight() const
{
	if (this->vertical_fov != 0) return std::tan(this->vertical_fov * (3.14159265f / 360.f));
	return this->width >= this->height ? 0.29f : 0.42f;
}

Vec3 Camera3D::Eye() const
{
	float t = this->Tilt();
	return this->target + Vec3{std::cos(this->yaw) * std::cos(t), std::sin(this->yaw) * std::cos(t), std::sin(t)} * this->distance;
}

/** Axes of the screen: to the right, up, and into the distance. */
static std::tuple<Vec3, Vec3, Vec3> CameraAxes(const Camera3D &c)
{
	Vec3 forward = (c.target - c.Eye()).Normalized();
	Vec3 right = forward.Cross({0, 0, 1}).Normalized();
	return {right, right.Cross(forward), forward};
}

/**
 * Get the direction from the camera through a point on the screen.
 * @param x Horizontal position in pixels.
 * @param y Vertical position in pixels.
 * @return The direction.
 */
Vec3 Camera3D::Ray(float x, float y) const
{
	auto [right, up, forward] = CameraAxes(*this);
	float unit = 2 * this->HalfHeight() / this->height;
	return (forward + right * ((x - this->width / 2.0f) * unit) + up * ((this->height / 2.0f - y) * unit)).Normalized();
}

Mat4 Camera3D::ViewProjection() const
{
	auto [r, u, f] = CameraAxes(*this);
	Vec3 e = this->Eye();
	float near = this->NearPlane();
	float far = this->FarPlane();
	float sy = 1 / this->HalfHeight();
	float sx = sy * this->height / this->width;
	float a = (far + near) / (far - near);
	float b = -2 * far * near / (far - near);
	return {
		sx * r.x, sy * u.x, a * f.x, f.x,
		sx * r.y, sy * u.y, a * f.y, f.y,
		sx * r.z, sy * u.z, a * f.z, f.z,
		-sx * r.Dot(e), -sy * u.Dot(e), -a * f.Dot(e) + b, -f.Dot(e)};
}

/**
 * Get where something is on the screen.
 * @param p What to look for.
 * @param[out] x Horizontal position in pixels.
 * @param[out] y Vertical position in pixels.
 * @return False when it is behind the camera.
 */
bool Camera3D::Project(const Vec3 &p, float &x, float &y) const
{
	auto [right, up, forward] = CameraAxes(*this);
	Vec3 d = p - this->Eye();
	float depth = d.Dot(forward);
	if (depth < 0.1f) return false;
	float unit = 2 * this->HalfHeight() / this->height;
	x = this->width / 2.0f + d.Dot(right) / depth / unit;
	y = this->height / 2.0f - d.Dot(up) / depth / unit;
	return true;
}

/** Get the point at height \a z that is seen at the given place of the screen. */
bool Camera3D::OnPlane(float x, float y, float z, Vec3 &result) const
{
	Vec3 dir = this->Ray(x, y);
	Vec3 eye = this->Eye();
	if (dir.z > -0.02f) return false;
	result = eye + dir * ((z - eye.z) / dir.z);
	return true;
}

/**
 * Zoom and turn with two fingers. What is between the fingers stays there.
 * @param scale How much further the fingers are apart than before.
 * @param angle How far the fingers turned, clockwise.
 * @param x Horizontal position between the fingers.
 * @param y Vertical position between the fingers.
 */
void Camera3D::Twist(float scale, float angle, float x, float y)
{
	Vec3 before, after;
	bool valid = this->OnPlane(x, y, this->target.z, before);
	this->distance = Clamp(this->distance / std::max(scale, 0.01f), MIN_DISTANCE, MAX_DISTANCE);
	this->yaw = std::remainder(this->yaw + angle, 6.2831853f);
	if (valid && this->OnPlane(x, y, this->target.z, after)) this->target = this->target + before - after;
}

/** Move the map such that what was at the first position is at the second. */
void Camera3D::Pan(float from_x, float from_y, float to_x, float to_y)
{
	Vec3 from, to;
	if (!this->OnPlane(from_x, from_y, this->target.z, from) || !this->OnPlane(to_x, to_y, this->target.z, to)) return;
	Vec3 d = from - to;
	/* Close to the horizon a small movement of the finger is a huge distance. */
	float length = std::sqrt(d.Dot(d));
	if (length > this->distance) d = d * (this->distance / length);
	this->target = this->target + d;
}

/** Whether the map in this viewport is drawn in 3D. */
bool IsView3D(const Viewport &vp)
{
	if (!_view3d.available || !_settings_client.gui.map_3d || BlitterFactory::GetCurrentBlitter()->GetScreenDepth() != 32) return false;
	if (_game_mode != GameMode::Normal && _game_mode != GameMode::Menu && _game_mode != GameMode::Editor) return false;
	const Window *w = GetMainWindow();
	return w != nullptr && w->viewport.get() == &vp;
}

/** Whether the main map is drawn in 3D. */
bool IsMainView3D()
{
	const Window *w = GetMainWindow();
	return w != nullptr && w->viewport != nullptr && IsView3D(*w->viewport);
}

/** Something changed on this tile, so its model has to be built again. */
void View3DMarkTileDirty(TileIndex tile)
{
	if (_view3d.dirty.empty() || tile >= Map::Size()) return;
	uint x = TileX(tile), y = TileY(tile);
	/* The walls of foundations depend on the tiles next to them. */
	uint x0 = (x > 1 ? x - 2 : 0) / CHUNK3D_SIZE, x1 = std::min((x + 2) / CHUNK3D_SIZE, _view3d.chunks_x - 1);
	uint y0 = (y > 1 ? y - 2 : 0) / CHUNK3D_SIZE, y1 = std::min((y + 2) / CHUNK3D_SIZE, _view3d.chunks_y - 1);
	for (uint cy = y0; cy <= y1; cy++) {
		for (uint cx = x0; cx <= x1; cx++) _view3d.dirty[cy * _view3d.chunks_x + cx] = 1;
	}
}

/** Everything may look different, like after changing a setting. */
void View3DMarkAllDirty()
{
	_view3d.all_dirty = true;
}

/** There is another map. */
void View3DReset()
{
	_view3d.dirty.clear();
	Diorama::StopCamera();
	_view3d.reset = true;
}

/** The scroll position that was last given to the viewport; when it is another one, something else wants to go somewhere. */
static Point _last_scroll = {INT32_MIN, INT32_MIN};
static float _zoom_goal = 0; ///< Distance that is being zoomed to, or 0.
static bool _turn_north = false; ///< Whether to turn back to the usual direction.
static Vec3 _scroll_goal; ///< Where to scroll to.
static bool _scrolling = false; ///< Whether to scroll there.

static Point TargetToScroll(const Viewport &vp, const Vec3 &t)
{
	return {static_cast<int>((t.y - t.x) * UNITS * 2 * ZOOM_BASE) - vp.virtual_width / 2,
			static_cast<int>((t.x + t.y - t.z) * UNITS * ZOOM_BASE) - vp.virtual_height / 2};
}

static Vec3 ScrollToTarget(const Viewport &vp, int x, int y)
{
	Point pt = InverseRemapCoords2(x + vp.virtual_width / 2, y + vp.virtual_height / 2, true);
	Vec3 result{pt.x / UNITS, pt.y / UNITS, 0};
	result.z = GetSlopePixelZ(pt.x, pt.y) / UNITS;
	return result;
}

/**
 * Move the camera, and tell the viewport where it is, for everything that is not drawn in 3D.
 * @param w The main window.
 * @param delta_ms Milliseconds since the last time.
 */
void View3DUpdateCamera(Window *w, uint32_t delta_ms)
{
	ViewportData &vp = *w->viewport;
	Camera3D &c = _view3d.camera;
	c.width = std::max(1, vp.width);
	c.height = std::max(1, vp.height);
	float ease = 1 - std::exp(-static_cast<float>(std::min<uint32_t>(delta_ms, 100)) / 90.0f);

	if (vp.follow_vehicle != VehicleID::Invalid() || vp.dest_scrollpos_x != _last_scroll.x || vp.dest_scrollpos_y != _last_scroll.y) {
		Diorama::StopCamera();
	}
	bool cinematic = Diorama::MoveCamera(std::min<uint32_t>(delta_ms, 100)*0.001f);
	if (cinematic) {
		_scrolling = _turn_north = false;
		_zoom_goal = 0;
	} else if (vp.follow_vehicle != VehicleID::Invalid()) {
		c.target = c.target + (GetVehiclePosition3D(Vehicle::Get(vp.follow_vehicle)->GetMovingFront()) - c.target) * ease;
		_scrolling = false;
	} else {
		if (vp.scrollpos_x != _last_scroll.x || vp.scrollpos_y != _last_scroll.y) {
			/* Jumped. */
			c.target = ScrollToTarget(vp, vp.scrollpos_x, vp.scrollpos_y);
			_scrolling = false;
		}
		if (vp.dest_scrollpos_x != _last_scroll.x || vp.dest_scrollpos_y != _last_scroll.y) {
			_scroll_goal = ScrollToTarget(vp, vp.dest_scrollpos_x, vp.dest_scrollpos_y);
			_scrolling = true;
		}
		if (_scrolling) {
			Vec3 d = _scroll_goal - c.target;
			c.target = c.target + d * ease;
			if (d.Dot(d) < 0.001f) _scrolling = false;
		}
	}

	c.target.x = Clamp(c.target.x, 1.0f, static_cast<float>(Map::SizeX() - 2));
	c.target.y = Clamp(c.target.y, 1.0f, static_cast<float>(Map::SizeY() - 2));
	/* Follow the height of the land slowly, otherwise dragging the map over hills is shaky. */
	float ground = GetSlopePixelZ(static_cast<int>(c.target.x * UNITS), static_cast<int>(c.target.y * UNITS)) / UNITS;
	if (!cinematic) {
		c.target.z += (ground - c.target.z) * ease * 0.5f;
		c.tilt_offset *= 1-ease;
	}

	if (_zoom_goal > 0) {
		c.distance += (_zoom_goal - c.distance) * ease;
		if (std::abs(_zoom_goal - c.distance) < 0.05f) _zoom_goal = 0;
	}
	if (_turn_north) {
		float d = std::remainder(0.7853982f - c.yaw, 6.2831853f);
		c.yaw += d * ease;
		if (std::abs(d) < 0.002f) _turn_north = false;
	}
	_view3d.fade += ((_view3d.highlight ? 1.0f : 0.0f) - _view3d.fade) * ease;
	if (_view3d.fade < 0.004f) _view3d.fade = 0;

	_last_scroll = TargetToScroll(vp, c.target);
	vp.scrollpos_x = vp.dest_scrollpos_x = vp.virtual_left = _last_scroll.x;
	vp.scrollpos_y = vp.dest_scrollpos_y = vp.virtual_top = _last_scroll.y;
}

/** Let go of a vehicle that is being followed, as the player moves the map. */
static void TakeControl()
{
	Diorama::StopCamera();
	Window *w = GetMainWindow();
	w->viewport->CancelFollow(*w);
	_scrolling = false;
}

void View3DPan(float from_x, float from_y, float to_x, float to_y)
{
	TakeControl();
	_view3d.camera.Pan(from_x, from_y, to_x, to_y);
	_last_scroll = TargetToScroll(*GetMainWindow()->viewport, _view3d.camera.target);
	ViewportData &vp = *GetMainWindow()->viewport;
	vp.scrollpos_x = vp.dest_scrollpos_x = _last_scroll.x;
	vp.scrollpos_y = vp.dest_scrollpos_y = _last_scroll.y;
}

void View3DTwist(float scale, float angle, float x, float y)
{
	_zoom_goal = 0;
	_turn_north = false;
	_view3d.camera.Twist(scale, angle, x, y);
	View3DPan(0, 0, 0, 0);
}

/** Orbit around the centre of the view without crossing the horizon or the vertical pole. */
void Camera3D::Orbit(float yaw_delta, float pitch_delta)
{
	this->yaw = std::remainder(this->yaw + yaw_delta, 6.2831853f);
	this->orbit_pitch = Clamp(this->Tilt() + pitch_delta, 0.24f, 1.48f);
	this->tilt_offset = 0;
}

void Camera3D::ResetOrbit()
{
	if (this->orbit_pitch == 0) return;
	float pitch = this->orbit_pitch;
	this->orbit_pitch = 0;
	this->tilt_offset = pitch - this->Tilt(); // Ease back to automatic tilt.
}

void View3DOrbit(float yaw_delta, float pitch_delta)
{
	if (yaw_delta == 0 && pitch_delta == 0) return;
	_zoom_goal = 0;
	_turn_north = false;
	_view3d.camera.Orbit(yaw_delta, pitch_delta);
	View3DPan(0, 0, 0, 0);
}

void View3DTurnNorth()
{
	Diorama::StopCamera();
	_view3d.camera.ResetOrbit();
	_turn_north = true;
}

/**
 * Zoom by one step.
 * @param in Whether to zoom in.
 * @return False when that is not possible any further.
 */
bool View3DZoom(bool in)
{
	Diorama::StopCamera();
	float current = _zoom_goal > 0 ? _zoom_goal : _view3d.camera.distance;
	float next = Clamp(in ? current / 1.5f : current * 1.5f, Camera3D::MIN_DISTANCE, Camera3D::MAX_DISTANCE);
	if (std::abs(next - current) < 0.01f) return false;
	_zoom_goal = next;
	return true;
}

/**
 * Find the place on the map that is seen somewhere on the screen.
 * @param x Horizontal position in the main window.
 * @param y Vertical position in the main window.
 * @param clamp_to_map Whether to use the edge of the map for what is outside.
 * @return Map coordinates, or (-1, -1) when there is nothing.
 */
Point View3DScreenToMap(int x, int y, bool clamp_to_map)
{
	const Camera3D &c = _view3d.camera;
	Vec3 pos = c.Eye();
	Vec3 dir = c.Ray(x, y);
	int max_x = Map::MaxX() * TILE_SIZE - 1;
	int max_y = Map::MaxY() * TILE_SIZE - 1;
	const float stride = c.distance / 400;
	float step = stride;
	TileIndex last_bridge = INVALID_TILE;
	float deck = 0;
	auto height = [&](const Vec3 &p) {
		int px = Clamp(static_cast<int>(p.x * UNITS), 0, max_x);
		int py = Clamp(static_cast<int>(p.y * UNITS), 0, max_y);
		TileIndex tile = TileVirtXY(px, py);
		if (IsBridgeAbove(tile) || IsBridgeTile(tile)) {
			bool middle = IsBridgeAbove(tile);
			Axis axis = middle ? GetBridgeAxis(tile) : DiagDirToAxis(GetTunnelBridgeDirection(tile));
			float side = axis == Axis::X ? p.y - TileY(tile) : p.x - TileX(tile);
			if (side >= BRIDGE_INSET_3D && side <= 1 - BRIDGE_INSET_3D) {
				if (!middle) return GetSlopePixelZ(px, py, true) / UNITS;
				/* Only intercept rays crossing the deck from above. Keep the
				 * ground selectable through the space under a high bridge. */
				if (last_bridge != tile) {
					last_bridge = tile;
					deck = GetBridgePixelHeight(GetSouthernBridgeEnd(tile)) / UNITS;
				}
				if (p.z >= deck - stride) return deck;
			}
		}
		return GetSlopePixelZ(px, py) / UNITS;
	};

	float travelled = 0;
	float limit = c.distance * 5;
	while (height(pos) < pos.z) {
		if (travelled > limit) {
			/* The sky. */
			if (!clamp_to_map) return {-1, -1};
			break;
		}
		pos = pos + dir * step;
		travelled += step;
	}
	/* Went through the surface within the last step. */
	for (int i = 0; i < 6; i++) {
		step /= 2;
		pos = pos + dir * (height(pos) < pos.z ? step : -step);
	}

	Point pt{static_cast<int>(std::floor(pos.x * UNITS)), static_cast<int>(std::floor(pos.y * UNITS))};
	if (!clamp_to_map && (!IsInsideMM(pt.x, 0, max_x + 1) || !IsInsideMM(pt.y, 0, max_y + 1))) return {-1, -1};
	int min = _settings_game.construction.freeform_edges ? TILE_SIZE : 0;
	return {Clamp(pt.x, min, max_x), Clamp(pt.y, min, max_y)};
}

/** Find the vehicle at a position on the screen, or right next to it. */
Vehicle *View3DVehicleAt(int x, int y)
{
	const Camera3D &c = _view3d.camera;
	float pixels_per_tile = c.height / (2 * c.HalfHeight() * c.distance);
	float best = std::max(pixels_per_tile * 0.35f, 12.0f);
	Vehicle *found = nullptr;
	for (Vehicle *v : Vehicle::Iterate()) {
		if (v->vehstatus.Any({VehState::Hidden, VehState::Unclickable})) continue;
		Vec3 p = GetVehiclePosition3D(v);
		if (std::abs(p.x - c.target.x) + std::abs(p.y - c.target.y) > c.distance * 4) continue;
		float sx, sy;
		if (!c.Project(p + Vec3{0, 0, 0.12f}, sx, sy)) continue;
		float d = std::hypot(sx - x, sy - y);
		if (d >= best) continue;
		best = d;
		found = v;
	}
	return found;
}

/**
 * Handle a click on one of the names on the map.
 * @return Whether there was one.
 */
bool View3DClickLabel(int x, int y)
{
	for (const Label3D &label : _view3d.labels) {
		if (label.width == 0 || std::abs(x - label.x) > label.width / 2 || std::abs(y - label.y) > label.height / 2) continue;
		switch (label.type) {
			case Label3D::Type::Town: if (Town::IsValidID(label.id) && !Diorama::Inspect(Diorama::Item::Town, label.id)) ShowTownViewWindow(static_cast<TownID>(label.id)); break;
			case Label3D::Type::Station: if (Station::IsValidID(label.id) && !Diorama::Inspect(Diorama::Item::Station, label.id)) ShowStationViewWindow(static_cast<StationID>(label.id)); break;
			case Label3D::Type::Waypoint: if (Waypoint::IsValidID(label.id)) ShowWaypointWindow(Waypoint::Get(label.id)); break;
			case Label3D::Type::Sign: if (Sign::IsValidID(label.id)) HandleClickOnSign(Sign::Get(label.id)); break;
		}
		return true;
	}
	return false;
}
