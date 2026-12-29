/** @file diorama_audio.cpp Spatial ambience and railway sounds for the 3D viewport. */
#include "../../stdafx.h"
#include "../../view3d.h"
#include "../../openttd.h"
#include "../../settings_type.h"
#include "../../train.h"
#include "../../station_map.h"
#include "../../water_map.h"
#include "diorama_audio.h"
#include "../../safeguards.h"

namespace DioramaAudio {

/* One producer under the game lock, one consumer in Core Audio. Never wait
 * for the other thread or access game objects in the audio callback. */
static std::atomic_flag busy = ATOMIC_FLAG_INIT;
static Scene pending;
static bool fresh = false;

void Submit(const Scene &scene)
{
	if (busy.test_and_set(std::memory_order_acquire)) return;
	pending = scene;
	fresh = true;
	busy.clear(std::memory_order_release);
}

static Stereo Scale(Stereo v, float amount)
{
	return {v.left*amount, v.right*amount};
}

static float Power(Stereo v)
{
	return v.left*v.left + v.right*v.right;
}

/* Place the listener between the lens and its focal plane. Use the same
 * right vector as CameraAxes and constant-power stereo panning. */
Stereo Locate(const Camera3D &camera, const Vec3 &point)
{
	Vec3 delta = point-camera.target;
	float distance = camera.distance;
	float pan = (-delta.x*std::sin(camera.yaw)+delta.y*std::cos(camera.yaw))/(distance*0.52f);
	pan = std::clamp(pan, -0.96f, 0.96f);
	float gain = 1.f/(1.f+0.061f*delta.Dot(delta)+0.011f*distance*distance);
	return {gain*std::sqrt(0.5f-0.5f*pan), gain*std::sqrt(0.5f+0.5f*pan)};
}

void Update(const Camera3D &camera, float daylight, float rain)
{
	Scene scene;
	if (_game_mode != GameMode::Normal || _pause_mode.Any() || camera.distance > 55) {
		Submit(scene);
		return;
	}
	if (_settings_client.sound.vehicle) {
		for (const Train *train : Train::Iterate()) {
			if (!train->IsFrontEngine() || train->IsInDepot() || train->vehstatus.Test(VehState::Crashed)) continue;
			auto *front = train->GetMovingFront();
			if (front->vehstatus.Test(VehState::Hidden)) continue;
			Vec3 point = GetVehiclePosition3D(front);
			Vec3 d = point-camera.target;
			if (d.Dot(d) > 24*24) continue;
			auto &voices = scene.trains;
			auto weakest = std::min_element(voices.begin(),voices.end(),[](auto &a, auto &b) { return Power(a.gain)<Power(b.gain); });
			Stereo gain = Locate(camera,point);
			if (Power(gain) <= Power(weakest->gain)) continue;
			bool steam = Engine::Get(train->engine_type)->VehInfo<RailVehicleInfo>().engclass == EngineClass::Steam;
			*weakest = {train->index.base(), gain, std::min(1.f, train->cur_speed/120.f), steam, train->current_order.IsType(OT_LOADING), IsRailStationTile(front->tile)};
		}
	}
	if (_settings_client.sound.ambient) {
		/* Integrate both banks, so crossing a winding river does not snap
		 * the source between two equally close tiles. */
		for (int dy = -8; dy <= 8; ++dy) {
			for (int dx = -8; dx <= 8; ++dx) {
				int x = int(camera.target.x)+dx, y = int(camera.target.y)+dy;
				if (x < 0 || y < 0 || x >= int(Map::SizeX()) || y >= int(Map::SizeY())) continue;
				TileIndex t = TileXY(x,y);
				bool water = IsTileType(t,TileType::Water) && IsRiver(t);
				if (!water && !IsTileType(t,TileType::Trees) && !IsTileType(t,TileType::Clear)) continue;
				Stereo gain = Locate(camera,{x+0.5f,y+0.5f,TileHeight(t)*0.5f});
				if (water) {
					scene.water.left += gain.left*gain.left;
					scene.water.right += gain.right*gain.right;
				} else if ((x*13+y*7)%19 == 0 && Power(gain)>Power(scene.birds)) {
					scene.birds = gain;
				}
			}
		}
		auto bank = [](float power) { return std::sqrt(power/(power+7.f)); };
		scene.water = {bank(scene.water.left),bank(scene.water.right)};
		scene.birds = Scale(scene.birds,daylight*(1-0.88f*rain));
		scene.rain = Scale(Locate(camera,camera.target),rain);
	}
	Submit(scene);
}

static constexpr float TAU = 6.2831853f;
static float Osc(float &phase, float hz, float dt)
{
	phase += hz*dt;
	phase -= std::floor(phase);
	return std::sin(TAU*phase);
}

/* Separate from both simulation RNGs. */
static float Noise()
{
	static uint32_t state = 0x4acf8123;
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	return (state >> 8)*(1.f/8388608.f)-1;
}

static float Follow(float &value, float target, float amount)
{
	value += (target-value)*amount;
	return value;
}

static void Approach(Stereo &gain, Stereo goal, float amount)
{
	Follow(gain.left,goal.left,amount);
	Follow(gain.right,goal.right,amount);
}

static void Add(Stereo &out, Stereo gain, float value)
{
	out.left += gain.left*value;
	out.right += gain.right*value;
}

struct TrainSound {
	EngineVoice voice;
	Stereo level;
	float speed = 0, cycle = 0, joint = 0, puff = 0, impact = 0;
	float bass = 0, hiss = 0, ring = 0, whistle = 4, pipe = 0, second = 0;

	float Sample(float dt)
	{
		Follow(speed,voice.speed,std::min(1.f,dt*14));
		float sound = 0;
		if (speed > 0.001f) {
			/* Four exhaust pulses per driver revolution. Each rail joint
			 * produces two short impacts from the passing wheelset. */
			cycle += 9.6f*speed*dt;
			if (cycle >= 1) { cycle -= 1; puff = 1; }
			float previous = joint;
			joint += 3.9f*speed*dt;
			if (joint >= 1) { joint -= 1; impact = 1; }
			if (previous < 0.24f && joint >= 0.24f) impact = 0.77f;
			puff *= 1-dt*(14+speed*9);
			impact *= 1-dt*69;
			float air = Noise();
			float low = Follow(bass,air,std::min(1.f,dt*1370));
			float high = Follow(hiss,air,std::min(1.f,dt*8900));
			if (voice.steam) sound += puff*(0.78f*low+0.31f*high);
			sound += 0.19f*low*std::sqrt(speed);
			sound += impact*(0.21f*air+0.135f*Osc(ring,373,dt)+0.09f*std::sin(TAU*ring*3));
		}
		if (whistle < 4) whistle += dt;
		if (whistle < 1.65f) {
			/* A short, breathy two-pipe departure signal with a soft tail. */
			float envelope = std::min(1.f,whistle*14)*std::exp(-5.3f*std::max(0.f,whistle-0.74f));
			float pitch = 516+3*std::sin(whistle*31)-33*(1-envelope);
			sound += envelope*(0.122f*Osc(pipe,pitch,dt)+0.082f*Osc(second,pitch*1.194f,dt)+0.016f*Noise());
		}
		return sound;
	}
};

struct WeatherSound {
	float stream = 0, rumble = 0, ripple = 0, air = 0, drop = 0, drip = 0, pitch = 0;
	float Sample(float dt, float water, float rain)
	{
		float n = Noise();
		float mid = Follow(stream,n,std::min(1.f,dt*5400));
		float low = Follow(rumble,n,std::min(1.f,dt*680));
		float surge = 0.86f+0.14f*Osc(ripple,0.31f,dt);
		float value = water*surge*(0.23f*low+0.096f*mid);
		float shower = Noise();
		float soft = Follow(air,shower,std::min(1.f,dt*14300));
		if (n > 1-160*dt) { drop = 1; pitch = 1630+870*Noise(); }
		drop *= 1-215*dt;
		return value+rain*(0.115f*soft+0.033f*shower+0.075f*drop*Osc(drip,pitch+350*drop,dt));
	}
};

struct Song {
	float time = -0.42f, pitch = 0, phase = 0;
	float Sample(float dt)
	{
		time += dt;
		if (time < 0) return 0;
		if (time > 0.77f) {
			time = -3.4f+1.63f*Noise();
			pitch = 460*Noise();
			return 0;
		}
		int note = int(time/0.201f);
		float t = (time-0.201f*note)/0.139f;
		if (t >= 1) return 0;
		constexpr float intervals[] = {0, 340, -115, 165};
		float hz = 2350+pitch+intervals[note]+(note%2 ? -330 : 470)*std::sin(4.5f*t)+65*std::sin(29*t);
		float shape = std::sin(3.141593f*t);
		return 0.072f*shape*shape*Osc(phase,hz,dt);
	}
};

void Mix(int16_t *samples, uint frames, uint rate, uint8_t volume)
{
	static Scene scene;
	static std::array<TrainSound,3> sounds;
	static Stereo water, birds, rain;
	static WeatherSound left, right;
	static Song song;
	static uint remaining = 0;
	if (!busy.test_and_set(std::memory_order_acquire)) {
		if (fresh) {
			scene = pending;
			fresh = false;
			bool audible = Power(scene.water)+Power(scene.rain)+Power(scene.birds) > 0 ||
					std::any_of(scene.trains.begin(),scene.trains.end(),[](auto &v) { return v.id != UINT32_MAX; });
			if (audible) remaining = rate;
		}
		busy.clear(std::memory_order_release);
	}
	if (remaining == 0 || rate < 8000) return;
	remaining -= std::min(remaining,frames);
	if (remaining < rate/2) scene = {}; // Fade out if the viewport stops submitting.
	/* Keep oscillators attached to vehicle IDs as the nearest trains change. */
	for (auto &s : sounds) {
		auto it = std::find_if(scene.trains.begin(),scene.trains.end(),[&](auto &v) { return v.id == s.voice.id; });
		if (it == scene.trains.end() || s.voice.id == UINT32_MAX) {
			s.voice.gain = {};
			if (Power(s.level)<0.000001f) s = {};
			continue;
		}
		bool arrival = !s.voice.platform && it->platform && it->speed > 0;
		bool departure = s.voice.loading && !it->loading;
		if ((arrival || departure) && s.whistle >= 4) s.whistle = 0;
		s.voice = *it;
	}
	for (auto v : scene.trains) {
		if (v.id == UINT32_MAX || std::any_of(sounds.begin(),sounds.end(),[&](auto &s) { return s.voice.id == v.id; })) continue;
		auto slot = std::find_if(sounds.begin(),sounds.end(),[](auto &s) { return s.voice.id == UINT32_MAX; });
		if (slot != sounds.end()) slot->voice = v;
	}
	float dt = 1.f/rate;
	float glide = 1-std::exp(-dt*29);
	float master = 43000.f*volume/127;
	for (uint i = 0; i < frames; ++i) {
		Approach(water,scene.water,glide);
		Approach(rain,scene.rain,glide);
		Approach(birds,scene.birds,glide);
		Stereo out{left.Sample(dt,water.left,rain.left),right.Sample(dt,water.right,rain.right)};
		Add(out,birds,song.Sample(dt));
		for (auto &s : sounds) {
			if (s.voice.id == UINT32_MAX) continue;
			Approach(s.level,s.voice.gain,glide);
			Add(out,s.level,s.Sample(dt));
		}
		for (float value : {out.left,out.right}) {
			if (volume != 0) *samples = int16_t(std::clamp(*samples+value*master,-32768.f,32767.f));
			++samples;
		}
	}
}
}
