/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_gesture.cpp Recognition of direct touch gestures, independent of the rest of the game. */

#include "stdafx.h"
#include "touch_gesture.h"

#include "safeguards.h"

/** Undo or finish what is going on, because another gesture starts. */
void TouchGestures::Abort()
{
	switch (this->state) {
		case State::Pressing:
			if (this->target == TouchTarget::DrawTool) {
				this->host.CancelPress();
			} else {
				this->host.Release();
			}
			break;

		case State::Holding:
			this->host.EndLongPress();
			break;

		default:
			break;
	}
	this->state = State::Ignoring;
}

/** Forget all fingers, e.g. because the app was sent to the background. */
void TouchGestures::Cancel()
{
	this->Abort();
	this->fingers.clear();
	this->state = State::Idle;
	this->flinging = false;
	this->last_tap_valid = false;
}

void TouchGestures::TrackSpeed(float dx, float dy, uint32_t now)
{
	float dt = static_cast<float>(std::max<uint32_t>(1, now - this->speed_time));
	/* Average over roughly the last 50 ms, as single events are noisy. */
	float weight = std::min(1.0f, dt / 50.0f);
	this->speed_x += (dx / dt - this->speed_x) * weight;
	this->speed_y += (dy / dt - this->speed_y) * weight;
	this->speed_time = now;
}

void TouchGestures::StartFling(bool list, uint32_t now)
{
	/* A finger that rested before being lifted wants the map to stay where it is. */
	if (now - this->speed_time > 60) return;
	if (std::hypot(this->speed_x, this->speed_y) < MIN_FLING * this->density) return;
	this->flinging = true;
	this->fling_list = list;
	this->speed_time = now;
}

void TouchGestures::StartTwoFingers()
{
	const Finger &a = this->fingers[0];
	const Finger &b = this->fingers[1];
	this->state = State::TwoFingers;
	this->centre_x = (a.x + b.x) / 2;
	this->centre_y = (a.y + b.y) / 2;
	this->zoom_reference = this->last_distance = std::hypot(a.x - b.x, a.y - b.y);
	this->last_angle = std::atan2(b.y - a.y, b.x - a.x);
	this->turned = 0;
	this->turning = false;
	this->host.BeginPan(this->centre_x, this->centre_y);
}

void TouchGestures::Down(int64_t id, float x, float y, uint32_t now)
{
	std::erase_if(this->fingers, [id](const Finger &f) { return f.id == id; });
	this->fingers.push_back({id, x, y});
	this->flinging = false;

	if (this->fingers.size() == 2) {
		this->Abort();
		this->last_tap_valid = false;
		this->StartTwoFingers();
		return;
	}
	if (this->fingers.size() > 2) {
		this->Abort();
		return;
	}

	this->start_x = x;
	this->start_y = y;
	this->start_time = now;
	this->speed_x = this->speed_y = 0;
	this->speed_time = now;
	this->state = State::Pending;
	this->target = this->host.Classify(x, y);

	switch (this->target) {
		case TouchTarget::DrawTool:
		case TouchTarget::PointTool:
			this->host.Hover(x, y);
			break;

		case TouchTarget::Grab:
			this->host.Press(x, y);
			this->state = State::Pressing;
			break;

		default:
			break;
	}
}

void TouchGestures::Move(int64_t id, float x, float y, uint32_t now)
{
	auto it = std::ranges::find(this->fingers, id, &Finger::id);
	if (it == this->fingers.end()) return;

	float dx = x - it->x;
	float dy = y - it->y;
	it->x = x;
	it->y = y;
	if (dx == 0 && dy == 0) return;

	bool moved = std::hypot(x - this->start_x, y - this->start_y) > SLOP * this->density;

	switch (this->state) {
		case State::Pending:
			if (!moved) break;
			this->speed_time = now;
			switch (this->target) {
				case TouchTarget::Map:
					this->state = State::Panning;
					this->host.BeginPan(this->start_x, this->start_y);
					break;

				case TouchTarget::DrawTool:
					this->state = State::Pressing;
					this->host.Press(this->start_x, this->start_y);
					this->host.Drag(x, y);
					break;

				case TouchTarget::PointTool:
					this->state = State::Aiming;
					this->host.BeginAim();
					this->host.Hover(x, y);
					break;

				case TouchTarget::List:
					this->state = State::Scrolling;
					this->host.BeginListScroll(this->start_x, this->start_y);
					break;

				case TouchTarget::Window:
					this->state = State::Pressing;
					this->host.GrabWindow(this->start_x, this->start_y);
					this->host.Drag(x, y);
					break;

				default:
					this->state = State::Ignoring;
					break;
			}
			break;

		case State::Holding:
			if (!moved || (this->target != TouchTarget::List && this->target != TouchTarget::Window)) break;
			/* Pick up the item that was held. */
			this->host.EndLongPress();
			this->state = State::Pressing;
			this->host.Press(this->start_x, this->start_y);
			this->host.Drag(x, y);
			break;

		case State::Aiming:
			this->host.Hover(x, y);
			break;

		case State::Pressing:
			this->host.Drag(x, y);
			break;

		case State::Panning:
			this->TrackSpeed(dx, dy, now);
			this->host.Pan(dx, dy);
			break;

		case State::Scrolling:
			this->TrackSpeed(0, dy, now);
			this->host.ListScroll(dy);
			break;

		case State::TwoFingers: {
			const Finger &a = this->fingers[0];
			const Finger &b = this->fingers[1];
			float cx = (a.x + b.x) / 2;
			float cy = (a.y + b.y) / 2;
			this->host.TwoFingerPan(cx - this->centre_x, cy - this->centre_y);
			this->centre_x = cx;
			this->centre_y = cy;

			float distance = std::hypot(a.x - b.x, a.y - b.y);
			float direction = std::atan2(b.y - a.y, b.x - a.x);
			float angle = std::remainder(direction - this->last_angle, 6.2831853f);
			float scale = this->last_distance > 0 && distance > 0 ? distance / this->last_distance : 1.0f;
			this->last_angle = direction;
			this->last_distance = distance;
			this->turned += angle;
			/* Fingers always turn a little when zooming. */
			bool turn = this->turning;
			if (std::abs(this->turned) > MIN_TURN) this->turning = true;
			if (this->host.Twist(scale, turn ? angle : 0.0f, cx, cy)) {
				this->zoom_reference = distance;
				break;
			}

			/* Fingers right next to each other are measured too inaccurately. */
			if (this->zoom_reference < 24 * this->density) this->zoom_reference = distance;
			if (this->zoom_reference <= 0) break;
			float ratio = distance / this->zoom_reference;
			if (ratio > ZOOM_STEP || ratio < 1.0f / ZOOM_STEP) {
				this->zoom_reference = distance;
				this->host.Zoom(ratio > 1.0f, cx, cy);
			}
			break;
		}

		default:
			break;
	}
}

void TouchGestures::Up(int64_t id, uint32_t now)
{
	auto it = std::ranges::find(this->fingers, id, &Finger::id);
	if (it == this->fingers.end()) return;
	Finger finger = *it;
	this->fingers.erase(it);

	if (!this->fingers.empty()) {
		/* Never let the last finger of a zoom click or build something. */
		if (this->state == State::TwoFingers) {
			this->state = State::Panning;
			this->speed_x = this->speed_y = 0;
			this->speed_time = now;
		} else {
			this->Abort();
		}
		return;
	}

	State old_state = this->state;
	this->state = State::Idle;
	bool tapped = false;

	switch (old_state) {
		case State::Pending: {
			if (this->target == TouchTarget::None) break;
			float x = this->start_x;
			float y = this->start_y;
			if (this->target == TouchTarget::DrawTool || this->target == TouchTarget::PointTool) {
				/* Use the position that is highlighted. */
				this->host.Hover(finger.x, finger.y);
				x = finger.x;
				y = finger.y;
			} else if (this->last_tap_valid && now - this->last_tap_time < DOUBLE_TAP &&
					std::hypot(x - this->last_tap_x, y - this->last_tap_y) < DOUBLE_TAP_DISTANCE * this->density) {
				/* Fingers are not precise enough to hit the same spot twice. */
				x = this->last_tap_x;
				y = this->last_tap_y;
			}
			this->host.Tap(x, y);
			tapped = true;
			this->last_tap_x = x;
			this->last_tap_y = y;
			this->last_tap_time = now;
			break;
		}

		case State::Holding: this->host.EndLongPress(); break;
		case State::Aiming: this->host.Tap(finger.x, finger.y); break;
		case State::Pressing: this->host.Release(); break;
		case State::Panning: this->StartFling(false, now); break;
		case State::Scrolling: this->StartFling(true, now); break;
		default: break;
	}
	this->last_tap_valid = tapped;
}

/**
 * Handle what depends on time; to be called regularly.
 * @param now The current time, in ms.
 */
void TouchGestures::Tick(uint32_t now)
{
	if (this->state == State::Pending && static_cast<int32_t>(now - this->start_time) >= static_cast<int32_t>(LONG_PRESS)) {
		switch (this->target) {
			case TouchTarget::DrawTool:
			case TouchTarget::PointTool:
				this->state = State::Aiming;
				this->host.StartAiming(this->fingers.front().x, this->fingers.front().y);
				break;

			case TouchTarget::None:
				this->state = State::Ignoring;
				break;

			default:
				this->state = State::Holding;
				this->host.LongPress(this->start_x, this->start_y);
				break;
		}
	}

	if (this->flinging) {
		int32_t dt = static_cast<int32_t>(now - this->speed_time);
		if (dt <= 0) return;
		this->speed_time = now;
		float t = static_cast<float>(std::min(dt, 100));
		if (this->fling_list) {
			this->host.ListScroll(this->speed_y * t);
		} else {
			this->host.Pan(this->speed_x * t, this->speed_y * t);
		}
		float keep = std::exp(-t / 280.0f);
		this->speed_x *= keep;
		this->speed_y *= keep;
		if (std::hypot(this->speed_x, this->speed_y) < 0.03f * this->density) this->flinging = false;
	}
}
