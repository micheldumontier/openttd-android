/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d.cpp Tests of the camera of the 3D view. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../view3d.h"
#include "../video/cocoa/diorama_audio.h"
#include "../timer/timer_game_tick.h"

#include "../safeguards.h"

static Camera3D MakeCamera(int width, int height, float distance, float yaw)
{
	Camera3D c;
	c.target = {100, 60, 2};
	c.width = width;
	c.height = height;
	c.distance = distance;
	c.yaw = yaw;
	return c;
}

TEST_CASE("3D camera - custom vertical lens keeps picking aligned after resize")
{
	auto c = MakeCamera(900, 600, 22, 1.2f);
	float automatic = c.HalfHeight();
	for (int angle : {20, 45, 75}) {
		c.vertical_fov = angle;
		for (int width : {480, 900, 1600}) {
			c.width = width;
			float x, y;
			Vec3 hit;
			REQUIRE(c.OnPlane(width * 0.65f, 400, c.target.z, hit));
			REQUIRE(c.Project(hit, x, y));
			CHECK(x == Approx(width * 0.65f).margin(0.1));
			CHECK(y == Approx(400).margin(0.1));
			CHECK(c.HalfHeight() == Approx(std::tan(angle * 3.14159265 / 360)));
		}
	}
	c.vertical_fov = 0;
	CHECK(c.HalfHeight() == automatic);
}

TEST_CASE("3D camera - middle drag orbits around a stable centre")
{
	Camera3D c = MakeCamera(1080, 720, 30, 0);
	float initial = c.Tilt();
	c.Orbit(6.2831853f + 0.5f, 0.1f);
	CHECK(c.yaw == Approx(0.5f));
	CHECK(c.distance == 30);
	c.distance = 12;
	CHECK(c.Tilt() == Approx(initial + 0.1f));
	for (float pitch : {-10.f, 10.f}) {
		c.Orbit(1, pitch);
		CHECK(c.Tilt() == Approx(pitch < 0 ? 0.24f : 1.48f));
		float x, y;
		REQUIRE(c.Project({100, 60, 2}, x, y));
		CHECK(x == Approx(540).margin(0.1));
		CHECK(y == Approx(360).margin(0.1));
	}
	c.ResetOrbit();
	CHECK(c.Tilt() == Approx(1.48f));
	c.tilt_offset = 0;
	CHECK(c.Tilt() == Approx(MakeCamera(1080, 720, 12, 0).Tilt()));
}

TEST_CASE("3D camera - directions are those of the 2D view")
{
	Camera3D c = MakeCamera(1080, 2410, 30, 0.7853982f);
	float x, y;
	REQUIRE(c.Project(c.target, x, y));
	CHECK(x == Approx(540).margin(0.1));
	CHECK(y == Approx(1205).margin(0.1));

	/* The x axis goes to the lower left, the y axis to the lower right, and up is up. */
	float px, py;
	REQUIRE(c.Project(c.target + Vec3{2, 0, 0}, px, py));
	CHECK(px < x);
	CHECK(py > y);
	REQUIRE(c.Project(c.target + Vec3{0, 2, 0}, px, py));
	CHECK(px > x);
	CHECK(py > y);
	REQUIRE(c.Project(c.target + Vec3{0, 0, 2}, px, py));
	CHECK(px == Approx(x).margin(0.1));
	CHECK(py < y);
	CHECK_FALSE(c.Project(c.Eye() * 2 - c.target, px, py));
}

TEST_CASE("3D camera - screen and map positions match")
{
	for (auto [w, h] : {std::pair{1080, 2410}, {2410, 1080}}) {
		for (float distance : {Camera3D::MIN_DISTANCE, 34.0f, Camera3D::MAX_DISTANCE}) {
			for (float yaw : {-2.5f, 0.7853982f, 2.0f}) {
				Camera3D c = MakeCamera(w, h, distance, yaw);
				Mat4 m = c.ViewProjection();
				for (auto [sx, sy] : {std::pair{0.1f, 0.1f}, {0.9f, 0.3f}, {0.4f, 0.95f}}) {
					Vec3 p;
					REQUIRE(c.OnPlane(sx * w, sy * h, 2, p));
					float x, y;
					REQUIRE(c.Project(p, x, y));
					CHECK(x == Approx(sx * w).margin(0.5));
					CHECK(y == Approx(sy * h).margin(0.5));
					/* The graphics hardware has to agree. */
					float cw = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
					CHECK(((m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12]) / cw + 1) / 2 == Approx(sx).margin(0.002));
					CHECK((1 - (m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13]) / cw) / 2 == Approx(sy).margin(0.002));
				}
			}
		}
	}
}

TEST_CASE("3D camera - the map stays under the fingers")
{
	Camera3D c = MakeCamera(1080, 2410, 30, 1.2f);
	Vec3 before, after;
	REQUIRE(c.OnPlane(300, 1500, 2, before));
	c.Pan(300, 1500, 450, 1400);
	REQUIRE(c.OnPlane(450, 1400, 2, after));
	CHECK(after.x == Approx(before.x).margin(0.02));
	CHECK(after.y == Approx(before.y).margin(0.02));

	REQUIRE(c.OnPlane(700, 900, 2, before));
	c.Twist(1.4f, 0.5f, 700, 900);
	REQUIRE(c.OnPlane(700, 900, 2, after));
	CHECK(after.x == Approx(before.x).margin(0.02));
	CHECK(after.y == Approx(before.y).margin(0.02));
	CHECK(c.distance == Approx(30 / 1.4f));

	c.Twist(1000, 0, 500, 500);
	CHECK(c.distance == Camera3D::MIN_DISTANCE);
	c.Twist(0.0001f, 0, 500, 500);
	CHECK(c.distance == Camera3D::MAX_DISTANCE);
}

TEST_CASE("3D camera - turning the fingers clockwise turns the map clockwise")
{
	Camera3D c = MakeCamera(1000, 1000, 30, 0.7853982f);
	Vec3 p;
	REQUIRE(c.OnPlane(500, 300, 2, p));
	c.Twist(1, 0.3f, 500, 500);
	float x, y;
	REQUIRE(c.Project(p, x, y));
	CHECK(x > 510);
}

TEST_CASE("3D lens - reconstruct focal and off-axis depth from the projection")
{
	for (float distance : {Camera3D::MIN_DISTANCE, 22.0f, Camera3D::MAX_DISTANCE}) {
		for (auto [w, h] : {std::pair{1800, 1200}, {900, 600}, {800, 1200}}) {
			Camera3D c = MakeCamera(w, h, distance, 1.2f);
			Mat4 m = c.ViewProjection();
			Vec3 forward = (c.target - c.Eye()).Normalized();
			for (float factor : {0.6f, 1.0f, 1.6f}) {
				Vec3 p = c.Eye() + forward * (distance * factor);
				if (factor != 1.0f) p = p + forward.Cross({0, 0, 1}) * (distance * 0.08f);
				float clip_z = m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
				float clip_w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
				float depth = (clip_z / clip_w + 1) * 0.5f;
				REQUIRE(depth > 0);
				REQUIRE(depth < 1);
				float z = c.NearPlane() * c.FarPlane() / (c.FarPlane() - depth * (c.FarPlane() - c.NearPlane()));
				CHECK(z == Approx(distance * factor).epsilon(0.0001));
			}
		}
	}
}

TEST_CASE("3D camera - trackside lens stays centred on the locomotive")
{
	Camera3D c = MakeCamera(900, 600, Camera3D::MIN_DISTANCE, 1.12f);
	c.tilt_offset = 0.24f - c.Tilt();
	for (float yaw : {-3.1f, -1.12f, 1.12f, 3.1f}) {
		c.yaw = yaw;
		float x, y;
		REQUIRE(c.Project(c.target, x, y));
		CHECK(x == Approx(450.f).margin(0.01));
		CHECK(y == Approx(300.f).margin(0.01));
		CHECK(c.Eye().z == Approx(c.target.z + c.distance * std::sin(0.24f)));
		Vec3 hit;
		REQUIRE(c.OnPlane(x, y, c.target.z, hit));
		CHECK((hit - c.target).Dot(hit - c.target) < 0.00001f);
	}
}

TEST_CASE("3D scenery - grazing and walking use simulation ticks")
{
	struct RestoreTick {
		TimerGameTick::TickCounter tick = TimerGameTick::counter;
		~RestoreTick() { TimerGameTick::counter = tick; }
	} restore;
	Vec3 point = _view3d.camera.Eye();
	for (auto kind : {Activity3D::Kind::Pasture, Activity3D::Kind::Pavement}) {
		std::vector<Activity3D> activity{{kind,point,8317,true}};
		Mesh3D initial, paused, moved, steam;
		TimerGameTick::counter = 30;
		DrawActivity3D(activity, point, initial, steam);
		DrawActivity3D(activity, point, paused, steam);
		TimerGameTick::counter += 58;
		DrawActivity3D(activity, point, moved, steam);
		REQUIRE_FALSE(initial.empty());
		REQUIRE(initial.size() % 4 == 0);
		REQUIRE(initial.size() == paused.size());
		REQUIRE(initial.size() == moved.size());
		auto same = [](const Vertex3D &a, const Vertex3D &b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
		CHECK(std::equal(initial.begin(), initial.end(), paused.begin(), same));
		CHECK_FALSE(std::equal(initial.begin(), initial.end(), moved.begin(), same));
		CHECK(steam.empty());
	}
}

#if defined(WITH_COCOA) && defined(WITH_OPENGL)
TEST_CASE("Diorama audio - panning follows the screen and zoom attenuates")
{
	Camera3D c = MakeCamera(900,600,5,0);
	Vec3 source = c.target+Vec3{0,2,0};
	auto centre = DioramaAudio::Locate(c,c.target);
	auto right = DioramaAudio::Locate(c,source);
	CHECK(centre.left == Approx(centre.right));
	CHECK(right.right > 2*right.left);
	c.yaw = 3.14159265f;
	auto left = DioramaAudio::Locate(c,source);
	CHECK(left.left == Approx(right.right));
	CHECK(left.right == Approx(right.left));
	c.distance = 20;
	CHECK(DioramaAudio::Locate(c,c.target).left < centre.left*0.3f);
}

TEST_CASE("Diorama audio - station signals, channel isolation, mute and fade")
{
	using namespace DioramaAudio;
	Scene scene;
	std::array<int16_t,1024> block{};
	auto render = [&](uint8_t volume = 100) {
		block.fill(0);
		Submit(scene);
		Mix(block.data(),512,44100,volume);
		int peak = 0, other = 0;
		for (size_t i = 0; i < block.size(); i += 2) {
			peak = std::max(peak,std::abs(int(block[i])));
			other = std::max(other,std::abs(int(block[i+1])));
		}
		CHECK(other == 0);
		return peak;
	};
	scene.trains[0] = {23, {1,0}, 0, true, true, true};
	CHECK(render() == 0);
	scene.trains[0].loading = false;
	for (int i = 0; i < 10; ++i) render();
	CHECK(render() > 1000);
	CHECK(render(0) == 0);
	scene = {};
	for (int i = 0; i < 90; ++i) render();
	CHECK(render() == 0);
	scene.rain = {1,0};
	CHECK(render() > 0);
	scene = {};
	for (int i = 0; i < 100; ++i) render();
	CHECK(render() == 0);
}
#endif

TEST_CASE("Diorama seasons - petals and fallen leaves")
{
	Vec3 point = _view3d.camera.Eye();
	Mesh3D mesh, steam;
	std::vector<Activity3D> trees{{Activity3D::Kind::FloweringTree,point,33,false}};
	for (float month : {0.f,3.5f,6.5f,9.5f}) {
		mesh.clear();
		DrawActivity3D(trees,point,mesh,steam,Season3D::At(month));
		CHECK(mesh.empty() == (month == 0.f || month == 6.5f));
		CHECK(mesh.size()%4 == 0);
	}
}

TEST_CASE("Diorama seasons - calendar landmarks and year rollover")
{
	CHECK(Season3D::At(3.5f).blossom == Approx(1));
	CHECK(Season3D::At(6.5f).summer == Approx(1));
	CHECK(Season3D::At(9.5f).autumn == Approx(1));
	CHECK(Season3D::At(0).bare == Approx(1));
	CHECK(Season3D::At(12).bare == Approx(Season3D::At(0).bare));
	for (int i = 0; i <= 366; ++i) {
		auto season = Season3D::At(i*12.f/366);
		for (float weight : {season.blossom,season.summer,season.autumn,season.bare}) {
			CHECK(weight >= 0);
			CHECK(weight <= 1);
		}
	}
}

TEST_CASE("Diorama scenery - overrides leave the automatic clocks independent")
{
	Scenery3D scene;
	Scenery3D::Conditions front{0.6f, 0.3f, 0.2f, 0.f, 0.4f};
	CHECK(scene.Month(8.7f) == Approx(8.7f));
	CHECK(scene.Phase(0.61f) == Approx(0.61f));
	CHECK(scene.Resolve(front).wet == Approx(front.wet));

	scene.season = Scenery3D::Season::Spring;
	CHECK(Season3D::At(scene.Month(0)).blossom == Approx(1));
	scene.season = Scenery3D::Season::Autumn;
	CHECK(Season3D::At(scene.Month(0)).autumn == Approx(1));
	scene.season = Scenery3D::Season::Summer;
	scene.time = Scenery3D::Time::Sunrise;
	auto sunrise = scene.Phase(0);
	scene.time = Scenery3D::Time::Sunset;
	CHECK(sunrise > 0.5f);
	CHECK(sunrise + scene.Phase(0) == Approx(1));
	scene.time = Scenery3D::Time::Night;
	scene.weather = Scenery3D::Weather::Snow;
	CHECK(scene.Phase(0) == Approx(0.5f));
	CHECK(Season3D::At(scene.Month(0)).summer == Approx(1));
	CHECK(scene.Resolve(front).winter == 1);
	CHECK(scene.Resolve(front).shower == 1);
	CHECK(scene.Resolve(front).wet == 0);

	front.winter = 1;
	scene.season = Scenery3D::Season::Winter;
	scene.time = Scenery3D::Time::Day;
	scene.weather = Scenery3D::Weather::Rain;
	CHECK(scene.Phase(0.5f) == Approx(0.1f));
	CHECK(Season3D::At(scene.Month(6)).bare == Approx(1));
	CHECK(scene.Resolve(front).winter == 0);
	CHECK(scene.Resolve(front).wet == 1);
	scene.weather = Scenery3D::Weather::Clear;
	CHECK(scene.Resolve(front).winter == 1);
	CHECK(scene.Resolve(front).shower == 0);
	scene.weather = Scenery3D::Weather::Cloudy;
	CHECK(scene.Resolve(front).cloud == 1);
	CHECK(scene.Resolve(front).shower == 0);
	scene.weather = Scenery3D::Weather::Mist;
	CHECK(scene.Resolve(front).mist == 1);
	scene.weather = Scenery3D::Weather::Automatic;
	CHECK(scene.Resolve(front).shower == Approx(front.shower));
}
