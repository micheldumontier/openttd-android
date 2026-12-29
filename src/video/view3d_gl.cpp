/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d_gl.cpp Draws the main map in 3D with OpenGL ES 3.0. */

#include "../stdafx.h"
#include "cocoa/diorama.h"

#define GL_GLEXT_PROTOTYPES
#if defined(_WIN32)
#	include <windows.h>
#endif
#if defined(__ANDROID__)
#	include "opengl_es.h"
#else
#	if defined(__APPLE__)
#		define GL_SILENCE_DEPRECATION
#		include <OpenGL/gl3.h>
#	else
#		include <GL/gl.h>
#	endif
#	include "../3rdparty/opengl/glext.h"
#endif

#include "view3d_gl.h"
#include "cocoa/diorama_audio.h"
#include "../view3d.h"
#include "../blitter/factory.hpp"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../debug.h"
#include "../gfx_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../openttd.h"
#include "../progress.h"
#include "../timer/timer_game_tick.h"
#include "../timer/timer_game_calendar.h"
#include "../settings_type.h"
#include "../signs_base.h"
#include "../station_base.h"
#include "../strings_func.h"
#include "../touch_func.h"
#include "../town.h"
#include "../transparency.h"
#include "../viewport_func.h"
#include "../waypoint_base.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "table/strings.h"

#include "../safeguards.h"

/** All functions of OpenGL that are used here. */
#define GL_FUNCTIONS(GL) \
	GL(glActiveTexture) GL(glAttachShader) GL(glBindAttribLocation) GL(glBindBuffer) GL(glBindFramebuffer) GL(glBindTexture) \
	GL(glBindVertexArray) GL(glBlendFunc) GL(glBufferData) GL(glCheckFramebufferStatus) GL(glClear) GL(glClearColor) GL(glColorMask) \
	GL(glCompileShader) GL(glCreateProgram) GL(glCreateShader) GL(glDeleteBuffers) GL(glDeleteFramebuffers) GL(glDeleteProgram) \
	GL(glDeleteShader) GL(glDeleteTextures) GL(glDeleteVertexArrays) GL(glDepthFunc) GL(glDepthMask) GL(glDisable) GL(glDrawArrays) \
	GL(glDrawBuffers) GL(glDrawElements) GL(glEnable) GL(glEnableVertexAttribArray) GL(glFramebufferTexture2D) GL(glGenBuffers) \
	GL(glGenerateMipmap) GL(glGenFramebuffers) GL(glGenTextures) GL(glGenVertexArrays) GL(glGetError) GL(glGetIntegerv) GL(glGetProgramInfoLog) \
	GL(glGetProgramiv) GL(glGetShaderInfoLog) GL(glGetShaderiv) GL(glGetUniformLocation) GL(glLinkProgram) GL(glPixelStorei) \
	GL(glPolygonOffset) GL(glReadBuffer) GL(glShaderSource) GL(glTexImage2D) GL(glTexParameteri) GL(glUniform1f) GL(glUniform1i) \
	GL(glUniform2f) GL(glUniform3f) GL(glUniform4f) GL(glUniform4fv) GL(glUniformMatrix4fv) GL(glUseProgram) GL(glVertexAttribIPointer) \
	GL(glVertexAttribPointer) GL(glViewport)

#define GL(function) static decltype(&function) _ ## function;
GL_FUNCTIONS(GL)
#undef GL

/* ---- Shaders ---- */

#ifdef __APPLE__
#define VIEW3D_VERSION "#version 150\n"
#else
#define VIEW3D_VERSION "#version 300 es\n"
#endif

static const char * const VERTEX_COMMON = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
precision highp int;
#endif
in vec4 a_pos;
in vec3 a_normal;
in uint a_material;
in vec4 a_colour;
uniform mat4 u_matrix;
uniform vec3 u_offset;
uniform float u_fade;
uniform vec4 u_season; // blossom, summer, autumn, leaf loss
/* The high nibble identifies the tree palette, the low nibble staggers
 * leaf fall across branches. Both render passes drop the same geometry. */
bool dormant()
{
	if (a_material == 22u || a_material == 23u) {
		float fork = mod(floor(a_colour.a*255.0+0.5),16.0);
		return u_season.w >= (fork+0.5)/16.0;
	}
	if (a_material == 24u) {
		float bloom = 0.26+0.74*u_season.x+0.20*u_season.y-0.26*(u_season.z+u_season.w);
		return a_colour.a >= bloom;
	}
	return false;
}
/* Position relative to the origin; plants and buildings sink into the ground when highlighting the tracks. */
vec3 position()
{
	vec3 p = a_pos.xyz / 128.0;
	if (a_material == 4u || a_material == 5u || (a_material >= 13u && a_material <= 18u) || a_material >= 22u) p.z = mix(p.z, a_pos.w / 128.0, u_fade * 0.93);
	return p + u_offset;
}
)";

static const char * const SCENE_VERTEX = R"(
uniform mat4 u_shadow_matrix;
uniform vec3 u_eye;
uniform vec3 u_sun;
uniform float u_shadow_texel;
out vec3 v_pos;
out vec3 v_shadow;
out vec3 v_colour;
out float v_height;
out vec3 v_normal;
uniform float u_time;
uniform vec3 u_origin;
out vec2 v_leaf;
flat out uint v_material;
void main()
{
	vec3 p = position();
	/* Animate only the cutout leaves and grass, with grass roots pinned. */
	if (a_material == 14u || a_material == 15u || a_material == 23u) {
		vec2 w = p.xy + u_origin.xy;
		float gust = sin(dot(w,vec2(1.7,0.9))-u_time*1.8);
		float flutter = sin(dot(w,vec2(7.1,4.2))-u_time*3.1);
		float sway = a_material != 15u ? 0.013 : ((gl_VertexID & 2) != 0 ? 0.018 : 0.0);
		p.xy += vec2(0.91,0.41)*sway*(gust+0.34*flutter);
	}
	v_pos = p;
	v_normal = a_normal;
	int corner = gl_VertexID & 3;
	v_leaf = vec2(corner == 1 || corner == 2 ? 1.0 : -1.0, corner >= 2 ? 1.0 : -1.0);
	/* Reuse the normal foliage lighting and cutouts after seasonal tinting. */
	v_material = a_material == 23u ? 14u : (a_material == 22u || a_material == 24u ? 4u : a_material);
	v_height = (a_pos.z - a_pos.w) / 128.0;
	v_colour = (a_material == 9u || a_material == 19u) ? a_colour.rgb : a_colour.rgb * a_colour.rgb;
	if (a_material == 22u || a_material == 23u) {
		float family = floor((a_colour.a*255.0+0.5)/16.0)/15.0;
		float value = max(0.03,v_colour.g);
		vec3 petals = mix(vec3(1.0,0.38,0.57),vec3(1.0,0.86,0.71),smoothstep(0.72,1.0,family));
		vec3 spring = mix(v_colour*vec3(1.13,1.35,1.28),petals*(0.31+value*2.35),step(0.68,family));
		vec3 amber = mix(vec3(1.0,0.60,0.049),vec3(0.93,0.086,0.019),family);
		v_colour = mix(v_colour,spring,u_season.x);
		v_colour *= mix(vec3(1.0),vec3(0.61,1.13,1.27),u_season.y);
		v_colour = mix(v_colour,amber*value*2.65,u_season.z);
	} else if (a_material == 15u) {
		v_colour *= vec3(1.0)+u_season.x*vec3(-0.15,0.22,0.23)+u_season.y*vec3(-0.38,0.13,0.22)+u_season.z*vec3(0.54,-0.23,-0.23);
	}
	/* Look up the shadow slightly in front of the surface, more so if the sun is at a low angle to it. */
	vec3 n = normalize(a_normal);
	vec3 q = p + n * u_shadow_texel * (1.0 + 2.0 * (1.0 - abs(dot(n, u_sun)))) ;
	v_shadow = (u_shadow_matrix * vec4(q, 1.0)).xyz * 0.5 + 0.5;
	gl_Position = dormant() ? vec4(2.0,2.0,2.0,1.0) : u_matrix * vec4(p, 1.0);
}
)";

static const char * const SCENE_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
precision highp int;
precision highp sampler2DShadow;
#endif
uniform sampler2DShadow u_shadow;
uniform sampler2DShadow u_moving;
uniform sampler2D u_detail;
uniform vec3 u_eye;
uniform vec3 u_sun;
uniform vec3 u_origin;
uniform vec3 u_sky;
uniform vec3 u_cycle; // daylight, golden hour, lamp strength
uniform vec4 u_weather; // simulation seconds, precipitation, wetness, snow cover
uniform vec4 u_season;
uniform vec3 u_climate; // overcast, morning mist, focal elevation
uniform int u_count;
uniform vec4 u_lights[24];
uniform vec2 u_fog;
uniform float u_shadow_size;
uniform float u_time;
uniform float u_fade;
in vec3 v_pos;
in vec3 v_shadow;
in vec3 v_colour;
in float v_height;
in vec3 v_normal;
in vec2 v_leaf;
flat in uint v_material;
out vec4 colour;

float noise(vec2 p);

float sunlight()
{
	/* Broken cloud shadows move continuously across terrain and trains. */
	vec2 wind = (v_pos.xy+u_origin.xy)*0.107-u_weather.x*vec2(0.046,0.013);
	float cloud = smoothstep(0.47,0.79,noise(wind)*0.73+noise(wind*2.7)*0.27);
	float sun = (1.0-0.45*cloud*(1.0-u_fade))*(1.0-0.84*u_climate.x);
	vec2 edge = abs(v_shadow.xy - 0.5) * 2.0;
	float outside = smoothstep(0.86, 0.98, max(edge.x, edge.y));
	if (outside >= 1.0) return sun;
	/* Filter comparisons over a disc for soft edges on foliage and roofs. */
	float sum = 0.0;
	vec2 dir = vec2(0.8,0.6);
	for (int i=0; i<12; ++i) {
		float r = sqrt((float(i)+0.5)/12.0)*3.15/u_shadow_size;
		sum += texture(u_shadow,v_shadow+vec3(dir*r,0.0));
		dir = mat2(-0.737369,0.675490,-0.675490,-0.737369)*dir;
	}
	/* Filter moving casters separately so static shadows stay cached. */
	vec2 r = vec2(1.35,0.64)/u_shadow_size;
	float moving = texture(u_moving,v_shadow+vec3(r,0.0))+texture(u_moving,v_shadow-vec3(r,0.0));
	r = vec2(-r.y,r.x);
	moving += texture(u_moving,v_shadow+vec3(r,0.0))+texture(u_moving,v_shadow-vec3(r,0.0));
	return sun*mix(min(sum/12.0,mix(moving*0.25,1.0,u_fade)),1.0,outside);
}

float noise(vec2 p)
{
	vec2 i = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	vec4 h = fract(sin(mod(vec4(i.x, i.x + 1.0, i.x, i.x + 1.0) * 12.9898 + vec4(i.y, i.y, i.y + 1.0, i.y + 1.0) * 78.233, 6.2831853)) * 4375.85);
	return mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y);
}

/* Light positions share the camera-relative coordinates of the scene. */
vec3 localLight(vec3 n, vec3 base, vec3 view, bool water)
{
	vec3 result = vec3(0);
	for (int i=0; i<u_count; ++i) {
		vec4 source = u_lights[i];
		vec3 d = source.xyz-v_pos;
		float r2 = dot(d,d);
		bool beam = source.w < 4.0;
		if (r2 > (beam ? 10.0 : water ? 16.0 : 1.65)) continue;
		vec3 ray = d*inversesqrt(max(r2,0.0001));
		vec3 tint = beam ? vec3(1.0,0.82,0.47) : vec3(1.0,0.52,0.155);
		float power = 0.19*(1.0-smoothstep(0.08,1.65,r2))/(0.079+r2);
		if (beam) {
			vec2 axis = vec2(cos(source.w),sin(source.w));
			float ahead = -dot(d.xy,axis);
			float lateral = abs(dot(d.xy,vec2(-axis.y,axis.x)));
			float width = 0.085+max(0.0,ahead)*0.245;
			float cone = (1.0-smoothstep(0.25,1.0,lateral/width))*smoothstep(-0.02,0.16,ahead);
			cone *= 1.0-smoothstep(0.21,0.48,abs(d.z-ahead*0.095));
			power = 2.85*cone*(1.0-smoothstep(0.1,3.0,ahead))/(0.8+r2*0.57);
		}
		if (water && d.z > 0.0) {
			/* Ripple the reflected lamp image along the viewer's sight line. */
			vec3 h = normalize(view+ray);
			vec2 axis = view.xy/max(length(view.xy),0.001);
			vec2 error = h.xy-n.xy*0.67;
			float across = dot(error,vec2(-axis.y,axis.x));
			float along = dot(error,axis);
			float streak = exp(-175.0*across*across-15.0*along*along)*(1.0-smoothstep(8.0,16.0,r2));
			result += tint*streak*1.35/(0.6+r2);
		}
		result += tint*power*base*(0.21+0.79*max(dot(n,ray),0.0));
	}
	return result*u_cycle.z;
}

/* Cook-Torrance lighting. Albedo, irradiance and reflections are linear.
 * The environment is an analytic sky/ground hemisphere, not a cubemap. */
vec3 illuminate(vec3 base, vec3 n, vec3 view, float visibility)
{
	float metallic = 0.0, roughness = 0.88;
	if (v_material == 10u) { metallic = 0.92; roughness = 0.27; }
	if (v_material == 11u) roughness = 0.71;
	if (v_material == 6u) roughness = 0.36;
	if (v_material == 2u) roughness = 0.63;
	if (v_material == 5u) roughness = 0.78;
	if (v_material == 12u || v_material == 13u) roughness = 0.19;

	float film = u_weather.z*smoothstep(0.1,0.8,n.z);
	if (v_material == 10u || v_material == 2u || v_material == 8u || v_material == 11u || v_material == 0u) {
		roughness = mix(roughness,v_material == 0u ? 0.58 : 0.19,film);
		base *= 1.0-0.34*film;
	}

	vec3 h = normalize(view + u_sun);
	float nv = max(dot(n,view), 0.015);
	float nl = max(dot(n,u_sun), 0.0);
	float nh = max(dot(n,h), 0.0);
	float vh = max(dot(view,h), 0.0);
	vec3 f0 = mix(vec3(0.04),base,metallic);
	vec3 fresnel = f0 + (1.0-f0) * pow(1.0-vh,5.0);
	float a = roughness * roughness;
	float a2 = a*a;
	float denom = nh*nh*(a2-1.0)+1.0;
	float distribution = a2 / max(3.141593 * denom*denom,0.000001);
	/* Height-correlated Smith visibility, including the BRDF denominator. */
	float masking = 0.5 / max(nl * sqrt(nv*nv*(1.0-a2)+a2) + nv * sqrt(nl*nl*(1.0-a2)+a2),0.0001);
	vec3 diffuse = (1.0-fresnel)*(1.0-metallic)*base / 3.141593;
	vec3 direct = (diffuse + distribution*masking*fresnel)*nl*vec3(5.65,4.47,3.12)*visibility;

	float up = clamp(0.5+0.5*n.z,0.0,1.0);
	vec3 fill = mix(vec3(0.245,0.192,0.142),vec3(0.325,0.383,0.482),up);
	vec3 reflection = reflect(-view,n);
	vec3 sky = mix(vec3(0.19,0.20,0.135),vec3(0.70,0.79,0.88),smoothstep(-0.2,0.42,reflection.z));
	vec3 envF = f0 + (max(vec3(1.0-roughness),f0)-f0)*pow(1.0-nv,5.0);
	vec3 indirect = fill*base*(1.0-metallic) + sky*envF*(1.0-0.8*roughness);
	if (v_material == 4u || v_material == 14u) {
		/* Transmitted sunlight on the back of leaves. */
		indirect += base * vec3(0.62,0.53,0.15) * max(0.0,-dot(n,u_sun))*visibility;
	}
	vec3 key = mix(vec3(0.038,0.073,0.18),vec3(1.0),u_cycle.x);
	vec3 ambient = mix(vec3(0.075,0.15,0.34),vec3(1.0),u_cycle.x);
	key = mix(key,vec3(1.52,0.52,0.15),u_cycle.y);
	ambient = mix(ambient,vec3(0.85,0.51,0.49),u_cycle.y);
	ambient *= mix(vec3(1),vec3(0.79,0.91,1.08),u_climate.x);
	if (v_material == 10u || v_material == 2u || v_material == 11u || v_material == 8u) {
		float sheen = v_material == 10u ? 0.53 : 0.074;
		indirect += film*sheen*vec3(0.66,0.82,1.0)*(1.2-0.8*nv);
	}
	return direct*key + indirect*ambient + localLight(n,base+0.045,view,false);
}

void main()
{
	vec3 to_eye = u_eye - v_pos;
	float dist = length(to_eye);
	vec3 c = v_colour;
	vec3 lit;
	float riverMask = 1.0;
	if (v_material == 21u) {
		float r = length(v_leaf);
		if (r >= 1.0) discard;
		float glow = exp(-r*r*5.2)*0.43+exp(-r*r*55.0)*0.55;
		colour = vec4(sqrt(c),glow*u_cycle.z);
		return;
	}
	if (v_material == 9u) {
		vec2 uv = c.xy*2.0-1.0;
		float alpha = (1.0-smoothstep(0.12,1.0,length(uv))) * (1.0-c.z) * 0.52;
		alpha *= 0.62+0.55*noise(uv*4.0+c.z);
		if (alpha < 0.015) discard;
		colour = vec4(mix(vec3(0.35,0.43,0.57),vec3(0.99,0.97,0.91),u_cycle.x),alpha);
		return;
	}
	if (v_material == 3u) {
		lit = c * 1.25;
	} else if (v_material == 20u) {
		lit = mix(c*0.64,vec3(1.0,0.71,0.29),u_cycle.z);
	} else if (v_material == 19u) {
		vec2 w = v_pos.xy + u_origin.xy;
		vec2 flow = (c.rg*255.0-128.0)/126.0;
		float deep = c.b;
		/* Two advection phases avoid a jump when the ripples wrap. */
		float phase = fract(u_time*0.32);
		float phase2 = fract(phase+0.5);
		vec2 p = w-flow*phase*0.88;
		vec2 q = w-flow*phase2*0.88;
		float blend = abs(phase*2.0-1.0);
		float swell = mix(noise(p*7.0),noise(q*7.0),blend);
		float ripple = mix(noise(p*vec2(29,17)),noise(q*vec2(29,17)),blend);
		float fine = mix(noise(p*vec2(61,38)),noise(q*vec2(61,38)),blend);
		vec2 slope = vec2(swell-0.5,ripple-0.5)*0.25 + (fine-0.5)*0.10;
		float rain = u_weather.y*(1.0-smoothstep(0.35,0.65,u_weather.w));
		float ring = 0.0;
		if (rain > 0.0) {
			vec2 cell = mat2(0.8,0.6,-0.6,0.8)*w*5.7;
			float age = fract(u_weather.x*1.9+noise(floor(cell))*7.0);
			vec2 jitter = vec2(noise(floor(cell)+7.0),noise(floor(cell)-3.0));
			vec2 delta = fract(cell)-0.5+(jitter-0.5)*0.46;
			ring = rain*smoothstep(0.0,0.13,age)*(1.0-age)*(1.0-smoothstep(0.01,0.055,abs(length(delta)-0.29*age)));
			slope += ring*delta;
		}
		vec3 n = normalize(vec3(slope,1.0));
		vec3 e = to_eye/dist;
		float light = sunlight();
		/* Refract the stationary gravel texture under the passing ripples. */
		float gravel = noise((w+slope*0.12)*38.0);
		vec3 shoal = mix(vec3(0.34,0.30,0.18),vec3(0.084,0.26,0.225),smoothstep(0.0,0.29,deep));
		shoal *= 0.66+0.68*gravel;
		vec3 bed = mix(shoal,vec3(0.013,0.087,0.115),smoothstep(0.06,0.79,deep));
		bed *= 0.77+0.37*swell+0.20*noise(w*46.0)*(1.0-deep);
		float fresnel = 0.065+0.49*pow(1.0-max(0.0,dot(n,e)),3.0);
		lit = mix(bed*(0.39+0.61*light),u_sky*u_sky*vec3(0.57,0.82,1.12),fresnel);
		float foam = (1.0-smoothstep(0.0,0.16,deep))*smoothstep(0.53,0.78,0.45*swell+0.55*fine);
		float sparkle = pow(max(dot(n,normalize(e+u_sun)),0.0),240.0);
		lit += vec3(0.86,0.94,1.0)*(0.15*ring+0.35*foam+light*(sparkle+0.17*smoothstep(0.74,0.89,ripple)));
		lit *= mix(vec3(0.065,0.139,0.34),vec3(1.0),u_cycle.x);
		float path = pow(max(dot(n,normalize(e+u_sun)),0.0),28.0);
		lit += u_cycle.y*vec3(1.0,0.33,0.054)*(0.054+light*(path*0.95+0.085*swell));
		lit += localLight(n,vec3(0.088),e,true);
		/* Store a ripple displacement in the offscreen colour alpha channel. */
		riverMask = 0.20+0.27*(ripple-0.5)+0.12*(swell-0.5);
	} else if (v_material == 1u) {
		vec2 w = v_pos.xy + u_origin.xy;
		float calm = clamp(24.0 / dist, 0.15, 1.0);
		vec2 slope = vec2(cos(w.x * 5.1 + w.y * 2.3 + u_time * 1.3) + cos(w.x * -3.7 + w.y * 7.9 + u_time * 1.7),
				cos(w.y * 4.7 - w.x * 1.9 + u_time * 1.1) + cos(w.y * 9.1 + w.x * 4.3 - u_time * 1.9)) * 0.045 * calm;
		vec3 n = normalize(vec3(slope, 1.0));
		vec3 e = to_eye / dist;
		float fresnel = 0.06 + 0.7 * pow(1.0 - max(dot(n, e), 0.0), 4.0);
		float s = sunlight();
		lit = c * (0.55 + 0.45 * s) * (0.94 + 0.12 * noise(w * 0.7 + u_time * 0.05));
		lit = mix(lit, u_sky * u_sky, fresnel);
		lit *= mix(vec3(0.09,0.16,0.33),vec3(1.0),u_cycle.x);
		lit += vec3(1.0, 0.95, 0.8) * u_cycle.x * pow(max(dot(n, normalize(e + u_sun)), 0.0), 180.0) * 0.8 * s;
	} else {
		vec3 n = normalize(v_normal);
		if (v_material == 14u && dot(n,to_eye) < 0.0) n = -n;
		float up = n.z * 0.5 + 0.5;
		if (v_material == 0u && n.z > 0.5) {
			vec2 w = v_pos.xy + u_origin.xy;
			c *= 0.82 + 0.19 * noise(w * 1.3) + 0.15 * noise(w * 7.0) * clamp(30.0 / dist, 0.0, 1.0);
			/* Meadow patches and fine flecks anchored to world coordinates. */
			float grass = smoothstep(0.92,1.43,c.g/max(0.001,c.r))*smoothstep(1.0,1.6,c.g/max(0.001,c.b));
			if (grass > 0.0) {
				vec3 soil = c;
				float meadow = smoothstep(0.20,0.86,noise(w*0.29)+0.13*noise(w*2.7));
				float edge = noise(w*3.1);
				vec2 uv = w*0.71 + vec2(edge,noise(w*1.4))*0.065;
				vec2 blade = texture(u_detail,uv).rg;
				vec2 straw = texture(u_detail,mat2(0.61,0.79,-0.79,0.61)*uv*1.48).rg;
				float dry = smoothstep(0.55,0.90,edge*0.45+meadow*0.32+noise(w*9.5)*0.28);
				c *= mix(vec3(0.57,0.69,0.54),vec3(1.24,0.99,0.60),meadow);
				c *= mix(vec3(1.0),vec3(1.34,1.04,0.76),dry);
				c *= 0.23 + 0.89*blade.x + 0.53*straw.x + 0.16*(noise(w*18.0)-0.5);
				/* Short blades fill the gaps between planted tufts. */
				float stems = texture(u_detail,w*0.19,-0.75).r;
				c *= 0.67+0.64*stems;
				/* Match the soil beneath the tufts, leaving ballast and roads alone. */
				c *= vec3(1.0)+u_season.x*vec3(-0.10,0.25,0.38)+u_season.y*vec3(-0.38,0.10,0.38);
				c *= mix(vec3(1),vec3(1.47,0.77,0.53),u_season.z);
				c = mix(soil,c,grass);
				n = normalize(n + vec3(blade.x-0.54,straw.x-0.54,0.0)*0.46*grass);
			}
		} else if (v_material == 4u || v_material == 5u) {
			c *= mix(0.72, 1.0, clamp(v_height * 2.6, 0.0, 1.0));
		}
		/* World-space grain, filtered before individual features alias. */
		vec3 world = v_pos + u_origin;
		float detail = 1.0 - smoothstep(0.007,0.033,length(fwidth(world)));
		if (v_material == 18u && abs(n.z) < 0.1) {
			float along = abs(n.x) > abs(n.y) ? world.y : world.x;
			vec2 blocks = vec2(along*8.0,world.z*16.0);
			blocks.x += 0.5*mod(floor(blocks.y),2.0);
			vec2 joint = abs(fract(blocks)-0.5);
			float mortar = smoothstep(0.39,0.5,max(joint.x,joint.y));
			c *= 0.64+0.54*noise(floor(blocks)*3.71);
			c *= 1.0+detail*((noise(blocks*5.0)-0.5)*0.43-mortar*0.39);
		} else if (v_material == 16u) {
			vec2 face = vec2(world.x+world.y*0.71,world.z+0.16*world.x-0.09*world.y);
			float grain = noise(face*56.0);
			float bed = face.y*14.0 + noise(face*6.0)*0.84 + grain*0.09;
			float seam = smoothstep(0.35,0.5,abs(fract(bed)-0.5));
			float moss = smoothstep(0.62,0.88,noise(world.xy*10.0)+grain*0.22)*max(n.z,0.0);
			c *= mix(0.72,1.19,noise(face*vec2(12.0,28.0)));
			c *= 1.0+detail*((grain-0.5)*0.60-0.31*seam);
			c *= mix(vec3(1.0),vec3(0.63,0.88,0.25),moss);
			n = normalize(n+vec3(0.0,0.0,detail*(grain-0.5)*0.27));
		} else if (v_material == 17u) {
			float fleece = noise((world.xy+world.z*vec2(0.63,0.81))*91.0);
			c *= 0.79+0.34*fleece;
		} else if (v_material == 15u) {
			vec2 uv = v_leaf*0.49 + 0.5;
			/* Bias toward a finer mip to keep gaps between neighbouring stems. */
			float coverage = texture(u_detail,uv,-1.15).g;
			if (coverage < 0.34) discard;
			c *= 0.78 + uv.y*0.97 + coverage*0.19;
			n = normalize(vec3(n.xy*0.18,1.0));
		} else if (v_material == 8u) {
			vec2 gravel = world.xy * 60.0;
			float chips = noise(gravel)+0.48*noise(gravel*1.81);
			/* Oxide leaching, dark patches of grease and fresh crushed stone. */
			float oxide = smoothstep(0.39,0.83,noise(world.xy*3.1)+0.23*(chips-0.74));
			float soot = smoothstep(0.61,0.91,noise(world.xy*1.35+9.7));
			c *= mix(vec3(0.92,0.95,1.02),vec3(0.87,0.51,0.32),oxide);
			c *= (1.0-0.48*soot)*max(0.18,0.91+detail*(chips-0.74)*1.22);
			n = normalize(n+vec3(noise(gravel+3.1)-0.5,chips-0.74,0.0)*detail*0.64);
		} else if (v_material == 11u) {
			c *= 0.85 + 0.26 * noise(world.xy * vec2(19.0,65.0));
		} else if (v_material == 4u || v_material == 14u) {
			vec2 leaf = world.xy + world.z * vec2(0.43,0.66);
			float cluster = (noise(leaf*24.0)+noise(world.yz*18.0)+noise(world.zx*28.0))/3.0;
			float fleck = noise(leaf*77.0)+noise(world.yz*67.0)+noise(world.zx*83.0);
			if (v_material == 14u) {
				vec4 spray = texture(u_detail,v_leaf*0.5+0.5,-1.15);
				if (spray.a < 0.41) discard;
				float vein = spray.b/spray.a;
				c *= 0.31 + vein*1.45;
				n = normalize(n + vec3(v_leaf*0.69,vein-0.23));
				c *= mix(0.82,1.22,cluster);
			}
			c *= max(0.18,0.87+(cluster-0.5)*1.29+detail*(fleck-1.5)*0.53);
			c += vec3(0.08,0.072,0.006)*smoothstep(1.87,2.41,fleck)*up*detail;
		} else if (v_material == 5u && detail > 0.0) {
			bool roof = n.z > 0.23 && n.z < 0.98;
			bool brick = abs(n.z) < 0.05 && c.r > c.g * 1.35 && c.r > 0.17;
			if (roof || brick) {
				float along = abs(n.x) > abs(n.y) ? world.y : world.x;
				vec2 cell = vec2(along,world.z) * (roof ? vec2(21.0,31.0) : vec2(14.0,33.0));
				cell.x += 0.5 * mod(floor(cell.y),2.0);
				vec2 f = fract(cell);
				vec2 edge = abs(f-0.5);
				float joint = smoothstep(0.40,0.50,max(edge.x,edge.y));
				float variation = noise(floor(cell)*1.79);
				float grain = texture(u_detail,vec2(along,world.z)*1.2).r;
				float shade = 0.59 + 0.52*variation + 0.23*grain;
				if (roof) {
					shade *= 0.80 + 0.30*f.y + 0.10*sin(f.x*3.14159);
					vec3 across = abs(n.x)>abs(n.y) ? vec3(0,1,0) : vec3(1,0,0);
					n = normalize(n + across*(f.x-0.5)*0.26*detail);
				}
				c *= mix(1.0,shade,detail);
				c = mix(c,roof ? c*0.24 : vec3(0.45,0.35,0.24),joint*detail*(roof ? 0.68 : 0.56));
			}
		}
		if (v_material == 12u || v_material == 13u) {
			vec3 reflected = reflect(-to_eye/dist,n);
			float sky = smoothstep(-0.45,0.25,reflected.z);
			c = mix(c*0.54,vec3(0.22,0.35,0.44),0.11+0.64*sky);
			c += vec3(0.09,0.12,0.14)*smoothstep(0.72,0.96,noise(world.xy*14.0+world.z*8.0));
		}
		/* Wind-scoured ridges and thin snow on foliage and ballast.
		 * Leave the running rails, vehicles and signal faces exposed. */
		if (u_weather.w > 0.0 && (v_material == 0u || v_material == 4u || v_material == 5u ||
				v_material == 8u || v_material == 11u || (v_material >= 14u && v_material <= 16u) || v_material == 18u)) {
			float grain = noise(world.xy*19.0);
			float drift = 0.62*noise(world.xy*1.4)+0.38*grain;
			float upSnow = smoothstep(0.12,0.8,n.z);
			if (v_material == 14u || v_material == 15u) upSnow = 0.52+0.36*n.z;
			if (v_material == 8u || v_material == 11u) upSnow *= 0.58;
			float cover = upSnow*smoothstep(0.12,0.68,u_weather.w+0.9*(drift-0.55));
			c = mix(c,vec3(0.77,0.86,0.97)*(0.81+0.25*grain),cover);
		}
		lit = illuminate(c, n, to_eye/dist, sunlight());
		if (v_material == 12u) lit += vec3(0.39,0.227,0.069)*u_cycle.z;
		/* Warm interior light stays visible through the cooler sky reflection. */
		if (v_material == 13u && v_colour.r > v_colour.b*2.0) {
			lit += vec3(0.52,0.27,0.069)*v_colour.r*(0.6+u_cycle.z);
		}
		/* Gentle shoulder keeps sunlit paint and metal highlights distinct. */
		vec3 excess = max(lit - 0.68, vec3(0.0));
		lit = min(lit,vec3(0.68)) + excess / (1.0 + excess/0.32);
	}
	if (v_material != 2u && v_material != 6u && v_material != 3u && v_material != 10u && v_material != 12u) {
		/* Only the tracks matter: turn the rest into something like a printed map. */
		float l = dot(lit, vec3(0.3, 0.55, 0.15));
		vec3 paper = v_material == 1u ? vec3(0.60, 0.72, 0.78) : vec3(0.80, 0.79, 0.74) * (0.80 + 0.45 * l);
		lit = mix(lit, paper, u_fade * 0.88);
	}
	/* Aerial perspective behind the focal plane, fading to sky at the horizon. */
	float depth = max(0.0,dist/u_fog.x-1.0);
	float veil = 0.12*smoothstep(0.02,0.83,depth)*(1.0-u_fade);
	vec3 air = mix(vec3(0.50,0.59,0.68),u_sky*u_sky,0.37+0.63*(1.0-u_cycle.x));
	float low = 1.0-smoothstep(0.08,1.72,v_pos.z-u_climate.z);
	float haze = 0.38*u_weather.y+u_climate.y*(0.23+0.51*low);
	veil = min(0.79,veil+haze*smoothstep(0.76,1.68,dist/u_fog.x));
	lit = mix(lit,air,veil);
	lit = mix(lit,u_sky*u_sky,smoothstep(u_fog.x*1.5+8.0,u_fog.y,dist));
	colour = vec4(sqrt(clamp(lit, 0.0, 1.0)), riverMask);
}
)";

static const char * const SHADOW_VERTEX = R"(
void main()
{
	gl_Position = u_matrix * vec4(position(), 1.0);
	/* The solid crown casts the tree shadow. Thin leaf sprays and water do not. */
	if (a_material == 1u || a_material == 19u || a_material == 14u || a_material == 15u || a_material == 23u || dormant()) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
}
)";

static const char * const SHADOW_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision mediump float;
#endif
void main() {}
)";

/** Colours that are laid over the map. */
static const char * const FLAT_VERTEX = R"(
out vec4 v_colour;
void main()
{
	vec3 p = position();
	v_colour = a_colour;
	if (a_material == 9u) { gl_Position = vec4(2.0,2.0,2.0,1.0); return; }
	gl_Position = u_matrix * vec4(p, 1.0);
}
)";

static const char * const FLAT_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision mediump float;
#endif
uniform float u_alpha;
in vec4 v_colour;
out vec4 colour;
void main() { colour = vec4(v_colour.rgb, v_colour.a * u_alpha); }
)";

static const char * const LABEL_VERTEX = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
#endif
uniform vec4 u_rect;
uniform vec2 u_screen;
out vec2 v_uv;
void main()
{
	v_uv = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
	vec2 p = (u_rect.xy + v_uv * u_rect.zw) / u_screen * 2.0 - 1.0;
	gl_Position = vec4(p.x, -p.y, 0.0, 1.0);
}
)";

static const char * const LABEL_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
#endif
uniform sampler2D u_texture;
uniform vec4 u_rect;
in vec2 v_uv;
out vec4 colour;
void main()
{
	/* Round corners. */
	vec2 half_size = u_rect.zw * 0.5;
	float r = min(half_size.y * 0.64, half_size.x);
	vec2 q = abs(v_uv * u_rect.zw - half_size) - (half_size - r);
	float d = length(max(q, 0.0)) - r;
	colour = vec4(texture(u_texture, v_uv).rgb, 0.97 * clamp(0.5 - d, 0.0, 1.0));
}
)";

#if defined(__APPLE__) || defined(__ANDROID__)
/* Full-screen triangle. Labels and the game interface are composited later. */
static const char * const LENS_VERTEX = VIEW3D_VERSION R"(
void main()
{
	vec2 v = vec2(float((gl_VertexID << 1) & 2),float(gl_VertexID & 2));
	gl_Position = vec4(v*2.0-1.0,0.0,1.0);
}
)";

static const char * const LENS_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
precision highp int;
precision highp sampler2D;
#endif
uniform sampler2D u_texture;
uniform sampler2D u_depth;
uniform vec2 u_screen;
uniform vec4 u_lens; // near, far, focal distance, half-height at unit distance
uniform float u_aperture;
uniform vec4 u_weather; // seconds, intensity, snow fraction, daylight

/* Stagger three curtains of precipitation between the eye and the focus.
 * Clip each layer against scene depth and soften nearby flakes. */
float precipitation(vec2 uv, float depth)
{
	float amount = 0.0;
	float snow = smoothstep(0.35,0.65,u_weather.z);
	for (int i=0; i<3; ++i) {
		float layer = float(i);
		float z = (0.32+0.32*layer)*u_lens.z;
		float visible = smoothstep(z-0.5,z+0.5,depth);
		if (visible == 0.0) continue;
		vec2 q = uv*(12.0+layer*9.0);
		float t = u_weather.x*(1.0+0.13*layer);
		q.x += q.y*0.21+snow*0.38*sin(t*1.6+layer);
		q.y += t*mix(13.0,1.63,snow);
		vec3 seed = fract(vec3(floor(q).xyx)*vec3(0.1031,0.11369,0.13787)+layer*0.17);
		seed += dot(seed,seed.yzx+19.19);
		vec3 randoms = fract((seed.xxy+seed.yzz)*seed.zyx);
		vec2 d = fract(q)-0.5-(randoms.xy-0.5)*vec2(0.83,0.41);
		d /= mix(vec2(0.024,0.28),vec2(0.048,0.052),snow);
		amount += visible*(1.0-smoothstep(0.14,1.0,length(d)))*(0.35+0.65*randoms.z);
	}
	return min(1.0,amount)*u_weather.y*mix(0.34,0.79,snow);
}
out vec4 colour;

float depthAt(vec2 pixel)
{
	float d = texture(u_depth,pixel / u_screen).r;
	return u_lens.x * u_lens.y / (u_lens.y - d * (u_lens.y-u_lens.x));
}

vec3 pointAt(vec2 pixel)
{
	float z = depthAt(pixel);
	return vec3((pixel-u_screen*0.5)*(2.0*u_lens.w/u_screen.y),-1.0)*z;
}

/* Reconstruct the visible tangent plane using the nearer neighbour on each
 * axis. This prevents a silhouette from tilting the normal into the ground. */
vec3 tangent(vec2 p, vec3 centre, vec2 offset)
{
	vec3 a = pointAt(p+offset)-centre;
	vec3 b = centre-pointAt(p-offset);
	return abs(a.z) < abs(b.z) ? a : b;
}

const mat2 golden = mat2(-0.737369,0.675490,-0.675490,-0.737369);
float occlusion(vec2 p, vec3 centre)
{
	vec3 n = normalize(cross(tangent(p,centre,vec2(1,0)),tangent(p,centre,vec2(0,1))));
	float scale = u_screen.y / (-2.0*centre.z*u_lens.w);
	float radius = min(45.0,0.245*scale);
	float sum = 0.0;
	vec2 dir = vec2(0.8,0.6);
	for (int i=0; i<16; ++i) {
		float t = (float(i)+0.5)/16.0;
		vec3 v = pointAt(p+round(dir*(1.5+radius*t*t)))-centre;
		float len = max(0.0001,length(v));
		float horizon = max(0.0,(dot(n,v)-0.002)/len-0.075);
		sum += horizon*(1.0-smoothstep(0.04,0.34,len));
		dir = golden*dir;
	}
	return 1.0-clamp(sum*0.135,0.0,0.54);
}

void main()
{
	vec2 p = gl_FragCoord.xy;
	vec3 centre = pointAt(p);
	float z = -centre.z;
	vec4 surface = texture(u_texture,p/u_screen);
	vec3 rgb = surface.rgb;
	if (surface.a < 0.45) {
		/* Only river pixels trace the reflected ray. Reject distant depth
		 * discontinuities and retain the sky colour for off-screen samples. */
		vec3 dx = tangent(p,centre,vec2(1,0)), dy = tangent(p,centre,vec2(0,1));
		vec3 n = normalize(cross(dx,dy));
		float distortion = surface.a-0.20;
		vec3 ray = reflect(normalize(centre),normalize(n+vec3(distortion*0.63,distortion*0.26,0)));
		for (int k = 1; k <= 24; ++k) {
			float t = float(k);
			vec3 hit = centre+ray*(0.038*t+0.0048*t*t+distortion*0.15);
			if (hit.z >= -u_lens.x) break;
			vec2 pixel = 0.5*u_screen+hit.xy*(u_screen.y/(-2.0*hit.z*u_lens.w));
			vec2 uv = pixel/u_screen;
			if (any(lessThan(uv,vec2(0))) || any(greaterThan(uv,vec2(1)))) break;
			float gap = -hit.z-depthAt(pixel);
			if (gap < 0.0) continue;
			vec4 reflected = texture(u_texture,uv);
			float weight = 0.42*(1.0-smoothstep(0.08,0.52,gap))*(1.0-smoothstep(17.0,24.0,t));
			if (reflected.a > 0.8) rgb = mix(rgb,reflected.rgb*vec3(0.79,0.91,0.95),weight);
			break;
		}
	}
	float ao = occlusion(p,centre);
	/* Thin-lens circle of confusion with a clear band around the target.
	 * Reject samples across the focal plane to preserve foreground edges. */
	float defocus = max(abs(u_lens.z/z-1.0)-0.13,0.0);
	float radius = min(10.0,defocus*u_aperture*u_screen.y*0.017);
	if (radius > 0.55) {
		vec3 sum = rgb*rgb;
		float weight = 1.0;
		vec2 dir = vec2(1,0);
		for (int i=0; i<20; ++i) {
			vec2 q = p + dir*radius*sqrt((float(i)+0.5)/20.0);
			float w = 1.0-smoothstep(0.04,0.19,abs(depthAt(q)-z)/z);
			vec3 sampleColour = texture(u_texture,q/u_screen).rgb;
			sum += sampleColour*sampleColour*w;
			weight += w;
			dir = golden*dir;
		}
		float blur = smoothstep(0.55,1.8,radius);
		rgb = mix(rgb,sqrt(sum/weight),blur);
		ao = mix(ao,1.0,0.72*blur);
	}
	rgb *= sqrt(ao);
	if (u_weather.y > 0.0) {
		float a = precipitation(p/u_screen.y,z);
		rgb = mix(rgb,vec3(0.84,0.92,1.0)*(0.55+0.45*u_weather.w),a);
	}
	colour = vec4(rgb,1.0);
}
)";
#endif

/* ---- State ---- */

#ifdef __ANDROID__
static int SHADOW_SIZE = 1024;
#else
static constexpr int SHADOW_SIZE = 2048;
#endif ///< Width and height of the shadow map.
static constexpr float LOD_DISTANCE = 46; ///< Pieces of the map closer to the camera than this have all details.
static constexpr Vec3 SKY{0.96f, 0.91f, 0.81f}; ///< Colour of the sky and of the haze.
static constexpr size_t MAX_LIGHTS = 24; ///< Matches u_lights in the scene shader.

using Clock = std::chrono::steady_clock;

/** Shader program with its parameters. */
struct Program3D {
	GLuint id = 0;
	GLint matrix, offset, fade, shadow_matrix, eye, sun, shadow_texel, shadow, origin, sky, fog, shadow_size, time, moving, alpha, rect, screen, texture;
	GLint depth, lens, aperture, detail, cycle, weather, season, climate, lights, count;
};

/** Buffer with quads. */
struct Buffer3D {
	GLuint vao = 0, vbo = 0;
	uint quads = 0;
};

/** Piece of the map. */
struct Chunk3D {
	Buffer3D mesh, lines;
	std::vector<Activity3D> activity;
	bool detailed = false; ///< Whether it was built with all details.
	uint32_t seen = 0;     ///< Last frame in which it was visible.
	Clock::time_point built{};
};

/** Texture with a name. */
struct LabelTexture {
	GLuint texture = 0;
	int width = 0, height = 0;
	uint32_t seen = 0;
};

/** Everything on the GPU. */
struct Renderer3D {
	bool ready = false;
	Program3D scene, shadow, flat, label;
#if defined(__APPLE__) || defined(__ANDROID__)
	Program3D lens;
	bool lens_ready = false;
	GLuint scene_fbo = 0, scene_depth = 0, scene_colour = 0;
	int scene_width = 0, scene_height = 0;
#endif
	GLuint detail_texture = 0, shadow_texture = 0, moving_texture = 0, shadow_framebuffer = 0;
	GLuint index_buffer = 0, empty_vao = 0;
	uint index_quads = 0;
	Buffer3D vehicles, steam, occupied, selection, surroundings;

	std::vector<Chunk3D> chunks;
	std::vector<uint> visible;            ///< Pieces of the map to draw.
	std::map<std::string, LabelTexture> label_textures;

	/* What to draw, as of the last time the game was looked at. */
	bool drawing = false;
	Camera3D camera;                      ///< Camera relative to #origin.
	Vec3 origin;
	uint32_t frame = 0;
	Clock::time_point last_frame = Clock::now();
	Clock::time_point start = Clock::now();

	Vec3 sky = SKY;
	Vec3 sun, cycle;
	Season3D season;
	float seconds, shower, wet, winter, cloud, mist;
	std::vector<Light3D> lights;
	Vec3 shadow_centre;                   ///< Middle of the shadow map, in map coordinates.
	float shadow_radius = 0;
	bool shadow_dirty = true;
	float shadow_fade = 0;
};

static Renderer3D _r;

/* ---- Helpers ---- */

static GLuint CompileShader(GLenum type, std::initializer_list<const char *> source)
{
	GLuint shader = _glCreateShader(type);
	_glShaderSource(shader, static_cast<GLsizei>(source.size()), source.begin(), nullptr);
	_glCompileShader(shader);
	GLint ok = GL_FALSE;
	_glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (ok != GL_TRUE) {
		std::array<char, 1024> log{};
		_glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size() - 1), nullptr, log.data());
		Debug(Facility::Driver, Severity::Critical, "3D view: shader: {}", log.data());
	}
	return shader;
}

static bool LinkProgram(Program3D &p, std::initializer_list<const char *> vertex, std::initializer_list<const char *> fragment)
{
	GLuint vs = CompileShader(GL_VERTEX_SHADER, vertex);
	GLuint fs = CompileShader(GL_FRAGMENT_SHADER, fragment);
	p.id = _glCreateProgram();
	_glAttachShader(p.id, vs);
	_glAttachShader(p.id, fs);
	/* GLSL 1.50 has no explicit vertex attribute locations. */
	_glBindAttribLocation(p.id, 0, "a_pos");
	_glBindAttribLocation(p.id, 1, "a_normal");
	_glBindAttribLocation(p.id, 2, "a_material");
	_glBindAttribLocation(p.id, 3, "a_colour");
	_glLinkProgram(p.id);
	_glDeleteShader(vs);
	_glDeleteShader(fs);
	GLint ok = GL_FALSE;
	_glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
	if (ok != GL_TRUE) {
		std::array<char, 1024> log{};
		_glGetProgramInfoLog(p.id, static_cast<GLsizei>(log.size() - 1), nullptr, log.data());
		Debug(Facility::Driver, Severity::Critical, "3D view: program: {}", log.data());
		return false;
	}
	p.matrix = _glGetUniformLocation(p.id, "u_matrix");
	p.offset = _glGetUniformLocation(p.id, "u_offset");
	p.fade = _glGetUniformLocation(p.id, "u_fade");
	p.shadow_matrix = _glGetUniformLocation(p.id, "u_shadow_matrix");
	p.eye = _glGetUniformLocation(p.id, "u_eye");
	p.sun = _glGetUniformLocation(p.id, "u_sun");
	p.shadow_texel = _glGetUniformLocation(p.id, "u_shadow_texel");
	p.shadow = _glGetUniformLocation(p.id, "u_shadow");
	p.origin = _glGetUniformLocation(p.id, "u_origin");
	p.season = _glGetUniformLocation(p.id, "u_season");
	p.weather = _glGetUniformLocation(p.id, "u_weather");
	p.climate = _glGetUniformLocation(p.id, "u_climate");
	p.cycle = _glGetUniformLocation(p.id, "u_cycle");
	p.lights = _glGetUniformLocation(p.id, "u_lights[0]");
	p.count = _glGetUniformLocation(p.id, "u_count");
	p.sky = _glGetUniformLocation(p.id, "u_sky");
	p.fog = _glGetUniformLocation(p.id, "u_fog");
	p.shadow_size = _glGetUniformLocation(p.id, "u_shadow_size");
	p.time = _glGetUniformLocation(p.id, "u_time");
	p.moving = _glGetUniformLocation(p.id, "u_moving");
	p.alpha = _glGetUniformLocation(p.id, "u_alpha");
	p.rect = _glGetUniformLocation(p.id, "u_rect");
	p.screen = _glGetUniformLocation(p.id, "u_screen");
	p.texture = _glGetUniformLocation(p.id, "u_texture");
	p.detail = _glGetUniformLocation(p.id, "u_detail");
	p.depth = _glGetUniformLocation(p.id, "u_depth");
	p.lens = _glGetUniformLocation(p.id, "u_lens");
	p.aperture = _glGetUniformLocation(p.id, "u_aperture");
	return true;
}

/** Make sure there are indices for this many quads. */
static void NeedIndices(uint quads)
{
	if (quads <= _r.index_quads) return;
	_r.index_quads = std::max(quads + quads / 2, 32768u);
	std::vector<uint32_t> indices;
	indices.reserve(static_cast<size_t>(_r.index_quads) * 6);
	for (uint32_t i = 0; i < _r.index_quads; i++) {
		for (uint32_t j : {0, 1, 2, 0, 2, 3}) indices.push_back(i * 4 + j);
	}
	_glBindVertexArray(_r.empty_vao);
	_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _r.index_buffer);
	_glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(uint32_t), indices.data(), GL_STATIC_DRAW);
}

static void Upload(Buffer3D &buffer, const Mesh3D &mesh, GLenum usage)
{
	buffer.quads = static_cast<uint>(mesh.size() / 4);
	if (buffer.quads == 0) return;
	NeedIndices(buffer.quads);
	if (buffer.vao == 0) {
		_glGenVertexArrays(1, &buffer.vao);
		_glGenBuffers(1, &buffer.vbo);
		_glBindVertexArray(buffer.vao);
		_glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo);
		_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _r.index_buffer);
		for (GLuint i = 0; i < 4; i++) _glEnableVertexAttribArray(i);
		_glVertexAttribPointer(0, 4, GL_SHORT, GL_FALSE, sizeof(Vertex3D), reinterpret_cast<void *>(offsetof(Vertex3D, x)));
		_glVertexAttribPointer(1, 3, GL_BYTE, GL_TRUE, sizeof(Vertex3D), reinterpret_cast<void *>(offsetof(Vertex3D, nx)));
		_glVertexAttribIPointer(2, 1, GL_UNSIGNED_BYTE, sizeof(Vertex3D), reinterpret_cast<void *>(offsetof(Vertex3D, material)));
		_glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex3D), reinterpret_cast<void *>(offsetof(Vertex3D, colour)));
		_glBindVertexArray(0);
	}
	_glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo);
	_glBufferData(GL_ARRAY_BUFFER, mesh.size() * sizeof(Vertex3D), mesh.data(), usage);
}

static void Free(Buffer3D &buffer)
{
	if (buffer.vao != 0) {
		_glDeleteVertexArrays(1, &buffer.vao);
		_glDeleteBuffers(1, &buffer.vbo);
	}
	buffer = {};
}

static void DrawBuffer(const Buffer3D &buffer)
{
	if (buffer.quads == 0) return;
	_glBindVertexArray(buffer.vao);
	_glDrawElements(GL_TRIANGLES, buffer.quads * 6, GL_UNSIGNED_INT, nullptr);
}

/** A tileable detail map. RG carries ground grain and tuft coverage, BA carries
 * leaf brightness and coverage. Generate once without using game randomness. */
static GLuint MakeDetailTexture()
{
	constexpr int width = 512;
	using Pixel = std::array<uint8_t, 4>;
	std::vector<Pixel> pixels(width * width, Pixel{106, 0, 0, 0});
	uint32_t state = 0x7d09a351;
	auto random = [&]() {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return static_cast<float>(state >> 8) / 16777216;
	};
	auto pixel = [&](int x, int y) -> Pixel & {
		return pixels[(y & (width-1)) * width + (x & (width-1))];
	};
	/* Paint curved tapered strokes in clumps. The wrapping coordinates keep
	 * blades intact across texture boundaries. */
	for (int i = 0; i < 14500; ++i) {
		float x = random()*width, y = random()*width;
		float wind = 0.6f*std::sin(y*0.049087f) + 0.4f*std::cos(x*0.07363f);

		for (int j = 0; j < 5; ++j) {
			float length = 3 + random()*10;
			float bend = wind + random()*1.7f-0.85f;
			float value = 45 + random()*126;
			for (int k = 0; k < length; ++k) {
				float t = k/length;
				Pixel &p = pixel(static_cast<int>(x + bend*k + t*t*2), static_cast<int>(y + k));
				p[0] = static_cast<uint8_t>(value + t*65);
			}
		}
	}
	/* The green channel is a separate cutout for standing grass. */
	for (int i = 0; i < 49; ++i) {
		float foot = 86 + random()*310;
		float lean = (foot-241)*0.42f + random()*66 - 33;
		float length = (180+random()*303)*(1-std::abs(foot-240)/470);
		for (int y = 0; y < length; ++y) {
			float t = y/length;
			int x = static_cast<int>(foot + lean*t*t + 13*t);
			int r = static_cast<int>(4.0f*(1-t));
			for (int j = -r; j <= r; ++j) pixel(x+j,y)[1] = 255;
		}
	}
	/* A spray of overlapping leaves with a lit half and a central vein.
	 * Premultiply brightness so mip filtering does not cause a dark fringe. */
	for (int i = 0; i < 580; ++i) {
		float angle = random()*6.283185f;
		/* Uneven sprays leave gaps between twigs. */
		float r = std::sqrt(random())*(184+33*std::cos(angle*5)+14*std::sin(angle*9));
		float x = 256+r*std::cos(angle), y = 256+r*std::sin(angle);
		float spin = angle + random()*2.2f - 1.1f;
		float cosine = std::cos(spin), sine = std::sin(spin);
		int length = 8+static_cast<int>(random()*15);
		float value = 72+random()*112;
		for (int a = -length; a <= length; ++a) {
			float u = float(a)/length;
			int half = static_cast<int>((1-u*u)*length*0.49f);
			for (int b = -half; b <= half; ++b) {
				Pixel &p = pixel(static_cast<int>(x+a*cosine-b*sine),static_cast<int>(y+a*sine+b*cosine));
				p[2] = static_cast<uint8_t>(value + (b == 0 ? 44 : b > 0 ? 26 : 0) + u*12);
				p[3] = 255;
			}
		}
	}
	GLuint texture = 0;
	_glGenTextures(1, &texture);
	_glActiveTexture(GL_TEXTURE0);
	_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	_glBindTexture(GL_TEXTURE_2D, texture);
	_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, width, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	_glGenerateMipmap(GL_TEXTURE_2D);
	_glBindTexture(GL_TEXTURE_2D, 0);
	return texture;
}

/**
 * Prepare for drawing the map in 3D in the current context.
 * @param get_proc Function to look up the functions of OpenGL.
 * @return Whether it is possible.
 */
bool View3DInit(GetOGLProcAddressProc get_proc)
{
#ifdef __ANDROID__
	SHADOW_SIZE=Diorama::HighDetail()?2048:1024;
#endif
	bool complete = true;
#define GL(function) _ ## function = reinterpret_cast<decltype(_ ## function)>(get_proc(#function)); complete &= _ ## function != nullptr;
	GL_FUNCTIONS(GL)
#undef GL
	if (!complete) return false;

	if (!LinkProgram(_r.scene, {VERTEX_COMMON, SCENE_VERTEX}, {SCENE_FRAGMENT})) return false;
	if (!LinkProgram(_r.shadow, {VERTEX_COMMON, SHADOW_VERTEX}, {SHADOW_FRAGMENT})) return false;
	if (!LinkProgram(_r.flat, {VERTEX_COMMON, FLAT_VERTEX}, {FLAT_FRAGMENT})) return false;
	if (!LinkProgram(_r.label, {LABEL_VERTEX}, {LABEL_FRAGMENT})) return false;
#if defined(__APPLE__) || defined(__ANDROID__)
	_r.lens_ready = LinkProgram(_r.lens, {LENS_VERTEX}, {LENS_FRAGMENT});
#endif

	_r.detail_texture = MakeDetailTexture();
	_glGenBuffers(1, &_r.index_buffer);
	_glGenVertexArrays(1, &_r.empty_vao);

	_glActiveTexture(GL_TEXTURE0);
	for (GLuint *depth : {&_r.shadow_texture,&_r.moving_texture}) {
		_glGenTextures(1, depth);
		_glBindTexture(GL_TEXTURE_2D, *depth);
		_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
		_glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SHADOW_SIZE, SHADOW_SIZE, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
		_glBindTexture(GL_TEXTURE_2D, 0);
	}

	GLint screen = 0;
	_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &screen);
	_glGenFramebuffers(1, &_r.shadow_framebuffer);
	_glBindFramebuffer(GL_FRAMEBUFFER, _r.shadow_framebuffer);
	_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, _r.shadow_texture, 0);
	GLenum none = GL_NONE;
	_glDrawBuffers(1, &none);
	_glReadBuffer(GL_NONE);
	bool usable = _glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
	_glBindFramebuffer(GL_FRAMEBUFFER, screen);
	if (!usable) return false;

	GLint depth = 0, samples = 0;
#ifdef __APPLE__
	glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, screen == 0 ? GL_DEPTH : GL_DEPTH_ATTACHMENT,
			GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depth);
#else
	_glGetIntegerv(GL_DEPTH_BITS, &depth);
#endif
	_glGetIntegerv(GL_SAMPLES, &samples);
	Debug(Facility::Driver, Severity::Error, "3D view: depth buffer with {} bits, {} samples", depth, samples);
	if (depth < 16) return false;

	_r.ready = true;
	_view3d.available = true;
	return true;
}

/** Forget everything on the GPU, because the context is destroyed. */
void View3DContextLost()
{
	_view3d.available = false;
	_r = Renderer3D{};
}

/* ---- Looking at the game ---- */

/** Whether a box, relative to the origin, may be visible. */
static bool IsBoxVisible(const Mat4 &m, const Vec3 &a, const Vec3 &b)
{
	std::array<int, 5> outside{};
	for (int i = 0; i < 8; i++) {
		float x = (i & 1) != 0 ? b.x : a.x, y = (i & 2) != 0 ? b.y : a.y, z = (i & 4) != 0 ? b.z : a.z;
		float cx = m[0] * x + m[4] * y + m[8] * z + m[12];
		float cy = m[1] * x + m[5] * y + m[9] * z + m[13];
		float cw = m[3] * x + m[7] * y + m[11] * z + m[15];
		if (cx < -cw) outside[0]++;
		if (cx > cw) outside[1]++;
		if (cy < -cw) outside[2]++;
		if (cy > cw) outside[3]++;
		if (cw < 0) outside[4]++;
	}
	return std::ranges::find(outside, 8) == outside.end();
}

/** Draw a name with the fonts of the game. */
static LabelTexture &GetLabelTexture(const Label3D &label)
{
	std::string key = fmt::format("{} {:02x}{:02x}{:02x}{}", GetCharacterHeight(FontSize::Normal), label.background.r, label.background.g, label.background.b, label.text);
	LabelTexture &t = _r.label_textures[key];
	t.seen = _r.frame;
	if (t.texture != 0) return t;

	Dimension d = GetStringBoundingBox(label.text);
	int pad_x = std::max<int>(12, TouchDp(10)), pad_y = std::max<int>(5, TouchDp(4));
	t.width = std::min<int>(d.width + 2 * pad_x, 1024);
	t.height = std::min<int>(d.height + 2 * pad_y, 256);
	std::vector<uint32_t> pixels(static_cast<size_t>(t.width) * t.height, Colour(255, 249, 233).data);
	{
		DrawPixelInfo dpi{.dst_ptr = pixels.data(), .left = 0, .top = 0, .width = t.width, .height = t.height, .pitch = t.width, .zoom = ZoomLevel::Min};
		AutoRestoreBackup screen_backup(_screen, dpi);
		AutoRestoreBackup disable_anim_backup(_screen_disable_anim, true);
		AutoRestoreBackup dpi_backup(_cur_dpi, &dpi);
		DrawString(pad_x, t.width - 1, pad_y, label.text, TextColour::Black);
	}
	/* Retain the company colour as a slim identifier. */
	for (int y = t.height / 4; y < 3 * t.height / 4; ++y) {
		for (int x = pad_x / 3; x < pad_x * 2 / 3; ++x) pixels[y * t.width + x] = Colour(label.background.r, label.background.g, label.background.b).data;
	}
	std::vector<uint8_t> rgba;
	rgba.reserve(pixels.size() * 4);
	for (uint32_t p : pixels) {
		Colour c(p);
		rgba.insert(rgba.end(), {c.r, c.g, c.b, 255});
	}
	_glGenTextures(1, &t.texture);
	_glActiveTexture(GL_TEXTURE0);
	_glBindTexture(GL_TEXTURE_2D, t.texture);
	_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	_glBindTexture(GL_TEXTURE_2D, 0);
	return t;
}

/** Find the names that are in sight, and where to show them. */
static void CollectLabels()
{
	std::vector<Label3D> &labels = _view3d.labels;
	labels.clear();
	if (_game_mode == GameMode::Menu || BlitterFactory::GetCurrentBlitter()->GetScreenDepth() != 32) return;

	const Camera3D &c = _view3d.camera;
	float range = c.distance * 1.7f;
	bool competitors = _display_opt.Test(DisplayOption::ShowCompetitorSigns);
	bool signs = !IsInvisibilitySet(TransparencyOption::Signs);
	auto add = [&](Label3D::Type type, uint32_t id, float x, float y, float height, Colour3D background, auto &&text) {
		if (std::abs(x - c.target.x) > range || std::abs(y - c.target.y) > range) return;
		Label3D label{type, id, {}, background, {x, y, 0}};
		label.pos.z = GetSlopePixelZ(static_cast<int>(x * TILE_SIZE), static_cast<int>(y * TILE_SIZE)) / static_cast<float>(TILE_SIZE) + height;
		if (!c.Project(label.pos, label.x, label.y)) return;
		if (label.x < 0 || label.x > c.width || label.y < 0 || label.y > c.height) return;
		label.text = text();
		labels.push_back(std::move(label));
	};
	auto owner_colour = [](Owner owner) {
		Colour3D result{0x59656A};
		if (const Company *company = Company::GetIfValid(owner); company != nullptr) {
			const Colour &p = _cur_palette.palette[GetColourGradient(company->colour, Shade::Dark).p];
			result = Colour3D{static_cast<uint32_t>(p.r << 16 | p.g << 8 | p.b)};
		}
		return result;
	};

	if (signs) {
		for (const BaseStation *st : BaseStation::Iterate()) {
			bool is_station = Station::IsExpected(st);
			if (!_display_opt.Test(is_station ? DisplayOption::ShowStationNames : DisplayOption::ShowWaypointNames)) continue;
			if (!competitors && _local_company != st->owner && st->owner != OWNER_NONE) continue;
			/* When far away, only what can be told apart. */
			if (c.distance > 70 && !is_station) continue;
			TileArea ta = st->spread;
			if (ta.tile == INVALID_TILE || ta.w == 0) ta = TileArea(st->xy, 1, 1);
			add(is_station ? Label3D::Type::Station : Label3D::Type::Waypoint, st->index.base(), TileX(ta.tile) + ta.w / 2.0f, TileY(ta.tile) + ta.h / 2.0f, 1.0f, owner_colour(st->owner), [st] { return st->GetCachedName(); });
		}
	}
	if (_display_opt.Test(DisplayOption::ShowTownNames)) {
		for (const Town *t : Town::Iterate()) {
			add(Label3D::Type::Town, t->index.base(), TileX(t->xy) + 0.5f, TileY(t->xy) + 0.5f, 1.8f, {0x26343A}, [t] { return t->GetCachedName(); });
		}
	}
	if (signs && _display_opt.Test(DisplayOption::ShowSigns)) {
		for (const Sign *si : Sign::Iterate()) {
			if (!competitors && _local_company != si->owner && si->owner != OWNER_DEITY) continue;
			add(Label3D::Type::Sign, si->index.base(), static_cast<float>(si->x) / TILE_SIZE, static_cast<float>(si->y) / TILE_SIZE, 0.6f, owner_colour(si->owner), [si] { return GetString(STR_SIGN_NAME, si->index); });
		}
	}

	/* The nearest ones win when there is not enough room for all. */
	std::ranges::stable_sort(labels, {}, [&](const Label3D &l) { Vec3 d = l.pos - c.target; return d.Dot(d) * (l.type == Label3D::Type::Town ? 0.6f : 1.0f); });
	uint shown = 0;
	for (size_t i = 0; i < labels.size() && shown < 40; i++) {
		Label3D &label = labels[i];
		if (label.text.empty()) continue;
		const LabelTexture &t = GetLabelTexture(label);
		float scale = Diorama::LabelScale();
		float width = std::round(t.width * scale), height = std::round(t.height * scale);
		bool free = std::none_of(labels.begin(), labels.begin() + i, [&](const Label3D &o) {
			return o.width > 0 && std::abs(o.x - label.x) < (o.width + width) / 2 + 4 && std::abs(o.y - label.y) < (o.height + height) / 2 + 4;
		});
		if (!free) continue;
		label.width = width;
		label.height = height;
		shown++;
	}
	std::erase_if(labels, [](const Label3D &l) { return l.width == 0; });

	if (_r.frame % 128 == 0) {
		std::erase_if(_r.label_textures, [](auto &i) {
			if (i.second.seen + 256 >= _r.frame) return false;
			_glDeleteTextures(1, &i.second.texture);
			return true;
		});
	}
}

/** Build the pieces of the map that are needed; as many as there is time for. */
static void UpdateChunks(const Mat4 &matrix)
{
	auto now = Clock::now();
	const Camera3D &c = _r.camera;
	Vec3 eye = c.Eye();

	struct Job { uint index; float order; bool detailed; };
	static std::vector<Job> jobs;
	jobs.clear();
	_r.visible.clear();

	float reach = c.distance * 3.2f + CHUNK3D_SIZE;
	int cx0 = std::max(0, static_cast<int>((_r.origin.x - reach) / CHUNK3D_SIZE)), cx1 = std::min<int>(_view3d.chunks_x - 1, static_cast<int>((_r.origin.x + reach) / CHUNK3D_SIZE));
	int cy0 = std::max(0, static_cast<int>((_r.origin.y - reach) / CHUNK3D_SIZE)), cy1 = std::min<int>(_view3d.chunks_y - 1, static_cast<int>((_r.origin.y + reach) / CHUNK3D_SIZE));
	bool missing = false;
	for (int cy = cy0; cy <= cy1; cy++) {
		for (int cx = cx0; cx <= cx1; cx++) {
			Vec3 a = Vec3{static_cast<float>(cx * CHUNK3D_SIZE), static_cast<float>(cy * CHUNK3D_SIZE), 0} - _r.origin;
			Vec3 b = a + Vec3{CHUNK3D_SIZE, CHUNK3D_SIZE, 0};
			/* The land in sight is around the height of the middle; allow for hills and high buildings. */
			a.z = -_r.origin.z;
			b.z = std::max(4.0f, 10.0f - _r.origin.z);
			b.z = std::max(b.z, _settings_game.construction.map_height_limit * 0.5f + 3 - _r.origin.z);
			if (!IsBoxVisible(matrix, a, b)) continue;

			uint index = cy * _view3d.chunks_x + cx;
			Chunk3D &chunk = _r.chunks[index];
			chunk.seen = _r.frame;
			_r.visible.push_back(index);

			Vec3 nearest{Clamp(eye.x, a.x, b.x), Clamp(eye.y, a.y, b.y), 0};
			Vec3 d = nearest - eye;
			float distance = std::sqrt(d.Dot(d));
			bool built = chunk.built != Clock::time_point{};
			/* Do not switch back and forth at the border. */
			float detail_range=LOD_DISTANCE;
#ifdef __ANDROID__
			if (!Diorama::HighDetail()) detail_range=24;
#endif
			bool detailed = distance < detail_range + (built && chunk.detailed ? 5.0f : 0.0f);
			if (!built) {
				missing = true;
				jobs.push_back({index, distance, detailed});
			} else if (_view3d.dirty[index] != 0 && now - chunk.built > std::chrono::milliseconds(250)) {
				jobs.push_back({index, distance + 200, detailed});
			} else if (chunk.detailed != detailed) {
				jobs.push_back({index, distance + 400, detailed});
			}
		}
	}

	std::ranges::sort(jobs, {}, &Job::order);
	auto deadline = now + std::chrono::milliseconds(missing ? 12 : 5);
	static Mesh3D mesh, lines;
	for (const Job &job : jobs) {
		Chunk3D &chunk = _r.chunks[job.index];
		_view3d.dirty[job.index] = 0;
		chunk.detailed = job.detailed;
		BuildChunk3D(job.index % _view3d.chunks_x, job.index / _view3d.chunks_x, job.detailed, mesh, lines, chunk.activity);
		Upload(chunk.mesh, mesh, GL_STATIC_DRAW);
		Upload(chunk.lines, lines, GL_STATIC_DRAW);
		chunk.built = Clock::now();
		_r.shadow_dirty = true;
		if (chunk.built > deadline) break;
	}

	if (_r.frame % 64 == 0) {
		size_t quads = 0;
		for (const Chunk3D &chunk : _r.chunks) quads += chunk.mesh.quads;
		if (quads * 4 * sizeof(Vertex3D) > 128 * 1024 * 1024) {
			for (Chunk3D &chunk : _r.chunks) {
				if (chunk.seen + 120 > _r.frame || chunk.mesh.vao == 0) continue;
				Free(chunk.mesh);
				Free(chunk.lines);
				chunk = {};
			}
		}
	}
}

/** Free everything about the map. */
static void FreeMap()
{
	for (Chunk3D &chunk : _r.chunks) {
		Free(chunk.mesh);
		Free(chunk.lines);
	}
	_r.chunks.clear();
	_r.visible.clear();
	_r.vehicles.quads = _r.steam.quads = _r.occupied.quads = _r.selection.quads = 0;
	_view3d.labels.clear();
	ResetMeshes3D();
}

/** One visual day every three minutes at normal speed.
 * Read the clock only while preparing a frame on the game thread. */
static void UpdateDaylight()
{
	constexpr uint ticks_per_day = 180000 / MILLISECONDS_PER_TICK;
	const auto &scenery = _view3d.scenery;
	float clock_phase = float(TimerGameTick::counter % ticks_per_day)/ticks_per_day;
	float phase = scenery.Phase(clock_phase);
	float angle = phase*6.2831853f;
	float elevation = std::cos(angle);
	auto ramp = [](float x) {
		x = Clamp(x,0.f,1.f);
		return x*x*(3-2*x);
	};
	float day = ramp((elevation+0.28f)/0.64f);
	float gold = ramp(1-std::abs(elevation-0.085f)/0.34f);
	float lamps = 1-ramp((elevation+0.15f)/0.39f);
	/* Passing fronts run independently of the solar clock. Wet surfaces
	 * dry slowly after the rain has stopped. No gameplay RNG is consumed. */
	_r.seconds = float(TimerGameTick::counter % 8000000) * (MILLISECONDS_PER_TICK * 0.001f);
	float front = float(TimerGameTick::counter % 4200) / 4200;
	float visible = 1-_view3d.fade;
	Scenery3D::Conditions automatic{};
	automatic.cloud = ramp((front-0.09f)/0.22f)*ramp((0.71f-front)/0.22f);
	automatic.shower = ramp((front-0.25f)/0.10f)*ramp((0.55f-front)/0.09f);
	automatic.mist = ramp(1-std::abs(clock_phase-0.79f)/0.105f);
	Season3D season;
	auto climate = _settings_game.game_creation.landscape;
	if (scenery.season != Scenery3D::Season::Automatic || climate == LandscapeType::Temperate || climate == LandscapeType::Arctic) {
		auto year = TimerGameCalendar::year;
		int days = TimerGameCalendar::date.base()-TimerGameCalendar::DateAtStartOfYear(year).base();
		float elapsed = days+float(TimerGameCalendar::date_fract)/Ticks::DAY_TICKS;
		float month = scenery.Month(12.f*elapsed/(TimerGameCalendar::IsLeapYear(year) ? 366.f : 365.f));
		season = Season3D::At(month);
		float cold = std::min(month,12-month);
		automatic.winter = ramp((2.3f-cold)/(climate == LandscapeType::Arctic ? 0.85f : 1.65f));
	}
	if (int(16*season.bare+0.5f) != int(16*_r.season.bare+0.5f)) _r.shadow_dirty = true;
	_r.season = season;
	automatic.wet = (1-automatic.winter)*ramp((front-0.26f)/0.12f)*ramp((0.85f-front)/0.35f);
	const auto conditions = scenery.Resolve(automatic);
	_r.cloud = visible*conditions.cloud;
	_r.shower = visible*conditions.shower;
	_r.mist = visible*conditions.mist;
	_r.winter = visible*conditions.winter;
	_r.wet = visible*conditions.wet;
	gold *= 1-0.82f*_r.cloud;

	/* Restore contrast when highlighting routes through scenery. */
	day += (1-day)*_view3d.fade;
	gold *= 1-_view3d.fade;
	_r.cycle = {day,gold,lamps*(1-_view3d.fade)};
	_r.sky = SKY*day+Vec3{0.13f,0.205f,0.35f}*(1-day);
	_r.sky = _r.sky*(1-gold)+Vec3{1,0.59f,0.32f}*gold;

	_r.sky = _r.sky*(1-0.56f*_r.cloud)+Vec3{0.57f,0.64f,0.73f}*((0.25f+0.75f*day)*0.56f*_r.cloud);

	/* Use moonlight when the sun sets. Keep the shadow projection and
	 * illumination direction together when reusing the terrain shadow map. */
	float azimuth = -0.57f-1.74f*std::sin(angle);
	Vec3 direction = Vec3{std::cos(azimuth),std::sin(azimuth),0.24f+0.30f*std::abs(elevation)}.Normalized();
	Vec3 change = direction-_r.sun;
	if (change.Dot(change) > 0.000064f) {
		_r.sun = direction;
		_r.shadow_dirty = true;
	}
}

/** Get everything from the game that is needed for drawing. The game must be waiting. */
void View3DPrepare()
{
	if (!_r.ready) return;
	bool was_drawing = std::exchange(_r.drawing, IsMainView3D());
	if (!_r.drawing) return;
	if (HasModalProgress() || _switch_mode != SwitchMode::None) {
		/* The map is changing. Keep what there is, unless it is about another map. */
		if (_view3d.reset) _r.drawing = false;
		return;
	}
	GLint unpack_row = 0;
	_glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpack_row);
	_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);

	uint chunks_x = CeilDiv(Map::SizeX(), CHUNK3D_SIZE), chunks_y = CeilDiv(Map::SizeY(), CHUNK3D_SIZE);
	if (_view3d.reset.exchange(false) || chunks_x != _view3d.chunks_x || chunks_y != _view3d.chunks_y || _r.chunks.empty()) {
		FreeMap();
		_view3d.chunks_x = chunks_x;
		_view3d.chunks_y = chunks_y;
		_r.chunks.resize(static_cast<size_t>(chunks_x) * chunks_y);
		_view3d.dirty.assign(_r.chunks.size(), 1);
	}
	/* Wires are part of the cached track geometry. */
	static bool wires_hidden = false;
	bool hidden = IsInvisibilitySet(TransparencyOption::Catenary) || _settings_game.vehicle.disable_elrails;
	bool changed = std::exchange(wires_hidden,hidden) != hidden;
	if (_view3d.all_dirty.exchange(false) || !was_drawing || changed) std::ranges::fill(_view3d.dirty, 1);

	auto now = Clock::now();
	float dt = std::min(0.1f, std::chrono::duration<float>(now - _r.last_frame).count());
	_r.last_frame = now;
	_r.frame++;

	const Camera3D &c = _view3d.camera;
	_r.origin = {std::floor(c.target.x), std::floor(c.target.y), std::floor(c.target.z * 2) / 2};
	_r.camera = c;
	_r.camera.target = c.target - _r.origin;
	Mat4 matrix = _r.camera.ViewProjection();

	UpdateChunks(matrix);

	static Mesh3D mesh, occupied, steam;
	float radius = std::min(c.distance * 2.2f + 8, 200.0f);
	UpdateDaylight();
	BuildVehicles3D(_r.origin, radius, dt, mesh, occupied, steam, _r.lights);
	DioramaAudio::Update(c,_r.cycle.x,_r.shower*(1-_r.winter));
	if (_r.cycle.z > 0.001f) {
		for (uint i : _r.visible) {
			for (const auto &item : _r.chunks[i].activity) {
				if (item.kind == Activity3D::Kind::Lamp) _r.lights.push_back({item.point-_r.origin,10.f});
			}
		}
		/* Bound fragment work, favouring headlights near the point of focus. */
		auto score = [](const Light3D &light) {
			Vec3 d = light.position-_r.camera.target;
			return d.Dot(d)-(light.heading < 4 ? 9.f : 0.f);
		};
		if (_r.lights.size() > MAX_LIGHTS) {
			std::nth_element(_r.lights.begin(),_r.lights.begin()+MAX_LIGHTS,_r.lights.end(),
					[&](const Light3D &a,const Light3D &b) { return score(a) < score(b); });
			_r.lights.resize(MAX_LIGHTS);
		}
		BuildHalos3D(_r.lights,_r.camera.Eye(),steam);
	} else {
		_r.lights.clear();
	}
	if (c.distance < 25 && _view3d.fade < 0.5f) {
		if (_r.cycle.x > 0.28f) DrawBirds3D(_r.origin, mesh);
		for (uint i : _r.visible) DrawActivity3D(_r.chunks[i].activity, _r.origin, mesh, steam, _r.season);
	}
	Upload(_r.steam, steam, GL_STREAM_DRAW);
	Upload(_r.vehicles, mesh, GL_STREAM_DRAW);
	Upload(_r.occupied, occupied, GL_STREAM_DRAW);
	BuildSelection3D(_r.origin, static_cast<int>(std::min(radius, 100.0f)), mesh);
	Upload(_r.selection, mesh, GL_STREAM_DRAW);
	BuildSurroundings3D(_r.origin, mesh);
	Upload(_r.surroundings, mesh, GL_STREAM_DRAW);
	CollectLabels();

	_glPixelStorei(GL_UNPACK_ROW_LENGTH, unpack_row);
}

/* ---- Drawing ---- */

/** Projection from the sun. */
static Mat4 ShadowMatrix()
{
	Vec3 f = _r.sun * -1;
	Vec3 r = f.Cross({0, 0, 1}).Normalized();
	Vec3 u = r.Cross(f);
	Vec3 c = _r.shadow_centre - _r.origin;
	float s = 1 / _r.shadow_radius, d = 1 / (_r.shadow_radius + 30);
	return {s * r.x, s * u.x, d * f.x, 0, s * r.y, s * u.y, d * f.y, 0, s * r.z, s * u.z, d * f.z, 0, -s * r.Dot(c), -s * u.Dot(c), -d * f.Dot(c), 1};
}

static Vec3 ChunkOffset(uint index)
{
	return Vec3{static_cast<float>(index % _view3d.chunks_x * CHUNK3D_SIZE), static_cast<float>(index / _view3d.chunks_x * CHUNK3D_SIZE), 0} - _r.origin;
}

static void SetSeason(const Program3D &program)
{
	auto &s = _r.season;
	_glUniform4f(program.season,s.blossom,s.summer,s.autumn,s.bare);
}

/** Update the shadow map, if what it shows moved or changed. */
static void DrawShadows()
{
	const Camera3D &c = _r.camera;
	float wanted = Clamp(c.distance * 0.95f, 6.0f, 85.0f);
	Vec3 centre = c.target + _r.origin;
	/* More of what is visible is behind the middle of the screen than in front of it. */
	centre = centre - Vec3{std::cos(c.yaw), std::sin(c.yaw), 0} * (c.distance * 0.18f);
	Vec3 d = centre - _r.shadow_centre;
	bool moved = std::sqrt(d.Dot(d)) > _r.shadow_radius * 0.12f || std::abs(wanted - _r.shadow_radius) > _r.shadow_radius * 0.15f;
	bool refresh = moved || _r.shadow_dirty || _r.shadow_fade != _view3d.fade;
	if (moved) {
		_r.shadow_radius = wanted;
		_r.shadow_centre = centre;
	}
	_r.shadow_dirty = false;
	_r.shadow_fade = _view3d.fade;

	GLint screen = 0;
	_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &screen);
	_glBindFramebuffer(GL_FRAMEBUFFER, _r.shadow_framebuffer);
	_glViewport(0, 0, SHADOW_SIZE, SHADOW_SIZE);
	_glEnable(GL_POLYGON_OFFSET_FILL);
	_glPolygonOffset(1.5f, 2.0f);
	_glUseProgram(_r.shadow.id);
	SetSeason(_r.shadow);
	Mat4 m = ShadowMatrix();
	_glUniformMatrix4fv(_r.shadow.matrix, 1, GL_FALSE, m.data());
	_glUniform1f(_r.shadow.fade, _view3d.fade);
	if (refresh) {
		_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, _r.shadow_texture, 0);
		_glClear(GL_DEPTH_BUFFER_BIT);
		for (uint i : _r.visible) {
			Vec3 o = ChunkOffset(i);
			_glUniform3f(_r.shadow.offset, o.x, o.y, o.z);
			DrawBuffer(_r.chunks[i].mesh);
		}
	}
	_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, _r.moving_texture, 0);
	_glClear(GL_DEPTH_BUFFER_BIT);
	_glUniform3f(_r.shadow.offset, 0, 0, 0);
	DrawBuffer(_r.vehicles);
	_glDisable(GL_POLYGON_OFFSET_FILL);
	_glBindFramebuffer(GL_FRAMEBUFFER, screen);
	_glViewport(0, 0, _screen.width, _screen.height);
}

#if defined(__APPLE__) || defined(__ANDROID__)
/**Reuse the colour and depth images across frames and resize with the backing pixels. */
static bool BeginLens(int width, int height, GLint screen)
{
#ifdef __ANDROID__
	if (!Diorama::HighDetail()) return false;
#endif
	if (!_r.lens_ready || width <= 0 || height <= 0) return false;
	if (_r.scene_fbo == 0) {
		_glGenFramebuffers(1, &_r.scene_fbo);
		_glGenTextures(1, &_r.scene_colour);
		_glGenTextures(1, &_r.scene_depth);
	}
	_glBindFramebuffer(GL_FRAMEBUFFER, _r.scene_fbo);
	if (width == _r.scene_width && height == _r.scene_height) return true;

	_glActiveTexture(GL_TEXTURE0);
	_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	for (bool depth : {false, true}) {
		GLuint texture = depth ? _r.scene_depth : _r.scene_colour;
		_glBindTexture(GL_TEXTURE_2D, texture);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, depth ? GL_NEAREST : GL_LINEAR);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, depth ? GL_NEAREST : GL_LINEAR);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		_glTexImage2D(GL_TEXTURE_2D, 0, depth ? GL_DEPTH_COMPONENT24 : GL_RGBA8, width, height, 0,
				depth ? GL_DEPTH_COMPONENT : GL_RGBA, depth ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE, nullptr);
		_glFramebufferTexture2D(GL_FRAMEBUFFER, depth ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
	}
	_glBindTexture(GL_TEXTURE_2D, 0);
	if (_glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		_glBindFramebuffer(GL_FRAMEBUFFER, screen);
		_r.lens_ready = false;
		Debug(Facility::Driver, Severity::Error, "3D view: lens framebuffer unavailable, rendering directly");
		return false;
	}
	_r.scene_width = width;
	_r.scene_height = height;
	Debug(Facility::Driver, Severity::Error, "3D view: ambient occlusion and lens active, {} x {}", width, height);
	return true;
}

static void FinishLens(GLint screen, const Camera3D &camera)
{
	const Program3D &p = _r.lens;
	_glBindFramebuffer(GL_FRAMEBUFFER, screen);
	_glDisable(GL_BLEND);
	_glUseProgram(p.id);
	_glActiveTexture(GL_TEXTURE0);
	_glBindTexture(GL_TEXTURE_2D, _r.scene_colour);
	_glUniform1i(p.texture, 0);
	_glActiveTexture(GL_TEXTURE3);
	_glBindTexture(GL_TEXTURE_2D, _r.scene_depth);
	_glUniform1i(p.depth, 3);
	_glUniform2f(p.screen, _r.scene_width, _r.scene_height);
	_glUniform4f(p.lens, camera.NearPlane(), camera.FarPlane(), camera.distance, camera.HalfHeight());
	/* Keep placement, route inspection and wide strategic views in focus. */
	float aperture = _r.selection.quads == 0 && _view3d.fade == 0 ? Clamp((27.0f - camera.distance) / 17.0f, 0.0f, 1.0f) : 0.0f;
	_glUniform1f(p.aperture, _view3d.depth_of_field ? aperture : 0.f);
	_glUniform4f(p.weather,_r.seconds,_r.shower*aperture,_r.winter,_r.cycle.x);
	_glBindVertexArray(_r.empty_vao);
	_glDrawArrays(GL_TRIANGLES, 0, 3);
	_glBindTexture(GL_TEXTURE_2D, 0);
	_glActiveTexture(GL_TEXTURE0);
	_glBindTexture(GL_TEXTURE_2D, 0);
}
#endif

/**
 * Draw the map, as it was when the game was looked at last.
 * @return Whether there is something to draw.
 */
bool View3DPaint()
{
	if (!_r.ready || !_r.drawing) return false;
#if defined(__APPLE__) || defined(__ANDROID__)
	GLint screen = 0;
	_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &screen);
	bool post = BeginLens(_screen.width, _screen.height, screen);
#endif

	_glDisable(GL_BLEND);
	_glEnable(GL_DEPTH_TEST);
	_glDepthFunc(GL_LEQUAL);
	_glDepthMask(GL_TRUE);
	_glViewport(0, 0, _screen.width, _screen.height);
	_glClearColor(_r.sky.x, _r.sky.y, _r.sky.z, 1);
	_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	DrawShadows();

	const Camera3D &c = _r.camera;
	Mat4 matrix = c.ViewProjection();
	Mat4 shadow = ShadowMatrix();
	Vec3 eye = c.Eye();
	float fade = _view3d.fade;

	const Program3D &p = _r.scene;
	_glActiveTexture(GL_TEXTURE0);
	_glBindTexture(GL_TEXTURE_2D, _r.shadow_texture);
	_glUseProgram(p.id);
	_glUniform1i(p.shadow, 0);
	_glActiveTexture(GL_TEXTURE1);
	_glBindTexture(GL_TEXTURE_2D, _r.moving_texture);
	_glUniform1i(p.moving, 1);
	_glActiveTexture(GL_TEXTURE4);
	_glBindTexture(GL_TEXTURE_2D, _r.detail_texture);
	_glUniform1i(p.detail, 4);
	_glActiveTexture(GL_TEXTURE0);
	_glUniformMatrix4fv(p.matrix, 1, GL_FALSE, matrix.data());
	_glUniformMatrix4fv(p.shadow_matrix, 1, GL_FALSE, shadow.data());
	_glUniform3f(p.eye, eye.x, eye.y, eye.z);
	_glUniform3f(p.sun, _r.sun.x, _r.sun.y, _r.sun.z);
	_glUniform3f(p.origin, _r.origin.x, _r.origin.y, _r.origin.z);
	_glUniform3f(p.sky, _r.sky.x, _r.sky.y, _r.sky.z);
	_glUniform4f(p.weather,_r.seconds,_r.shower,_r.wet,_r.winter);
	_glUniform3f(p.climate,_r.cloud,_r.mist,_r.camera.target.z);
	SetSeason(p);
	_glUniform3f(p.cycle,_r.cycle.x,_r.cycle.y,_r.cycle.z);
	_glUniform1i(p.count,static_cast<GLint>(_r.lights.size()));
	if (!_r.lights.empty()) {
		std::array<GLfloat,MAX_LIGHTS*4> packed;
		size_t i = 0;
		for (const auto &light : _r.lights) {
			packed[i++] = light.position.x;
			packed[i++] = light.position.y;
			packed[i++] = light.position.z;
			packed[i++] = light.heading;
		}
		_glUniform4fv(p.lights,static_cast<GLsizei>(_r.lights.size()),packed.data());
	}
	_glUniform2f(p.fog, c.distance, c.distance * 4.0f + 30);
	_glUniform1f(p.shadow_size, SHADOW_SIZE);
	_glUniform1f(p.shadow_texel, 2 * _r.shadow_radius / SHADOW_SIZE);
	_glUniform1f(p.time, std::fmod(std::chrono::duration<float>(_r.last_frame - _r.start).count(), 3600.0f));
	_glUniform1f(p.fade, fade);
	for (uint i : _r.visible) {
		Vec3 o = ChunkOffset(i);
		_glUniform3f(p.offset, o.x, o.y, o.z);
		DrawBuffer(_r.chunks[i].mesh);
	}

	_glUniform3f(p.offset, 0, 0, 0);
	DrawBuffer(_r.surroundings);

	/* What lies on the map. */
	const Program3D &f = _r.flat;
	_glEnable(GL_BLEND);
	_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	_glUseProgram(f.id);
	_glUniformMatrix4fv(f.matrix, 1, GL_FALSE, matrix.data());
	_glUniform1f(f.fade, fade);
	_glDepthMask(GL_FALSE);
	if (fade > 0) {
		/* Also show what is behind hills. */
		_glDisable(GL_DEPTH_TEST);
		_glUniform1f(f.alpha, fade);
		for (uint i : _r.visible) {
			Vec3 o = ChunkOffset(i);
			_glUniform3f(f.offset, o.x, o.y, o.z);
			DrawBuffer(_r.chunks[i].lines);
		}
		_glUniform3f(f.offset, 0, 0, 0);
		DrawBuffer(_r.occupied);
		_glEnable(GL_DEPTH_TEST);
	}
	_glUniform3f(f.offset, 0, 0, 0);
	_glUniform1f(f.alpha, 1);
	DrawBuffer(_r.selection);

	_glDepthMask(GL_TRUE);
	/* Keep blending enabled for locomotive steam. */
	_glUseProgram(p.id);
	_glUniform3f(p.offset, 0, 0, 0);
	DrawBuffer(_r.vehicles);
	/* Test steam against the scene, but keep the depth of the solid objects
	 * behind it for ambient occlusion and lens focus. */
	_glDepthMask(GL_FALSE);
	DrawBuffer(_r.steam);
	_glDepthMask(GL_TRUE);
	_glDisable(GL_DEPTH_TEST);

#if defined(__APPLE__) || defined(__ANDROID__)
	if (post) FinishLens(screen, c);
#endif
	/* Names. */
	_glEnable(GL_BLEND);
	_glUseProgram(_r.label.id);
	_glUniform1i(_r.label.texture, 0);
	_glUniform2f(_r.label.screen, static_cast<float>(c.width), static_cast<float>(c.height));
	_glBindVertexArray(_r.empty_vao);
	for (auto it = _view3d.labels.rbegin(); it != _view3d.labels.rend(); ++it) {
		const LabelTexture &t = GetLabelTexture(*it);
		_glBindTexture(GL_TEXTURE_2D, t.texture);
		_glUniform4f(_r.label.rect, std::round(it->x - it->width / 2), std::round(it->y - it->height / 2), it->width, it->height);
		_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	}

	_glBindVertexArray(0);
	_glBindTexture(GL_TEXTURE_2D, 0);
	_glClearColor(0, 0, 0, 1);
	return true;
}
