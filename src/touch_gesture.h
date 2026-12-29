/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_gesture.h Recognition of direct touch gestures, independent of the rest of the game. */

#ifndef TOUCH_GESTURE_H
#define TOUCH_GESTURE_H

/** What is under a finger that was just put down; this decides what moving that finger does. */
enum class TouchTarget : uint8_t {
	None,      ///< Nothing that reacts to touch.
	Map,       ///< A map without a selected tool: dragging scrolls it.
	DrawTool,  ///< A map with a tool that works along a line or on an area: dragging draws.
	PointTool, ///< A map with a tool that places one thing: sliding aims, lifting the finger places.
	List,      ///< Something with a scrollbar: dragging scrolls it.
	Grab,      ///< Something that follows the finger right away, like a scrollbar or a slider.
	Window,    ///< Any other part of a window: dragging moves the window.
};

/** The actions the gestures result in. All positions are in screen pixels. */
class TouchHost {
public:
	virtual ~TouchHost() = default;

	/** Determine what is at the given position. */
	virtual TouchTarget Classify(float x, float y) = 0;
	/** A complete click. */
	virtual void Tap(float x, float y) = 0;
	/** Show what the selected tool would do here, without doing it. */
	virtual void Hover(float x, float y) = 0;
	/** Press the (virtual) left button. */
	virtual void Press(float x, float y) = 0;
	/** Move with the left button pressed. */
	virtual void Drag(float x, float y) = 0;
	/** Release the left button, completing the action. */
	virtual void Release() = 0;
	/** Release the left button, undoing the action. */
	virtual void CancelPress() = 0;
	/** Start moving the window at this position; continues with Drag() and Release(). */
	virtual void GrabWindow(float x, float y) = 0;
	/** The finger was held still: explain what is here. */
	virtual void LongPress(float x, float y) = 0;
	/** The finger of a long press was lifted. */
	virtual void EndLongPress() = 0;
	/** The finger was held still with a tool selected; it now only aims. */
	virtual void StartAiming(float x, float y) = 0;
	/** The finger starts to move the highlight of a tool. */
	virtual void BeginAim() {}
	/** Start scrolling the map at this position. */
	virtual void BeginPan(float x, float y) = 0;
	/** Scroll the map; it follows the finger(s). */
	virtual void Pan(float dx, float dy) = 0;
	virtual void TwoFingerPan(float dx, float dy) { this->Pan(dx,dy); }
	/** Start scrolling the list at this position. */
	virtual void BeginListScroll(float x, float y) = 0;
	/** Scroll the list; it follows the finger. */
	virtual void ListScroll(float dy) = 0;
	/** Zoom the map one step around the given position. */
	virtual void Zoom(bool in, float x, float y) = 0;
	/**
	 * Zoom and turn the map continuously around the given position.
	 * @param scale How much further apart the fingers are than before.
	 * @param angle How far the fingers turned clockwise, in radians.
	 * @return False when this map can only be zoomed in steps.
	 */
	virtual bool Twist([[maybe_unused]] float scale, [[maybe_unused]] float angle, [[maybe_unused]] float x, [[maybe_unused]] float y) { return false; }
};

/**
 * Turns finger movements into actions on whatever the finger touches:
 * - tap to click;
 * - drag the map, lists and windows, with the first two continuing for a moment after a flick;
 * - with a tool selected, drag to build; put down a second finger to cancel;
 * - hold to get an explanation, or hold and then drag to drag an item out of a list;
 * - two fingers always scroll and zoom the map.
 */
class TouchGestures {
public:
	static constexpr float SLOP = 9.0f; ///< Furthest a finger may move (in dp) while still being considered not to move.
	static constexpr uint32_t LONG_PRESS = 420; ///< How long (in ms) to hold a finger still for a long press.
	static constexpr uint32_t DOUBLE_TAP = 350; ///< Longest time (in ms) between the taps of a double tap.
	static constexpr float DOUBLE_TAP_DISTANCE = 24.0f; ///< Furthest distance (in dp) between the taps of a double tap.
	static constexpr float ZOOM_STEP = 1.45f; ///< Change in finger distance for one zoom step.
	static constexpr float MIN_TURN = 0.16f; ///< How far (in radians) two fingers have to turn before the map turns too.
	static constexpr float MIN_FLING = 0.25f; ///< Slowest speed (in dp per ms) for the map to continue scrolling.

	explicit TouchGestures(TouchHost &host) : host(host) {}

	void SetDensity(float density) { this->density = density; }
	void Down(int64_t id, float x, float y, uint32_t now);
	void Move(int64_t id, float x, float y, uint32_t now);
	void Up(int64_t id, uint32_t now);
	void Tick(uint32_t now);
	void Cancel();

	/** Whether any finger is on the screen. */
	bool IsActive() const { return !this->fingers.empty(); }

private:
	/** A finger on the screen. */
	struct Finger {
		int64_t id;
		float x, y;
	};

	/** What the finger(s) are currently doing. */
	enum class State : uint8_t {
		Idle,       ///< No finger down.
		Pending,    ///< One finger down that has not moved yet.
		Holding,    ///< Long press.
		Aiming,     ///< Moving the highlight of a tool.
		Pressing,   ///< Dragging with the left button pressed.
		Panning,    ///< Scrolling the map with one finger.
		Scrolling,  ///< Scrolling a list.
		TwoFingers, ///< Scrolling and zooming the map.
		Ignoring,   ///< Waiting for all fingers to be lifted.
	};

	TouchHost &host;
	float density = 1; ///< Pixels per dp.
	std::vector<Finger> fingers;
	State state = State::Idle;
	TouchTarget target = TouchTarget::None;
	float start_x = 0, start_y = 0; ///< Where the finger was put down.
	uint32_t start_time = 0; ///< When the finger was put down.

	float centre_x = 0, centre_y = 0; ///< Previous centre of two fingers.
	float zoom_reference = 0; ///< Distance between the fingers at the last zoom step.
	float last_distance = 0; ///< Previous distance between the fingers.
	float last_angle = 0; ///< Previous direction from one finger to the other.
	float turned = 0; ///< How far the fingers turned.
	bool turning = false; ///< Whether the map turns with the fingers.

	bool last_tap_valid = false;
	uint32_t last_tap_time = 0;
	float last_tap_x = 0, last_tap_y = 0;

	float speed_x = 0, speed_y = 0; ///< Speed of the finger, or of the scrolling after it was lifted, in pixels per ms.
	uint32_t speed_time = 0; ///< When the speed was last updated.
	bool flinging = false; ///< Whether scrolling continues without a finger.
	bool fling_list = false; ///< Whether that is a list instead of the map.

	void Abort();
	void TrackSpeed(float dx, float dy, uint32_t now);
	void StartFling(bool list, uint32_t now);
	void StartTwoFingers();
};

#endif /* TOUCH_GESTURE_H */
