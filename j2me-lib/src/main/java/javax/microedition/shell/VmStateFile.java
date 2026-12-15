package javax.microedition.shell;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;

/** J2ME state v2. Bind the entire payload (including NanoJ2ME's header) to the exact JAR and screen. */
final class VmStateFile {
	private static final int MAGIC = 0x4A325302; // J2S + format version
	private static final int SHA_BYTES = 32;
	private final byte[] header;
	private final int frameBytes;
	private final int maxPayload;

	VmStateFile(ByteBuffer jar, int width, int height, int blobLimit) {
		MessageDigest hash = sha256();
		hash.update(jar.duplicate());
		header = ByteBuffer.allocate(12 + SHA_BYTES).putInt(MAGIC)
				.putInt(width).putInt(height).put(hash.digest()).array();
		frameBytes = width * height * 4;
		maxPayload = 1 + frameBytes + blobLimit;
	}

	private static MessageDigest sha256() {
		try {
			return MessageDigest.getInstance("SHA-256");
		} catch (NoSuchAlgorithmException e) {
			throw new AssertionError(e);
		}
	}

	private byte[] checksum(byte[] payload) {
		MessageDigest hash = sha256();
		hash.update(header);
		return hash.digest(payload);
	}

	byte[] read(File source) throws IOException {
		try (FileInputStream file = new FileInputStream(source);
			 DataInputStream in = new DataInputStream(file)) {
			long size = file.getChannel().size() - header.length - SHA_BYTES;
			if (size <= 1 + frameBytes || size > maxPayload) return null;
			byte[] actual = new byte[header.length];
			in.readFully(actual);
			if (!Arrays.equals(actual, header)) return null;
			byte[] payload = new byte[(int) size];
			in.readFully(payload);
			byte[] expected = new byte[SHA_BYTES];
			in.readFully(expected);
			if (payload[0] != 0 && payload[0] != 1) return null;
			if (in.read() != -1 || !MessageDigest.isEqual(expected, checksum(payload))) return null;
			return payload;
		}
	}

	boolean write(File target, byte[] payload) throws IOException {
		if (payload.length > maxPayload) return false;
		File staging = File.createTempFile(".j2me-", ".tmp", target.getAbsoluteFile().getParentFile());
		try {
			try (FileOutputStream out = new FileOutputStream(staging)) {
				out.write(header);
				out.write(payload);
				out.write(checksum(payload));
				out.getFD().sync();
			}
			return staging.renameTo(target);
		} finally {
			staging.delete();
		}
	}
}
