package javax.microedition.media;

import android.media.MediaPlayer;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayInputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

import ru.playsoftware.j2meloader.util.IOUtils;

/** Validates imported banks and wraps DLS-backed MIDI in Mobile XMF for Android. */
public final class MidiSoundBank {
	private static final int MAX_XMF_SIZE = 0x0fffffff;
	private static final byte[] PROBE_MIDI = {
			'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
			'M', 'T', 'r', 'k', 0, 0, 0, 12,
			0, (byte) 0x90, 60, 90, 96, (byte) 0x80, 60, 0, 0, (byte) 0xff, 0x2f, 0
	};

	private MidiSoundBank() {
	}

	/** Validates a staging copy using the same synthesizer that plays it in game. */
	public static File prepare(File bank, File cacheDirectory) throws IOException {
		if (isSoundFont(bank)) {
			SoundFontSynth.close(SoundFontSynth.load(bank));
			return bank;
		}
		File prepared = DlsSoundBank.prepare(bank);
		boolean valid = false;
		try {
			File probe = File.createTempFile("midi-bank", ".mxmf", cacheDirectory);
			try {
				write(probe, prepared, new ByteArrayInputStream(PROBE_MIDI), PROBE_MIDI.length);
				MediaPlayer player = new MediaPlayer();
				try (FileInputStream input = new FileInputStream(probe)) {
					player.setDataSource(input.getFD());
					player.prepare();
				} finally {
					player.release();
				}
			} finally {
				probe.delete();
			}
			valid = true;
			return prepared;
		} finally {
			if (!valid && prepared != bank) prepared.delete();
		}
	}

	static boolean isSoundFont(File bank) throws IOException {
		try (DataInputStream input = new DataInputStream(new FileInputStream(bank))) {
			return input.readInt() == 0x52494646 && input.skipBytes(4) == 4
					&& input.readInt() == 0x7366626b; // RIFF sfbk
		}
	}

	static void write(File output, File bank, InputStream midi, long midiSize) throws IOException {
		try (FileInputStream bankFile = new FileInputStream(bank);
			 DataInputStream dls = new DataInputStream(new BufferedInputStream(bankFile));
			 DataOutputStream out = new DataOutputStream(new BufferedOutputStream(new FileOutputStream(output)))) {
			long bankSize = bankFile.getChannel().size();
			dls.mark(12);
			if (dls.readInt() != 0x52494646
					|| (Integer.reverseBytes(dls.readInt()) & 0xffffffffL) + 8 != bankSize
					|| dls.readInt() != 0x444c5320) {
				throw new IOException("Expected a RIFF DLS sound bank");
			}
			dls.reset();

			if (midiSize > MAX_XMF_SIZE || bankSize > MAX_XMF_SIZE) {
				throw new IOException("Mobile XMF resource is too large");
			}
			int bankNode = nodeSize((int) bankSize);
			int midiNode = nodeSize((int) midiSize);
			int rootNode = nodeSize(bankNode + midiNode);
			int treeStart = fileHeaderSize(rootNode);
			int fileLength = treeStart + rootNode;
			if (fileLength > MAX_XMF_SIZE) {
				throw new IOException("Mobile XMF file is too large");
			}

			out.writeBytes("XMF_2.00");
			out.writeInt(2); // Mobile XMF
			out.writeInt(1); // Mobile XMF revision
			writeVlq(out, fileLength);
			out.writeByte(0); // No metadata types table
			writeVlq(out, treeStart);
			writeVlq(out, fileLength - 1);
			writeNodeHeader(out, rootNode, 2);
			writeNodeHeader(out, bankNode, 0);
			IOUtils.copy(dls, out);
			writeNodeHeader(out, midiNode, 0);
			IOUtils.copy(midi, out);
		}
	}

	private static int fileHeaderSize(int treeSize) {
		int size = 20;
		int measured;
		do {
			measured = size;
			int fileLength = measured + treeSize;
			size = 17 + vlqSize(fileLength) + vlqSize(measured) + vlqSize(fileLength - 1);
		} while (size != measured);
		return size;
	}

	private static int nodeSize(int payloadSize) {
		// Besides its size VLQ, each node has four one-byte header fields and an inline reference.
		int withoutLength = payloadSize + 5;
		return withoutLength + vlqSize(withoutLength + vlqSize(withoutLength));
	}

	private static void writeNodeHeader(DataOutputStream out, int nodeSize, int children) throws IOException {
		writeVlq(out, nodeSize);
		out.writeByte(children);
		out.writeByte(vlqSize(nodeSize) + 4);
		out.writeByte(0); // No node metadata
		out.writeByte(0); // No unpackers
		out.writeByte(1); // Inline resource
	}

	private static int vlqSize(int value) {
		return Math.max(1, (Integer.SIZE - Integer.numberOfLeadingZeros(value) + 6) / 7);
	}

	private static void writeVlq(DataOutputStream out, int value) throws IOException {
		for (int shift = (vlqSize(value) - 1) * 7; shift > 0; shift -= 7) {
			out.writeByte((value >>> shift) | 0x80);
		}
		out.writeByte(value & 0x7f);
	}
}
