/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_func.h Playing the game directly with the fingers: interface adjustments and state. */

#ifndef TOUCH_FUNC_H
#define TOUCH_FUNC_H

#include "economy_type.h"
#include "touch_gesture.h"
#include "window_type.h"

struct Window;

/** State of playing with touch. */
struct TouchState {
	bool ui = false;       ///< Whether the interface is adjusted to fingers: larger buttons, a bar with modifiers, ...
	bool active = false;   ///< Whether the last input came from a finger; there is no cursor to show or hover with then.
	bool dark = false;     ///< Whether the window being drawn gets the dark look, instead of its own colours.
	bool ctrl = false;     ///< Whether the on-screen Ctrl button is switched on.
	bool estimate = false; ///< Whether the on-screen button to estimate costs (Shift) is switched on.
	std::optional<Money> price{}; ///< What it costs to build what was drawn, if known.
	float density = 1;     ///< Pixels per dp (1/160 inch) of the screen.
};

extern TouchState _touch;

/**
 * Size for something that is to be touched.
 * @param dp The size in dp (1/160 inch); 48 is comfortable, below 30 gets difficult.
 * @return The size in pixels, or 0 when the interface is not adjusted to fingers, so it can be used as a minimum.
 */
inline uint TouchDp(uint dp)
{
	return _touch.ui ? static_cast<uint>(dp * _touch.density) : 0;
}

bool UsePhoneInterface();

static constexpr uint TOUCH_ROW_DP = 28; ///< Minimum height in dp of a row in a list one can select from.

bool HideMouseCursor();
void SetTouchInterface(bool enable);

/** Applies touch gestures to the game. */
class GameTouchHost : public TouchHost {
public:
	TouchTarget Classify(float x, float y) override;
	void Tap(float x, float y) override;
	void Hover(float x, float y) override;
	void BeginAim() override;
	void Press(float x, float y) override;
	void Drag(float x, float y) override;
	void Release() override;
	void CancelPress() override;
	void GrabWindow(float x, float y) override;
	void LongPress(float x, float y) override;
	void EndLongPress() override;
	void StartAiming(float x, float y) override;
	void BeginPan(float x, float y) override;
	void Pan(float dx, float dy) override;
	void TwoFingerPan(float dx, float dy) override;
	void BeginListScroll(float x, float y) override;
	void ListScroll(float dy) override;
	void Zoom(bool in, float x, float y) override;
	bool Twist(float scale, float angle, float x, float y) override;

private:
	float pan_rest_x = 0, pan_rest_y = 0; ///< Sub-pixel remainder of scrolling the map.
	bool pan_3d = false; ///< Whether it is the map in 3D that is moved.
	float pan_x = 0, pan_y = 0; ///< Where the finger is that moves the map in 3D.
	bool panel_scroll=false, panel_drag=false;
	double panel_grab=0;
	float panel_x=0, panel_y=0;
	Window *list_window = nullptr; ///< Window with the list being scrolled; may have been closed.
	WidgetID list_scrollbar = INVALID_WIDGET; ///< Scrollbar of the list being scrolled.
	float list_unit = 1; ///< Pixels per unit of the scrollbar.
	float list_rest = 0; ///< Remainder of scrolling the list.

	void MoveCursor(float x, float y);
	void FinishPress();
};

#endif /* TOUCH_FUNC_H */
