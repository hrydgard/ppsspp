// Unfinished.
// TODO:
// Zoom gesture a la http://www.zdnet.com/blog/burnette/how-to-use-multi-touch-in-android-2-part-6-implementing-the-pinch-zoom-gesture/1847

#include <cstring>

#include "Common/TimeUtil.h"
#include "Common/Input/GestureDetector.h"
#include "Common/System/Display.h"

const float estimatedInertiaDamping = 0.75f;
// A VR controller's pointer jitters, so a press needs to move further before it becomes a drag.
const float vrDragThresholdScale = 4.0f;

// A VR pointer's distance is how far it is from where it was pressed, so jitter doesn't add up.
// Elsewhere it's the length of the path, so a drag that comes back still counts.
static void AddDistance(float &distance, float pos, float lastPos, float downPos, bool vrPointer) {
	if (vrPointer) {
		distance = fabsf(pos - downPos);
	} else {
		distance += fabsf(pos - lastPos);
	}
}

GestureDetector::GestureDetector() {
	memset(pointers, 0, sizeof(pointers));
}

TouchInput GestureDetector::Update(const TouchInput &touch, const Bounds &bounds) {
	if (touch.id < 0 || touch.id >= MAX_PTRS) {
		return touch;
	}
	// Mouse / 1-finger-touch control.
	Pointer &p = pointers[touch.id];
	const bool pressed = (touch.flags & TouchInputFlags::DOWN) && bounds.Contains(touch.x, touch.y);
	if (pressed) {
		p.vrPointer = (touch.flags & TouchInputFlags::VR_POINTER) != 0;
	}
	const float dragThreshold = (p.vrPointer ? vrDragThresholdScale : 1.0f) * 5.0f / g_display.dpi_scale_y;
	bool cancelUp = false;
	if (pressed) {
		p.down = true;
		p.downTime = time_now_d();
		p.downX = touch.x;
		p.downY = touch.y;
		p.lastX = touch.x;
		p.lastY = touch.y;
		p.distanceX = 0.0f;
		p.distanceY = 0.0f;
		p.estimatedInertiaX = 0.0f;
		p.estimatedInertiaY = 0.0f;
	} else if (touch.flags & TouchInputFlags::UP) {
		// The finger can move between the last MOVE and the UP (a quick flick may not have a MOVE at all),
		// so a drag can first show up here. It's too late to scroll, but the press mustn't become a click.
		if (p.down && !p.active) {
			AddDistance(p.distanceX, touch.x, p.lastX, p.downX, p.vrPointer);
			AddDistance(p.distanceY, touch.y, p.lastY, p.downY, p.vrPointer);
			p.lastX = touch.x;
			p.lastY = touch.y;
			if ((gestureMask_ & GESTURE_DRAG_VERTICAL) && p.distanceY > p.distanceX && p.distanceY > dragThreshold) {
				cancelUp = true;
			}
			if ((gestureMask_ & GESTURE_DRAG_HORIZONTAL) && p.distanceX > p.distanceY && p.distanceX > dragThreshold) {
				cancelUp = true;
			}
		}
		p.down = false;
	} else {
		AddDistance(p.distanceX, touch.x, p.lastX, p.downX, p.vrPointer);
		AddDistance(p.distanceY, touch.y, p.lastY, p.downY, p.vrPointer);

		p.estimatedInertiaX += touch.x - p.lastX;
		p.estimatedInertiaY += touch.y - p.lastY;
		p.estimatedInertiaX *= estimatedInertiaDamping;
		p.estimatedInertiaY *= estimatedInertiaDamping;

		p.lastX = touch.x;
		p.lastY = touch.y;
	}

	if ((gestureMask_ & GESTURE_DRAG_VERTICAL) && p.distanceY > p.distanceX) {
		if (p.down) {
			double timeDown = time_now_d() - p.downTime;
			if (!p.active && p.distanceY > dragThreshold) {
				p.active |= GESTURE_DRAG_VERTICAL;
				// Kill the drag. TODO: Only cancel the drag in one direction.
				TouchInput inp2 = touch;
				inp2.flags = TouchInputFlags::UP | TouchInputFlags::CANCEL;
				return inp2;
			}
		} else {
			p.active = 0;
		}
	}

	if ((gestureMask_ & GESTURE_DRAG_HORIZONTAL) && p.distanceX > p.distanceY) {
		if (p.down) {
			double timeDown = time_now_d() - p.downTime;
			if (!p.active && p.distanceX > dragThreshold) {
				p.active |= GESTURE_DRAG_HORIZONTAL;
				// Kill the drag. TODO: Only cancel the drag in one direction.
				TouchInput inp2 = touch;
				inp2.flags = TouchInputFlags::UP | TouchInputFlags::CANCEL;
				return inp2;
			}
		} else {
			p.active = 0;
		}
	}

	if (cancelUp) {
		TouchInput inp2 = touch;
		inp2.flags |= TouchInputFlags::CANCEL;
		return inp2;
	}
	return touch;
}

void GestureDetector::UpdateFrame() {
	for (int i = 0; i < MAX_PTRS; i++) {
		pointers[i].estimatedInertiaX *= estimatedInertiaDamping;
		pointers[i].estimatedInertiaY *= estimatedInertiaDamping;
	}
}

bool GestureDetector::IsGestureActive(Gesture gesture, int touchId) const {
	if (touchId < 0 || touchId >= MAX_PTRS)
		return false;
	return (pointers[touchId].active & gesture) != 0;
}

bool GestureDetector::GetGestureInfo(Gesture gesture, int touchId, float info[4]) const {
	if (touchId < 0 || touchId >= MAX_PTRS)
		return false;
	memset(info, 0, sizeof(float) * 4);
	if (!(pointers[touchId].active & gesture)) {
		return false;
	}

	switch (gesture) {
	case GESTURE_DRAG_HORIZONTAL:
		info[0] = pointers[touchId].lastX - pointers[touchId].downX;
		info[1] = pointers[touchId].estimatedInertiaX;
		return true;
	case GESTURE_DRAG_VERTICAL:
		info[0] = pointers[touchId].lastY - pointers[touchId].downY;
		info[1] = pointers[touchId].estimatedInertiaY;
		return true;
	default:
		return false;
	}
}
