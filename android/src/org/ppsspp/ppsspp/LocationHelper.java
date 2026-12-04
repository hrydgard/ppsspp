package org.ppsspp.ppsspp;

import android.content.Context;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Bundle;
import android.util.Log;

import androidx.annotation.NonNull;

// We only have ACCESS_COARSE_LOCATION, so there's no satellite status or NMEA data (both need fine
// location). sceUsbGps keeps its own made-up satellite list.
class LocationHelper implements LocationListener {
	private static final String TAG = LocationHelper.class.getSimpleName();
	private final LocationManager mLocationManager;
	private boolean mLocationEnable;
	// What the game has asked for, which is what we go back to on resume.
	private boolean mLocationWanted = false;
	private boolean mPaused = false;

	LocationHelper(Context context) {
		mLocationManager = (LocationManager) context.getSystemService(Context.LOCATION_SERVICE);
		mLocationEnable = false;
	}

	void startLocationUpdates() {
		mLocationWanted = true;
		if (mPaused) {
			Log.d(TAG, "startLocationUpdates: paused, deferring to resume");
			return;
		}
		startListening();
	}

	void stopLocationUpdates() {
		mLocationWanted = false;
		stopListening();
	}

	// Don't keep the GPS going while we're in the background. The game isn't running to see it anyway.
	void pause() {
		mPaused = true;
		stopListening();
	}

	void resume() {
		mPaused = false;
		if (mLocationWanted) {
			startListening();
		}
	}

	private void startListening() {
		Log.d(TAG, "startLocationUpdates");
		if (mLocationEnable) {
			return;
		}
		// Each provider can be missing (WiFi-only tablets, TVs, Chromebooks), which throws
		// IllegalArgumentException. Before Android 12 the GPS provider also needs fine location, which
		// we don't have, so it throws SecurityException. Set the flag as soon as one is registered,
		// so stopListening removes it.
		for (String provider : new String[] { LocationManager.GPS_PROVIDER, LocationManager.NETWORK_PROVIDER }) {
			try {
				if (!mLocationManager.isProviderEnabled(provider)) {
					Log.i(TAG, "Location provider " + provider + " is disabled");
				}
				mLocationManager.requestLocationUpdates(provider, 1000, 0, this);
				mLocationEnable = true;
			} catch (SecurityException | IllegalArgumentException e) {
				Log.i(TAG, "Location provider " + provider + " not available: " + e);
			}
		}
		if (!mLocationEnable) {
			Log.i(TAG, "No location provider found");
		}
	}

	private void stopListening() {
		Log.d(TAG, "stopLocationUpdates");
		if (mLocationEnable) {
			mLocationEnable = false;
			mLocationManager.removeUpdates(this);
		}
	}


	/*
	 * LocationListener
	 */

	@Override
	public void onLocationChanged(Location location) {
		long time = location.getTime() / 1000; // ms to s !!
		float latitude = (float) location.getLatitude();
		float longitude = (float) location.getLongitude();
		float altitude = location.hasAltitude() ? (float) location.getAltitude() : 0.0f;
		float speed = location.getSpeed() * 3.6f; // m/s to km/h !!
		float bearing = location.getBearing();
		final float hdop = 1.0f;  // Only available from NMEA, which needs fine location.

		NativeApp.setGpsDataAndroid(time, hdop, latitude, longitude, altitude, speed, bearing);
	}

	@Override
	public void onStatusChanged(String provider, int status, Bundle extras) {
	}

	@Override
	public void onProviderEnabled(@NonNull String provider) {
	}

	@Override
	public void onProviderDisabled(@NonNull String provider) {
	}
}
