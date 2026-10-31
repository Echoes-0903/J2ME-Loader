/*
 * Copyright 2026 J2ME Loader contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package javax.microedition.media;

import java.io.BufferedOutputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;

/** The ADPCM WAV and SMAF audio subset used by the former compact FFmpeg dependency. */
final class AdpcmAudioConverter {

	private static final int IMA = 0x11;
	private static final int YAMAHA = 0x20;
	private static final int[] IMA_STEPS = {
			7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
			34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
			130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371,
			408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166,
			1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024,
			3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845,
			8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
			20350, 22385, 24623, 27086, 29794, 32767
	};
	private static final int[] IMA_INDEX = {-1, -1, -1, -1, 2, 4, 6, 8};
	private static final int[] YAMAHA_SCALE = {230, 230, 230, 230, 307, 409, 512, 614};
	private static final int[] SMAF_RATES = {4000, 8000, 11025, 22050, 44100};

	private AdpcmAudioConverter() {
	}

	/** Returns the source unchanged for other formats. The source is never deleted or modified. */
	static File convert(File source) throws IOException {
		try (PcmWavWriter output = new PcmWavWriter(source.getParentFile())) {
			if (!decode(source, output)) return source;
			output.finish();
			return output.file;
		}
	}

	interface PcmSink {
		void start(int sampleRate, int channels) throws IOException;
		void write(int left, int right) throws IOException;
	}

	// Keeping decoding separate from WAV output permits exact PCM comparisons with reference files.
	static boolean decode(File source, PcmSink output) throws IOException {
		try (RandomAccessFile input = new RandomAccessFile(source, "r")) {
			Format format = readFormat(input);
			if (format == null) return false;
			if (format.channels < 1 || format.channels > 2 ||
					format.sampleRate < 1000 || format.sampleRate > 192000) {
				throw new IOException("Invalid ADPCM channel count or sample rate");
			}
			output.start(format.sampleRate, format.channels);
			input.seek(format.offset);
			if (format.codec == IMA) decodeIma(input, format, output);
			else decodeYamaha(input, format, output);
			return true;
		}
	}

	private static final class Format {
		int codec, channels, sampleRate, blockAlign, samplesPerBlock;
		long offset = -1, size, sampleCount = Long.MAX_VALUE;
	}

	private static Format readFormat(RandomAccessFile input) throws IOException {
		if (input.length() < 12) return null;
		int signature = input.readInt();
		if (signature == 0x52494646) return readWav(input); // RIFF
		if (signature == 0x4d4d4d44) return readMmf(input); // MMMD
		return null;
	}

	private static Format readWav(RandomAccessFile input) throws IOException {
		long end = 8 + readU32Le(input);
		if (input.readInt() != 0x57415645) return null; // WAVE
		checkEnd(input, end, input.length());
		Format format = new Format();
		while (input.getFilePointer() + 8 <= end) {
			int tag = input.readInt();
			long size = readU32Le(input);
			long next = input.getFilePointer() + size;
			checkEnd(input, next, end);
			if (tag == 0x666d7420) { // fmt
				if (size < 16) throw new IOException("Truncated WAV format");
				int codec = readU16Le(input);
				if (codec != IMA && codec != 0x69 && codec != YAMAHA) return null;
				format.codec = codec == 0x69 ? IMA : codec;
				format.channels = readU16Le(input);
				long rate = readU32Le(input);
				if (rate > Integer.MAX_VALUE) throw new IOException("Invalid WAV sample rate");
				format.sampleRate = (int) rate;
				readU32Le(input); // average bytes per second
				format.blockAlign = readU16Le(input);
				if (readU16Le(input) != 4) throw new IOException("Unsupported ADPCM sample width");
				if (format.codec == IMA) {
					if (format.blockAlign < 4 * format.channels) {
						throw new IOException("Invalid IMA block alignment");
					}
					if (size >= 20 && readU16Le(input) >= 2) {
						format.samplesPerBlock = readU16Le(input);
					}
				}
			} else if (tag == 0x64617461 && format.offset < 0) { // data
				format.offset = input.getFilePointer();
				format.size = size;
			} else if (tag == 0x66616374 && size >= 4) { // fact
				long count = readU32Le(input);
				if (count > 0 && count != 0xffffffffL) format.sampleCount = count;
			}
			// RIFF chunks are padded to an even byte boundary; the pad isn't audio data.
			input.seek(next + (size & 1));
		}
		if (format.codec == 0) return null;
		if (format.offset < 0 || format.size == 0) throw new IOException("WAV has no ADPCM data");
		return format;
	}

	private static Format readMmf(RandomAccessFile input) throws IOException {
		long end = 8 + (input.readInt() & 0xffffffffL);
		checkEnd(input, end, input.length());
		while (input.getFilePointer() + 8 <= end) {
			int tag = input.readInt();
			long size = input.readInt() & 0xffffffffL;
			long next = input.getFilePointer() + size;
			checkEnd(input, next, end);
			if ((tag >>> 8) == 0x415452) { // ATRx: sampled audio, not MTRx MIDI events
				if (next - input.getFilePointer() < 6) throw new IOException("Truncated SMAF track");
				input.skipBytes(2); // format and sequence type
				int params = input.readUnsignedByte();
				int rateCode = params & 15;
				if (((params >>> 4) & 7) != 1) return null; // Yamaha ADPCM
				if (rateCode >= SMAF_RATES.length) throw new IOException("Invalid SMAF sample rate");
				Format format = new Format();
				format.codec = YAMAHA;
				format.channels = (params >>> 7) + 1;
				format.sampleRate = SMAF_RATES[rateCode];
				input.skipBytes(3); // wave base bit and time bases
				while (input.getFilePointer() + 8 <= next) {
					int child = input.readInt();
					long childSize = input.readInt() & 0xffffffffL;
					long childEnd = input.getFilePointer() + childSize;
					checkEnd(input, childEnd, next);
					if ((child >>> 8) == 0x417761) { // Awax
						format.offset = input.getFilePointer();
						format.size = childSize;
						if (childSize == 0) throw new IOException("SMAF has no ADPCM data");
						return format;
					}
					input.seek(childEnd);
				}
				throw new IOException("SMAF audio track has no wave data");
			}
			input.seek(next);
		}
		return null;
	}

	private static void decodeIma(RandomAccessFile input, Format format, PcmSink output)
			throws IOException {
		byte[] block = new byte[format.blockAlign];
		int[] predictor = new int[2];
		int[] index = new int[2];
		int[][] samples = new int[2][8];
		long remaining = format.size;
		long frames = 0;
		while (remaining > 0 && frames < format.sampleCount) {
			int size = (int) Math.min(block.length, remaining);
			input.readFully(block, 0, size);
			remaining -= size;
			int headerSize = 4 * format.channels;
			if (size < headerSize) throw new IOException("Truncated IMA block header");
			for (int channel = 0; channel < format.channels; channel++) {
				int pos = channel * 4;
				predictor[channel] = (short) ((block[pos] & 255) | (block[pos + 1] << 8));
				index[channel] = block[pos + 2] & 255;
				if (index[channel] > 88) throw new IOException("Invalid IMA step index");
			}
			output.write(predictor[0], predictor[format.channels - 1]);
			frames++;
			int blockFrames = 1;
			int limit = format.samplesPerBlock == 0 ? Integer.MAX_VALUE : format.samplesPerBlock;
			for (int pos = headerSize; pos < size && blockFrames < limit; pos += 4 * format.channels) {
				int count = Math.min(4, Math.max(0, size - pos - 4 * (format.channels - 1))) * 2;
				count = (int) Math.min(count, Math.min(limit - blockFrames, format.sampleCount - frames));
				for (int channel = 0; channel < format.channels; channel++) {
					for (int n = 0; n < count; n++) {
						int value = block[pos + channel * 4 + n / 2] & 255;
						int nibble = (value >>> ((n & 1) * 4)) & 15;
						int step = IMA_STEPS[index[channel]];
						int delta = ((2 * (nibble & 7) + 1) * step) >> 3;
						predictor[channel] = clip(predictor[channel] + ((nibble & 8) == 0 ? delta : -delta));
						index[channel] = Math.max(0, Math.min(88, index[channel] + IMA_INDEX[nibble & 7]));
						samples[channel][n] = predictor[channel];
					}
				}
				for (int n = 0; n < count; n++) output.write(samples[0][n], samples[format.channels - 1][n]);
				frames += count;
				blockFrames += count;
			}
		}
	}

	private static void decodeYamaha(RandomAccessFile input, Format format, PcmSink output)
			throws IOException {
		byte[] buffer = new byte[4096];
		int[] predictor = new int[2];
		int[] step = {127, 127};
		long remaining = format.size;
		long frames = 0;
		while (remaining > 0 && frames < format.sampleCount) {
			int size = (int) Math.min(buffer.length, remaining);
			input.readFully(buffer, 0, size);
			remaining -= size;
			for (int n = 0; n < size && frames < format.sampleCount; n++) {
				for (int half = 0; half < 2 && frames < format.sampleCount; half++) {
					int channel = format.channels == 1 ? 0 : half;
					int nibble = ((buffer[n] & 255) >>> (half * 4)) & 15;
					int delta = ((2 * (nibble & 7) + 1) * step[channel]) / 8;
					predictor[channel] = clip(predictor[channel] + ((nibble & 8) == 0 ? delta : -delta));
					step[channel] = Math.max(127, Math.min(24576, (step[channel] * YAMAHA_SCALE[nibble & 7]) >> 8));
					if (format.channels == 1 || half == 1) {
						output.write(predictor[0], predictor[format.channels - 1]);
						frames++;
					}
				}
			}
		}
	}

	private static int clip(int value) {
		return Math.max(-32768, Math.min(32767, value));
	}

	private static int readU16Le(RandomAccessFile input) throws IOException {
		return input.readUnsignedByte() | (input.readUnsignedByte() << 8);
	}

	private static long readU32Le(RandomAccessFile input) throws IOException {
		return Integer.reverseBytes(input.readInt()) & 0xffffffffL;
	}

	private static void checkEnd(RandomAccessFile input, long end, long parentEnd) throws IOException {
		if (end < input.getFilePointer() || end > parentEnd) throw new IOException("Truncated audio chunk");
	}

	/** Bounded-memory, windowed-sinc resampling to the previous 16 kHz, PCM-U8 WAV output. */
	private static final class PcmWavWriter implements PcmSink, Closeable {
		private static final int OUTPUT_RATE = 16000;
		private final File directory;
		private File file;
		private OutputStream stream;
		private boolean finished;
		private int sampleRate, channels, radius;
		private double cutoff;
		private int[][] ring;
		private final int[] first = new int[2];
		private long inputFrames, outputFrames;

		PcmWavWriter(File directory) {
			this.directory = directory;
		}

		@Override
		public void start(int sampleRate, int channels) throws IOException {
			this.sampleRate = sampleRate;
			this.channels = channels;
			cutoff = Math.min(1.0, OUTPUT_RATE * 0.97 / sampleRate);
			radius = (int) Math.ceil(16 / cutoff);
			ring = new int[channels][2 * radius + 2];
			file = File.createTempFile("media-pcm", ".wav", directory);
			stream = new BufferedOutputStream(new FileOutputStream(file));
			stream.write(new byte[44]);
		}

		@Override
		public void write(int left, int right) throws IOException {
			if (sampleRate == OUTPUT_RATE) {
				writeFrame(left, right);
				inputFrames++;
				return;
			}
			if (inputFrames == 0) {
				first[0] = left;
				first[1] = right;
			}
			int pos = (int) (inputFrames % ring[0].length);
			ring[0][pos] = left;
			if (channels == 2) ring[1][pos] = right;
			inputFrames++;
			while (outputFrames * sampleRate / OUTPUT_RATE + radius < inputFrames) resampleFrame();
		}

		private void resampleFrame() throws IOException {
			long position = outputFrames * sampleRate;
			long center = position / OUTPUT_RATE;
			double fraction = (position % OUTPUT_RATE) / (double) OUTPUT_RATE;
			double weightSum = 0, left = 0, right = 0;
			for (int tap = 1 - radius; tap <= radius; tap++) {
				double distance = tap - fraction;
				double angle = Math.PI * distance * cutoff;
				double sinc = Math.abs(angle) < 1e-10 ? 1 : Math.sin(angle) / angle;
				double weight = sinc * (0.5 + 0.5 * Math.cos(Math.PI * distance / radius));
				long frame = center + tap;
				int pos = (int) (Math.max(0, Math.min(inputFrames - 1, frame)) % ring[0].length);
				left += weight * (frame < 0 ? first[0] : ring[0][pos]);
				if (channels == 2) right += weight * (frame < 0 ? first[1] : ring[1][pos]);
				weightSum += weight;
			}
			writeFrame(clip((int) Math.round(left / weightSum)), clip((int) Math.round(right / weightSum)));
		}

		private void writeFrame(int left, int right) throws IOException {
			if ((outputFrames + 1) * channels > 0xffffffffL - 37) throw new IOException("PCM WAV is too large");
			stream.write((left >> 8) + 128);
			if (channels == 2) stream.write((right >> 8) + 128);
			outputFrames++;
		}

		void finish() throws IOException {
			long targetFrames = (inputFrames * OUTPUT_RATE + sampleRate - 1) / sampleRate;
			while (outputFrames < targetFrames) resampleFrame();
			if (outputFrames == 0) throw new IOException("ADPCM has no samples");
			long dataSize = outputFrames * channels;
			if ((dataSize & 1) != 0) stream.write(0);
			stream.close();
			stream = null;
			try (RandomAccessFile header = new RandomAccessFile(file, "rw")) {
				header.writeBytes("RIFF");
				header.writeInt(Integer.reverseBytes((int) (36 + dataSize + (dataSize & 1))));
				header.writeBytes("WAVEfmt ");
				header.writeInt(Integer.reverseBytes(16));
				header.writeShort(Short.reverseBytes((short) 1)); // PCM
				header.writeShort(Short.reverseBytes((short) channels));
				header.writeInt(Integer.reverseBytes(OUTPUT_RATE));
				header.writeInt(Integer.reverseBytes(OUTPUT_RATE * channels));
				header.writeShort(Short.reverseBytes((short) channels));
				header.writeShort(Short.reverseBytes((short) 8));
				header.writeBytes("data");
				header.writeInt(Integer.reverseBytes((int) dataSize));
			}
			finished = true;
		}

		@Override
		public void close() throws IOException {
			try {
				if (stream != null) stream.close();
			} finally {
				if (!finished && file != null) file.delete();
			}
		}
	}
}
