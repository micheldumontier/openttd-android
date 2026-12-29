/** @file diorama_audio.h Camera-relative sound for the Cocoa 3D viewport. */
#pragma once

struct Camera3D;
struct Vec3;

namespace DioramaAudio {
#if (defined(WITH_COCOA) || defined(__ANDROID__)) && defined(WITH_OPENGL)
struct Stereo {
	float left = 0, right = 0;
};

struct EngineVoice {
	uint32_t id = UINT32_MAX;
	Stereo gain;
	float speed = 0;
	bool steam = false;
	bool loading = false;
	bool platform = false;
};

struct Scene {
	std::array<EngineVoice, 3> trains{};
	Stereo water, birds, rain;
};

Stereo Locate(const Camera3D &camera, const Vec3 &point);
void Submit(const Scene &scene);
void Update(const Camera3D &camera, float daylight, float rain);
void Mix(int16_t *samples, uint frames, uint rate, uint8_t volume);
#else
inline void Update(const Camera3D &, float, float) {}
inline void Mix(int16_t *, uint, uint, uint8_t) {}
#endif
}
