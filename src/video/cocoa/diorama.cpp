/** @file diorama.cpp Floating controls for the Cocoa 3D viewport. */
#include "../../stdafx.h"
#ifdef __ANDROID__
#include <jni.h>
#include <sys/system_properties.h>
#include <sys/syscall.h>
#include "../../touch_func.h"
#include <fcntl.h>
#include <unistd.h>
#include <SDL.h>
#include <fstream>
#else
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#endif
#include "../../company_base.h"
#include "../../company_func.h"
#include "../../company_gui.h"
#include "../../gfx_func.h"
#include "../../openttd.h"
#include "../../progress.h"
#include "../../rail_gui.h"
#include "../../strings_func.h"
#include "../../settings_type.h"
#include "../../timer/timer_game_calendar.h"
#include "../../toolbar_gui.h"
#include "../../view3d.h"
#include "../../train.h"
#include "../../landscape.h"
#include "../../viewport_func.h"
#include "../../window_func.h"
#include "../../window_gui.h"
#include "../../widgets/rail_widget.h"
#include "../../widgets/toolbar_widget.h"
#include "table/strings.h"
#include "diorama.h"
#include "../../command_func.h"
#include "../../core/utf8.hpp"
#include "../../industry.h"
#include "../../industry_map.h"
#include "../../town.h"
#include "../../town_map.h"
#include "../../station_base.h"
#include "../../station_func.h"
#include "../../station_map.h"
#include "../../vehicle_gui.h"
#include "../../vehicle_cmd.h"
#include "../../vehicle_func.h"
#include "../../gui.h"
#include "../../news_gui.h"
#include "../../string_func.h"
#include "../../rail_construction.h"
#include "../../tilehighlight_func.h"
#include "../../train_cmd.h"
#include "../../tunnelbridge_map.h"
#include "../../track_func.h"
#include "../../rail.h"
#include "../../cargotype.h"
#include "../../depot_base.h"
#include "../../depot_func.h"
#include "../../engine_base.h"
#include "../../engine_func.h"
#include "../../rail_map.h"
#include "../../train_planner_build.h"
#include "../../order_cmd.h"
#include "../../timetable.h"
#include "../../timetable_cmd.h"
#include "../../misc_cmd.h"
#include "../../mixer.h"
#include "../../music/music_driver.hpp"
#include "../../fios.h"
#include "../../fileio_func.h"
#include "../../network/network.h"
#include "../../saveload/saveload_func.h"
#include "../../timer/timer_game_tick.h"
#include "../../widgets/intro_widget.h"
#include "../../settingentry_gui.h"
#include <charconv>
#include <filesystem>
#include "../../genworld.h"
#include "../../widgets/misc_widget.h"
#include "../../widgets/error_widget.h"
#include "../../blitter/factory.hpp"
#include "../../touch_draw.h"
#include "../../zoom_func.h"
#include "../../heightmap.h"
#include "../../highscore.h"
#include "../../help_gui.h"
#include "../../safeguards.h"

void ShowIndustryViewWindow(IndustryID industry);

namespace Diorama {
static bool enabled = true;
#ifdef __ANDROID__
static bool high_detail=false;
bool HighDetail() { return high_detail; }
#endif
static int font_percent = 90;
float LabelScale() { return enabled ? font_percent / 100.f : 1.f; }
static constexpr int paper = 0xfff9e9, ink = 0x17332e, teal = 0x00695b;
static constexpr WidgetID tools[] = {WID_RAT_AUTORAIL, WID_RAT_BUILD_STATION, WID_RAT_BUILD_SIGNALS,
	WID_RAT_BUILD_BRIDGE, WID_RAT_BUILD_TUNNEL, WID_RAT_BUILD_DEPOT, WID_RAT_DEMOLISH};
static constexpr const char *names[] = {"Track", "Station", "Signals", "Bridge", "Tunnel", "Depot", "Clear"};

static bool Available()
{
	return _game_mode == GameMode::Normal && !HasModalProgress() && _screen.width >= 640 && _screen.height >= 400 &&
		Company::IsValidID(_local_company) && FindWindowById(WindowClass::MainWindow, 0) != nullptr && IsMainView3D();
}

bool Replaces(const Window *w)
{
	if (!enabled) return false;
	#ifdef __ANDROID__
	if (w->window_class==WindowClass::TouchBar) return Available();
#endif
	bool chrome = w->window_class == WindowClass::MainToolbar || w->window_class == WindowClass::Statusbar ||
		((w->window_class == WindowClass::BuildToolbar || w->window_class == WindowClass::BuildStation ||
		w->window_class == WindowClass::BuildSignal || w->window_class == WindowClass::BuildDepot ||
		w->window_class == WindowClass::BuildBridge) && w->window_number == WindowNumber(TransportType::Rail));
	return (chrome || IsRailJoin(w)) && Available();
}

bool Toggle()
{
	ReleaseMovement();
	if (!Available()) return false;
	StopCamera();
	ResetInspector();
	enabled = !enabled;
	MarkWholeScreenDirty();
	return true;
}

#ifdef __ANDROID__
#include "../android_canvas.inc"
#else
static void ColourFor(CGContextRef c, int rgb)
{
	double r = (rgb >> 16) / 255., g = ((rgb >> 8) & 255) / 255., b = (rgb & 255) / 255.;
	CGContextSetRGBFillColor(c, r, g, b, 1);
	CGContextSetRGBStrokeColor(c, r, g, b, 1);
}

static void Card(CGContextRef c, double x, double y, double w, double h, int rgb, int radius = 12)
{
	ColourFor(c, rgb);
	auto path = CGPathCreateWithRoundedRect(CGRectMake(x, y, w, h), radius, radius, nullptr);
	CGContextAddPath(c, path);
	CGContextFillPath(c);
	CGPathRelease(path);
}

static void Text(CGContextRef c, double x, double y, const std::string &str, double size, double width, bool leading = false)
{
	size *= font_percent / 100.;
	auto s = CFStringCreateWithCString(nullptr, str.c_str(), kCFStringEncodingUTF8);
	if (!s) return;
	auto font = CTFontCreateUIFontForLanguage(kCTFontUIFontEmphasizedSystem, size, nullptr);
	const void *keys[] = {kCTFontAttributeName, kCTForegroundColorFromContextAttributeName};
	const void *values[] = {font, kCFBooleanTrue};
	auto attrs = CFDictionaryCreate(nullptr, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	auto a = CFAttributedStringCreate(nullptr, s, attrs);
	auto line = CTLineCreateWithAttributedString(a);
	double w = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
	double k = std::min(1., width / std::max(1., w));
	CGContextSaveGState(c);
	CGContextTranslateCTM(c, leading ? x : x - w * k / 2, y + size * k * 0.34);
	CGContextScaleCTM(c, k, -k);
	CGContextSetTextMatrix(c, CGAffineTransformIdentity);
	CGContextSetTextPosition(c, 0, 0);
	CTLineDraw(line, c);
	CGContextRestoreGState(c);
	CFRelease(line); CFRelease(a); CFRelease(attrs); CFRelease(font); CFRelease(s);
}

#endif

static void Icon(CGContextRef c, int index, int x)
{
	CGContextSaveGState(c);
	CGContextTranslateCTM(c, x, 25);
	CGContextSetLineWidth(c, 2);
	CGContextSetLineCap(c, kCGLineCapRound);
	CGContextSetLineJoin(c, kCGLineJoinRound);
	auto stroke = [&](std::initializer_list<CGPoint> points) {
		CGContextAddLines(c, points.begin(), points.size());
		CGContextStrokePath(c);
	};
	switch (index) {
		case 0:
			stroke({{-10,10},{-5,-10}}); stroke({{10,10},{5,-10}});
			for (int i = 0; i < 4; ++i) stroke({{-8.-i,-8.+5*i},{8.+i,-8.+5*i}});
			break;
		case 1:
			stroke({{-14,-4},{-7,-11},{7,-11},{14,-4},{-14,-4}});
			stroke({{-10,-4},{-10,9},{10,9},{10,-4}}); stroke({{-3,9},{-3,1},{3,1},{3,9}});
			break;
		case 2:
			CGContextStrokeEllipseInRect(c, CGRectMake(-5,-11,10,10));
			stroke({{0,-1},{0,10}}); stroke({{-5,10},{5,10}}); stroke({{0,3},{7,3}});
			break;
		case 3:
			stroke({{-15,6},{-9,-7},{9,-7},{15,6},{-15,6},{-15,10}});
			stroke({{-9,-7},{0,6},{9,-7}}); stroke({{15,6},{15,10}});
			break;
		case 4:
			for (double r : {7.,12.}) {
				CGContextMoveToPoint(c,-r,9); CGContextAddArc(c,0,1,r,3.141593,6.283185,0);
				CGContextAddLineToPoint(c,r,9); CGContextStrokePath(c);
			}
			break;
		case 5:
			stroke({{-11,9},{-11,-4},{0,-11},{11,-4},{11,9},{-11,9}});
			stroke({{-6,9},{-6,-1},{6,-1},{6,9}}); stroke({{-6,4},{6,4}});
			break;
		case 6:
			stroke({{-9,-4},{-6,-8},{6,-8},{10,-4},{10,8},{-9,8},{-9,-4}});
			stroke({{-13,-4},{14,-4}}); stroke({{-3,0},{-3,5}}); stroke({{4,0},{4,5}});
			break;
	}
	CGContextRestoreGState(c);
}

/* Rasterise each floating panel only when its data changes. Clip copies to the
 * portion cleared by the viewport so overlapping game windows remain intact. */
struct Panel {
	int x = 0, y = 0, w = 0, h = 0;
	double scale = 1;
	std::vector<uint32_t> pixels;
	void Render(int left, int top, int width, int height, double zoom, auto paint, bool invalidate=true)
	{
		int new_w = std::ceil(width * zoom), new_h = std::ceil(height * zoom);
		/* The backing store retains pixels outside the new panel, including its shadow. */
		if (invalidate && w > 0 && (x != left || y != top || w != new_w || h != new_h)) {
			AddDirtyBlock(x, y, x + w, y + h);
		}
		x = left; y = top; scale = zoom;
		w = new_w; h = new_h;
		pixels.assign(w * h, 0);
#ifdef __ANDROID__
		AndroidCanvas canvas;
		auto c=&canvas;
		CGContextScaleCTM(c,zoom,zoom);
#else
		auto space = CGColorSpaceCreateDeviceRGB();
		auto c = CGBitmapContextCreate(pixels.data(), w, h, 8, 4*w, space, kCGImageAlphaPremultipliedFirst | uint32_t(kCGBitmapByteOrder32Little));
		CGColorSpaceRelease(space);
		if (!c) return;
		CGContextTranslateCTM(c, 0, h);
		CGContextScaleCTM(c, zoom, -zoom);
		CGContextSetShadow(c, CGSizeMake(0,-2), 5);
#endif
		Card(c, 4, 4, width-8, height-9, paper, 15);
#ifndef __ANDROID__
		CGContextSetShadowWithColor(c, CGSizeZero, 0, nullptr);
#endif
		ColourFor(c, ink);
		paint(c);
#ifdef __ANDROID__
		canvas.Flush(pixels.data(),w,h,w);
#else
		CGContextRelease(c);
#endif
		if (invalidate) AddDirtyBlock(x, y, x+w, y+h);
	}
	bool Contains(int px, int py) const { return px >= x && px < x+w && py >= y && py < y+h; }
};

enum class Shot { Free, Follow, Trackside, Flyover, Tour };
static Shot stage = Shot::Follow;
static Vec3 trackside_focus;
static float trackside_yaw = 0;
static bool place_camera = false;

/** Keep filming the trailing cars as they enter a tunnel. */
static const Vehicle *VisibleCar(const Train *train)
{
	for (const Vehicle *car = train->GetMovingFront(); car; car = car->GetMovingNext()) {
		if (!car->vehstatus.Test(VehState::Hidden)) return car;
	}
	return nullptr;
}
static Shot shot = Shot::Free;
static VehicleID subject = VehicleID::Invalid();
static float flight_time = 0;
static float notice_time = 0;
static float toast_time = 0;
static float side = 1;

void StopCamera()
{
	shot = Shot::Free;
	subject = VehicleID::Invalid();
	side = 1;
	notice_time = 0;
}

static bool Eligible(const Train *train)
{
	return train && train->IsFrontEngine() && train->owner == _local_company && !train->IsInDepot() && !train->vehstatus.Test(VehState::Crashed);
}

/* Pick near the focal point first, then cycle by vehicle ID, including wraparound. */
static void SelectShot(Shot mode, bool next)
{
	if (mode == Shot::Free) {
		StopCamera();
		return;
	}
	notice_time = 0;
	if (mode != Shot::Flyover && (next || !Eligible(Train::GetIfValid(subject)))) {
		const Train *best = nullptr;
		float nearest = 0;
		for (const Train *train : Train::Iterate()) {
			if (!Eligible(train) || !VisibleCar(train)) continue;
			Vec3 d = GetVehiclePosition3D(train->GetMovingFront()) - _view3d.camera.target;
			if (next && subject != VehicleID::Invalid()) {
				if (best && std::pair{best->index <= subject, best->index} < std::pair{train->index <= subject, train->index}) continue;
			} else if (best && d.Dot(d) >= nearest) {
				continue;
			}
			best = train;
			nearest = d.Dot(d);
		}
		if (!best) {
			StopCamera();
			notice_time = 2;
			return;
		}
		subject = best->index;
	}
	if (!next && mode == shot && (mode == Shot::Follow || mode == Shot::Trackside)) side = -side;
	stage = mode == Shot::Tour ? Shot::Follow : mode;
	place_camera = true;
	auto *window = GetMainWindow();
	window->viewport->CancelFollow(*window);
	shot = mode;
	flight_time = 0;
}

static void MoveWithKeys(float seconds);

/* Follow the displayed locomotive position, including bridge height and
 * curve interpolation. Exponential easing keeps motion independent of FPS. */
bool MoveCamera(float seconds)
{
	MoveWithKeys(seconds);
	toast_time = std::max(0.f, toast_time-seconds);
	notice_time = std::max(0.f, notice_time-seconds);
	if (shot == Shot::Free) return false;
	if (!enabled || !Available()) {
		StopCamera();
		return false;
	}
	auto &c = _view3d.camera;
	float blend = 1-std::exp(-seconds*2.7f);
	c.ResetOrbit();
	float tilt = c.Tilt();
	float distance, pitch;
	flight_time += seconds;
	/* Keep the tour active across train changes. Each shot starts from the
	 * current lens, including when a player interrupts the sequence. */
	if (shot == Shot::Tour) {
		if (!Eligible(Train::GetIfValid(subject)) || (stage == Shot::Flyover && flight_time >= 4.5f)) {
			SelectShot(Shot::Tour, true);
			if (shot == Shot::Free) return false;
		} else if (stage == Shot::Follow && flight_time >= 7.f) {
			stage = Shot::Trackside;
			place_camera = true;
			flight_time = 0;
		} else if (stage == Shot::Trackside && flight_time >= 5.f) {
			stage = Shot::Flyover;
			flight_time = 0;
		}
	}
	const Train *train = Train::GetIfValid(subject);
	if (stage != Shot::Flyover && !Eligible(train)) {
		StopCamera();
		return false;
	}
	const Vehicle *front = stage == Shot::Flyover ? nullptr : VisibleCar(train);
	if (!front) {
		place_camera = true;
		c.yaw = std::remainder(c.yaw+seconds*0.135f*std::min(1.f,flight_time),6.2831853f);
		distance = 13.f+3.5f*std::sin(flight_time*0.23f);
		pitch = 0.59f+0.14f*std::sin(flight_time*0.23f);
	} else {
		Vec3 focus = GetVehiclePosition3D(front)+Vec3{0,0,0.19f};
		float heading = (to_underlying(Direction::SW)-to_underlying(front->direction))*0.7853982f;
		/* The displayed coach chord gives a continuous heading on curves. */
		if (const Vehicle *coach = front->GetMovingNext(); coach && !coach->vehstatus.Test(VehState::Hidden)) {
			Vec3 chord = GetVehiclePosition3D(front)-GetVehiclePosition3D(coach);
			float span = std::hypot(chord.x,chord.y);
			if (span > 0.04f && span < 1.f) heading = std::atan2(chord.y,chord.x);
		}
		Vec3 forward{std::cos(heading),std::sin(heading),0};
		float yaw;
		if (stage == Shot::Trackside) {
			/* Let the train run past the lens. Once clear, move to a new
			 * vantage along its actual route, including after a reversal. */
			Vec3 drift = focus-trackside_focus;
			if (place_camera || drift.Dot(drift) > 2.5f*2.5f) {
				trackside_focus = focus+forward*1.12f;
				trackside_yaw = heading+side*1.22f;
				place_camera = false;
			}
			focus = trackside_focus;
			yaw = trackside_yaw;
			distance = 5.2f;
			pitch = 0.36f;
		} else {
			focus = focus-forward*(front->GetMovingNext() ? 0.42f : 0.f);
			yaw = heading+side*2.12f;
			distance = 4.7f;
			pitch = 0.56f;
		}
		Vec3 delta = focus-c.target;
		float rate = stage == Shot::Trackside || delta.Dot(delta) > 4 ? 3.f : 9.f;
		c.target = c.target+delta*(1-std::exp(-seconds*rate));
		c.yaw += std::remainder(yaw-c.yaw,6.2831853f)*(1-std::exp(-seconds*1.65f));
		/* Pull back during transfers between distant trains. */
		distance = std::max(distance,std::min(Camera3D::MAX_DISTANCE,std::sqrt(delta.Dot(delta))*0.65f));
	}
	c.distance += (distance-c.distance)*blend;
	c.tilt_offset = 0;
	float normal = c.Tilt();
	c.tilt_offset = tilt+(pitch-tilt)*blend-normal;
	/* Clear hills between the lens and subject, even on a steep embankment. */
	Vec3 ray = c.Eye()-c.target;
	for (int i = 1; i <= 8; ++i) {
		Vec3 sample = c.target+ray*(i/8.f);
		float ground = GetSlopePixelZOutsideMap(int(sample.x*TILE_SIZE),int(sample.y*TILE_SIZE))/float(TILE_SIZE);
		float needed = (ground+0.12f-sample.z)*8.f/i;
		if (needed > 0) c.tilt_offset = std::max(c.tilt_offset, std::asin(std::min(0.9f,(ray.z+needed)/c.distance))-normal);
	}
	return true;
}

static Panel clock_panel, funds, dock, station, cameras;
static constexpr int camera_width = 322;
static constexpr int camera_edges[] = {7, 49, 103, 172, 229, 271, 315};
static constexpr int dock_width = 512;

enum class Desk { Closed, Fleet, Stations, Economy, Towns, Industry, Depot, Route, Atlas, Menu, Keymap, Display, Scene, Saves, Stock, Settings, Option, Times, Rules, Name, Folder, Details, Accounts, Leave, FileInfo, Rename, Article, Links, NewGame, Scores };
static void ReadArticle(const NewsItem &news);
static bool PanelKey(uint code, char32_t key);
static void Details(Item type,uint32_t id);
static void OpenDesk(Desk target);
static void OpenDepot(TileIndex tile);
static void EditRoute(VehicleID id);
static void ResetDesk();
#include "diorama_inspector.inc"
#include "diorama_construction.inc"
static constexpr std::array<uint8_t,10> defaults = {'W','S','A','D','Q','E','R','F',WKC_SPACE,0};
static constexpr const char *action_names[] = {"Forward","Backward","Move left","Move right","Rotate left","Rotate right","Tilt up","Tilt down","Pause / play","Move faster"};
static auto bindings = defaults;
static constexpr int boost = 9;
static int capture = -1;
static void SavePreferences();
static void ChangeFont(int value)
{
	font_percent = Clamp(value,75,125);
#ifdef __ANDROID__
	SavePreferences();
#else
	auto number = CFNumberCreate(nullptr,kCFNumberIntType,&font_percent);
	CFPreferencesSetAppValue(CFSTR("DioramaTextPercent"),number,kCFPreferencesCurrentApplication);
	CFRelease(number);
	CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
#endif
	panel_key.clear();
	inbox_key.clear();
	construction_key.clear();
	MarkWholeScreenDirty();
}

static bool movement_enabled = true, boosting = false;

static std::string KeyName(uint key)
{
	switch (key) {
		case 0: return "Shift";
		case WKC_SPACE: return "Space";
		case WKC_LEFT: return "←";
		case WKC_UP: return "↑";
		case WKC_RIGHT: return "→";
		case WKC_DOWN: return "↓";
		default:
			if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::string(1, char(key));
			return {};
	}
}

/* Store only user choices, never transient camera or game state. */
static void SavePreferences()
{
	std::array<uint8_t,21> values{};
	std::copy(bindings.begin(), bindings.end(), values.begin());
	values[10] = _view3d.camera.vertical_fov;
	values[11] = movement_enabled;
	values[12] = _view3d.depth_of_field;
	values[13] = _view3d.scenery.weather != Scenery3D::Weather::Clear;
	values[14] = _view3d.scenery.time == Scenery3D::Time::Day;
	values[15] = _view3d.highlight;
	// Keep the first 16 bytes and Android font/detail offsets compatible with v1.
	values[18] = static_cast<uint8_t>(_view3d.scenery.season);
	values[19] = static_cast<uint8_t>(_view3d.scenery.time);
	values[20] = static_cast<uint8_t>(_view3d.scenery.weather);
#ifdef __ANDROID__
	values[16] = font_percent;
	values[17] = high_detail;
	std::ofstream out(_personal_dir+"diorama-v1.dat",std::ios::binary);
	out.write(reinterpret_cast<const char *>(values.data()),values.size());
#else
	auto data = CFDataCreate(nullptr, values.data(), values.size());
	CFPreferencesSetAppValue(CFSTR("DioramaControlsV1"), data, kCFPreferencesCurrentApplication);
	CFRelease(data);
	CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
#endif
}

void LoadPreferences()
{
#ifdef __ANDROID__
	char model[PROP_VALUE_MAX]{};
	__system_property_get("ro.product.model",model);
	high_detail=std::string_view(model).starts_with("SM-F956") || SDL_GetSystemRAM()>=9500;
	std::ifstream in(_personal_dir+"diorama-v1.dat",std::ios::binary);
	uint8_t v[21]{};
	in.read(reinterpret_cast<char *>(v),sizeof(v));
	auto length = in.gcount();
	if (length >= 18) {
		if (v[16]>=75 && v[16]<=125) font_percent=v[16];
		high_detail=v[17]!=0;
#else
	Boolean valid_size = false;
	auto saved_size = CFPreferencesGetAppIntegerValue(CFSTR("DioramaTextPercent"), kCFPreferencesCurrentApplication, &valid_size);
	if (valid_size && saved_size >= 75 && saved_size <= 125) font_percent = int(saved_size);
	auto data = CFPreferencesCopyAppValue(CFSTR("DioramaControlsV1"), kCFPreferencesCurrentApplication);
	if (!data) return;
	auto length = CFGetTypeID(data) == CFDataGetTypeID() ? CFDataGetLength(static_cast<CFDataRef>(data)) : 0;
	if (length >= 16) {
		auto v = CFDataGetBytePtr(static_cast<CFDataRef>(data));
#endif
		bool valid = true;
		for (size_t i = 0; i < bindings.size(); ++i) {
			if ((!v[i] && i != boost) || KeyName(v[i]).empty() || std::find(v,v+i,v[i]) != v+i) valid = false;
		}
		if (valid) std::copy_n(v,bindings.size(),bindings.begin());
		_view3d.camera.vertical_fov = v[10] >= 20 && v[10] <= 75 ? v[10] : 0;
		movement_enabled = v[11];
		_view3d.depth_of_field = v[12];
		auto &scene = _view3d.scenery;
		scene.weather = v[13] ? Scenery3D::Weather::Automatic : Scenery3D::Weather::Clear;
		scene.time = v[14] ? Scenery3D::Time::Day : Scenery3D::Time::Automatic;
		scene.season = Scenery3D::Season::Automatic;
		if (length >= 21) {
			if (v[18] <= static_cast<uint8_t>(Scenery3D::Season::Winter)) scene.season = static_cast<Scenery3D::Season>(v[18]);
			if (v[19] <= static_cast<uint8_t>(Scenery3D::Time::Night)) scene.time = static_cast<Scenery3D::Time>(v[19]);
			if (v[20] <= static_cast<uint8_t>(Scenery3D::Weather::Snow)) scene.weather = static_cast<Scenery3D::Weather>(v[20]);
		}
		_view3d.highlight = v[15];
	}
#ifndef __ANDROID__
	CFRelease(data);
#endif
}
static DirectionKeys movement, rotation;
#include "diorama_workspace.inc"

static bool MapHasKeyboardFocus()
{
	return enabled && Available() && desk == Desk::Closed &&
			!searching && !EditBoxInGlobalFocus() && !FindWindowByClass(WindowClass::ConfirmPopupQuery);
}

void ReleaseMovement()
{
	movement = {};
	rotation = {};
	boosting = false;
}

bool CameraKey(uint key, bool down, bool repeat)
{
	if (down && capture >= 0 && desk == Desk::Keymap && enabled && Available() &&
			!EditBoxInGlobalFocus() && !FindWindowByClass(WindowClass::ConfirmPopupQuery)) {
		if (repeat) return true;
		feedback.clear();
		if (key != WKC_ESC) {
			if (key == WKC_SHIFT && capture == boost) {
				key = 0;
			} else if (!key || KeyName(key).empty()) {
				feedback = "Use a letter, number, arrow or Space. Esc cancels.";
				Refresh();
				return true;
			}
			auto other = std::ranges::find(bindings,key);
			if (other != bindings.end() && other != bindings.begin()+capture) {
				if (bindings[capture] == 0) {
					feedback = "That key is in use. Choose another key or press Esc.";
					Refresh();
					return true;
				}
				feedback = fmt::format("Swapped with {}",action_names[other-bindings.begin()]);
				*other = bindings[capture];
			}
			bindings[capture] = key;
			SavePreferences();
		}
		capture = -1;
		Refresh();
		return true;
	}
	if (!key || key == WKC_SHIFT) return false;
	auto found = std::ranges::find(bindings,key);
	if (found == bindings.end()) return false;
	int index = found - bindings.begin();
	if (down && (!MapHasKeyboardFocus() || (index < 4 && !movement_enabled))) return false;
	if (index == 8) {
		if (down && !repeat) ClickToolbarButton(WID_TN_PAUSE);
	} else if (index == boost) {
		boosting = down;
	} else {
		static constexpr DirectionKey directions[] = {DirectionKey::Up,DirectionKey::Down,DirectionKey::Left,DirectionKey::Right,
			DirectionKey::Left,DirectionKey::Right,DirectionKey::Up,DirectionKey::Down};
		(index < 4 ? movement : rotation).Set(directions[index], down);
	}
	return true;
}

static void MoveWithKeys(float seconds)
{
	if (!movement.Any() && !rotation.Any()) return;
	if (!MapHasKeyboardFocus()) {
		ReleaseMovement();
		return;
	}
	int yaw = rotation.Test(DirectionKey::Right) - rotation.Test(DirectionKey::Left);
	int pitch = rotation.Test(DirectionKey::Down) - rotation.Test(DirectionKey::Up);
	if (yaw || pitch) View3DOrbit(yaw * 1.6f * seconds, pitch * 0.85f * seconds);
	int x = movement.Test(DirectionKey::Right) - movement.Test(DirectionKey::Left);
	int y = movement.Test(DirectionKey::Up) - movement.Test(DirectionKey::Down);
	if ((!x && !y) || seconds <= 0) return;
	auto &c = _view3d.camera;
	float step = c.distance * seconds * ((bindings[boost] ? boosting : _shift_pressed) ? 1.5f : 0.6f) / std::sqrt(float(x*x + y*y));
	float s = std::sin(c.yaw), co = std::cos(c.yaw);
	c.target.x += (-s*x - co*y) * step;
	c.target.y += (co*x - s*y) * step;
	View3DPan(0, 0, 0, 0);
}

#include "diorama_style.inc"
#ifdef __ANDROID__
bool TextEntry() { return typing || searching; }
#endif

void Update()
{
	static std::string previous;
	if (!enabled || !Available()) { previous.clear(); return; }
	Window *rail = FindWindowById(WindowClass::BuildToolbar, TransportType::Rail);
	int selected = -1;
	for (int i = 0; rail && i < 7; ++i) if (rail->IsWidgetLowered(tools[i])) selected = i;
	auto date = GetString(STR_JUST_DATE_LONG, TimerGameCalendar::date);
	auto money = GetString(STR_JUST_CURRENCY_LONG, Company::Get(_local_company)->money);
	bool paused = _pause_mode.Any(), fast = _game_speed != 100;
	int w = _screen.width, h = _screen.height;
	Window *picker = FindWindowById(WindowClass::BuildStation, TransportType::Rail);
	const auto &gui = _settings_client.gui;
	bool along_x = picker && picker->IsWidgetLowered(WID_BRAS_PLATFORM_DIR_X);
	bool remove = rail && rail->IsWidgetLowered(WID_RAT_REMOVE);
	auto state = fmt::format("{} {} {} {} {} {} {} {} {} {} {} {} {} {}", w, h, selected, date, money, paused, fast,
		picker != nullptr, along_x, gui.station_numtracks, gui.station_platlength, gui.station_dragdrop, gui.station_show_coverage, remove);
	state += fmt::format(" {} {} {}", to_underlying(shot), subject.base(), notice_time > 0);
#ifdef __ANDROID__
	double s = h>w ? std::min({3.5,w/540.,h/740.}) : std::min({3.5,w/820.,h/560.});
#else
	double s = std::min({2., w / 820., h / 560.});
#endif
	UpdateInspector(w,h,s);
	UpdateConstruction(w,h,s,rail,selected,remove);
	UpdateDesk(w,h,s);
	state += fmt::format(" {} {}",mode,font_percent);
#ifdef __ANDROID__
	const bool confirm=_touch.ui && IsPlaceSizingHeld();
	auto estimate=_touch.price ? GetString(STR_JUST_CURRENCY_SHORT,*_touch.price) : GetString(STR_DOCK_NO_PRICE);
	if (confirm) state+=" confirm "+estimate;
#endif
	if (previous == state) return;
	previous = state;
	int m = int(10*s);
	if (picker && !remove && mode == 1) {
		UpdateRailStationSelection(picker);
		station.Render((w-int(dock_width*s))/2, h-m-int(126*s), dock_width, 54, s, [&](auto c) {
			auto button = [&](int x, int width, std::string label, bool active = false) {
				Card(c, x, 10, width, 29, active ? teal : 0xe7ecdf, 8);
				ColourFor(c, active ? paper : ink);
				Text(c, x+width/2, 24, label, 13, width-6);
			};
			button(11, 72, along_x ? "Rotate  ↗" : "Rotate  ↘");
			button(90, 26, "−"); Text(c, 159, 24, fmt::format("{} platform{}", gui.station_numtracks,gui.station_numtracks==1?"":"s"), 13, 82); button(202, 26, "+");
			button(237, 26, "−"); Text(c, 293, 24, fmt::format("{} tile{}", gui.station_platlength,gui.station_platlength==1?"":"s"), 13, 56); button(323, 26, "+");
			button(357, 53, gui.station_dragdrop ? "Drag" : "Fixed", gui.station_dragdrop);
			button(416, 85, "Coverage", gui.station_show_coverage);
		});
	} else if (station.w) {
		AddDirtyBlock(station.x, station.y, station.x+station.w, station.y+station.h);
		station = {};
	}
	clock_panel.Render(m, m, 252, 50, s, [&](auto c) {
		Text(c, 81, 24, date, 15, 138);
		Card(c, 155, 9, 43, 31, teal, 10);
		ColourFor(c, paper);
		Text(c, 176, 24, paused ? "▶" : "Ⅱ", 17, 26);
		if (fast) Card(c, 201, 9, 42, 31, teal, 10); else ColourFor(c, paper);
		ColourFor(c, fast ? paper : ink);
		Text(c, 222, 24, "▶▶", 13, 35);
	});
	double camera_scale = std::min(s,(w-536*s)/camera_width);
	int camera_top=m;
#ifdef __ANDROID__
	if (h>w) {
		camera_scale=s;
		camera_top=int(63*s);
	}
#endif
	cameras.Render((w-int(camera_width*camera_scale))/2, camera_top, camera_width, 50, camera_scale, [&](auto c) {
		const char *labels[] = {"Free", "Follow", "Trackside", "Flyover", "Tour", "Next"};
		const auto &edges = camera_edges;
		for (int i = 0; i < 6; ++i) {
			int width = edges[i+1]-edges[i];
			bool active = i == to_underlying(shot);
			if (active) Card(c, edges[i], 9, width, 31, teal, 9);
			ColourFor(c, active ? paper : ink);
			Text(c, edges[i]+width/2, 24, labels[i], 12, width-3);
		}
		if (notice_time > 0) {
			Card(c, 51, 9, 124, 31, 0xe7ecdf, 9);
			ColourFor(c, ink);
			Text(c, 113, 24, "No train available", 12, 118);
		}
	});
	funds.Render(w-m-int(242*s), m, 242, 50, s, [&](auto c) {
		Text(c, 76, 24, money, 16, 126);
		Card(c, 145, 9, 87, 31, 0xe7ecdf, 10);
		ColourFor(c, ink); Text(c, 188, 24, "Classic", 14, 78);
	});
	dock.Render((w-int(dock_width*s))/2, h-m-int(72*s), dock_width, 72, s, [&](auto c) {
		Card(c,4,4,dock_width-8,63,ink,15);
#ifdef __ANDROID__
		if (confirm) {
			Card(c,12,12,138,46,0xf5e4d7,10);
			ColourFor(c,0x973e24);
			Text(c,81,35,"Cancel",16,126);
			Card(c,362,12,138,46,teal,10);
			ColourFor(c,paper);
			Text(c,256,35,estimate,17,200);
			Text(c,431,35,"Build",16,126);
			return;
		}
#endif
		for (int i = 0; i < 7; ++i) {
			int x = 46 + i*70;
			if (i == 6) Card(c,x-36,15,1,41,0x52726a,0);
			if (selected == i) Card(c,x-32,9,64,53,(i==6 || remove)?0xb54b32:paper,10);
			ColourFor(c,selected==i ? ((i==6 || remove)?paper:ink) : (i==6?0xffab8c:paper));
			Icon(c, i, x);
			Text(c, x, 49, selected == i && remove ? "Remove" : names[i], 12, 60);
		}
	});
}

void Draw(int left, int top, int right, int bottom)
{
	if (!enabled || !Available()) return;
	for (auto p : {&clock_panel, &funds, &dock, &station, &cameras, &inbox, &inspector, &construction, &navigation, &workspace}) {
#ifdef __ANDROID__
		if (p==&navigation && desk!=Desk::Closed && _screen.height>_screen.width) continue;
#endif
		int x = std::max(left, p->x), end = std::min(right, p->x + p->w);
		if (end <= x) continue;
		for (int y = std::max(top, p->y); y < std::min(bottom, p->y + p->h); ++y) {
			auto dst = static_cast<uint32_t *>(_cur_dpi->dst_ptr) + (y-_cur_dpi->top)*_cur_dpi->pitch + x-_cur_dpi->left;
			std::copy_n(p->pixels.data() + (y-p->y)*p->w + x-p->x, end-x, dst);
		}
	}
}

bool Click(int x, int y)
{
	if (!enabled || !Available()) return false;
#ifdef __ANDROID__
	if (_touch.ui && IsPlaceSizingHeld() && dock.Contains(x,y)) {
		double u=(x-dock.x)/dock.scale;
		if (u>=12 && u<150) VpCancelPlaceSizing();
		if (u>=362 && u<500) VpConfirmPlaceSizing();
		return true;
	}
#endif
	if (DeskClick(x,y)) return true;
	if (ConstructionClick(x,y)) return true;
	if (InspectorClick(x,y)) return true;
	if (clock_panel.Contains(x,y)) {
		double pos = (x-clock_panel.x)/clock_panel.scale;
		if (pos >= 150) ClickToolbarButton(pos < 200 ? WID_TN_PAUSE : WID_TN_FAST_FORWARD);
	} else if (cameras.Contains(x,y)) {
		int u = (x-cameras.x)/cameras.scale;
		if (u < camera_edges[1]) SelectShot(Shot::Free, false);
		else if (u < camera_edges[2]) SelectShot(Shot::Follow, false);
		else if (u < camera_edges[3]) SelectShot(Shot::Trackside, false);
		else if (u < camera_edges[4]) SelectShot(Shot::Flyover, false);
		else if (u < camera_edges[5]) SelectShot(Shot::Tour, false);
		else SelectShot(shot == Shot::Tour || shot == Shot::Trackside ? shot : Shot::Follow, true);
	} else if (funds.Contains(x,y)) {
		if ((x-funds.x)/funds.scale >= 142) return Toggle();
		OpenDesk(Desk::Economy);
	} else if (station.Contains(x,y)) {
		Window *picker = FindWindowById(WindowClass::BuildStation, TransportType::Rail);
		if (!picker) return true;
		const auto &gui = _settings_client.gui;
		int u = (x-station.x)/station.scale;
		int v = (y-station.y)/station.scale;
		if (v<10 || v>=39) return true;
		WidgetID id;
		if (u >= 11 && u < 83) {
			id = picker->IsWidgetLowered(WID_BRAS_PLATFORM_DIR_X) ? WID_BRAS_PLATFORM_DIR_Y : WID_BRAS_PLATFORM_DIR_X;
		} else if ((u>=90 && u<116) || (u>=202 && u<228)) {
			int n = std::clamp(int(gui.station_numtracks) + (u < 118 ? -1 : u >= 200 ? 1 : 0), 1, 7);
			id = WID_BRAS_PLATFORM_NUM_BEGIN + n;
		} else if ((u>=237 && u<263) || (u>=323 && u<349)) {
			int n = std::clamp(int(gui.station_platlength) + (u < 265 ? -1 : u >= 321 ? 1 : 0), 1, 7);
			id = WID_BRAS_PLATFORM_LEN_BEGIN + n;
		} else if (u>=357 && u<410) {
			id = WID_BRAS_PLATFORM_DRAG_N_DROP;
		} else {
			if (u<416 || u>=501) return true;
			id = gui.station_show_coverage ? WID_BRAS_HIGHLIGHT_OFF : WID_BRAS_HIGHLIGHT_ON;
		}
		if (!picker->IsWidgetDisabled(id)) picker->OnClick({}, id, 1);
	} else if (dock.Contains(x,y)) {
		item = Item::None;
		CloseWindowById(WindowClass::BuildBridge,TransportType::Rail);
		if (IsRailJoin(FindWindowById(WindowClass::JoinStation,0))) CloseWindowById(WindowClass::JoinStation,0);
		StopCamera();
		int u = int((x-dock.x)/dock.scale)-11;
		if (u < 0 || u >= 490) return true;
		int i = u/70;
		if (i >= 0 && i < 7) {
			Window *w = ShowBuildRailToolbar(_last_built_railtype);
			if (w && !w->IsWidgetDisabled(tools[i])) w->OnClick({}, tools[i], 1);
		}
	} else return false;
	return true;
}
}
