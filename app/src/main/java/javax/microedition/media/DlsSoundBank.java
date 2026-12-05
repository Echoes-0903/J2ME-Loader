package javax.microedition.media;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;

/** Adapts imported DLS files to the MIDI decoder used by Android's MediaPlayer. */
final class DlsSoundBank {
	private static final int RIFF = 0x52494646;
	private static final int DLS = 0x444c5320;
	private static final int LIST = 0x4c495354;
	private static final int INSTRUMENTS = 0x6c696e73; // lins
	private static final int INSTRUMENT = 0x696e7320; // "ins "
	private static final int INSTRUMENT_HEADER = 0x696e7368; // insh
	private static final int WAVE_POOL = 0x7776706c; // wvpl
	private static final int POOL_TABLE = 0x7074626c; // ptbl
	private static final int WAVE = 0x77617665;
	private static final int FORMAT = 0x666d7420; // "fmt "
	private static final int DATA = 0x64617461;
	private static final int WAVE_FORMAT_ALAW = 6;
	private static final int MOBILE_MELODY = 0x7900;
	private static final int MOBILE_PERCUSSION = 0x7800;
	private static final int PERCUSSION_FLAG = 0x80000000;

	private DlsSoundBank() {
	}

	/** Returns the staging file, or a second temporary staging file if samples were expanded. */
	static File prepare(File stagedBank) throws IOException {
		try (RandomAccessFile file = new RandomAccessFile(stagedBank, "rw")) {
			Chunk root = readChunk(file, 0, file.length());
			if (root.id != RIFF || root.end != file.length() || root.type(file) != DLS) {
				throw new IOException("Expected a RIFF DLS sound bank");
			}
			Chunk instruments = findChunk(file, root, LIST, INSTRUMENTS);
			Chunk pool = findChunk(file, root, LIST, WAVE_POOL);
			Chunk table = findChunk(file, root, POOL_TABLE, 0);
			if (instruments == null || pool == null || table == null) {
				throw new IOException("DLS sound bank has no instruments or wave pool");
			}
			mapInstruments(file, instruments);
			return expandAlaw(stagedBank, file, root, pool, table);
		}
	}

	private static File expandAlaw(File stagedBank, RandomAccessFile file, Chunk root, Chunk pool,
								   Chunk table) throws IOException {
		HashMap<Long, Chunk> compressedFormats = new HashMap<>();
		for (long offset = pool.data + 4; offset < pool.end; ) {
			Chunk wave = readChunk(file, offset, pool.end);
			if (wave.id == LIST && wave.type(file) == WAVE) {
				Chunk format = findChunk(file, wave, FORMAT, 0);
				if (format != null && format.end - format.data >= 16) {
					file.seek(format.data);
					if (readShort(file) == WAVE_FORMAT_ALAW) compressedFormats.put(offset, format);
				}
			}
			offset = wave.next();
		}
		if (compressedFormats.isEmpty()) return stagedBank;

		File expanded = File.createTempFile("j2me-midi-pcm", ".dls", stagedBank.getParentFile());
		boolean complete = false;
		try (RandomAccessFile output = new RandomAccessFile(expanded, "rw")) {
			output.writeInt(RIFF);
			output.writeInt(0); // RIFF size, filled after replacing the wave pool
			output.writeInt(DLS);
			HashMap<Integer, Integer> offsets = new HashMap<>();
			long outputTable = 0;
			byte[] buffer = new byte[16 * 1024];
			for (long offset = root.data + 4; offset < root.end; ) {
				Chunk chunk = readChunk(file, offset, root.end);
				if (chunk.data == pool.data) {
					writeWavePool(file, output, pool, compressedFormats, offsets, buffer);
				} else {
					if (chunk.data == table.data) outputTable = output.getFilePointer() + 8;
					copyChunk(file, output, chunk, buffer);
				}
				offset = chunk.next();
			}
			finishChunk(output, 0);
			updatePoolOffsets(output, outputTable, table.end - table.data, offsets);
			complete = true;
			return expanded;
		} finally {
			if (!complete) expanded.delete();
		}
	}

	private static void writeWavePool(RandomAccessFile file, RandomAccessFile output, Chunk pool,
									  HashMap<Long, Chunk> formats, HashMap<Integer, Integer> offsets,
									  byte[] buffer) throws IOException {
		long poolStart = output.getFilePointer();
		output.writeInt(LIST);
		output.writeInt(0);
		output.writeInt(WAVE_POOL);
		long wavesStart = output.getFilePointer();
		for (long offset = pool.data + 4; offset < pool.end; ) {
			Chunk wave = readChunk(file, offset, pool.end);
			offsets.put((int) (offset - pool.data - 4), (int) (output.getFilePointer() - wavesStart));
			Chunk format = formats.get(offset);
			if (format == null) {
				copyChunk(file, output, wave, buffer);
			} else {
				writePcmWave(file, output, wave, format, buffer);
			}
			offset = wave.next();
		}
		finishChunk(output, poolStart);
	}

	private static void writePcmWave(RandomAccessFile file, RandomAccessFile output, Chunk wave,
									 Chunk format, byte[] buffer) throws IOException {
		file.seek(format.data + 2);
		int channels = readShort(file);
		int sampleRate = readInt(file);
		file.skipBytes(6); // bytes per second and block alignment
		if (channels != 1 || readShort(file) != 8) {
			throw new IOException("Expected a mono 8-bit A-law wave");
		}
		long start = output.getFilePointer();
		output.writeInt(LIST);
		output.writeInt(0);
		output.writeInt(WAVE);
		for (long offset = wave.data + 4; offset < wave.end; ) {
			Chunk part = readChunk(file, offset, wave.end);
			if (part.id == FORMAT) {
				output.writeInt(FORMAT);
				writeInt(output, 16);
				writeShort(output, 1); // PCM
				writeShort(output, 1); // mono
				writeInt(output, sampleRate);
				writeInt(output, sampleRate * 2);
				writeShort(output, 2); // block alignment
				writeShort(output, 16); // bits per sample
			} else if (part.id == DATA) {
				writePcmSamples(file, output, part, buffer);
			} else {
				copyChunk(file, output, part, buffer);
			}
			offset = part.next();
		}
		finishChunk(output, start);
	}

	private static void writePcmSamples(RandomAccessFile file, RandomAccessFile output, Chunk data,
										byte[] buffer) throws IOException {
		int remaining = (int) (data.end - data.data);
		output.writeInt(DATA);
		writeInt(output, remaining * 2);
		file.seek(data.data);
		while (remaining > 0) {
			int count = Math.min(remaining, buffer.length / 2);
			file.readFully(buffer, 0, count);
			for (int index = count - 1; index >= 0; index--) {
				int sample = decodeAlaw(buffer[index]);
				buffer[2 * index] = (byte) sample;
				buffer[2 * index + 1] = (byte) (sample >> 8);
			}
			output.write(buffer, 0, count * 2);
			remaining -= count;
		}
	}

	private static int decodeAlaw(byte code) {
		int value = code ^ 0x55;
		int segment = (value >>> 4) & 7;
		int mantissa = (value & 15) << 4;
		int magnitude = segment == 0 ? mantissa + 8 : (mantissa + 264) << (segment - 1);
		return (value & 0x80) != 0 ? magnitude : -magnitude;
	}

	private static void updatePoolOffsets(RandomAccessFile output, long table, long size,
										  HashMap<Integer, Integer> offsets) throws IOException {
		if (size < 8) throw new IOException("Incomplete DLS pool table");
		output.seek(table);
		int headerSize = readInt(output);
		int cues = readInt(output);
		if (headerSize < 8 || headerSize > size || cues < 0 || cues > (size - headerSize) / 4) {
			throw new IOException("Invalid DLS pool table");
		}
		for (int index = 0; index < cues; index++) {
			long position = table + headerSize + 4L * index;
			output.seek(position);
			Integer offset = offsets.get(readInt(output));
			if (offset == null) throw new IOException("DLS pool cue does not reference a wave");
			output.seek(position);
			writeInt(output, offset);
		}
	}

	private static void finishChunk(RandomAccessFile output, long start) throws IOException {
		long end = output.getFilePointer();
		output.seek(start + 4);
		writeInt(output, (int) (end - start - 8));
		output.seek(end);
	}

	private static void copyChunk(RandomAccessFile file, RandomAccessFile output, Chunk chunk,
								  byte[] buffer) throws IOException {
		file.seek(chunk.data - 8);
		long remaining = chunk.next() - file.getFilePointer();
		while (remaining > 0) {
			int count = (int) Math.min(remaining, buffer.length);
			file.readFully(buffer, 0, count);
			output.write(buffer, 0, count);
			remaining -= count;
		}
	}

	private static int readShort(RandomAccessFile file) throws IOException {
		return Short.reverseBytes(file.readShort()) & 0xffff;
	}

	private static int readInt(RandomAccessFile file) throws IOException {
		return Integer.reverseBytes(file.readInt());
	}

	private static void writeShort(RandomAccessFile file, int value) throws IOException {
		file.writeShort(Short.reverseBytes((short) value));
	}

	private static void writeInt(RandomAccessFile file, int value) throws IOException {
		file.writeInt(Integer.reverseBytes(value));
	}

	private static Chunk findChunk(RandomAccessFile file, Chunk parent, int id, int type) throws IOException {
		for (long offset = parent.data + 4; offset < parent.end; ) {
			Chunk child = readChunk(file, offset, parent.end);
			if (child.id == id && (id != LIST || child.type(file) == type)) return child;
			offset = child.next();
		}
		return null;
	}

	private static void mapInstruments(RandomAccessFile file, Chunk list) throws IOException {
		ArrayList<BankChange> changes = new ArrayList<>();
		HashSet<Integer> mobilePresets = new HashSet<>();
		for (long offset = list.data + 4; offset < list.end; ) {
			Chunk instrument = readChunk(file, offset, list.end);
			offset = instrument.next();
			if (instrument.id != LIST || instrument.type(file) != INSTRUMENT) continue;
			for (long child = instrument.data + 4; child < instrument.end; ) {
				Chunk header = readChunk(file, child, instrument.end);
				child = header.next();
				if (header.id != INSTRUMENT_HEADER) continue;
				if (header.end - header.data < 12) throw new IOException("Incomplete DLS instrument header");
				long bankOffset = header.data + 4;
				file.seek(bankOffset);
				int bank = Integer.reverseBytes(file.readInt());
				int program = Integer.reverseBytes(file.readInt()) & 0x7f;
				int bankNumber = bank & ~PERCUSSION_FLAG;
				if (bankNumber == MOBILE_MELODY || bankNumber == MOBILE_PERCUSSION) {
					mobilePresets.add((bankNumber << 8) | program);
				} else if (bankNumber == 0) {
					int mobileBank = bank == 0 ? MOBILE_MELODY : MOBILE_PERCUSSION;
					changes.add(new BankChange(bankOffset, mobileBank, program));
				}
				break;
			}
		}
		for (BankChange change : changes) {
			if (!mobilePresets.add((change.bank << 8) | change.program)) continue;
			file.seek(change.offset);
			file.writeInt(Integer.reverseBytes(change.bank));
		}
	}

	private static Chunk readChunk(RandomAccessFile file, long start, long limit) throws IOException {
		if (limit - start < 8) throw new IOException("Incomplete DLS chunk");
		file.seek(start);
		int id = file.readInt();
		long size = Integer.reverseBytes(file.readInt()) & 0xffffffffL;
		Chunk chunk = new Chunk(id, start + 8, start + 8 + size);
		if (chunk.end > limit) throw new IOException("DLS chunk exceeds enclosing data");
		return chunk;
	}

	private static final class Chunk {
		final int id;
		final long data;
		final long end;

		Chunk(int id, long data, long end) {
			this.id = id;
			this.data = data;
			this.end = end;
		}

		long next() {
			return end + ((end - data) & 1);
		}

		int type(RandomAccessFile file) throws IOException {
			if (end - data < 4) throw new IOException("Incomplete DLS chunk type");
			file.seek(data);
			return file.readInt();
		}
	}

	private static final class BankChange {
		final long offset;
		final int bank;
		final int program;

		BankChange(long offset, int bank, int program) {
			this.offset = offset;
			this.bank = bank;
			this.program = program;
		}
	}
}
