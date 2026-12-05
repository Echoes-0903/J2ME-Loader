package javax.microedition.media;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/** Converts between MMAPI microseconds and the ticks used by FluidSynth's SMF player. */
final class MidiTimeline {
	private static final int DEFAULT_TEMPO = 500000;
	private final int division;
	private final List<Tempo> tempoChanges;
	private final long duration;

	private MidiTimeline(int division, int endTick, List<Tempo> tempoChanges) {
		this.division = division;
		this.tempoChanges = tempoChanges;
		Tempo previous = tempoChanges.get(0);
		for (int index = 1; index < tempoChanges.size(); index++) {
			Tempo next = tempoChanges.get(index);
			next.timeUnits = previous.timeUnits + (long) (next.tick - previous.tick) * previous.usecPerBeat;
			previous = next;
		}
		duration = (previous.timeUnits + (long) (endTick - previous.tick) * previous.usecPerBeat) / division;
	}

	static MidiTimeline read(File path) throws IOException {
		try (RandomAccessFile file = new RandomAccessFile(path, "r")) {
			if (file.readInt() != 0x4d546864 || file.readInt() != 6) throw invalidMidi();
			int format = file.readUnsignedShort();
			int tracks = file.readUnsignedShort();
			int division = file.readShort();
			// FluidSynth accepts format 0/1 with metrical timing.
			if (format > 1 || tracks == 0 || division <= 0) throw invalidMidi();
			List<Tempo> tempos = new ArrayList<>();
			tempos.add(new Tempo(0, DEFAULT_TEMPO));
			int endTick = 0;
			for (int index = 0; index < tracks; index++) {
				if (file.readInt() != 0x4d54726b) throw invalidMidi();
				int size = file.readInt();
				long end = file.getFilePointer() + size;
				if (size < 0 || end > file.length()) throw invalidMidi();
				endTick = Math.max(endTick, readTrack(file, end, tempos));
				file.seek(end);
			}
			Collections.sort(tempos, (left, right) -> Integer.compare(left.tick, right.tick));
			return new MidiTimeline(division, endTick, tempos);
		}
	}

	private static int readTrack(RandomAccessFile file, long end, List<Tempo> tempos) throws IOException {
		int tick = 0;
		int runningStatus = 0;
		while (file.getFilePointer() < end) {
			int delta = readVlq(file);
			if (delta > Integer.MAX_VALUE - tick) throw invalidMidi();
			tick += delta;
			int first = file.readUnsignedByte();
			int status = first < 0x80 ? runningStatus : first;
			if (status == 0xff) {
				int type = file.readUnsignedByte();
				int length = readVlq(file);
				long next = file.getFilePointer() + length;
				if (next > end) throw invalidMidi();
				if (type == 0x51 && length == 3) {
					int tempo = (file.readUnsignedByte() << 16) | file.readUnsignedShort();
					if (tempo == 0) throw invalidMidi();
					tempos.add(new Tempo(tick, tempo));
				}
				file.seek(next);
				if (type == 0x2f) return tick;
			} else if (status == 0xf0 || status == 0xf7) {
				int length = readVlq(file);
				skip(file, end, length);
				runningStatus = 0;
			} else if (status >= 0x80 && status < 0xf0) {
				runningStatus = status;
				int type = status & 0xf0;
				int dataBytes = type == 0xc0 || type == 0xd0 ? 1 : 2;
				skip(file, end, first < 0x80 ? dataBytes - 1 : dataBytes);
			} else {
				throw invalidMidi();
			}
		}
		return tick;
	}

	private static int readVlq(RandomAccessFile file) throws IOException {
		int value = 0;
		for (int index = 0; index < 4; index++) {
			int next = file.readUnsignedByte();
			value = (value << 7) | (next & 0x7f);
			if ((next & 0x80) == 0) return value;
		}
		throw invalidMidi();
	}

	private static void skip(RandomAccessFile file, long end, int length) throws IOException {
		long next = file.getFilePointer() + length;
		if (next > end) throw invalidMidi();
		file.seek(next);
	}

	private static IOException invalidMidi() {
		return new IOException("Unsupported or invalid Standard MIDI file");
	}

	long duration() {
		return duration;
	}

	int tickAt(long usec) {
		long timeUnits = Math.min(duration, Math.max(0, usec)) * division;
		int low = 0;
		int high = tempoChanges.size();
		while (high - low > 1) {
			int middle = (low + high) / 2;
			if (tempoChanges.get(middle).timeUnits <= timeUnits) low = middle;
			else high = middle;
		}
		Tempo tempo = tempoChanges.get(low);
		return (int) (tempo.tick + (timeUnits - tempo.timeUnits) / tempo.usecPerBeat);
	}

	private static final class Tempo {
		final int tick;
		final int usecPerBeat;
		long timeUnits;

		Tempo(int tick, int usecPerBeat) {
			this.tick = tick;
			this.usecPerBeat = usecPerBeat;
		}
	}
}
