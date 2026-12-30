package org.ppsspp.ppsspp;

import androidx.activity.OnBackPressedCallback;
import androidx.annotation.Keep;

import org.ppsspp.proto.TombstoneProtos;
import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.app.UiModeManager;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Color;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.hardware.display.DeviceProductInfo;
import android.hardware.display.DisplayManager;
import android.hardware.input.InputManager;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.PowerManager;
import android.os.StrictMode;
import android.provider.MediaStore;
import android.provider.Settings;
import android.text.InputType;
import android.text.TextUtils;
import android.util.DisplayMetrics;
import android.util.Log;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.webkit.MimeTypeMap;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.annotation.NonNull;
import androidx.annotation.RequiresApi;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.content.FileProvider;
import androidx.core.graphics.Insets;
import androidx.core.view.DisplayCutoutCompat;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.io.File;
import java.io.InputStream;
import java.lang.ref.WeakReference;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public class PpssppActivity extends AppCompatActivity implements SensorEventListener {
	private static final String TAG = "PpssppActivity";

	// Allows us to skip a lot of initialization on secondary calls to onCreate.
	private static boolean initialized = false;

	// The activity that owns the native side (the render thread, the audio). Usually the only one alive, but
	// not always: after a finish() and a quick relaunch, Android creates and resumes the new activity before
	// the old one's onStop and onDestroy, which then must leave the native side alone. Weak, so this alone
	// doesn't keep a destroyed activity around.
	private static WeakReference<PpssppActivity> currentActivity = new WeakReference<>(null);
	// Numbers the activities, for the log.
	private static int activityCounter = 0;
	private int activityNumber = 0;

	// The surface we hand to the native render loop thread, for both OpenGL and Vulkan.
	private NativeSurfaceView mSurfaceView;
	private DisplayXRSupport displayXR;
	// Which bars updateSystemUiVisibility hid. Before Android 11, the insets don't tell us: decorFitsSystemWindows(false)
	// sets LAYOUT_STABLE, so they keep the space of hidden bars.
	private boolean statusBarsHidden = false;
	private boolean navigationBarsHidden = false;
	// For watchSystemBarsLegacy. The count is reset on focus and configuration changes, so a system that keeps showing
	// the bars doesn't get a flickering loop.
	private static final int MAX_REHIDE_ATTEMPTS = 3;
	private int rehideAttempts = 0;
	private int reportedSystemUiVisibility = 0;
	private final Runnable rehideSystemBars = this::rehideSystemBars;
	private final Runnable updateSystemUiVisibilityRunnable = () -> {
		if (!isDestroyed()) {
			updateSystemUiVisibility();
		}
	};
	private Surface mSurface;

	// For accelerometer sensing.
	// The sensor service's first call (the sensor list) has been slow enough to ANR, so everything that talks
	// to it runs in order on this thread. The events arrive here too: at game rate they kept a slow main thread busy,
	// and some ROMs make a binder call per event.
	private HandlerThread sensorThread;
	private Handler sensorHandler;
	// Only touched on sensorThread.
	private SensorManager mSensorManager;
	private Sensor mAccelerometer;
	private Sensor mGyroscope;

	private String shortcutParam = "";
	private static String overrideShortcutParam = null;

	// Remember settings for best audio latency
	private int optimalFramesPerBuffer;
	private int optimalSampleRate;

	private boolean sustainedPerfSupported;

	// audioFocusChangeListener to listen to changes in audio state
	private AudioFocusChangeListener audioFocusChangeListener;
	private AudioManager audioManager;
	private InputManager.InputDeviceListener inputDeviceListener;

	// The game on a second display, while there's one (and the backend can draw to it) and we're started.
	private ExternalDisplayPresentation externalDisplayPresentation;
	private boolean externalDisplayWatched = false;
	// The last display list sent to the native side (System Information).
	private String lastDisplayDescription = "";
	private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
		@Override
		public void onDisplayAdded(int displayId) {
			updateExternalDisplay();
		}

		@Override
		public void onDisplayRemoved(int displayId) {
			updateExternalDisplay();
		}

		@Override
		public void onDisplayChanged(int displayId) {
			// The device's own screen changes all the time (refresh rate).
			if (displayId != Display.DEFAULT_DISPLAY) {
				updateExternalDisplay();
			}
		}
	};

	// This is to avoid losing the game/menu state etc when we are just
	// switched-away from or rotated etc.
	private boolean shuttingDown;
	// Shutting down for a graphics restart (recreate), which comes back up in this process.
	private boolean restarting;

	// There's one render loop thread. Whether it runs, and on which activity's surface (activityNumber).
	// surfaceChanged also fires for rotations and resizes, where the thread just keeps going.
	private static boolean renderLoopRunning = false;
	private static int renderLoopActivity = 0;

	// Allow for multiple connected gamepads but just consider them the same for now.
	// Actually this is not entirely true, see the code.
	private final ArrayList<InputDeviceState> inputPlayers = new ArrayList<>();

	// The devices that were connected at the last onStop. Null before that.
	private int[] inputDeviceIdsAtStop;

	// The open input boxes. There can be two, if a game's OSK pops up over a UI one.
	private final ArrayList<AlertDialog> inputDialogs = new ArrayList<>();
	private NativeSurfaceManager surfaceManager = null;
	private static LocationHelper mLocationHelper;
	private static InfraredHelper mInfraredHelper;
	private static boolean mInfraredHelperFailed = false;
	private static CameraHelper mCameraHelper;

	private static final String[] permissionsForStorage = {
		Manifest.permission.WRITE_EXTERNAL_STORAGE,
	};
	private static final String[] permissionsForLocation = {
		Manifest.permission.ACCESS_COARSE_LOCATION,
	};
	private static final String[] permissionsForCamera = {
		Manifest.permission.CAMERA
	};
	private static final String[] permissionsForMicrophone = {
		Manifest.permission.RECORD_AUDIO
	};
	private static final String[] permissionsForLocalNetwork = {
		"android.permission.ACCESS_LOCAL_NETWORK"
	};

	public static final int REQUEST_CODE_STORAGE_PERMISSION = 1;
	public static final int REQUEST_CODE_LOCATION_PERMISSION = 2;
	public static final int REQUEST_CODE_CAMERA_PERMISSION = 3;
	public static final int REQUEST_CODE_MICROPHONE_PERMISSION = 4;
	public static final int REQUEST_CODE_LOCAL_NETWORK_PERMISSION = 5;

	// Once we received a "modern" mouse event, we stop listening to old style mouse
	// button events.
	public static boolean useModernMouseEvents = false;

	// Workaround for bizarre behavior on Pocophone where we get modern events
	// for the left mouse button, but wacky BACK keyboard event with source == mouse
	// for the right mouse button.
	public static boolean useModernMouseEventsB2 = false;

	// Functions for the app activity to override to change behaviour.

	public native void registerCallbacks();
	public native void unregisterCallbacks();

	// Key used by shortcut.
	public static final String SHORTCUT_EXTRA_KEY = "org.ppsspp.ppsspp.Shortcuts";
	// Key used for debugging.
	public static final String ARGS_EXTRA_KEY = "org.ppsspp.ppsspp.Args";

	private static boolean m_hasNoNativeBinary = false;

	public static boolean libraryLoaded = false;

	public static void applyAchievementsHostOverride(String host) {
		if (!initialized || !libraryLoaded || host == null || host.isEmpty()) {
			return;
		}

		NativeApp.setAchievementsHostOverride(host);
	}

	public static void clearAchievementsHostOverride() {
		if (!initialized || !libraryLoaded) {
			return;
		}

		NativeApp.clearAchievementsHostOverride();
	}

	public static void CheckABIAndLoadLibrary() {
		try {
			System.loadLibrary("ppsspp_jni");
			libraryLoaded = true;
		} catch (UnsatisfiedLinkError e) {
			Log.e(TAG, "LoadLibrary failed, UnsatifiedLinkError: " + e);
			m_hasNoNativeBinary = true;
		}
	}

	static {
		CheckABIAndLoadLibrary();
	}

	private void detectOptimalAudioSettings() {
		try {
			optimalFramesPerBuffer = Integer.parseInt(this.audioManager.getProperty(AudioManager.PROPERTY_OUTPUT_FRAMES_PER_BUFFER));
		} catch (NumberFormatException e) {
			// Ignore, if we can't parse it, it's bogus and zero is a fine value (means we couldn't detect it).
		}
		try {
			optimalSampleRate = Integer.parseInt(this.audioManager.getProperty(AudioManager.PROPERTY_OUTPUT_SAMPLE_RATE));
		} catch (NumberFormatException e) {
			// Ignore, if we can't parse it it's bogus and zero is a fine value (means we couldn't detect it).
		}
	}

	boolean askForPermissions(String[] permissions, int requestCode) {
		boolean shouldAsk = false;
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
			for (String permission : permissions) {
				if (this.checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) {
					shouldAsk = true;
				}
			}
			if (shouldAsk) {
				this.requestPermissions(permissions, requestCode);
			}
		}
		return shouldAsk;
	}

	public void sendInitialGrants() {
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
			// Let's start out granted if it was granted already.
			if (this.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED) {
				NativeApp.sendMessageFromJava("permission_granted", "storage");
			} else {
				NativeApp.sendMessageFromJava("permission_denied", "storage");
			}

			// ACCESS_LOCAL_NETWORK exists from Android 17 (API 37). Earlier versions report it as denied.
			if (Build.VERSION.SDK_INT >= 37) {
				if (this.checkSelfPermission("android.permission.ACCESS_LOCAL_NETWORK") == PackageManager.PERMISSION_GRANTED) {
					NativeApp.sendMessageFromJava("permission_granted", "local_network");
				} else {
					NativeApp.sendMessageFromJava("permission_denied", "local_network");
				}
			} else {
				NativeApp.sendMessageFromJava("permission_granted", "local_network");
			}
		}
	}

	boolean permissionsGranted(String[] permissions, int[] grantResults) {
		// Empty arrays mean the request was cancelled (for example by another one arriving).
		if (grantResults.length == 0 || grantResults.length < permissions.length) {
			return false;
		}
		for (int i = 0; i < permissions.length; i++) {
			if (grantResults[i] != PackageManager.PERMISSION_GRANTED)
				return false;
		}
		return true;
	}

	@Override
	public void onRequestPermissionsResult(int requestCode, @NonNull String [] permissions, @NonNull int[] grantResults) {
		super.onRequestPermissionsResult(requestCode, permissions, grantResults);
		if (requestCode == DisplayXRSupport.CAMERA_REQUEST && displayXR != null) {
			displayXR.cameraPermissionResult(grantResults);
			return;
		}
		switch (requestCode) {
			case REQUEST_CODE_STORAGE_PERMISSION:
				if (permissionsGranted(permissions, grantResults)) {
					NativeApp.sendMessageFromJava("permission_granted", "storage");
				} else {
					NativeApp.sendMessageFromJava("permission_denied", "storage");
				}
				break;
			case REQUEST_CODE_LOCATION_PERMISSION:
				if (permissionsGranted(permissions, grantResults)) {
					mLocationHelper.startLocationUpdates();
				}
				break;
			case REQUEST_CODE_CAMERA_PERMISSION:
				if (mCameraHelper != null && permissionsGranted(permissions, grantResults)) {
					mCameraHelper.startCamera();
				}
				break;
			case REQUEST_CODE_MICROPHONE_PERMISSION:
				if (permissionsGranted(permissions, grantResults)) {
					NativeApp.audioRecording_Start();
				}
				break;
			case REQUEST_CODE_LOCAL_NETWORK_PERMISSION:
				if (permissionsGranted(permissions, grantResults)) {
					NativeApp.sendMessageFromJava("permission_granted", "local_network");
				} else {
					NativeApp.sendMessageFromJava("permission_denied", "local_network");
				}
				break;
			default:
		}
	}

	public void setShortcutParam(String shortcutParam) {
		this.shortcutParam = ((shortcutParam == null) ? "" : shortcutParam);
	}

	// Unofficial hacks to get a list of SD cards that are not the main "external storage".
	private static ArrayList<String> getSdCardPaths(final Context context) {
		ArrayList<String> result = new ArrayList<>();
		File[] externalFilesDirs = context.getExternalFilesDirs(null);
		String primaryRoot = Environment.getExternalStorageDirectory().getAbsolutePath();

		if (externalFilesDirs != null) {
			for (File dir : externalFilesDirs) {
				// getExternalFilesDirs() can return a non-null path for a card slot with no
				// media inserted, so make sure it's actually mounted before trusting it.
				if (dir != null && Environment.MEDIA_MOUNTED.equals(Environment.getExternalStorageState(dir))) {
					String root = getRootOfInnerSdCardFolder(dir);
					if (root != null && !root.equalsIgnoreCase(primaryRoot)) {
						if (!result.contains(root)) {
							Log.i(TAG, "SD card found: " + root);
							result.add(root);
						}
					}
				}
			}
		}

		if (result.isEmpty()) {
			// Fallback for some very old or unusual devices.
			String[] varNames = { "EXTERNAL_SDCARD_STORAGE", "SECONDARY_STORAGE" };
			for (String var : varNames) {
				String secStore = System.getenv(var);
				if (secStore != null && !secStore.isEmpty()) {
					result.add(secStore);
					break;
				}
			}
		}

		return result;
	}

	/** Given any file/folder inside an sd card, this will return the path of the sd card */
	private static String getRootOfInnerSdCardFolder(File file) {
		if (file == null)
			return null;
		File current = file;
		final long totalSpace = current.getTotalSpace();
		if (totalSpace <= 0) {
			return null;
		}
		while (true) {
			final File parentFile = current.getParentFile();
			if (parentFile == null || !parentFile.canRead()) {
				break;
			}
			if (parentFile.getTotalSpace() != totalSpace) {
				break;
			}
			current = parentFile;
		}
		return current.getAbsolutePath();
	}

	// What every activity needs for itself, not just the first one (Initialize).
	private void initActivityServices() {
		// detectOptimalAudioSettings() needs audioManager.
		this.audioManager = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
		if (this.audioManager != null) {
			this.audioFocusChangeListener = new AudioFocusChangeListener();
		} else {
			Log.e(TAG, "Failed to get audio manager, likely not supported on this device.");
		}

		// Get the optimal buffer sz
		detectOptimalAudioSettings();
		PowerManager powerManager = (PowerManager) getSystemService(Context.POWER_SERVICE);
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
			if (powerManager != null && powerManager.isSustainedPerformanceModeSupported()) {
				sustainedPerfSupported = true;
				NativeApp.sendMessageFromJava("sustained_perf_supported", "1");
			}
		}
		if (isExternalDisplayBlocked()) {
			NativeApp.sendMessageFromJava("external_display_blocked", "1");
		}
	}

	public void Initialize() {
		ApplicationInfo appInfo = getApplicationInfo();

		int deviceType = NativeApp.DEVICE_TYPE_MOBILE;
		if (isVRDevice()) {
			deviceType = NativeApp.DEVICE_TYPE_VR;
		}
		UiModeManager uiModeManager = (UiModeManager) getSystemService(UI_MODE_SERVICE);
		switch (uiModeManager.getCurrentModeType()) {
			case Configuration.UI_MODE_TYPE_TELEVISION:
				deviceType = NativeApp.DEVICE_TYPE_TV;
				Log.i(TAG, "Running on an Android TV Device");
				break;
			case Configuration.UI_MODE_TYPE_DESK:
				deviceType = NativeApp.DEVICE_TYPE_DESKTOP;
				Log.i(TAG, "Running on an Android desktop computer (!)");
				break;
			// All other device types are treated the same.
		}

		String extStorageState = Environment.getExternalStorageState();
		String extStorageDir = Environment.getExternalStorageDirectory().getAbsolutePath();
		File externalFiles = this.getExternalFilesDir(null);
		String externalFilesDir = externalFiles == null ? "" : externalFiles.getAbsolutePath();
		String nativeLibDir = appInfo.nativeLibraryDir;

		Log.i(TAG, "Ext storage: " + extStorageState + " " + extStorageDir);
		Log.i(TAG, "Ext files dir: " + externalFilesDir);

		File filesDir = this.getFilesDir();
		String dataDir = null;
		if (filesDir != null) {
			// Null has been seen in Google Play stacktraces
			dataDir = filesDir.getAbsolutePath();
		}
		String apkFilePath = appInfo.sourceDir;
		File cacheDirFile = getCacheDir();
		// Can be null under the same storage conditions as getFilesDir().
		String cacheDir = cacheDirFile != null ? cacheDirFile.getAbsolutePath() : null;

		String model = Build.MANUFACTURER + ":" + Build.MODEL;
		String languageRegion = Locale.getDefault().getLanguage() + "_" + Locale.getDefault().getCountry();
		String shortcut = overrideShortcutParam == null ? shortcutParam : overrideShortcutParam;
		overrideShortcutParam = null;
		shortcutParam = null;

		PackageManager packageManager = getPackageManager();
		String installerName = getInstallerName(packageManager);

		NativeApp.audioConfig(optimalFramesPerBuffer, optimalSampleRate);
		DisplayXRSupport.detect(this);
		NativeApp.init(model, deviceType, languageRegion, apkFilePath, dataDir, extStorageDir, externalFilesDir, nativeLibDir, "", cacheDir, shortcut, installerName, Build.VERSION.SDK_INT, Build.BOARD);

		// Finding the SD cards does a statfs per parent directory, which can block on a slow card, so not on the UI thread.
		final Context appContext = getApplicationContext();
		new Thread(() -> {
			try {
				ArrayList<String> sdCards = getSdCardPaths(appContext);
				if (!sdCards.isEmpty()) {
					// String.join doesn't exist on old devices.
					StringBuilder s = new StringBuilder();
					for (int i = 0; i < sdCards.size(); i++) {
						Log.i(TAG, "SD card: " + sdCards.get(i));
						if (i != 0) {
							s.append(":");
						}
						s.append(sdCards.get(i));
					}
					NativeApp.sendMessageFromJava("additionalStorageDirs", s.toString());
				}
			} catch (Exception e) {
				NativeApp.reportException(e, null);
				Log.e(TAG, "Failed to get SD storage dirs: " + e);
			}
		}, "SdCardPaths").start();

		// Both need the config.
		ContentUri.flushShortcutUris(this);
		ContentUri.manageUriGrants(this);

		sendInitialGrants();

		// OK, config should be initialized, we can query for screen rotation.
		updateScreenRotation("Initialize");

		// These are static and outlive the activity, and the system services they look up hang on to
		// the context they came from. So don't give them the activity.
		if (mLocationHelper == null) {
			mLocationHelper = new LocationHelper(getApplicationContext());
		}
		if (mCameraHelper == null) {
			mCameraHelper = new CameraHelper(getApplicationContext());
		}
	}

	@NonNull
	private String getInstallerName(PackageManager packageManager) {
		String installerName;
		String packageName = getPackageName();
		try {
			if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R)
				installerName = packageManager.getInstallSourceInfo(packageName).getInstallingPackageName();
			else {
				installerName = packageManager.getInstallerPackageName(packageName);
			}
			if (installerName == null || installerName.isEmpty()) {
				installerName = "unknown";
			}
		} catch (Exception e) {
			installerName = "unknown";
			Log.e(TAG, "Exception while determining installer name");
		}
		return installerName;
	}

	private void updateSustainedPerformanceMode() {
		if (sustainedPerfSupported && Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
			// Query the native application on the desired rotation.
			String str = NativeApp.queryConfig("sustainedPerformanceMode");
			try {
				int enable = Integer.parseInt(str);
				getWindow().setSustainedPerformanceMode(enable != 0);
			} catch (NumberFormatException e) {
				Log.e(TAG, "Invalid perf mode: " + str);
			}
		}
	}

	private static final int ORIENTATION_UNKNOWN = Integer.MIN_VALUE;
	// What we last asked for. Only this activity sets it.
	private int requestedOrientation = ORIENTATION_UNKNOWN;

	@SuppressLint("SourceLockedOrientationActivity")
	private void updateScreenRotation(String cause) {
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
			if (isInMultiWindowMode()) {
				// Do not try to enforce rotation! This can result in re-init loops.
				Log.e(TAG, "Multi window mode, not setting orientation");
				return;
			}
		}

		// Query the native application on the desired rotation.
		int rot;
		String rotString = NativeApp.queryConfig("screenRotation");
		try {
			rot = Integer.parseInt(rotString);
		} catch (NumberFormatException e) {
			Log.e(TAG, "Invalid rotation: " + rotString);
			return;
		}

		// WARNING: when adding new modes here, check NativeSurfaceManager.surfaceCreated.

		int nativeRotation = ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
		switch (rot) {
			case 0:
				nativeRotation = ActivityInfo.SCREEN_ORIENTATION_SENSOR;
				break;
			case 1:
				nativeRotation = ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE;
				break;
			case 2:
				nativeRotation = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;
				break;
			case 3:
				nativeRotation = ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE;
				break;
			case 4:
				nativeRotation = ActivityInfo.SCREEN_ORIENTATION_REVERSE_PORTRAIT;
				break;
			case 5:
				nativeRotation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
				break;
		}

		// getRequestedOrientation is a binder call, which has been slow enough to ANR in onResume, so only ask once.
		if (requestedOrientation == ORIENTATION_UNKNOWN) {
			requestedOrientation = getRequestedOrientation();
		}
		if (requestedOrientation != nativeRotation) {
			Log.i(TAG, "Changing requested rotation to " + rot + " ('" + rotString + "') (" + cause + ")");
			setRequestedOrientation(nativeRotation);
			requestedOrientation = nativeRotation;
		} else {
			Log.i(TAG, "Rotation already set.");
		}
	}

	// The setting is per orientation. During a rotation the native side still has the old one (it follows
	// the surface size), so say which one we mean.
	private boolean useImmersive(int orientation) {
		boolean portrait = orientation == Configuration.ORIENTATION_PORTRAIT;
		String immersive = NativeApp.queryConfig(portrait ? "immersiveModePortrait" : "immersiveModeLandscape");
		return immersive.equals("1");
	}

	private void updateSystemUiVisibility() {
		updateSystemUiVisibility(getResources().getConfiguration().orientation);
	}

	@SuppressLint("InlinedApi")
	private void updateSystemUiVisibility(int orientation) {
		Window window = getWindow();

		WindowInsetsControllerCompat controller = WindowCompat.getInsetsController(getWindow(), getWindow().getDecorView());

		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
			// Tell Android to use light icons on the bars.
			controller.setAppearanceLightStatusBars(false);
			controller.setAppearanceLightNavigationBars(false);
		}
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
			// This tells Android to not add any automatic shadows. Each change redoes the bar views (which some ROMs
			// hook with slow calls), and this runs on every focus change, so only when needed.
			if (window.isStatusBarContrastEnforced()) {
				window.setStatusBarContrastEnforced(false);
			}
			if (!window.isNavigationBarContrastEnforced()) {
				window.setNavigationBarContrastEnforced(true);  // we do want this on the nav bar, for now.
			}
		}

		// setStatusBarColor makes a binder call (setTaskDescription) even when the color doesn't change,
		// and this runs on every focus and configuration change. That call has been slow enough to ANR.
		if (window.getStatusBarColor() != Color.TRANSPARENT) {
			window.setStatusBarColor(Color.TRANSPARENT);
		}
		if (window.getNavigationBarColor() != 0x80000000) {
			window.setNavigationBarColor(0x80000000);
		}

		controller.setSystemBarsBehavior(
			WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
		);

		// We always hide the status bar in landscape. In split screen and other multi-window modes the system
		// shows the bars anyway, so leave room for them.
		final boolean multiWindow = Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && isInMultiWindowMode();
		final boolean immersive = useImmersive(orientation);
		statusBarsHidden = !multiWindow && (immersive || orientation == Configuration.ORIENTATION_LANDSCAPE);
		navigationBarsHidden = !multiWindow && immersive;
		if (statusBarsHidden) {
			controller.hide(WindowInsetsCompat.Type.statusBars());
		} else {
			controller.show(WindowInsetsCompat.Type.statusBars());
		}
		if (navigationBarsHidden) {
			controller.hide(WindowInsetsCompat.Type.navigationBars());
		} else {
			controller.show(WindowInsetsCompat.Type.navigationBars());
		}
		// With LAYOUT_STABLE the insets may not change, so the listener wouldn't pick up what we hid.
		if (mSurfaceView != null) {
			ViewCompat.requestApplyInsets(mSurfaceView);
		}
		checkSystemBarsLegacy();

		surfaceManager.updateDisplayMeasurements();
	}

	// Before Android 11, the bars are hidden with view flags, and the system can show them again while we still
	// want them hidden. Swipes don't come here: with IMMERSIVE_STICKY they don't change the flags.
	// This only gets changes, so checkSystemBarsLegacy handles a request to hide them that had no effect.
	@SuppressWarnings("deprecation")
	private void watchSystemBarsLegacy() {
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
			return;
		}
		final View decorView = getWindow().getDecorView();
		decorView.setOnSystemUiVisibilityChangeListener(visibility -> {
			Log.i(TAG, "System bar visibility changed: " + Integer.toHexString(visibility));
			reportedSystemUiVisibility = visibility;
			if (hiddenBarsShown() != 0) {
				checkSystemBarsLegacy();
			}
		});
	}

	// Checks in a while that the bars we want hidden are, and hides them again if not. Needed after each time we
	// hide them, since the listener isn't called if they just stay visible.
	private void checkSystemBarsLegacy() {
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
			return;
		}
		View decorView = getWindow().getDecorView();
		decorView.removeCallbacks(rehideSystemBars);
		if (statusBarsHidden || navigationBarsHidden) {
			decorView.postDelayed(rehideSystemBars, 500);
		}
	}

	// The flags of the bars we want hidden that the system last reported as shown.
	@SuppressWarnings("deprecation")
	private int hiddenBarsShown() {
		int hideFlags = (navigationBarsHidden ? View.SYSTEM_UI_FLAG_HIDE_NAVIGATION : 0) | (statusBarsHidden ? View.SYSTEM_UI_FLAG_FULLSCREEN : 0);
		return hideFlags & ~reportedSystemUiVisibility;
	}

	@SuppressWarnings("deprecation")
	private void rehideSystemBars() {
		if (isDestroyed() || !hasWindowFocus()) {
			// onWindowFocusChanged makes this check again when we get focus back.
			return;
		}
		// Hidden again since (by a focus change, or our own clear-and-set below).
		if (hiddenBarsShown() == 0) {
			return;
		}
		if (rehideAttempts >= MAX_REHIDE_ATTEMPTS) {
			Log.w(TAG, "System bars still shown (visibility " + Integer.toHexString(reportedSystemUiVisibility) + "), giving up hiding them");
			return;
		}
		rehideAttempts++;
		Log.i(TAG, "System bars we hid are shown (visibility " + Integer.toHexString(reportedSystemUiVisibility) + "), hiding them again");
		View decorView = getWindow().getDecorView();
		int hideFlags = (navigationBarsHidden ? View.SYSTEM_UI_FLAG_HIDE_NAVIGATION : 0) | (statusBarsHidden ? View.SYSTEM_UI_FLAG_FULLSCREEN : 0);
		int flags = decorView.getSystemUiVisibility();
		if ((flags & hideFlags) == hideFlags) {
			// Our flags still say hidden, so setting them again wouldn't reach the window manager (the view only
			// reports changes). Clear them, and set them again after the next layout.
			decorView.setSystemUiVisibility(flags & ~hideFlags);
			decorView.postDelayed(updateSystemUiVisibilityRunnable, 100);
			return;
		}
		updateSystemUiVisibility();
	}

	// Makes this the activity that owns the native side.
	private void takeOver() {
		activityNumber = ++activityCounter;
		PpssppActivity previous = currentActivity.get();
		currentActivity = new WeakReference<>(this);
		if (previous == null) {
			Log.i(TAG, "Activity #" + activityNumber + " created" + (initialized ? ", adopting the native side left running" : ""));
		} else if (previous.isDestroyed()) {
			Log.i(TAG, "Activity #" + activityNumber + " replaces #" + previous.activityNumber + ", which is destroyed");
		} else {
			// The finish() and quick relaunch case. Fine, but the old one's lifecycle calls from here on are worth seeing.
			Log.w(TAG, "Activity #" + activityNumber + " replaces #" + previous.activityNumber + ", which is still alive (finishing: " + previous.isFinishing() + ")");
		}
	}

	private boolean isCurrent() {
		return currentActivity.get() == this;
	}

	// True if this activity owns the native side, otherwise logs that it skipped what.
	private boolean checkCurrent(String what) {
		if (isCurrent()) {
			return true;
		}
		PpssppActivity current = currentActivity.get();
		Log.w(TAG, "Activity #" + activityNumber + ": skipping " + what + ", " + (current != null ? "#" + current.activityNumber : "no activity") + " owns the native side now");
		return false;
	}

	// Starts the native render loop thread, which owns the graphics context and its surface.
	public native boolean runRenderLoop(Surface surface);
	// Tells the render loop thread to exit, so we can restart it.
	public native void requestExitRenderLoop();

	@Override
	protected void onSaveInstanceState(@NonNull Bundle outState) {
		if (displayXR != null) { displayXR.saveState(outState); }
		super.onSaveInstanceState(outState);
	}

	@Override
	public void onCreate(Bundle savedInstanceState) {
		super.onCreate(savedInstanceState);

		if (BuildConfig.DEBUG) {
			// Logs unclosed streams/cursors, unregistered receivers and leaked activities (tag StrictMode).
			StrictMode.VmPolicy.Builder vmPolicy = new StrictMode.VmPolicy.Builder()
				.detectLeakedClosableObjects()
				.detectLeakedRegistrationObjects()
				.detectLeakedSqlLiteObjects()
				.detectActivityLeaks()
				.penaltyLog();
			if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
				vmPolicy.detectContentUriWithoutPermission();
			}
			StrictMode.setVmPolicy(vmPolicy.build());
		}

		if (m_hasNoNativeBinary) {
			// Nothing else gets set up, so everything else that Android calls has to check for this too
			// or we'll crash before the user gets to read the message.
			AlertDialog.Builder builder = new AlertDialog.Builder(this);
			builder.setMessage("The native part of PPSSPP for ABI " + Build.CPU_ABI + " is missing. Try downloading an official build?")
				.setTitle("Error starting PPSSPP")
				.setPositiveButton("OK", (dialog, which) -> finish())
				.setOnCancelListener(dialog -> finish())
				.show();
			return;
		}

		takeOver();

		WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
		watchSystemBarsLegacy();

		// In case app launched from homescreen shortcut, get shortcut parameter
		// using Intent extra string. Intent extra will be null if launch normal
		// (from app drawer or file explorer).
		String shortcutParam = parseIntent(getIntent());
		if (shortcutParam != null) {
			Log.i(TAG, "Found Shortcut Parameter in data, passing on: " + shortcutParam);
			setShortcutParam(shortcutParam);
		}
		// So its file grant is kept (see ContentUri.manageUriGrants).
		ContentUri.queueShortcutUri(this, getIntent().getStringExtra(SHORTCUT_EXTRA_KEY));

		String achievementsHostOverride = AchievementsHostOverrideReceiver.getAchievementsHostOverride(this);
		if (achievementsHostOverride != null && !achievementsHostOverride.isEmpty()) {
			NativeApp.setAchievementsHostOverride(achievementsHostOverride);
			Log.i(TAG, "Found achievements host override");
		}

		Log.i(TAG, "onCreate begin");

		sensorThread = new HandlerThread("Sensors");
		sensorThread.start();
		sensorHandler = new Handler(sensorThread.getLooper());
		sensorHandler.post(() -> {
			mSensorManager = (SensorManager)getSystemService(Activity.SENSOR_SERVICE);
			if (mSensorManager == null) {
				return;
			}
			mAccelerometer = mSensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
			mGyroscope = mSensorManager.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
			String sensors = (mAccelerometer != null ? "1" : "0") + ":" + (mGyroscope != null ? "1" : "0");
			Log.i(TAG, "Sensors (accelerometer:gyro): " + sensors);
			NativeApp.sendMessageFromJava("sensors", sensors);
		});

		surfaceManager = new NativeSurfaceManager(this);
		TextRenderer.init(this);
		shuttingDown = false;
		registerCallbacks();

		// This calls NativeApp.setDisplayParameters. Make sure that's done early in order
		// to be able to set defaults when loading config for the first time. Like figuring out
		// whether to start at 1x or 2x.
		surfaceManager.updateDisplayMeasurements();

		initActivityServices();

		// On the first run, the shortcut parameter is passed to NativeApp.init in here.
		final boolean firstRun = !initialized;
		if (!initialized) {
			Initialize();
			initialized = true;
		}

		PowerSaveModeReceiver.register(this);

		// OK, config should be initialized, we can query for screen rotation.
		updateScreenRotation("onCreate");
		updateSustainedPerformanceMode();

		setVolumeControlStream(AudioManager.STREAM_MUSIC);

		updateAudioFocus(this.audioManager, this.audioFocusChangeListener);
		NativeApp.audioInit();

		updateSystemUiVisibility();

		mSurfaceView = new NativeSurfaceView(this);
		displayXR = new DisplayXRSupport(this, mSurfaceView, savedInstanceState);
		surfaceManager.setSurfaceView(mSurfaceView);
		setInsetsListener(mSurfaceView);
		setContentView(mSurfaceView);

		// The render loop thread will be started once we get a surface.

		// A recreate (savedInstanceState set) gets the same intent back, which was already acted on.
		if (!firstRun && savedInstanceState == null && shortcutParam != null && !shortcutParam.isEmpty()) {
			// The native side is already up, so it didn't see this through NativeApp.init.
			Log.i(TAG, "Got shortcutParam in onCreate on secondary run: " + shortcutParam);
			NativeApp.sendMessageFromJava("shortcutParam", shortcutParam);
		}

		// Set up the back key handling to be future-compatible
		OnBackPressedCallback callback = new OnBackPressedCallback(true) {
			// Note: For "pretty" back handling internally, we could handle things like handleOnBackProgressed etc
			// if we want to implement our own back previews.
			@Override
			public void handleOnBackPressed() {
				if (NativeApp.isAtTopLevel()) {
					// Pass through to normal logic, allowing backing out of the main screen.
					// The setEnabled dance seems to be the normal way of handling this, to avoid recursive loops.
					setEnabled(false);
					getOnBackPressedDispatcher().onBackPressed();
					setEnabled(true);
				} else {
					// Pass straight into the native code.
					NativeApp.keyDown(NativeApp.DEVICE_ID_DEFAULT, KeyEvent.KEYCODE_BACK, false);
					NativeApp.keyUp(NativeApp.DEVICE_ID_DEFAULT, KeyEvent.KEYCODE_BACK);
				}
			}
		};

		// Add the callback to the dispatcher
		getOnBackPressedDispatcher().addCallback(this, callback);

		inputDeviceListener =
			new InputManager.InputDeviceListener() {
				@Override
				public void onInputDeviceAdded(int deviceId) {
					Log.i(TAG, "onInputDeviceAdded");
					addInputDevice(deviceId);
				}

				@Override
				public void onInputDeviceRemoved(int deviceId) {
					Log.i(TAG, "onInputDeviceRemoved");
					removeInputDevice(deviceId);
				}

				@Override
				public void onInputDeviceChanged(int deviceId) {
					InputDevice device = InputDevice.getDevice(deviceId);
					if (device == null) {
						return;
					}
					for (InputDeviceState input : inputPlayers) {
						if (input.getDevice().getId() == deviceId) {
							input.updateDevice(device);
							return;
						}
					}
				}
			};

		Log.i(TAG, "onCreate end");
	}

	private void addInputDevice(int deviceId) {
		InputDevice device = InputDevice.getDevice(deviceId);
		if (device == null) {
			Log.i(TAG, "BAD: Invalid device id");
			return;
		}

		for (InputDeviceState input : inputPlayers) {
			if (input.getDevice().getId() == deviceId) {
				Log.i(TAG, "Unexpected: Device already registered");
				return;
			}
		}

		// None was found, just add it.
		InputDeviceState state = new InputDeviceState(device, true);
		inputPlayers.add(state);
		Log.i(TAG, "Input player registered on connect: desc = " + device.getDescriptor());
	}

	private void removeInputDevice(int deviceId) {
		for (int i = 0; i < inputPlayers.size(); i++) {
			InputDeviceState state = inputPlayers.get(i);
			if (state.getDevice().getId() == deviceId) {
				Log.i(TAG, "Input device removed: " + state.getDevice().getName());

				// Notifies the native side, and releases whatever the device was holding down.
				state.Disconnect();
				inputPlayers.remove(i);
				break;
			}
		}
	}

	private static boolean containsId(int[] ids, int id) {
		for (int i : ids) {
			if (i == id) {
				return true;
			}
		}
		return false;
	}

	// The input device listener isn't registered while we're stopped, so catch up on what it missed.
	// A controller that disconnected and came back has a new ID, so it's both removed and added.
	private void syncInputDevicesAfterStop() {
		if (inputDeviceIdsAtStop == null) {
			return;
		}
		final int[] ids = InputDevice.getDeviceIds();
		for (InputDeviceState input : new ArrayList<>(inputPlayers)) {
			final int id = input.getDevice().getId();
			if (!containsId(ids, id)) {
				removeInputDevice(id);
			}
		}
		for (int id : ids) {
			if (!containsId(inputDeviceIdsAtStop, id)) {
				addInputDevice(id);
			}
		}
		inputDeviceIdsAtStop = null;
	}

	// When we lose focus, are stopped or the render loop goes away, the real releases might not reach the
	// native side.
	private void releaseAllInput() {
		for (InputDeviceState input : inputPlayers) {
			input.releaseAll();
		}
	}

	@Override
	public void onWindowFocusChanged(boolean hasFocus) {
		Log.i(TAG, "onWindowFocusChanged");
		super.onWindowFocusChanged(hasFocus);
		if (m_hasNoNativeBinary) {
			return;
		}
		if (hasFocus) {
			rehideAttempts = 0;
		} else {
			releaseAllInput();
		}
		updateSustainedPerformanceMode();
		updateSystemUiVisibility();
	}

	private void applyFrameRate(Surface surface, float frameRateHz) {
		Log.i(TAG, "applyFramerate");
		if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R)
			return;
		if (surface != null) {
			try {
				int method = NativeApp.getDisplayFramerateMode();
				if (method > 0) {
					Log.i(TAG, "Setting desired framerate to " + frameRateHz + " Hz method=" + method);
					switch (method) {
						case 1:
							surface.setFrameRate(frameRateHz, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
							break;
						case 2:
							surface.setFrameRate(frameRateHz, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
							break;
						case 3:
							if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
								surface.setFrameRate(frameRateHz, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE, Surface.CHANGE_FRAME_RATE_ALWAYS);
							}
							break;
						default:
							break;
					}

				}
			} catch (Exception e) {
				Log.e(TAG, "Failed to request framerate: " + e);
			}
		}
	}

	private void setInsetsListener(SurfaceView surfaceView) {
		ViewCompat.setOnApplyWindowInsetsListener(surfaceView, (v, insets) -> {
			updateInsets(insets);  // replace your updateInsets() to support WindowInsetsCompat
			return insets;               // or WindowInsetsCompat.CONSUMED if you want to stop propagation
		});
	}

	private void updateInsets(WindowInsetsCompat insetCompat) {
		if (insetCompat == null) {
			return;
		}
		DisplayCutoutCompat cutout = insetCompat.getDisplayCutout();
		boolean hasCameraCutout = cutout != null && !cutout.getBoundingRects().isEmpty();
		int types = WindowInsetsCompat.Type.captionBar() | WindowInsetsCompat.Type.displayCutout();
		if (!statusBarsHidden) {
			types |= WindowInsetsCompat.Type.statusBars();
		}
		if (!navigationBarsHidden) {
			types |= WindowInsetsCompat.Type.navigationBars();
		}
		Insets insets = insetCompat.getInsets(types);
		int left = insets.left;
		int right = insets.right;
		int top = insets.top;
		int bottom = insets.bottom;
		// Where the navigation bar is when shown, which it is for a while after a swipe from the edge even when hidden.
		Insets navBar = insetCompat.getInsetsIgnoringVisibility(WindowInsetsCompat.Type.navigationBars());
		NativeApp.sendMessageFromJava("safe_insets", left + ":" + right + ":" + top + ":" + bottom + ":" + (hasCameraCutout ? 1 : 0)
			+ ":" + navBar.left + ":" + navBar.right + ":" + navBar.top + ":" + navBar.bottom);
	}

	public void notifySurface(Surface surface) {
		mSurface = surface;

		if (!initialized) {
			Log.e(TAG, "notifySurface: Saving surface, but can't start/stop threads while not initialized");
			return;
		}

		// If we got a surface, this starts the thread.
		if (mSurface != null) {
			// applyFramerate is called in here.
			Log.i(TAG, "notifySurface: got surface, starting thread.");
			startRenderLoopThread();
		} else {
			// The surface must not be touched once surfaceDestroyed returns. This is what normally stops the
			// render loop; onStop does it too, for a stopped activity that keeps its surface.
			Log.i(TAG, "notifySurface: Surface is gone, making sure the render thread is too.");
			joinRenderLoopThread();
		}
		updateSustainedPerformanceMode();
	}

	// Shows the game on a presentation display (like a TV on HDMI), if there's one, the backend can draw
	// to a second surface (Vulkan) and the setting says so. Otherwise Android mirrors the phone there.
	private void updateExternalDisplay() {
		Display display = null;
		DisplayManager displayManager = (DisplayManager)getSystemService(Context.DISPLAY_SERVICE);
		// The display we're on (in desktop windowing, that can be the external one). Not the device's main one.
		int ownDisplayId = getWindowManager().getDefaultDisplay().getDisplayId();
		Display[] presentationDisplays = displayManager.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION);
		if (externalDisplayWatched && "1".equals(NativeApp.queryConfig("externalDisplayOutput"))) {
			for (Display candidate : presentationDisplays) {
				if (candidate.getDisplayId() != ownDisplayId && whyNotATv(candidate) == null) {
					display = candidate;
					break;
				}
			}
		}
		describeDisplays(displayManager.getDisplays(), presentationDisplays, ownDisplayId, display);
		if (externalDisplayPresentation != null && (display == null || !externalDisplayPresentation.isShowing() || externalDisplayPresentation.getDisplay().getDisplayId() != display.getDisplayId())) {
			dismissExternalDisplay();
		}
		if (externalDisplayPresentation != null || display == null) {
			return;
		}
		Log.i(TAG, "Showing the game on display " + display.getDisplayId() + " (" + display.getName() + ")");
		ExternalDisplayPresentation presentation = new ExternalDisplayPresentation(this, display);
		presentation.setOnDismissListener(dialog -> {
			// Dismissed by the system, which some display changes (like a mode switch) do. Show it again if it should be.
			if (externalDisplayPresentation == presentation) {
				externalDisplayPresentation = null;
				new Handler(Looper.getMainLooper()).post(this::updateExternalDisplay);
			}
		});
		try {
			presentation.show();
			externalDisplayPresentation = presentation;
		} catch (RuntimeException e) {
			// InvalidDisplayException and BadTokenException, and on some Android 13 MediaTek devices, a RuntimeException
			// ("bad array lengths") from the window manager's binder call.
			Log.w(TAG, "Couldn't show the game on display " + display.getDisplayId() + ": " + e);
		}
	}

	// Display.getType()'s values. It's hidden API, so reading it can fail: getDisplayType returns -1 then.
	private static final int DISPLAY_TYPE_INTERNAL = 1;
	private static final int DISPLAY_TYPE_EXTERNAL = 2;
	private static final int DISPLAY_TYPE_WIFI = 3;
	private static final int DISPLAY_TYPE_OVERLAY = 4;
	private static final int DISPLAY_TYPE_VIRTUAL = 5;

	private static int getDisplayType(Display display) {
		try {
			Object type = Display.class.getMethod("getType").invoke(display);
			return type instanceof Integer ? (Integer)type : -1;
		} catch (Exception e) {
			return -1;
		}
	}

	private static String displayTypeName(int type) {
		switch (type) {
		case 0: return "UNKNOWN";
		case DISPLAY_TYPE_INTERNAL: return "INTERNAL";
		case DISPLAY_TYPE_EXTERNAL: return "EXTERNAL";
		case DISPLAY_TYPE_WIFI: return "WIFI";
		case DISPLAY_TYPE_OVERLAY: return "OVERLAY";
		case DISPLAY_TYPE_VIRTUAL: return "VIRTUAL";
		case -1: return "?";
		default: return Integer.toString(type);
		}
	}

	// Why the game shouldn't move to this presentation display by itself, or null if it should.
	private static String whyNotATv(Display display) {
		int type = getDisplayType(display);
		if (type == DISPLAY_TYPE_INTERNAL) {
			return "built in";
		}
		// Made by an app or the system (screen recording, casting to an app), not a screen.
		if (type == DISPLAY_TYPE_VIRTUAL) {
			return "virtual";
		}
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
			// A second screen that's part of the device (a dual-screen handheld's, a cover screen).
			DeviceProductInfo info = display.getDeviceProductInfo();
			if (info != null && info.getConnectionToSinkType() == DeviceProductInfo.CONNECTION_TO_SINK_BUILT_IN) {
				return "built in";
			}
			// A TV or monitor on a cable has product info, from its EDID. Wireless and simulated displays have none.
			if (info == null && type != DISPLAY_TYPE_WIFI && type != DISPLAY_TYPE_OVERLAY) {
				return "no product info";
			}
		}
		// A 4:3 or squarer display is a handheld's second screen. TVs and monitors are 16:9 or 16:10.
		DisplayMetrics metrics = new DisplayMetrics();
		display.getRealMetrics(metrics);
		int longSide = Math.max(metrics.widthPixels, metrics.heightPixels);
		int shortSide = Math.min(metrics.widthPixels, metrics.heightPixels);
		if (shortSide <= 0 || (float)longSide / (float)shortSide < 1.5f) {
			return "too square for a TV";
		}
		// Last, so the log says if a rule above catches it.
		if (isExternalDisplayBlocked()) {
			return "blocked on this device";
		}
		return null;
	}

	// Devices that report presentation displays that aren't TVs. AYN's handhelds: the Thor's second screen, and
	// one on the Odin 2 Max, which has no second screen (#23311). The setting is hidden on these.
	private static boolean isExternalDisplayBlocked() {
		return "AYN".equalsIgnoreCase(Build.MANUFACTURER);
	}

	// One line per display, for System Information and the log, with what we made of it.
	private void describeDisplays(Display[] displays, Display[] presentationDisplays, int ownDisplayId, Display chosen) {
		StringBuilder sb = new StringBuilder();
		for (Display d : displays) {
			DisplayMetrics metrics = new DisplayMetrics();
			d.getRealMetrics(metrics);
			sb.append('#').append(d.getDisplayId()).append(" \"").append(d.getName()).append("\" ");
			sb.append(metrics.widthPixels).append('x').append(metrics.heightPixels);
			sb.append(String.format(Locale.ROOT, " %.2fHz", d.getRefreshRate()));
			sb.append(" type=").append(displayTypeName(getDisplayType(d)));
			sb.append(String.format(Locale.ROOT, " flags=0x%x", d.getFlags()));
			if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
				DeviceProductInfo info = d.getDeviceProductInfo();
				if (info == null) {
					sb.append(" product=none");
				} else {
					sb.append(" product=\"").append(info.getName()).append("\" pnp=").append(info.getManufacturerPnpId());
					sb.append(" sink=").append(info.getConnectionToSinkType());
				}
			}
			boolean presentation = false;
			for (Display p : presentationDisplays) {
				if (p.getDisplayId() == d.getDisplayId()) {
					presentation = true;
					break;
				}
			}
			sb.append(": ");
			if (d.getDisplayId() == ownDisplayId) {
				sb.append("ours");
			} else if (!presentation) {
				sb.append("not a presentation display");
			} else if (chosen != null && chosen.getDisplayId() == d.getDisplayId()) {
				sb.append("game shown here");
			} else {
				String why = whyNotATv(d);
				sb.append(why != null ? "skipped, " + why : "would get the game");
			}
			sb.append('\n');
		}
		String description = sb.toString();
		if (!description.equals(lastDisplayDescription)) {
			lastDisplayDescription = description;
			Log.i(TAG, "Displays:\n" + description);
			NativeApp.setDisplayList(description);
		}
	}

	private void dismissExternalDisplay() {
		// Cleared first, so its dismiss listener knows it was us.
		ExternalDisplayPresentation presentation = externalDisplayPresentation;
		externalDisplayPresentation = null;
		if (presentation != null) {
			presentation.dismiss();
		}
	}

	// The render loop thread (EmuThread) is now spawned from the native side.
	protected void startRenderLoopThread() {
		synchronized (PpssppActivity.class) {
			if (mSurface == null) {
				Log.i(TAG, "Activity #" + activityNumber + ": not starting the render loop yet, no surface");
				return;
			}
			if (!checkCurrent("starting the render loop")) {
				return;
			}
			if (renderLoopRunning) {
				if (renderLoopActivity == activityNumber) {
					Log.i(TAG, "Activity #" + activityNumber + ": render loop already running, surface changed in place");
					return;
				}
				// The previous activity should have stopped it when it finished or lost its surface.
				Log.e(TAG, "Activity #" + activityNumber + ": the render loop is still running on #" + renderLoopActivity + "'s surface. Stopping it first.");
				requestExitRenderLoop();
				renderLoopRunning = false;
			}

			Log.i(TAG, "Activity #" + activityNumber + ": starting the render loop");
			applyFrameRate(mSurface, 60.0f);
			renderLoopRunning = runRenderLoop(mSurface);
			renderLoopActivity = activityNumber;
		}
	}

	// Stops the render loop if it's running on this activity's surface. Waits until the thread has exited.
	private void joinRenderLoopThread() {
		synchronized (PpssppActivity.class) {
			if (!renderLoopRunning) {
				return;
			}
			if (renderLoopActivity != activityNumber) {
				// After a finish() and a quick relaunch, the old activity's surface goes away late, with the
				// loop already running on the new one's.
				Log.i(TAG, "Activity #" + activityNumber + ": leaving the render loop alone, it's running on #" + renderLoopActivity + "'s surface");
				return;
			}
			Log.i(TAG, "Activity #" + activityNumber + ": stopping the render loop");
			// The native side ignores input without a render loop.
			releaseAllInput();
			requestExitRenderLoop();
			renderLoopRunning = false;
		}
	}

	@Override
	protected void onDestroy() {
		super.onDestroy();
		if (m_hasNoNativeBinary) {
			return;
		}
		Log.i(TAG, "onDestroy begin");

		View decorView = getWindow().getDecorView();
		decorView.removeCallbacks(rehideSystemBars);
		decorView.removeCallbacks(updateSystemUiVisibilityRunnable);

		mSurfaceView = null;
		mSurface = null;

		if (sensorThread != null) {
			// After the unregister that onStop posted.
			sensorThread.quitSafely();
			sensorThread = null;
			sensorHandler = null;
		}

		// Probably vain attempt to help the garbage collector...
		audioFocusChangeListener = null;
		audioManager = null;

		if (displayXR != null) {
			displayXR.close();
			displayXR = null;
		}
		surfaceManager.setSurfaceView(null);
		// Otherwise its window leaks, and its request is never answered. Dismissing answers it as cancelled.
		for (AlertDialog dlg : new ArrayList<>(inputDialogs)) {
			dlg.dismiss();
		}
		inputDialogs.clear();

		// After finish(), Android is free to deliver onDestroy late, after it has already created and resumed a
		// new activity if the user was quick to relaunch. That one found initialized still set and adopted the
		// native state, so shutting down here would pull the audio and the graphics context out from under it.
		// (recreate() is not affected, it destroys the old activity before creating the new one.)
		if (checkCurrent("shutting down audio and the native side in onDestroy")) {
			if (shuttingDown) {
				// TODO: Can we ensure that the GL thread has stopped rendering here?
				// I've seen crashes that seem to indicate that sometimes it hasn't...
				// Only now, since the audio state holds the microphone's, which the next activity needs
				// while the native side (and the game using the mic) keeps running.
				NativeApp.audioShutdown();
				Log.i(TAG, "in onDestroy, shutting down. Calling NativeApp.shutdown().");
				NativeApp.shutdown();
				unregisterCallbacks();
				initialized = false;
			} else if (!isChangingConfigurations()) {
				// Backed out of, or destroyed by the system, with the native side left running for the next
				// activity. Until that one registers, the native side mustn't keep this one alive or call it.
				Log.i(TAG, "in onDestroy, but not shutting down. Letting go of the activity.");
				unregisterCallbacks();
			} else {
				Log.i(TAG, "in onDestroy, but not shutting down.");
			}
		}
		// Really ugly workaround for VR issues when PPSSPP restarts. A graphics restart is fine, since the
		// native shutdown takes OpenXR down too and the new activity sets it up again.
		if (isVRDevice() && !restarting) {
			// onStop only asked for the streams to close. Wait for that, or exit's static destructors can run under it.
			if (initialized) {
				NativeApp.audioShutdown();
			}
			System.exit(0);
		}
		Log.i(TAG, "onDestroy end");
	}

	// Emulation, audio and input follow visibility (onStart/onStop) rather than focus (onPause/onResume): a
	// permission dialog on top, or the other app of a split screen having focus, leaves the game on screen,
	// and it should keep running and playing. The render loop is really owned by the surface (notifySurface),
	// which normally goes away with the visibility anyway.
	@Override
	protected void onStart() {
		super.onStart();
		if (m_hasNoNativeBinary) {
			return;
		}
		Log.i(TAG, "onStart begin");

		// A replaced activity shouldn't be started again, but if it is, the native side isn't its to resume.
		if (checkCurrent("resuming audio and location in onStart")) {
			if (mLocationHelper != null) {
				mLocationHelper.resume();
			}
			NativeApp.resume();
		}
		updateAudioFocus(this.audioManager, this.audioFocusChangeListener);
		if (sensorHandler != null) {
			final Handler handler = sensorHandler;
			handler.post(() -> {
				if (mAccelerometer != null) {
					mSensorManager.registerListener(this, mAccelerometer, SensorManager.SENSOR_DELAY_GAME, handler);
				}
				if (mGyroscope != null) {
					mSensorManager.registerListener(this, mGyroscope, SensorManager.SENSOR_DELAY_GAME, handler);
				}
			});
		}

		InputManager inputManager = (InputManager)getSystemService(Context.INPUT_SERVICE);
		inputManager.registerInputDeviceListener(inputDeviceListener, null);
		syncInputDevicesAfterStop();

		if (checkCurrent("showing the game on a second display")) {
			// For the message on the TV while we're in the menus, "In menus on <the name>".
			if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N_MR1) {
				NativeApp.setDeviceName(Settings.Global.getString(getContentResolver(), Settings.Global.DEVICE_NAME));
			}
			DisplayManager displayManager = (DisplayManager)getSystemService(Context.DISPLAY_SERVICE);
			displayManager.registerDisplayListener(displayListener, null);
			externalDisplayWatched = true;
			updateExternalDisplay();
		}

		// In case the surface outlived the stop. Otherwise this waits for surfaceCreated.
		startRenderLoopThread();
		Log.i(TAG, "onStart end");
	}

	@Override
	protected void onStop() {
		super.onStop();
		if (m_hasNoNativeBinary) {
			return;
		}
		Log.i(TAG, "onStop begin");

		InputManager inputManager = (InputManager)getSystemService(Context.INPUT_SERVICE);
		inputManager.unregisterInputDeviceListener(inputDeviceListener);
		inputDeviceIdsAtStop = InputDevice.getDeviceIds();
		releaseAllInput();

		// Before the render thread stops, so it can let go of the second display's surface.
		DisplayManager displayManager = (DisplayManager)getSystemService(Context.DISPLAY_SERVICE);
		displayManager.unregisterDisplayListener(displayListener);
		externalDisplayWatched = false;
		dismissExternalDisplay();

		// Normally surfaceDestroyed has done this already, but not every device destroys the surface of a
		// stopped activity, and an invisible game shouldn't keep running.
		joinRenderLoopThread();

		if (sensorHandler != null) {
			sensorHandler.post(() -> {
				if (mSensorManager != null) {
					mSensorManager.unregisterListener(this);
				}
			});
		}
		loseAudioFocus(this.audioManager, this.audioFocusChangeListener);

		if (mSurfaceView != null) {
			mSurfaceView.onActivityStopped();
		}

		// After a finish() and a quick relaunch, this comes after the new activity's onStart, and the audio and
		// the location updates are its now.
		if (checkCurrent("pausing audio and location in onStop")) {
			Log.i(TAG, "Calling NativeApp.pause...");
			NativeApp.pause();
			if (mLocationHelper != null) {
				mLocationHelper.pause();
			}
		}
		Log.i(TAG, "onStop end");
	}

	@Override
	protected void onPause() {
		super.onPause();
		if (m_hasNoNativeBinary) {
			return;
		}
		Log.i(TAG, "onPause begin");
		if (isFinishing()) {
			// Gone for good. A quick relaunch creates the next activity before this one's onStop, and the
			// render thread has to be free for it by then.
			Log.i(TAG, "Finishing, joining render thread...");
			joinRenderLoopThread();
		}
		// The camera goes to whichever app has focus.
		if (mCameraHelper != null) {
			Log.i(TAG, "Calling mCameraHelper.pause");
			mCameraHelper.pause();
		}
		if (displayXR != null) {
			displayXR.pause();
		}
		Log.i(TAG, "onPause end");
	}

	@Override
	protected void onResume() {
		super.onResume();
		if (m_hasNoNativeBinary) {
			return;
		}
		Log.i(TAG, "onResume begin");

		updateSustainedPerformanceMode();
		updateSystemUiVisibility();

		// OK, config should be initialized, we can query for screen rotation.
		updateScreenRotation("onResume");

		if (mCameraHelper != null) {
			mCameraHelper.resume();
		}
		if (displayXR != null) {
			displayXR.resume();
		}
		Log.i(TAG, "onResume end");
	}

	void refreshDisplayXRSurface() {
		if (surfaceManager != null) {
			surfaceManager.refreshSize();
		}
	}

	// Sensor management
	@Override
	public void onAccuracyChanged(Sensor sensor, int arg1) {}

	@Override
	public void onSensorChanged(SensorEvent event) {
		switch (event.sensor.getType()) {
		case Sensor.TYPE_ACCELEROMETER:
			NativeApp.accelerometer(event.values[0], event.values[1], event.values[2]);
			break;
		case Sensor.TYPE_GYROSCOPE:
			NativeApp.gyroscope(event.values[0], event.values[1], event.values[2], event.timestamp);
			break;
		}
	}

	@Override
	public void onConfigurationChanged(@NonNull Configuration newConfig) {
		super.onConfigurationChanged(newConfig);
		Log.i(TAG, "onConfigurationChanged: orientation=" + newConfig.orientation + " density=" + newConfig.densityDpi
			+ " screen=" + newConfig.screenWidthDp + "x" + newConfig.screenHeightDp + "dp");
		if (m_hasNoNativeBinary) {
			return;
		}
		// The surface size change that comes with it is what actually updates the native side.
		rehideAttempts = 0;
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
			// This re-measures the display, so the density check below sees the new value.
			updateSystemUiVisibility(newConfig.orientation);
		} else {
			// This can be called in the middle of the window's layout (ViewRootImpl.performTraversals), and the view
			// flags that hide the bars don't reach the system if they change then. The bars stayed visible when
			// starting with the screen locked to landscape from a launcher in portrait.
			new Handler(Looper.getMainLooper()).post(updateSystemUiVisibilityRunnable);
			surfaceManager.updateDisplayMeasurements();
		}
		// A density change doesn't resize the surface, so it needs separate handling.
		surfaceManager.densityChanged();
	}

	@Override
	public void onMultiWindowModeChanged(boolean isInMultiWindowMode, @NonNull Configuration newConfig) {
		// onConfigurationChanged not called on multi-window change
		Log.i(TAG, "onMultiWindowModeChanged: isInMultiWindowMode = " + isInMultiWindowMode);
		super.onMultiWindowModeChanged(isInMultiWindowMode, newConfig);
		if (m_hasNoNativeBinary) {
			return;
		}
		// Also re-measures the display.
		updateSystemUiVisibility(newConfig.orientation);
	}

	// keep this static so we can call this even if we don't
	// instantiate NativeAudioPlayer
	public static void updateAudioFocus(AudioManager audioManager, AudioFocusChangeListener focusChangeListener) {
		if (audioManager == null) {
			// Not supported on this device, we logged in init.
			return;
		}
		// Each request and abandon is a binder call to the audio service, which has been slow enough to ANR, so only
		// make them when the state changes.
		if (NativeApp.queryConfig("audioMixWithOthers").equals("0")) {
			// Shouldn't mix with others - take over.
			if (!focusChangeListener.requested) {
				Log.i(TAG, "Taking audio focus");
				audioManager.requestAudioFocus(focusChangeListener, AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN);
				focusChangeListener.requested = true;
			}
		} else {
			// Mix with others - abandon focus so we don't kick others out.
			loseAudioFocus(audioManager, focusChangeListener);
		}
	}

	// keep this static so we can call this even if we don't
	// instantiate NativeAudioPlayer
	public static void loseAudioFocus(AudioManager audioManager, AudioFocusChangeListener focusChangeListener) {
		if (audioManager != null && focusChangeListener != null && focusChangeListener.requested) {
			Log.i(TAG, "Abandoning audio focus");
			audioManager.abandonAudioFocus(focusChangeListener);
			focusChangeListener.requested = false;
		}
	}

	private InputDeviceState getInputDeviceState(InputEvent event) {
		InputDevice device = event.getDevice();
		if (device == null) {
			return null;
		}

		// Match by ID - InputDevice objects get replaced after device configuration changes, so after one of
		// those, comparing references would register the same device again.
		final int id = device.getId();
		for (InputDeviceState input : inputPlayers) {
			if (input.getDevice().getId() == id) {
				// The listener doesn't hear about changes while we're stopped, so check here too.
				input.updateDevice(device);
				return input;
			}
		}

		// None was found, just add and return it.
		InputDeviceState state = new InputDeviceState(device, false);
		inputPlayers.add(state);
		Log.i(TAG, "Input player post-registered: desc = " + device.getDescriptor());
		return state;
	}

	protected String getInputDeviceDebugString() {
		StringBuilder buffer = new StringBuilder();
		// Called from the render thread, while the UI thread can add and remove devices. A debug string
		// isn't worth locking every input event for, and an exception escaping to native kills the app.
		try {
			for (InputDeviceState input : inputPlayers) {
				buffer.append(input.getDebugString());
			}
		} catch (RuntimeException e) {
			return "(devices changing)";
		}
		if (buffer.length() == 0) {
			return "(no devices)";
		}
		return buffer.toString();
	}

	// We grab the keys before onKeyDown/... even see them. This is also better because it lets us
	// distinguish devices.
	@Override
	public boolean dispatchKeyEvent(KeyEvent event) {
		if (m_hasNoNativeBinary) {
			return super.dispatchKeyEvent(event);
		}
		// Log.d(TAG, "key event source: " + event.getSource());
		if (NativeApp.isFromSource(event, InputDevice.SOURCE_MOUSE)) {
			Log.i(TAG, "Forwarding key event from mouse: " + event.getKeyCode() + " useModernB2: " + useModernMouseEventsB2);
			if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && !useModernMouseEventsB2) {
				// Probably a right click
				switch (event.getAction()) {
					case KeyEvent.ACTION_DOWN:
						NativeApp.mouse(-1, -1, 2, 1);
						break;
					case KeyEvent.ACTION_UP:
						NativeApp.mouse(-1, -1, 2, 2);
						break;
				}
			}
			return true;
		}

		InputDeviceState state = getInputDeviceState(event);
		if (state == null) {
			return super.dispatchKeyEvent(event);
		}

		// Let's let back and menu through to dispatchKeyEvent.
		boolean passThrough = false;

		int sources = event.getSource();

		// Is this really only for the Xperia Play special handling in OnKeyDown?
		// And if so, can we just handle it here instead?
		switch (event.getKeyCode()) {
			case KeyEvent.KEYCODE_BACK:
				passThrough = true;
				break;
			default:
				break;
		}

		// Don't passthrough back button if from gamepad.
		// XInput device on Android returns source 1281 or 0x501, which equals GAMEPAD | KEYBOARD.
		// Shield Remote returns 769 or 0x301 which equals DPAD | KEYBOARD.

		if (InputDeviceState.inputSourceIsJoystick(sources)) {
			passThrough = false;
		}

		if (!passThrough) {
			switch (event.getAction()) {
				case KeyEvent.ACTION_DOWN:
				{
					int unicode = event.getUnicodeChar();
					if (unicode != 0 && !Character.isISOControl(unicode)) {
						char c = (char) unicode;
						Log.i(TAG, "Key char event " + unicode);
						// Handle alphanumeric character
						NativeApp.keyChar(NativeApp.DEVICE_ID_KEYBOARD, c);
						// Note: We also want to generate a KeyDown event with keycode.
					}

					// Log.i(TAG, "KeyEvent Down");
					if (state.onKeyDown(event)) {
						return true;
					}
					break;
				}

				case KeyEvent.ACTION_UP:
					// Log.i(TAG, "KeyEvent Up");
					if (state.onKeyUp(event)) {
						return true;
					}
					break;
			}
		}

		// Let's go through the old path (onKeyUp, onKeyDown).
		return super.dispatchKeyEvent(event);
	}

	@RequiresApi(Build.VERSION_CODES.N)
	void sendMouseDelta(float dx, float dy) {
		// Ignore zero deltas.
		if (Math.abs(dx) > 0.001 || Math.abs(dy) > 0.001) {
			NativeApp.mouseDelta(dx, dy);
		}
	}

	@Override
	public boolean onGenericMotionEvent(MotionEvent event) {
		if (m_hasNoNativeBinary) {
			return super.onGenericMotionEvent(event);
		}
		if (InputDeviceState.inputSourceIsJoystick(event.getSource())) {
			InputDeviceState state = getInputDeviceState(event);
			if (state == null) {
				Log.w(TAG, "Joystick event but failed to get input device state.");
				return super.onGenericMotionEvent(event);
			}
			state.onJoystickMotion(event);
			return true;
		}

		if ((event.getSource() & InputDevice.SOURCE_CLASS_POINTER) != 0) {
			if ((event.getSource() & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE) {
				if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
					float dx = event.getAxisValue(MotionEvent.AXIS_RELATIVE_X);
					float dy = event.getAxisValue(MotionEvent.AXIS_RELATIVE_Y);
					sendMouseDelta(dx, dy);
				}
				switch (event.getAction()) {
					case MotionEvent.ACTION_MOVE:
						Log.i(TAG, "Erroneous move event"); // should be in touch events
						return true;
					case MotionEvent.ACTION_HOVER_MOVE:
						// Log.i(TAG, "Action Hover Move");
						// process the mouse hover movement...
						NativeApp.mouse(event.getX(), event.getY(), 0, 0);
						return true;
					case MotionEvent.ACTION_SCROLL:
						float scrollX = event.getAxisValue(MotionEvent.AXIS_HSCROLL);
						float scrollY = event.getAxisValue(MotionEvent.AXIS_VSCROLL);
						// Log.i(TAG, "Action Scroll: " + scrollX + " " + scrollY);
						NativeApp.mouseWheelEvent(scrollX, scrollY);
						return true;
				}
			}
		}

		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
			int button = event.getActionButton();
			switch (event.getActionMasked()) {
				case MotionEvent.ACTION_BUTTON_PRESS: {
					Log.i(TAG, "action button press: button: " + button);
					useModernMouseEvents = true;
					if (button > 1) {
						useModernMouseEventsB2 = true;
					}
					NativeApp.mouse(event.getX(), event.getY(), button, 1);
					return true;
				}
				case MotionEvent.ACTION_BUTTON_RELEASE: {
					Log.i(TAG, "action button release: button: " + button);
					NativeApp.mouse(event.getX(), event.getY(), button, 2);
					return true;
				}
				default:
					break;
			}
		}
		return super.onGenericMotionEvent(event);
	}

	@SuppressLint("NewApi")
	@Override
	public boolean onKeyDown(int keyCode, KeyEvent event) {
		if (m_hasNoNativeBinary) {
			return super.onKeyDown(keyCode, event);
		}
		// Eat these keys, to avoid accidental exits / other screwups.
		// Maybe there's even more we need to eat on tablets?
		boolean repeat = event.getRepeatCount() > 0;
		switch (keyCode) {
			case KeyEvent.KEYCODE_BACK:
				if (event.isAltPressed()) {
					NativeApp.keyDown(NativeApp.DEVICE_ID_PAD_0, 1004, repeat); // special custom keycode for the O button on Xperia Play
				} else {
					super.onKeyDown(keyCode, event);
				}
				return true;
			case KeyEvent.KEYCODE_MENU:
			case KeyEvent.KEYCODE_SEARCH:
				NativeApp.keyDown(NativeApp.DEVICE_ID_DEFAULT, keyCode, repeat);
				return true;

			case KeyEvent.KEYCODE_DPAD_UP:
			case KeyEvent.KEYCODE_DPAD_DOWN:
			case KeyEvent.KEYCODE_DPAD_LEFT:
			case KeyEvent.KEYCODE_DPAD_RIGHT:
				// Joysticks are supported in Honeycomb MR1 and later via the onGenericMotionEvent method.
				if (InputDeviceState.inputSourceIsJoystick(event.getSource())) {
					// Pass through / ignore
					return super.onKeyDown(keyCode, event);
				}
				// Fall through
			default:
				// send the rest of the keys through.
				// TODO: get rid of the three special cases above by adjusting the native side of the code.
				// Log.d(TAG, "Key down: " + keyCode + ", KeyEvent: " + event);
				return NativeApp.keyDown(NativeApp.DEVICE_ID_DEFAULT, keyCode, repeat);
		}
	}

	@SuppressLint("NewApi")
	@Override
	public boolean onKeyUp(int keyCode, KeyEvent event) {
		if (m_hasNoNativeBinary) {
			return super.onKeyUp(keyCode, event);
		}
		switch (keyCode) {
			case KeyEvent.KEYCODE_BACK:
				if (event.isAltPressed()) {
					NativeApp.keyUp(NativeApp.DEVICE_ID_PAD_0, 1004); // special custom keycode
				} else {
					return super.onKeyUp(keyCode, event);
				}
				return true;
			case KeyEvent.KEYCODE_MENU:
			case KeyEvent.KEYCODE_SEARCH:
				// Search probably should also be ignored. We send it to the app.
				NativeApp.keyUp(NativeApp.DEVICE_ID_DEFAULT, keyCode);
				return true;

			case KeyEvent.KEYCODE_DPAD_UP:
			case KeyEvent.KEYCODE_DPAD_DOWN:
			case KeyEvent.KEYCODE_DPAD_LEFT:
			case KeyEvent.KEYCODE_DPAD_RIGHT:
				// Joysticks are supported in Honeycomb MR1 and later via the onGenericMotionEvent method.
				if (InputDeviceState.inputSourceIsJoystick(event.getSource())) {
					return super.onKeyUp(keyCode, event);
				}
				// Fall through
			default:
				// send the rest of the keys through.
				// Log.d(TAG, "Key down: " + keyCode + ", KeyEvent: " + event);
				return NativeApp.keyUp(NativeApp.DEVICE_ID_DEFAULT, keyCode);
		}
	}

	@Override
	protected void onActivityResult(int packedRequest, int resultCode, Intent data) {
		super.onActivityResult(packedRequest, resultCode, data);
		Log.i(TAG, "onActivityResult: packedRequest=" + packedRequest + " resultCode=" + resultCode);
	}

	private AlertDialog.Builder createDialogBuilder() {
		return new AlertDialog.Builder(this);
	}

	// The input box's contents. A phone in landscape has room for little more than one row above the keyboard,
	// so there everything goes side by side: title, text field, buttons. Otherwise it's laid out like a normal dialog.
	private static class InputBoxLayout extends LinearLayout {
		final TextView title;
		final EditText input;
		final LinearLayout buttons;
		final Button cancel;
		final Button ok;

		InputBoxLayout(Context context) {
			super(context);
			title = new TextView(context);
			title.setSingleLine();
			title.setEllipsize(TextUtils.TruncateAt.END);
			input = new EditText(context);
			input.setSingleLine();
			cancel = new Button(context, null, android.R.attr.buttonBarButtonStyle);
			ok = new Button(context, null, android.R.attr.buttonBarButtonStyle);
			buttons = new LinearLayout(context);
			buttons.addView(cancel, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
			buttons.addView(ok, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
			addView(title);
			addView(input);
			addView(buttons);
			arrange(getResources().getConfiguration());
		}

		@Override
		protected void onConfigurationChanged(Configuration newConfig) {
			super.onConfigurationChanged(newConfig);
			arrange(newConfig);
		}

		private int dp(int value) {
			return Math.round(value * getResources().getDisplayMetrics().density);
		}

		private void arrange(Configuration config) {
			boolean oneRow = config.screenHeightDp < 480;
			LayoutParams titleParams, inputParams, buttonParams;
			if (oneRow) {
				setOrientation(HORIZONTAL);
				setGravity(Gravity.CENTER_VERTICAL);
				setPadding(dp(16), dp(4), dp(8), dp(4));
				title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
				title.setMaxWidth(dp(160));
				input.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
				titleParams = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
				titleParams.setMarginEnd(dp(8));
				inputParams = new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1.0f);
				buttonParams = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
			} else {
				setOrientation(VERTICAL);
				setGravity(Gravity.NO_GRAVITY);
				setPadding(dp(20), dp(16), dp(20), dp(4));
				title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
				title.setMaxWidth(Integer.MAX_VALUE);
				input.setGravity(Gravity.CENTER);
				titleParams = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
				inputParams = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
				inputParams.topMargin = dp(8);
				buttonParams = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
				buttonParams.gravity = Gravity.END;
			}
			title.setLayoutParams(titleParams);
			input.setLayoutParams(inputParams);
			buttons.setLayoutParams(buttonParams);
		}
	}

	// The return value is sent to C++ via requestID.
	public void inputBox(final int requestId, final String title, String defaultText, boolean passwordMasking, String defaultAction) {
		AlertDialog.Builder builder = createDialogBuilder();
		// The title and buttons are ours: the dialog's own take more height than a phone in landscape has left
		// above the keyboard, which squeezed the text field out of sight.
		final InputBoxLayout box = new InputBoxLayout(builder.getContext());
		final EditText input = box.input;
		box.title.setText(title);
		box.title.setVisibility(title.isEmpty() ? View.GONE : View.VISIBLE);
		box.ok.setText(defaultAction);
		box.cancel.setText("Cancel");

		if (passwordMasking) {
			input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
		} else {
			input.setInputType(InputType.TYPE_CLASS_TEXT);
		}
		// In landscape, keyboards otherwise go fullscreen with an edit box of their own, covering the dialog.
		input.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN);
		input.setText(defaultText);
		input.setFocusableInTouchMode(true);
		input.requestFocus();
		input.selectAll();

		// Answered exactly once: OK and Done are followed by a dismiss.
		final boolean[] answered = { false };
		builder.setView(box);
		builder.setOnDismissListener(	d -> {
			Log.i(TAG, "input box dismissed");
			if (!answered[0]) {
				answered[0] = true;
				NativeApp.sendRequestResult(requestId, false, "", 0);
			}
			inputDialogs.remove(d);
			// Also comes after onDestroy dismissed it.
			if (!isDestroyed()) {
				updateSystemUiVisibility();
			}
		});

		AlertDialog dlg = builder.create();
		final Runnable accept = () -> {
			Log.i(TAG, "input box successful");
			if (!answered[0]) {
				answered[0] = true;
				NativeApp.sendRequestResult(requestId, true, input.getText().toString(), 0);
			}
			dlg.dismiss();
		};
		box.ok.setOnClickListener(v -> accept.run());
		box.cancel.setOnClickListener(v -> dlg.cancel());
		input.setOnEditorActionListener((v, actionId, event) -> {
			// IME_NULL with a key event is Enter on a hardware keyboard.
			boolean enterKey = actionId == EditorInfo.IME_NULL && event != null && event.getAction() == KeyEvent.ACTION_DOWN;
			if (actionId == EditorInfo.IME_ACTION_DONE || enterKey) {
				accept.run();
				return true; // Consume the event
			}
			return false;
		});
		dlg.setCancelable(true);
		Window wnd = dlg.getWindow();
		if (wnd != null) {
			// Moves the dialog up out of the keyboard's way.
			wnd.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
		}
		try {
			dlg.show();
			inputDialogs.add(dlg);
			input.requestFocus();
		} catch (Exception e) {
			NativeApp.reportException(e, "AlertDialog");
			// The dismiss listener won't run, and the native side (maybe a game's OSK) waits for an answer.
			if (!answered[0]) {
				answered[0] = true;
				NativeApp.sendRequestResult(requestId, false, "", 0);
			}
		}
	}

	public boolean processCommand(String command, String params) {
		SurfaceView surfView = mSurfaceView;
		if (command.equals("launchBrowser")) {
			// Special case for twitter
			if (params.startsWith("https://twitter.com/#!/")) {
				try {
					String twitter_user_name = params.replaceFirst("https://twitter.com/#!/", "");
					try {
						Log.i(TAG, "Launching twitter directly: " + twitter_user_name);
						startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("twitter://user?screen_name=" + twitter_user_name)));
					} catch (Exception e) {
						startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("https://twitter.com/#!/" + twitter_user_name)));
					}
					return true;
				} catch (Exception e) { // For example, android.content.ActivityNotFoundException
					Log.e(TAG, e.toString());
					return false;
				}
			} else {
				// Don't need a separate launchMarket, can just use launchBrowser with a market:
				// http://stackoverflow.com/questions/3442366/android-link-to-market-from-inside-another-app
				// http://developer.android.com/guide/publishing/publishing.html#marketintent
				try {
					Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(params));
					startActivity(i);
					return true;
				} catch (Exception e) {
					NativeApp.reportException(e, params);
					// No browser?
					Log.e(TAG, e.toString());
					return false;
				}
			}
		} else if (command.equals("launchEmail")) {
			try {
				Intent send = new Intent(Intent.ACTION_SENDTO);
				String uriText;
				uriText = "mailto:email@gmail.com" + "?subject=Your app is..." + "&body=great! Or?";
				uriText = uriText.replace(" ", "%20");
				Uri uri = Uri.parse(uriText);
				send.setData(uri);
				startActivity(Intent.createChooser(send, "E-mail the app author!"));
				return true;
			} catch (Exception e) { // For example, android.content.ActivityNotFoundException
				NativeApp.reportException(e, params);
				Log.e(TAG, e.toString());
				return false;
			}
		} else if (command.equals("browse_image")) {
			try {
				int requestId = Integer.parseInt(params);
				// 1. To Launch the picker:
				Intent picker = new Intent(Intent.ACTION_PICK, MediaStore.Images.Media.EXTERNAL_CONTENT_URI);
				Intent proxy = new Intent(this, ImageResultProxyActivity.class);
				proxy.putExtra("picker_intent", picker);
				proxy.putExtra("request_id", requestId);
				Log.i(TAG, "image request ID: " + requestId);
				startActivity(proxy);
				return true;
			} catch (Exception e) { // For example, android.content.ActivityNotFoundException
				NativeApp.reportException(e, params);
				Log.e(TAG, e.toString());
				return false;
			}
		} else if (command.equals("browse_file") || command.equals("browse_file_audio") || command.equals("browse_file_zip")) {
			try {
				int requestId = Integer.parseInt(params);
				Log.i(TAG, "browse_file request ID: " + requestId);
				Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
				intent.addCategory(Intent.CATEGORY_OPENABLE);
				if (command.equals("browse_file_audio")) {
					// Trickery for multiple mime types.
					String [] mimeTypes = {"audio/x-wav", "audio/x-mpeg3", "audio/mpeg"};
					intent.setType("*/*");
					intent.putExtra(Intent.EXTRA_MIME_TYPES, mimeTypes);
				} else if (command.equals("browse_file_zip")) {
					intent.setType("application/zip");
				} else {
					intent.setType("*/*");
				}
				intent.addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);

				Intent proxy = new Intent(this, DocumentResultProxyActivity.class);
				proxy.putExtra("picker_intent", intent);
				proxy.putExtra("request_id", requestId);
				startActivity(proxy);
				return true;
			} catch (Exception e) {
				NativeApp.reportException(e, params);
				Log.e(TAG, e.toString());
				return false;
			}
		} else if (command.equals("browse_file_save")) {
			try {
				// requestId:@:suggested filename
				String[] param = params.split(":@:", 2);
				int requestId = Integer.parseInt(param[0]);
				Log.i(TAG, "browse_file_save request ID: " + requestId);
				Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
				intent.addCategory(Intent.CATEGORY_OPENABLE);
				// The generic type keeps the extension of the suggested name.
				intent.setType("application/octet-stream");
				if (param.length > 1) {
					intent.putExtra(Intent.EXTRA_TITLE, param[1]);
				}

				Intent proxy = new Intent(this, DocumentResultProxyActivity.class);
				proxy.putExtra("picker_intent", intent);
				proxy.putExtra("request_id", requestId);
				startActivity(proxy);
				return true;
			} catch (Exception e) {
				NativeApp.reportException(e, params);
				Log.e(TAG, e.toString());
				return false;
			}
		} else if (command.equals("browse_folder")) {
			try {
				int requestId = Integer.parseInt(params);
				Log.i(TAG, "browse_folder request ID: " + requestId);
				Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
				intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
				intent.addFlags(Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
				intent.addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
				intent.putExtra(Intent.EXTRA_LOCAL_ONLY, true);  // Only allow local folders.

				Intent proxy = new Intent(this, DocumentResultProxyActivity.class);
				proxy.putExtra("picker_intent", intent);
				proxy.putExtra("request_id", requestId);
				startActivity(proxy);
				return true;
			} catch (Exception e) {
				NativeApp.reportException(e, params);
				Log.e(TAG, e.toString());
				return false;
			}
		} else if (command.equals("share_text")) {
			try {
				Intent sendIntent = new Intent();
				sendIntent.setType("text/plain");
				sendIntent.putExtra(Intent.EXTRA_TEXT, params);
				sendIntent.setAction(Intent.ACTION_SEND);
				Intent shareIntent = Intent.createChooser(sendIntent, null);
				startActivity(shareIntent);
				return true;
			} catch (Exception e) { // For example, android.content.ActivityNotFoundException
				NativeApp.reportException(e, params);
				Log.e(TAG, e.toString());
				return false;
			}
		} else if (command.equals("share_file")) {
			String[] parts = params.split(":@:", 2);
			if (parts.length != 2) {
				Log.e(TAG, "share_file: bad parameter '" + params + "'");
				return false;
			}
			return shareFile(parts[1], parts[0]);
		} else if (command.equals("toast")) {
			Toast toast = Toast.makeText(this, params, Toast.LENGTH_LONG);
			toast.show();
			Log.i(TAG, params);
			return true;
		} else if (command.equals("showKeyboard") && surfView != null) {
			InputMethodManager inputMethodManager = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
			inputMethodManager.showSoftInput(surfView, InputMethodManager.SHOW_IMPLICIT);
			return true;
		} else if (command.equals("hideKeyboard") && surfView != null) {
			InputMethodManager inputMethodManager = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
			inputMethodManager.hideSoftInputFromWindow(surfView.getWindowToken(), 0);
			return true;
		} else if (command.equals("forceKeyboard") && mSurfaceView != null) {
			// "on" = keep the soft keyboard up (and let it type into the game), "persist" = also bring it back after
			// an app switch, "off" = hide it again.
			mSurfaceView.setKeyboardForced(!params.equals("off"), params.equals("persist"));
			return true;
		} else if (command.equals("inputbox")) {
			String title = "Input";
			String defString = "";
			String[] param = params.split(":@:", 4);
			int requestID = Integer.parseInt(param[0]);
			boolean passwordMasking = param.length > 1 && param[1].equals("1");
			if (param.length > 2 && !param[2].isEmpty())
				title = param[2];
			if (param.length > 3)
				defString = param[3];
			// Workaround for issue #13363 to fix Split/Second game start - it requires text input
			// but we don't support it on VR devices.
			if (isVRDevice()) {
				Log.w(TAG, "VR: Missing UI, supplying default string for text input request");
				NativeApp.sendRequestResult(requestID, false, defString, 0);
				return true;
			}
			// Don't log defString, it can be a password.
			Log.i(TAG, "Launching inputbox: #" + requestID + " " + title);
			inputBox(requestID, title, defString, passwordMasking, "OK");
			return true;
		} else if (command.equals("vibrate")) {
			int milliseconds = -1;
			if (!params.isEmpty()) {
				try {
					milliseconds = Integer.parseInt(params);
				} catch (NumberFormatException e) {
					Log.i(TAG,"bad vibrate param " + params);
				}
			}
			// Special parameters to perform standard haptic feedback
			// operations
			// -1 = Standard keyboard press feedback
			// -2 = Virtual key press
			// -3 = Long press feedback
			// Note that these three do not require the VIBRATE Android
			// permission.
			if (surfView != null) {
				try {
					switch (milliseconds) {
						case -1:
							surfView.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP, HapticFeedbackConstants.FLAG_IGNORE_GLOBAL_SETTING);
							break;
						case -2:
							// The touch controls. KEYBOARD_TAP rather than VIRTUAL_KEY, which some phone makers
							// silence (it's meant for the navigation bar's keys).
							surfView.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP, HapticFeedbackConstants.FLAG_IGNORE_GLOBAL_SETTING);
							break;
						case -3:
							surfView.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS, HapticFeedbackConstants.FLAG_IGNORE_GLOBAL_SETTING);
							break;
						default:
							// Requires the vibrate permission, which we don't have, so disabled.
							break;
					}
				} catch (Exception e) {
					// Ignore. Seen these in reporting but don't understand how.
				}
			} else {
				Log.e(TAG, "Can't vibrate, no surface view");
			}
			return true;
		} else if (command.equals("finish")) {
			Log.i(TAG, "Setting shuttingDown = true and calling Finish");
			shuttingDown = true;
			finish();
			return true;
		} else if (command.equals("rotate")) {
			updateScreenRotation("rotate");
			return true;
		} else if (command.equals("sustainedPerfMode")) {
			updateSustainedPerformanceMode();
			return true;
		} else if (command.equals("externalDisplay")) {
			updateExternalDisplay();
			return true;
		} else if (command.equals("immersive")) {
			updateSystemUiVisibility();
			return true;
		} else if (command.equals("audio_mode_changed")) {
			updateAudioFocus(this.audioManager, this.audioFocusChangeListener);
			return true;
		} else if (command.equals("recreate")) {
			recreate();
			return true;
		} else if (command.equals("graphics_restart")) {
			Log.i(TAG, "graphics_restart: Calling recreate() on activity");
			if (params != null && !params.isEmpty()) {
				overrideShortcutParam = params;
			}
			shuttingDown = true;
			restarting = true;
			recreate();
			return true;
		} else if (command.equals("ask_permission") && params.equals("storage")) {
			if (askForPermissions(permissionsForStorage, REQUEST_CODE_STORAGE_PERMISSION)) {
				NativeApp.sendMessageFromJava("permission_pending", "storage");
			} else {
				NativeApp.sendMessageFromJava("permission_granted", "storage");
			}
			return true;
		} else if (command.equals("ask_permission") && params.equals("local_network")) {
			if (Build.VERSION.SDK_INT >= 37) {
				if (askForPermissions(permissionsForLocalNetwork, REQUEST_CODE_LOCAL_NETWORK_PERMISSION)) {
					NativeApp.sendMessageFromJava("permission_pending", "local_network");
				} else {
					NativeApp.sendMessageFromJava("permission_granted", "local_network");
				}
			} else {
				NativeApp.sendMessageFromJava("permission_granted", "local_network");
			}
			return true;
		} else if (command.equals("gps_command")) {
			if (params.equals("open")) {
				if (!getPackageManager().hasSystemFeature(PackageManager.FEATURE_LOCATION)) {
					Log.i(TAG, "No location hardware, not starting location updates");
					return true;
				}
				if (!askForPermissions(permissionsForLocation, REQUEST_CODE_LOCATION_PERMISSION)) {
					mLocationHelper.startLocationUpdates();
				}
			} else if (params.equals("close")) {
				mLocationHelper.stopLocationUpdates();
			}
			return true;
		} else if (command.equals("infrared_command")) {
			// Created on first use: asking the IR service about the emitter can hang, and only the
			// games that use the IR port need it.
			if (mInfraredHelper == null && !mInfraredHelperFailed) {
				try {
					mInfraredHelper = new InfraredHelper(getApplicationContext());
				} catch (Exception e) {
					mInfraredHelperFailed = true;
					Log.i(TAG, "InfraredHelper exception: " + e);
				}
			}
			if (mInfraredHelper == null) {
				return false;
			}
			if (params.startsWith("sircs")) {
				Pattern pattern = Pattern.compile("sircs_(\\d+)_(\\d+)_(\\d+)_(\\d+)");
				Matcher matcher = pattern.matcher(params);
				if (!matcher.matches())
					return false;
				int ir_version = Integer.parseInt(matcher.group(1));
				int ir_command = Integer.parseInt(matcher.group(2));
				int ir_address = Integer.parseInt(matcher.group(3));
				int ir_count   = Integer.parseInt(matcher.group(4));
				mInfraredHelper.sendSircCommand(ir_version, ir_command, ir_address, ir_count);
			}
			return true;
		} else if (command.equals("camera_command")) {
			if (mCameraHelper == null) {
				return false;
			}
			if (params.startsWith("startVideo")) {
				Pattern pattern = Pattern.compile("startVideo_(\\d+)x(\\d+)");
				Matcher matcher = pattern.matcher(params);
				if (!matcher.matches())
					return false;
				int width = Integer.parseInt(matcher.group(1));
				int height = Integer.parseInt(matcher.group(2));
				mCameraHelper.setCameraSize(width, height);
				if (!askForPermissions(permissionsForCamera, REQUEST_CODE_CAMERA_PERMISSION)) {
					mCameraHelper.startCamera();
				}
			} else if (params.equals("stopVideo")) {
				mCameraHelper.stopCamera();
			}
			return true;
		} else if (command.equals("microphone_command")) {
			if (params.startsWith("startRecording:")) {
				// No point asking for permission for a microphone the device doesn't have.
				if (!getPackageManager().hasSystemFeature(PackageManager.FEATURE_MICROPHONE)) {
					Log.i(TAG, "No microphone, not starting recording");
					return true;
				}
				// RECORD_AUDIO is only requested from Android 6 on (uses-permission-sdk-23), so older versions
				// don't have it, and opening the input stream without it crashes in libmedia on some.
				if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M &&
					getPackageManager().checkPermission(Manifest.permission.RECORD_AUDIO, getPackageName()) != PackageManager.PERMISSION_GRANTED) {
					Log.i(TAG, "No microphone permission before Android 6, not starting recording");
					return true;
				}
				int sampleRate = Integer.parseInt(params.replace("startRecording:", ""));
				NativeApp.audioRecording_SetSampleRate(sampleRate);
				if (!askForPermissions(permissionsForMicrophone, REQUEST_CODE_MICROPHONE_PERMISSION)) {
					NativeApp.audioRecording_Start();
				}
			} else if (params.equals("stopRecording")) {
				NativeApp.audioRecording_Stop();
			}
			return true;
		} else if (command.equals("set_keep_screen_bright")) {
			Window window = this.getWindow();
			if (params.equals("on")) {
				// Keep the screen bright - very annoying if it goes dark when using tilt or a joystick
				window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
				updateSustainedPerformanceMode();
			} else {
				// Only keep the screen bright ingame.
				window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
			}
			return true;
		} else if (command.equals("testException")) {
			try {
				throw new Exception();
			} catch (Exception e) {
				NativeApp.reportException(e, params);
			}
			return true;
		} else if (command.equals("show_folder")) {
			try {
				Uri selectedUri = Uri.parse(params);
				Intent intent = new Intent(Intent.ACTION_VIEW);
				intent.setDataAndType(selectedUri, "resource/folder");
				if (intent.resolveActivityInfo(getPackageManager(), 0) != null) {
					startActivity(intent);
					Log.i(TAG, "Started activity for " + params);
					return true;
				} else {
					Log.w(TAG, "No file explorer installed");
					// if you reach this place, it means there is no any file
					// explorer app installed on your device
					return false;
				}
			} catch (Exception e) {
				NativeApp.reportException(e, params);
				return false;
			}
		} else if (command.equals("copy_to_clipboard")) {
			ClipboardManager clipboard = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
			ClipData clip = ClipData.newPlainText("Copied Text", params);
			clipboard.setPrimaryClip(clip);
			return true;
		} else {
			Log.w(TAG, "Unknown string command " + command);
			return false;
		}
	}

	// Offers a file to other apps through the share sheet. The receiver gets read access to this file only.
	private boolean shareFile(String path, String mimeType) {
		try {
			Uri uri;
			if (path.startsWith("content://")) {
				// In a folder picked through the storage access framework. Our access to it can be passed on.
				uri = Uri.parse(path);
			} else {
				uri = FileProvider.getUriForFile(this, getPackageName() + ".fileprovider", new File(path));
			}
			if (mimeType.isEmpty()) {
				// Document URIs have the path encoded, so decode before looking for the extension.
				String decoded = Uri.decode(path);
				String extension = MimeTypeMap.getFileExtensionFromUrl(Uri.encode(decoded.substring(decoded.lastIndexOf('/') + 1)));
				String guessed = extension.isEmpty() ? null : MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension.toLowerCase(Locale.ROOT));
				mimeType = guessed != null ? guessed : "application/octet-stream";
			}
			Log.i(TAG, "Sharing " + uri + " as " + mimeType);
			Intent send = new Intent(Intent.ACTION_SEND);
			send.setType(mimeType);
			send.putExtra(Intent.EXTRA_STREAM, uri);
			// Through a chooser, the read grant only reaches the chosen app via the ClipData.
			send.setClipData(ClipData.newRawUri("", uri));
			send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
			startActivity(Intent.createChooser(send, null));
			return true;
		} catch (Exception e) {
			// IllegalArgumentException from FileProvider: a path outside file_paths.xml.
			Log.e(TAG, "shareFile failed for " + path + ": " + e);
			NativeApp.reportException(e, path);
			return false;
		}
	}

	public static boolean isVRDevice() {
		return BuildConfig.FLAVOR.startsWith("vr");
	}

	private static String parseIntent(Intent intent) {
		Uri data = intent.getData();
		String args = intent.getStringExtra(ARGS_EXTRA_KEY);
		if (data != null) {
			String path = data.toString();
			// Do some unescaping. Not really sure why needed.
			String quotedPath = "\"" + path.replace("\\", "\\\\").replace("\"", "\\\"") + "\"";
			if (args != null) {
				// Launchers that open the game by URI can still pass options. The path goes first, so it's the one booted.
				Log.i(TAG, "Found args parameter in extra-data alongside the data URI: " + args);
				return quotedPath + " " + args;
			}
			return quotedPath;
		} else {
			String param = intent.getStringExtra(SHORTCUT_EXTRA_KEY);
			if (param != null) {
				Log.i(TAG, "Found Shortcut Parameter in extra-data: " + param);
				return "\"" + param.replace("\\", "\\\\").replace("\"", "\\\"") + "\"";
			} else if (args != null) {
				Log.i(TAG, "Found args parameter in extra-data: " + args);
				return args;
			} else {
				return null;
			}
		}
	}

	public static void logIntentExtras(Intent intent) {
		if (intent == null) {
			Log.i(TAG, "Intent is null");
			return;
		}
		Bundle bundle = intent.getExtras();
		if (bundle != null) {
			for (String key : bundle.keySet()) {
				Object value = bundle.get(key);
				String type = (value != null) ? value.getClass().getSimpleName() : "null";
				Log.i(TAG, String.format("Extra Key: %s | Value: %s | Type: %s", key, value, type));
			}
		} else {
			Log.i(TAG, "Intent has no extras.");
		}
	}

	@Override
	public void onNewIntent(Intent intent) {
		super.onNewIntent(intent);
		if (m_hasNoNativeBinary) {
			return;
		}

		Log.i(TAG, "onNewIntent: " + intent.toString());

		if (intent.hasExtra("request_id")) {
			logIntentExtras(intent);
			int requestId = intent.getIntExtra("request_id", -1);
			int resultCode = intent.getIntExtra("result_code", NativeApp.RESULT_CANCELED);
			String path = intent.getStringExtra("result_path");

			if (resultCode == NativeApp.RESULT_OK && path != null) {
				Log.i(TAG, "Received valid proxied result: path='" + path + "' requestId=" + requestId);
				NativeApp.sendRequestResult(requestId, true, path, 0);
			} else {
				Log.i(TAG, "Received failed or cancelled proxied result: path='" + path + "' requestId=" + requestId + " resultCode=" + resultCode);
				NativeApp.sendRequestResult(requestId, false, path != null ? path : "", resultCode);
			}
		} else {
			// Someone launched a shortcut while we were running....
			setIntent(intent);
			ContentUri.queueShortcutUri(this, intent.getStringExtra(SHORTCUT_EXTRA_KEY));
			String value = parseIntent(intent);
			if (value != null) {
				// TODO: Actually send a command to the native code to launch the new game.
				Log.i(TAG, "NEW INTENT AT RUNTIME: " + value);
				Log.i(TAG, "Posting a 'shortcutParam' message to the C++ code.");
				NativeApp.sendMessageFromJava("shortcutParam", value);
			}
		}
	}

	// For commands that carry a native request ID (always first in the parameter), answers it as failed, since the
	// native side waits for an answer.
	private static void failRequestCommand(String command, String parameter) {
		if (!command.equals("inputbox") && !command.equals("browse_image") && !command.startsWith("browse_file") && !command.equals("browse_folder")) {
			return;
		}
		try {
			NativeApp.sendRequestResult(Integer.parseInt(parameter.split(":@:", 2)[0]), false, "", 0);
		} catch (NumberFormatException e) {
			Log.e(TAG, "Bad request ID for command '" + command + "'");
		}
	}

	// called by the C++ code through JNI. Dispatch anything we can't directly handle
	// on the gfx thread to the UI thread.
	@Keep
	@SuppressWarnings("unused")
	public void postCommand(String command, String parameter) {
		runOnUiThread(() -> {
			// Posted before this activity was destroyed, but runs after.
			if (isDestroyed()) {
				Log.w(TAG, "Dropping command '" + command + "' for a destroyed activity");
				failRequestCommand(command, parameter);
				return;
			}
			boolean success;
			try {
				success = processCommand(command, parameter);
			} catch (Exception e) {
				// A bad parameter, or a system service throwing (setPrimaryClip does on some devices).
				NativeApp.reportException(e, command);
				success = false;
			}
			if (!success) {
				// Not logging the parameter, an inputbox one can contain a password.
				Log.e(TAG, "processCommand failed: cmd: '" + command + "'");
				failRequestCommand(command, parameter);
			}
		});
	}

	@Keep
	@SuppressWarnings("unused")
	public String getDebugString(String str) {
		if (str.equals("InputDevice")) {
			return getInputDeviceDebugString();
		} else {
			return "bad debug string: " + str;
		}
	}
	private static String exitReasonToString(int reason) {
		switch (reason) {
			case android.app.ApplicationExitInfo.REASON_ANR:
				return "ANR (Application Not Responding)";
			case android.app.ApplicationExitInfo.REASON_CRASH:
				return "Crash (Java/Kotlin Exception)";
			case android.app.ApplicationExitInfo.REASON_CRASH_NATIVE:
				return "Native Crash";
			case android.app.ApplicationExitInfo.REASON_DEPENDENCY_DIED:
				return "Dependency Died";
			case android.app.ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE:
				return "Excessive Resource Usage";
			case android.app.ApplicationExitInfo.REASON_EXIT_SELF:
				return "Exited Self (Graceful Exit)";
			case android.app.ApplicationExitInfo.REASON_INITIALIZATION_FAILURE:
				return "Initialization Failure";
			case android.app.ApplicationExitInfo.REASON_LOW_MEMORY:
				return "Low Memory Kill";
			case android.app.ApplicationExitInfo.REASON_OTHER:
				return "Other";
			case android.app.ApplicationExitInfo.REASON_PERMISSION_CHANGE:
				return "Permission Change";
			case android.app.ApplicationExitInfo.REASON_SIGNALED:
				return "Signaled (OS Kill)";
			case android.app.ApplicationExitInfo.REASON_UNKNOWN:
				return "Unknown";
			case android.app.ApplicationExitInfo.REASON_USER_REQUESTED:
				return "User Requested Stop";
			case android.app.ApplicationExitInfo.REASON_USER_STOPPED:
				return "User Force Stopped";

			// Android 14 (API 34) added these
			case android.app.ApplicationExitInfo.REASON_PACKAGE_STATE_CHANGE:
				return "Package State Change"; // API 34+
			case android.app.ApplicationExitInfo.REASON_PACKAGE_UPDATED:
				return "Package Updated"; // API 34+
			case android.app.ApplicationExitInfo.REASON_FREEZER:
				return "App Freezer"; // API 34+
			default:
				return "Unrecognized Reason (" + reason + ")";
		}
	}

	static String getFilenameFromPath(String path) {
		int lastSlashIndex = path.lastIndexOf('/');
		if (lastSlashIndex != -1) {
			return path.substring(lastSlashIndex + 1);
		} else {
			return path;
		}
	}

	@Keep
	@SuppressWarnings("unused")
	@RequiresApi(api = Build.VERSION_CODES.R)
	public ArrayList<String> getNativeCrashHistory(int max) {
		ActivityManager activityManager =
			(ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);

		Log.i(TAG, "Fetching " + max + " exit reasons...");
		List<ApplicationExitInfo> exitReasons =
			activityManager.getHistoricalProcessExitReasons(
				/* packageName */ null,
				/* pid */ 0,
				/* maxNum */ max
			);

		SimpleDateFormat timestampFormatter = new SimpleDateFormat("MMM dd, yyyy 'at' HH:mm:ss", Locale.getDefault());
		ArrayList<String> tombstones = new ArrayList<>();
		for (ApplicationExitInfo aei : exitReasons) {
			if (aei.getReason() == ApplicationExitInfo.REASON_CRASH_NATIVE) {
				try {
					// Get the tombstone input stream
					InputStream trace = aei.getTraceInputStream();
					if (trace != null) {
						try {
							// Tombstone is a protobuf-generated class
							TombstoneProtos.Tombstone tombstone = TombstoneProtos.Tombstone.parseFrom(trace);

							Log.i(TAG, "Adding tombstone.");
							StringBuilder desc = new StringBuilder(exitReasonToString(aei.getReason()) + "\n\n");
							Date exitDate = new Date(aei.getTimestamp());
							desc.append(timestampFormatter.format(exitDate)).append("\n");
							if (!tombstone.getAbortMessage().isEmpty()) {
								desc.append(tombstone.getAbortMessage()).append("\n");
							} else {
								for (TombstoneProtos.Cause x : tombstone.getCausesList()) {
									desc.append(x.getHumanReadable()).append("\n");
								}
							}
							int crashingTid = tombstone.getTid();
							TombstoneProtos.Thread thread = tombstone.getThreadsMap().get(crashingTid);
							if (thread != null) {
								desc.append("Stack trace of crashing thread:\n");
								for (int i = 0; i < thread.getCurrentBacktraceCount(); i++) {
									TombstoneProtos.BacktraceFrame frame = thread.getCurrentBacktrace(i);
									String functionName = frame.getFunctionName();
									if (functionName != null && !functionName.isEmpty()) {
										desc.append(String.format("%08x: %s : %s + %x\n", frame.getRelPc(), getFilenameFromPath(frame.getFileName()), functionName, frame.getFunctionOffset()));
									}
								}
							}
							// Format the tombstone to be displayable.
							tombstones.add(desc.toString());
							// use tombstone...
						} catch (Exception e) {
							Log.e(TAG, e.toString());
						} finally {
							trace.close();
						}
					} else {
						Log.e(TAG, "Trace input stream was null, ignoring. Reason: " + exitReasonToString(aei.getReason()));
					}
				} catch (Exception e) {
					Log.e(TAG, e.toString());
				}
			} else {
				String desc = exitReasonToString(aei.getReason()) + "\n\n";
				// desc += aei.toString(); no interesting data
				tombstones.add(desc);
			}
		}
		return tombstones;
	}
}
