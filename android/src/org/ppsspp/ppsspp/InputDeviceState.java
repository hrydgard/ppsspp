package org.ppsspp.ppsspp;

import android.util.Log;
import android.view.InputDevice;
import android.view.InputDevice.MotionRange;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.Set;
import java.util.HashSet;


public class InputDeviceState {
	private static final String TAG = "InputDeviceState";

	// MotionEvent stores its axes in a 64-bit mask, so axis IDs are always below this.
	private static final int MAX_AXES = 64;

	// These three are replaced by updateDevice.
	private int deviceId;
	private InputDevice mDevice;
	private int sources;

	// The last value sent for each axis, indexed by axis ID.
	private final float[] mAxisPrevValue = new float[MAX_AXES];

	// Buffers for the native calls.
	private final int[] mAxisIds = new int[MAX_AXES];
	private final float[] mValues = new float[MAX_AXES];

	private final Set<Integer> pressedKeys = new HashSet<>();


	InputDevice getDevice() {
		return mDevice;
	}

	final int getDeviceId() {
		return deviceId;
	}

	static void logAdvanced(InputDevice device) {
		Log.i(TAG, "Vendor ID:" + device.getVendorId() + " productId: " + device.getProductId() + " sources: " + String.format("%08x", device.getSources()));
	}

	public String getDebugString() {
		StringBuilder str = new StringBuilder(mDevice.getName() + " sources: " + String.format("%08x", sources) + "\n  classes: ");

		String[] classes = { "BUTTON ", "POINTER ", "TRACKBALL ", "POSITION ", "JOYSTICK " };
		for (int i = 0; i < 5; i++) {
			if ((sources & (1 << i)) != 0) {
				str.append(classes[i]);
			}
		}
		str.append("\n  ");

		// Check the full identifications.
		if ((sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) {
			str.append("GAMEPAD ");
		}

		if ((sources & InputDevice.SOURCE_KEYBOARD) == InputDevice.SOURCE_KEYBOARD) {
			str.append("KEYBOARD");
			if (mDevice.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC) {
				str.append("(alpha) ");
			} else {
				str.append(" ");
			}
		}

		if ((sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) {
			str.append("JOYSTICK ");
		}
		if ((sources & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD) {
			str.append("DPAD ");
		}
		if ((sources & InputDevice.SOURCE_HDMI) == InputDevice.SOURCE_HDMI) {
			// what?
			str.append("HDMI ");
		}
		if ((sources & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE) {
			str.append("MOUSE ");
		}
		if ((sources & InputDevice.SOURCE_MOUSE_RELATIVE) == InputDevice.SOURCE_MOUSE_RELATIVE) {
			str.append("MOUSE_RELATIVE ");
		}
		if ((sources & InputDevice.SOURCE_ROTARY_ENCODER) == InputDevice.SOURCE_ROTARY_ENCODER) {
			str.append("ROTARY_ENCODER ");
		}
		if ((sources & InputDevice.SOURCE_STYLUS) == InputDevice.SOURCE_STYLUS) {
			str.append("STYLUS ");
		}
		if ((sources & InputDevice.SOURCE_TOUCHPAD) == InputDevice.SOURCE_TOUCHPAD) {
			str.append("TOUCHPAD ");
		}
		if ((sources & InputDevice.SOURCE_TOUCHSCREEN) == InputDevice.SOURCE_TOUCHSCREEN) {
			str.append("TOUCHSCREEN ");
		}
		if ((sources & InputDevice.SOURCE_TOUCH_NAVIGATION) == InputDevice.SOURCE_TOUCH_NAVIGATION) {
			str.append("TOUCH_NAVIGATION ");
		}
		if ((sources & InputDevice.SOURCE_BLUETOOTH_STYLUS) == InputDevice.SOURCE_BLUETOOTH_STYLUS) {
			str.append("BLUETOOTH_STYLUS ");
		}
		str.append("\n  axes: ").append(mDevice.getMotionRanges().size()).append("\n");
		return str.toString();
	}

	public static boolean inputSourceIsJoystick(int source) {
		return (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK ||
				(source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD ||
				(source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;
	}

	private static int classifyDevice(InputDevice device) {
		final int sources = device.getSources();
		// First, anything that's a gamepad is a gamepad, even if it has a keyboard or pointer.
		// We also don't bother supporting multiple gamepads, we send them all to PAD0.
		if ((sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) {
			return NativeApp.DEVICE_ID_PAD_0;
		} else if ((sources & InputDevice.SOURCE_KEYBOARD) == InputDevice.SOURCE_KEYBOARD && device.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC) {
			return NativeApp.DEVICE_ID_KEYBOARD;
		} else if (inputSourceIsJoystick(sources)) {
			return NativeApp.DEVICE_ID_PAD_0;
		} else if ((sources & InputDevice.SOURCE_CLASS_POINTER) == InputDevice.SOURCE_CLASS_POINTER) {
			return NativeApp.DEVICE_ID_MOUSE;
		} else {
			// Built-in device buttons like Back etc.
			return NativeApp.DEVICE_ID_DEFAULT;
		}
	}

	public InputDeviceState(InputDevice device, boolean fromConnectedNotification) {
		mDevice = device;
		sources = device.getSources();
		deviceId = classifyDevice(device);

		Log.i(TAG, "Registering input device with " + device.getMotionRanges().size() + " axes: " + device.getName());
		logAdvanced(device);
		if (fromConnectedNotification) {
			notifyConnected();
		}
	}

	private void notifyConnected() {
		if (deviceId == NativeApp.DEVICE_ID_PAD_0) {
			NativeApp.sendMessageFromJava("inputDeviceConnectedID", String.valueOf(deviceId));
			NativeApp.sendMessageFromJava("inputDeviceConnected", mDevice.getName());
		}
	}

	// Android replaces the InputDevice object when the device changes. A controller can consist of several
	// kernel devices that Android merges into one, so its sources and axes can grow after it was added.
	public void updateDevice(InputDevice device) {
		if (device == mDevice) {
			return;
		}
		Log.i(TAG, "Input device changed, now has " + device.getMotionRanges().size() + " axes: " + device.getName());
		logAdvanced(device);

		final int newDeviceId = classifyDevice(device);
		final boolean reclassified = newDeviceId != deviceId;
		if (reclassified) {
			// Release what's held under the old ID, later events will use the new one.
			Disconnect();
		}
		mDevice = device;
		sources = device.getSources();
		deviceId = newDeviceId;
		if (reclassified) {
			notifyConnected();
		}
	}

	public void Disconnect() {
		if (deviceId == NativeApp.DEVICE_ID_PAD_0) {
			NativeApp.sendMessageFromJava("inputDeviceDisconnectedID", String.valueOf(this.deviceId));
		}
		releaseAll();
	}

	// Releases all the buttons and axes. Also called when the app loses input focus, since we don't get to see
	// the real releases then.
	public void releaseAll() {
		for (int value : pressedKeys) {
			NativeApp.keyUp(deviceId, value);
		}
		pressedKeys.clear();
		releaseAxes();
	}

	private void releaseAxes() {
		int count = 0;
		for (int axisId = 0; axisId < MAX_AXES; axisId++) {
			if (mAxisPrevValue[axisId] != 0.0f) {
				mAxisIds[count] = axisId;
				mValues[count] = 0.0f;
				count++;
				mAxisPrevValue[axisId] = 0.0f;
			}
		}
		if (count > 0) {
			NativeApp.joystickAxis(deviceId, mAxisIds, mValues, count);
		}
	}

	// This is called from dispatchKeyEvent.
	public boolean onKeyDown(KeyEvent event) {
		int keyCode = event.getKeyCode();
		boolean repeat = event.getRepeatCount() > 0;

		if (isInvalidKeyCode(keyCode) && isEventSentByNintendoSwitchLeftJoyCon(event)) {
			int remappedKeyCode = remapNintendoSwitchLeftJoyConKeyCodeFromScanCode(event.getScanCode());
			if (remappedKeyCode != 0) {
				pressedKeys.add(remappedKeyCode);
				// need to pass false for the repeat flag, otherwise pressing two adjacent dpad buttons simultaneously to move diagonally does not work.
				return NativeApp.keyDown(deviceId, remappedKeyCode, false);
			}
		}

		pressedKeys.add(keyCode);
		return NativeApp.keyDown(deviceId, keyCode, repeat);
	}

	// This is called from dispatchKeyEvent.
	public boolean onKeyUp(KeyEvent event) {
		int keyCode = event.getKeyCode();

		if (isInvalidKeyCode(keyCode) && isEventSentByNintendoSwitchLeftJoyCon(event)) {
			int remappedKeyCode = remapNintendoSwitchLeftJoyConKeyCodeFromScanCode(event.getScanCode());
			if (remappedKeyCode != 0) {
				pressedKeys.remove(remappedKeyCode);
				return NativeApp.keyUp(deviceId, remappedKeyCode);
			}
		}

		pressedKeys.remove(keyCode);
		return NativeApp.keyUp(deviceId, keyCode);
	}

	public void onJoystickMotion(MotionEvent event) {
		if (!inputSourceIsJoystick(event.getSource())) {
			Log.i(TAG, "Not a joystick event: source = " + event.getSource());
			return;
		}
		if (event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
			// Sent if an axis is held when we lose focus. It has the held values, not zeros.
			releaseAxes();
			return;
		}
		// Don't cache the list of axes, it can change (see updateDevice). getMotionRanges() just returns a list
		// that the InputDevice already has. An axis can be listed more than once, for different sources.
		int count = 0;
		for (MotionRange range : mDevice.getMotionRanges()) {
			int axisId = range.getAxis();
			if (axisId < 0 || axisId >= MAX_AXES || count >= MAX_AXES) {
				continue;
			}
			float value = event.getAxisValue(axisId);
			if (value != mAxisPrevValue[axisId]) {
				mAxisIds[count] = axisId;
				mValues[count] = value;
				count++;
				mAxisPrevValue[axisId] = value;
			}
		}
		NativeApp.joystickAxis(deviceId, mAxisIds, mValues, count);
	}

	private boolean isInvalidKeyCode(int keyCode) {
		return keyCode == 0;
	}

	private boolean isEventSentByNintendoSwitchLeftJoyCon(KeyEvent event) {
		InputDevice device = event.getDevice();
		if (device == null || device.getName() == null) {
			return false;
		}
		return device.getName().contains("Nintendo Switch Left Joy-Con");
	}

	private int remapNintendoSwitchLeftJoyConKeyCodeFromScanCode(int scanCode) {
		switch (scanCode) {
			case 544:
				return KeyEvent.KEYCODE_DPAD_UP;
			case 545:
				return KeyEvent.KEYCODE_DPAD_DOWN;
			case 546:
				return KeyEvent.KEYCODE_DPAD_LEFT;
			case 547:
				return KeyEvent.KEYCODE_DPAD_RIGHT;
			default:
				return 0;
		}
	}
}
