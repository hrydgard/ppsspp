package org.ppsspp.ppsspp;

import android.media.AudioManager;
import android.media.AudioManager.OnAudioFocusChangeListener;

import androidx.annotation.Keep;

public class AudioFocusChangeListener implements OnAudioFocusChangeListener {
	// not used right now, but we may need to use it sometime. So just store it
	// for now.
	private boolean hasAudioFocus = false;

	// Whether we asked for focus and haven't abandoned it since. Only used on the UI thread.
	boolean requested = false;

	@Override
	public void onAudioFocusChange(int focusChange) {
		switch (focusChange) {
		case AudioManager.AUDIOFOCUS_GAIN:
			hasAudioFocus = true;
			break;

		case AudioManager.AUDIOFOCUS_LOSS:
			hasAudioFocus = false;
			// A permanent loss takes us off the focus stack, so the next update should ask again.
			requested = false;
			break;
		}
	}

	@Keep
	public boolean hasAudioFocus() {
		return hasAudioFocus;
	}
}
