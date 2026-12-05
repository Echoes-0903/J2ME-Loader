package javax.microedition.media;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.Process;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;

import javax.microedition.media.control.MetaDataControl;
import javax.microedition.media.protocol.DataSource;

import ru.playsoftware.j2meloader.util.IOUtils;

/** Streams SMF music synthesized with one imported SF2 bank. */
final class SoundFontMidiPlayer extends BasePlayer {
	private static final int SAMPLE_RATE = SoundFontSynth.SAMPLE_RATE;
	private static final int CHANNELS = 2;
	private static final int FRAMES_PER_BUFFER = 256;
	private static final int MICROS_PER_SECOND = 1000000;
	// Bring SF2 playback into the same loudness range as Android's MIDI player.
	private static final float OUTPUT_GAIN = 12.0f;
	private static final float OUTPUT_PEAK = 0.90f;
	private static final float LIMITER_RELEASE = (float) (1 - Math.exp(-1 / (SAMPLE_RATE * 0.050)));

	private final DataSource source;
	private final File bank;
	private final MidiTimeline timeline;
	private final long durationFrames;
	private final InternalMetaData metadata = new InternalMetaData();
	private final Object outputLock = new Object();
	private final float[] synthPcm = new float[FRAMES_PER_BUFFER * CHANNELS];
	private final short[] pcm = new short[synthPcm.length];
	private float leftGain = OUTPUT_GAIN;
	private float rightGain = OUTPUT_GAIN;
	private float limiterGain = 1.0f;
	private AudioTrack track;
	private Thread outputThread;
	private byte[] midi;
	private long synth;
	private boolean playing;
	private boolean looping;
	private boolean closed;
	private long revision;
	private long firstFrame;
	private long writtenFrames;
	private int pcmOffset;
	private int pcmLimit;

	SoundFontMidiPlayer(DataSource source, File bank, MidiTimeline timeline) {
		this.source = source;
		this.bank = bank;
		this.timeline = timeline;
		durationFrames = Math.max(1, framesAt(timeline.duration()));
		addControl(MetaDataControl.class.getName(), metadata);
	}

	@Override
	public void doRealize() throws IOException {
		synchronized (outputLock) {
			if (track != null) return;
			source.connect();
			try (FileInputStream input = new FileInputStream(source.getLocator())) {
				midi = IOUtils.toByteArray(input);
			}
			synth = SoundFontSynth.load(bank);
			try {
				if (!SoundFontSynth.loadMidi(synth, midi, 0)) throw new IOException("Could not open MIDI in FluidSynth");
				track = openOutput();
			} catch (IOException | RuntimeException error) {
				SoundFontSynth.close(synth);
				synth = 0;
				throw new IOException("Could not prepare SF2 MIDI playback", error);
			}
		}
	}

	private AudioTrack openOutput() throws IOException {
		int minimum = AudioTrack.getMinBufferSize(SAMPLE_RATE, AudioFormat.CHANNEL_OUT_STEREO,
				AudioFormat.ENCODING_PCM_16BIT);
		if (minimum <= 0) throw new IOException("No stereo PCM audio output");
		AudioTrack output = new AudioTrack.Builder()
				.setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME)
						.setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
				.setAudioFormat(new AudioFormat.Builder().setSampleRate(SAMPLE_RATE)
						.setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
						.setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
				.setBufferSizeInBytes(Math.max(minimum, pcm.length * Short.BYTES * 4))
				.setTransferMode(AudioTrack.MODE_STREAM)
				.build();
		if (output.getState() == AudioTrack.STATE_INITIALIZED) return output;
		output.release();
		throw new IOException("Could not initialize SF2 audio output");
	}

	@Override
	public void doPrefetch() throws IOException {
		MicroPlayer.readMetadata(source, metadata);
	}

	@Override
	public void doStart() {
		synchronized (outputLock) {
			if (track == null) return;
			if (!looping && firstFrame + playedFrames() >= durationFrames) seekLocked(0);
			if (outputThread == null) {
				outputThread = new Thread(this::outputMusic, "J2ME SoundFont");
				outputThread.setDaemon(true);
				outputThread.start();
			}
			track.play();
			revision++;
			playing = true;
			outputLock.notifyAll();
		}
	}

	@Override
	public void doStop() {
		synchronized (outputLock) {
			revision++;
			pauseOutput();
		}
	}

	@Override
	protected void doHostPause() {
		synchronized (outputLock) {
			pauseOutput();
		}
	}

	private void pauseOutput() {
		if (playing) track.pause();
		playing = false;
		outputLock.notifyAll();
	}

	@Override
	public void doReset() {
		synchronized (outputLock) {
			if (track != null) seekLocked(0);
		}
	}

	@Override
	public void doClose() {
		synchronized (outputLock) {
			closed = true;
			playing = false;
			revision++;
			if (track != null) {
				track.release();
				track = null;
			}
			if (synth != 0) {
				SoundFontSynth.close(synth);
				synth = 0;
			}
			midi = null;
			outputLock.notifyAll();
		}
		source.disconnect();
	}

	@Override
	public synchronized void doSetMediaTime(long usec) {
		synchronized (outputLock) {
			if (track == null) return;
			seekLocked(Math.max(0, Math.min(usec, timeline.duration())));
			if (!playing && firstFrame < durationFrames && state == STARTED && !MediaRuntimeAudio.isHostPaused()) {
				doStart();
			}
		}
	}

	private void seekLocked(long usec) {
		if (playing) track.pause();
		track.flush();
		firstFrame = usec == timeline.duration() ? durationFrames : framesAt(usec);
		writtenFrames = 0;
		pcmOffset = pcmLimit = 0;
		revision++;
		if (!SoundFontSynth.loadMidi(synth, midi, timeline.tickAt(usec))) {
			throw new IllegalStateException("Could not seek in SF2 MIDI playback");
		}
		if (playing) track.play();
		outputLock.notifyAll();
	}

	@Override
	public long doGetMediaTime() {
		synchronized (outputLock) {
			long frame = firstFrame + playedFrames();
			if (looping && frame > durationFrames) frame %= durationFrames;
			return frame >= durationFrames ? timeline.duration() : microsAt(frame);
		}
	}

	@Override
	public long doGetDuration() {
		return timeline.duration();
	}

	@Override
	public String doGetContentType() {
		return source.getContentType();
	}

	@Override
	public void doSetLooping(boolean value) {
		synchronized (outputLock) {
			if (looping && !value && track != null) {
				seekLocked(microsAt((firstFrame + playedFrames()) % durationFrames));
			}
			looping = value;
		}
	}

	@Override
	public void doSetVolume(float left, float right) {
		synchronized (outputLock) {
			leftGain = left * OUTPUT_GAIN;
			rightGain = right * OUTPUT_GAIN;
			// Mute samples already queued in AudioTrack as well.
			if (track != null) track.setVolume(left == 0 && right == 0 ? 0 : 1);
		}
	}

	private void outputMusic() {
		Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
		try {
			while (true) {
				long finished;
				boolean failed;
				synchronized (outputLock) {
					while (!playing && !closed) outputLock.wait();
					if (closed) return;
					if (!looping && firstFrame + writtenFrames >= durationFrames) {
						if (playedFrames() < writtenFrames) {
							outputLock.wait(5);
							continue;
						}
						failed = false;
					} else {
						int written = writePcm();
						if (written >= 0) {
							if (written == 0) outputLock.wait(5);
							continue;
						}
						failed = true;
					}
					track.pause();
					playing = false;
					finished = revision;
				}
				// BasePlayer calls us while holding its monitor. Release the output lock first.
				synchronized (this) {
					synchronized (outputLock) {
						if (closed || finished != revision) continue;
					}
					if (failed) {
						stop();
						postEvent(PlayerListener.ERROR, "SF2 audio output failed");
					} else {
						complete();
					}
				}
			}
		} catch (InterruptedException interrupted) {
			Thread.currentThread().interrupt();
		}
	}

	private int writePcm() {
		if (pcmOffset == pcmLimit) {
			long frame = firstFrame + writtenFrames;
			if (frame >= durationFrames && frame % durationFrames == 0) {
				if (!SoundFontSynth.loadMidi(synth, midi, 0)) return -1;
			}
			long remaining = durationFrames - frame % durationFrames;
			if (!SoundFontSynth.render(synth, synthPcm, FRAMES_PER_BUFFER)) return -1;
			pcmOffset = 0;
			pcmLimit = (int) Math.min(remaining, FRAMES_PER_BUFFER) * CHANNELS;
			applyOutputGain();
		}
		int written = track.write(pcm, pcmOffset, pcmLimit - pcmOffset, AudioTrack.WRITE_NON_BLOCKING);
		if (written > 0) {
			pcmOffset += written;
			writtenFrames += written / CHANNELS;
		}
		return written;
	}

	private void applyOutputGain() {
		for (int i = 0; i < pcmLimit; i += CHANNELS) {
			float left = synthPcm[i] * leftGain;
			float right = synthPcm[i + 1] * rightGain;
			float peak = Math.max(Math.abs(left), Math.abs(right));
			// Limit both channels together so the stereo balance stays intact.
			limiterGain += (1 - limiterGain) * LIMITER_RELEASE;
			if (peak * limiterGain > OUTPUT_PEAK) limiterGain = OUTPUT_PEAK / peak;
			pcm[i] = (short) Math.round(left * limiterGain * Short.MAX_VALUE);
			pcm[i + 1] = (short) Math.round(right * limiterGain * Short.MAX_VALUE);
		}
	}

	private long playedFrames() {
		return track == null ? 0 : track.getPlaybackHeadPosition() & 0xffffffffL;
	}

	private static long framesAt(long usec) {
		return usec / MICROS_PER_SECOND * SAMPLE_RATE + usec % MICROS_PER_SECOND * SAMPLE_RATE / MICROS_PER_SECOND;
	}

	private static long microsAt(long frames) {
		return frames / SAMPLE_RATE * MICROS_PER_SECOND + frames % SAMPLE_RATE * MICROS_PER_SECOND / SAMPLE_RATE;
	}
}
