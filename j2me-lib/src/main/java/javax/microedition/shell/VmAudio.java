package javax.microedition.shell;

import android.util.Log;
import android.util.LongSparseArray;

import androidx.annotation.Keep;

import java.io.ByteArrayInputStream;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.FutureTask;

import javax.microedition.media.Manager;
import javax.microedition.media.Player;
import javax.microedition.media.control.VolumeControl;

/** One VM owns these backends. Only the guest's encoded data and media clock are saved. */
@Keep
final class VmAudio {
	// Only the VM accesses the map. The worker owns the player until start finishes.
	private final LongSparseArray<FutureTask<Player>> active = new LongSparseArray<>();
	private final ExecutorService effects = Executors.newSingleThreadExecutor(r -> new Thread(r, "VM sound effects"));

	long start(long key, byte[] data, String type, long time, boolean loop, int level) {
		FutureTask<Player> task = new FutureTask<>(() -> play(data, type, time, loop, level));
		active.put(key, task);
		// MediaPlayer.prepare() can take several frames. Keep resume and looping music synchronous.
		if (!loop && time == 0 && ("audio/midi".equals(type) || "audio/x-wav".equals(type))) {
			effects.execute(task);
			return 0;
		}
		task.run();
		Player player = player(key);
		if (player != null) return Math.max(0, player.getDuration());
		active.remove(key);
		return -1;
	}

	private Player play(byte[] data, String type, long time, boolean loop, int level) {
		Player player = null;
		try {
			player = Manager.createPlayer(new ByteArrayInputStream(data), type);
			player.prefetch();
			if (loop) player.setLoopCount(-1);
			if (time > 0) player.setMediaTime(time);
			((VolumeControl) player).setLevel(level);
			player.start();
			if (time > 0) Log.d("J2meVm", "Resume " + type + " at " + time + " us");
			return player;
		} catch (Exception error) {
			if (player != null) player.close();
			Log.w("J2meVm", "Cannot play " + type, error);
			return null;
		}
	}

	// Explicit controls and snapshots must see the actual backend position.
	private Player player(long key) {
		FutureTask<Player> task = active.get(key);
		if (task == null) return null;
		try {
			return task.get();
		} catch (InterruptedException e) {
			Thread.currentThread().interrupt();
			throw new IllegalStateException(e);
		} catch (ExecutionException e) {
			throw new IllegalStateException(e.getCause());
		}
	}

	long time(long key) {
		Player player = player(key);
		return player == null ? 0 : Math.max(0, player.getMediaTime());
	}

	void seek(long key, long time) {
		try {
			Player player = player(key);
			if (player != null) player.setMediaTime(time);
		} catch (Exception error) {
			Log.w("J2meVm", "Cannot seek audio", error);
		}
	}

	void volume(long key, int level) {
		Player player = player(key);
		if (player != null) ((VolumeControl) player).setLevel(level);
	}

	// Poll without waiting for preparation. -1 means completion, -2 means start failed.
	long poll(long key, boolean needDuration) {
		FutureTask<Player> task = active.get(key);
		if (task != null && !task.isDone()) return 0;
		Player player = player(key);
		if (player != null && player.getState() == Player.STARTED) {
			return needDuration ? Math.max(0, player.getDuration()) : 0;
		}
		active.remove(key);
		if (player == null) return -2; // Failed preparation is not end-of-media.
		effects.execute(player::close);
		return -1;
	}

	void stop(long key) {
		Player player = player(key);
		active.remove(key);
		if (player != null) player.close();
	}

	void close() {
		for (int i = active.size() - 1; i >= 0; --i) stop(active.keyAt(i));
		effects.shutdown();
	}
}
