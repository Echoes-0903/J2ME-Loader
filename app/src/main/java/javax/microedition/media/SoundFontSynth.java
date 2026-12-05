package javax.microedition.media;

import android.os.Build;

import java.io.File;
import java.io.IOException;

final class SoundFontSynth {
	static final int SAMPLE_RATE = 44100;

	private SoundFontSynth() {
	}

	static long load(File bank) throws IOException {
		if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) {
			throw new IOException("SF2 playback requires Android 6.0");
		}
		try {
			Library.ensureLoaded();
			long handle = open(bank.getPath(), SAMPLE_RATE);
			if (handle != 0) return handle;
		} catch (LinkageError error) {
			throw new IOException("FluidSynth is unavailable", error);
		}
		throw new IOException("FluidSynth could not load the SF2 sound bank");
	}

	private static final class Library {
		static {
			System.loadLibrary("j2me_soundfont");
		}

		static void ensureLoaded() {
		}
	}

	private static native long open(String bank, int sampleRate);
	static native boolean loadMidi(long handle, byte[] midi, int tick);
	static native boolean render(long handle, float[] pcm, int frames);
	static native void close(long handle);
}
