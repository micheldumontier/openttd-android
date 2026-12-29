/** @file rail_construction.h Read-only construction previews and compact picker actions. */
#pragma once
#include "tile_type.h"
#include "window_type.h"

struct Window;
struct RailPreview {
	WidgetID tool = -1;
	TileIndex start = INVALID_TILE, end = INVALID_TILE;
	int direction = 0;
	bool semaphore = false;
	bool blocked = false;
	bool joining = false;
	std::string price, reason;
};

struct RailChoice {
	uint id;
	std::string title, speed, price;
};

RailPreview EstimateRailPlacement(WidgetID tool);
std::string CurrentRailName();
void CycleRailType(Window *rail, bool forward);
std::vector<RailChoice> RailBridgeChoices(Window *w, RailPreview &preview);
void AcceptRailBridge(Window *w, uint id);
bool IsRailJoin(const Window *w);
std::vector<RailChoice> RailJoinChoices(Window *w, RailPreview &preview);
void AcceptRailJoin(Window *w, uint id);

namespace Diorama {
#if (defined(WITH_COCOA) || defined(__ANDROID__)) && defined(WITH_OPENGL)
const RailPreview &ConstructionPreview();
#else
inline const RailPreview &ConstructionPreview() { static const RailPreview none; return none; }
#endif
}
