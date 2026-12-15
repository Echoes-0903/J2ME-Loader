package javax.microedition.shell;

import android.util.Log;
import android.util.LongSparseArray;

import androidx.annotation.Keep;

import java.io.ByteArrayInputStream;

import javax.microedition.media.Manager;
import javax.microedition.media.Player;
import javax.microedition.media.control.VolumeControl;

/** One VM owns these backends. Only the guest's encoded data and media clock are saved. */
@Keep
final class VmAudio {
	private final LongSparseArray<Player> active = new LongSparseArray<>();

	long start(long key, byte[] data, String type, long time, boolean loop, int level) {
		Player player = null;
		try {
			player = Manager.createPlayer(new ByteArrayInputStream(data), type);
			player.prefetch();
			if (loop) player.setLoopCount(-1);
			if (time > 0) player.setMediaTime(time);
			((VolumeControl) player).setLevel(level);
			player.start();
			long duration = player.getDuration();
			active.put(key, player);
			if (time > 0) Log.d("J2meVm", "Resume " + type + " at " + time + " us");
			return Math.max(0, duration);
		} catch (Exception error) {
			if (player != null) player.close();
			Log.w("J2meVm", "Cannot play " + type, error);
			return -1;
		}
	}

	long time(long key) {
		Player player = active.get(key);
		return player == null ? 0 : Math.max(0, player.getMediaTime());
	}

	void seek(long key, long time) {
		try {
			active.get(key).setMediaTime(time);
		} catch (Exception error) {
			Log.w("J2meVm", "Cannot seek audio", error);
		}
	}

	void volume(long key, int level) {
		((VolumeControl) active.get(key)).setLevel(level);
	}

	// A negative result signals completion. Only query duration until the backend knows it.
	long poll(long key, boolean needDuration) {
		Player player = active.get(key);
		if (player != null && player.getState() == Player.STARTED) {
			return needDuration ? Math.max(0, player.getDuration()) : 0;
		}
		stop(key);
		return -1;
	}

	void stop(long key) {
		Player player = active.get(key);
		active.remove(key);
		if (player != null) player.close();
	}

	void close() {
		for (int i = active.size() - 1; i >= 0; --i) active.valueAt(i).close();
		active.clear();
	}
}
