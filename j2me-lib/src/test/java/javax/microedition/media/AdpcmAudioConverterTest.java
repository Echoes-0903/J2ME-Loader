package javax.microedition.media;

import static org.junit.Assert.*;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public final class AdpcmAudioConverterTest {

	@Rule public final TemporaryFolder temporary = new TemporaryFolder();

	@Test
	public void imaMonoStereoAliasAndShortFinalBlocksMatchReferencePcm() throws Exception {
		for (String name : new String[]{"ima-mono", "ima-stereo", "ima-alias",
				"ima-mono-tail", "ima-stereo-tail", "ima-unknown-length"}) {
			assertDecoded(name, ".wav");
		}
	}

	@Test
	public void yamahaWavPreservesStateAcrossReadBuffersAndHonorsFactLength() throws Exception {
		assertDecoded("yamaha-mono", ".wav");
		assertDecoded("yamaha-stereo", ".wav");
	}

	@Test
	public void smafAudioTracksMatchReferenceAtEverySupportedSampleRate() throws Exception {
		for (String name : new String[]{"yamaha-1-0", "yamaha-1-1", "yamaha-1-2",
				"yamaha-2-3", "yamaha-2-4"}) {
			assertDecoded(name, ".mmf");
		}
	}

	@Test
	public void wavOutputAt16kHzMatchesReferenceBytesAndPreservesSource() throws Exception {
		for (String name : new String[]{"ima-mono", "ima-stereo", "ima-mono-tail",
				"ima-stereo-tail", "yamaha-mono", "yamaha-stereo"}) {
			File input = fixture(name + ".wav");
			byte[] original = Files.readAllBytes(input.toPath());
			File converted = AdpcmAudioConverter.convert(input);
			assertNotEquals(input, converted);
			assertArrayEquals(name, resource(name + ".u8"), pcmData(converted));
			assertArrayEquals(original, Files.readAllBytes(input.toPath()));
		}
	}

	@Test
	public void resamplingPreservesDurationChannelsAndTracksReferenceAudio() throws Exception {
		for (String name : new String[]{"yamaha-1-0", "yamaha-1-1", "yamaha-1-2",
				"yamaha-2-3", "yamaha-2-4"}) {
			File converted = AdpcmAudioConverter.convert(fixture(name + ".mmf"));
			byte[] actual = pcmData(converted);
			byte[] reference = resource(name + ".u8");
			int channels = name.contains("-2-") ? 2 : 1;
			assertEquals(channels, littleEndian(converted).getShort(22));
			assertTrue(name + " duration", Math.abs(actual.length - reference.length) <= channels);
			// Independent filters differ near stream edges; compare their interior RMS error in U8 units.
			double squaredError = 0;
			int count = Math.min(actual.length, reference.length) - 64 * channels;
			for (int n = 32 * channels; n < count + 32 * channels; n++) {
				int difference = (actual[n] & 255) - (reference[n] & 255);
				squaredError += difference * difference;
			}
			assertTrue(name + " RMS error " + Math.sqrt(squaredError / count),
					Math.sqrt(squaredError / count) < 4);
		}
	}

	@Test
	public void downsamplingSuppressesFrequenciesAboveOutputNyquist() throws Exception {
		byte[] audible = pcmData(AdpcmAudioConverter.convert(fixture("yamaha-tone-1000.wav")));
		byte[] ultrasonic = pcmData(AdpcmAudioConverter.convert(fixture("yamaha-tone-12000.wav")));
		assertTrue(rms(audible) > 35);
		assertTrue("aliased RMS " + rms(ultrasonic), rms(ultrasonic) < 6);
	}

	@Test
	public void ordinaryAudioAndMidiLikeMmfPassThroughWithoutCreatingFiles() throws Exception {
		byte[] pcm = resource("ima-mono.wav");
		ByteBuffer.wrap(pcm).order(ByteOrder.LITTLE_ENDIAN).putShort(chunk(pcm, "fmt "), (short) 1);
		assertPassThrough("pcm.wav", pcm);
		assertPassThrough("midi.mid", new byte[]{'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1});
		byte[] mmf = resource("yamaha-1-1.mmf");
		for (int n = 0; n < mmf.length - 3; n++) {
			if (mmf[n] == 'A' && mmf[n + 1] == 'T' && mmf[n + 2] == 'R') mmf[n] = 'M';
		}
		assertPassThrough("midi.mmf", mmf);
	}

	@Test
	public void malformedChunkLengthsFailWithoutChangingSourceOrLeavingOutput() throws Exception {
		byte[] wav = resource("ima-mono.wav");
		ByteBuffer.wrap(wav).order(ByteOrder.LITTLE_ENDIAN)
				.putInt(chunk(wav, "data") - 4, Integer.MAX_VALUE);
		assertFailed("broken-chunk.wav", wav);
		byte[] mmf = resource("yamaha-1-1.mmf");
		ByteBuffer.wrap(mmf).putInt(4, Integer.MAX_VALUE);
		assertFailed("broken-chunk.mmf", mmf);
	}

	@Test
	public void invalidImaBlockCleansUpAnAlreadyOpenedOutput() throws Exception {
		byte[] wav = resource("ima-mono.wav");
		wav[chunk(wav, "data") + 2] = (byte) 99;
		assertFailed("bad-index.wav", wav);
	}

	@Test
	public void simultaneousConversionsKeepDecoderStateAndOutputFilesIndependent() throws Exception {
		ExecutorService executor = Executors.newFixedThreadPool(3);
		try {
			List<Callable<byte[]>> jobs = new ArrayList<>();
			File source = fixture("ima-stereo.wav");
			for (int n = 0; n < 6; n++) {
				jobs.add(() -> pcmData(AdpcmAudioConverter.convert(source)));
			}
			for (Future<byte[]> result : executor.invokeAll(jobs)) {
				assertArrayEquals(resource("ima-stereo.u8"), result.get());
			}
		} finally {
			executor.shutdownNow();
		}
	}

	private void assertDecoded(String name, String extension) throws Exception {
		ByteArrayOutputStream pcm = new ByteArrayOutputStream();
		assertTrue(AdpcmAudioConverter.decode(fixture(name + extension), new AdpcmAudioConverter.PcmSink() {
			private int channels;
			@Override public void start(int rate, int count) { channels = count; }
			@Override public void write(int left, int right) {
				pcm.write(left & 255);
				pcm.write((left >>> 8) & 255);
				if (channels == 2) {
					pcm.write(right & 255);
					pcm.write((right >>> 8) & 255);
				}
			}
		}));
		assertArrayEquals(name, resource(name + ".s16le"), pcm.toByteArray());
	}

	private void assertPassThrough(String name, byte[] data) throws Exception {
		File source = temporary.newFile(name);
		Files.write(source.toPath(), data);
		int before = temporary.getRoot().list().length;
		assertSame(source, AdpcmAudioConverter.convert(source));
		assertEquals(before, temporary.getRoot().list().length);
		assertArrayEquals(data, Files.readAllBytes(source.toPath()));
	}

	private void assertFailed(String name, byte[] data) throws Exception {
		File source = temporary.newFile(name);
		Files.write(source.toPath(), data);
		int before = temporary.getRoot().list().length;
		assertThrows(IOException.class, () -> AdpcmAudioConverter.convert(source));
		assertEquals(before, temporary.getRoot().list().length);
		assertArrayEquals(data, Files.readAllBytes(source.toPath()));
	}

	private File fixture(String name) throws Exception {
		File file = temporary.newFile(name);
		Files.write(file.toPath(), resource(name));
		return file;
	}

	private static byte[] resource(String name) throws IOException {
		try (InputStream in = AdpcmAudioConverterTest.class.getResourceAsStream("/audio/adpcm/" + name)) {
			if (in == null) throw new IOException("Missing fixture " + name);
			ByteArrayOutputStream out = new ByteArrayOutputStream();
			byte[] buffer = new byte[4096];
			for (int read; (read = in.read(buffer)) != -1;) out.write(buffer, 0, read);
			return out.toByteArray();
		}
	}

	private static ByteBuffer littleEndian(File file) throws IOException {
		return ByteBuffer.wrap(Files.readAllBytes(file.toPath())).order(ByteOrder.LITTLE_ENDIAN);
	}

	private static byte[] pcmData(File wav) throws IOException {
		ByteBuffer bytes = littleEndian(wav);
		assertEquals(16000, bytes.getInt(24));
		assertEquals(1, bytes.getShort(20));
		assertEquals(8, bytes.getShort(34));
		assertEquals(bytes.limit() - 8, bytes.getInt(4));
		byte[] pcm = new byte[bytes.getInt(40)];
		bytes.position(44);
		bytes.get(pcm);
		return pcm;
	}

	private static int chunk(byte[] wav, String name) {
		ByteBuffer bytes = ByteBuffer.wrap(wav).order(ByteOrder.LITTLE_ENDIAN);
		for (int pos = 12; pos + 8 <= wav.length;) {
			if (wav[pos] == name.charAt(0) && wav[pos + 1] == name.charAt(1) &&
					wav[pos + 2] == name.charAt(2) && wav[pos + 3] == name.charAt(3)) return pos + 8;
			int size = bytes.getInt(pos + 4);
			pos += 8 + size + (size & 1);
		}
		throw new AssertionError("Missing chunk " + name);
	}

	private static double rms(byte[] data) {
		double sum = 0;
		for (int n = 32; n < data.length - 32; n++) {
			int value = (data[n] & 255) - 128;
			sum += value * value;
		}
		return Math.sqrt(sum / (data.length - 64));
	}
}
