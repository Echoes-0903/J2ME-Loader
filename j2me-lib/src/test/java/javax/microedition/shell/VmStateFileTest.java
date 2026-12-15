package javax.microedition.shell;

import static org.junit.Assert.*;

import java.io.File;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public class VmStateFileTest {
	@Rule public TemporaryFolder files = new TemporaryFolder();
	private final ByteBuffer jar = ByteBuffer.wrap(new byte[]{1, 2, 3});
	private final byte[] payload = new byte[32];
	private final VmStateFile format = new VmStateFile(jar, 2, 3, payload.length);

	@Test public void bindsJarAndGeometryAcrossSessions() throws Exception {
		File slot = files.newFile();
		assertTrue(format.write(slot, payload));
		assertEquals(0, jar.position());
		assertArrayEquals(payload, new VmStateFile(jar, 2, 3, payload.length).read(slot));
		assertNull(new VmStateFile(jar, 3, 2, payload.length).read(slot));
		assertNull(new VmStateFile(ByteBuffer.wrap(new byte[]{1, 2, 4}), 2, 3, payload.length).read(slot));
	}

	@Test public void rejectsCorruptionAndTruncation() throws Exception {
		File slot = files.newFile();
		assertTrue(format.write(slot, payload));
		try (RandomAccessFile file = new RandomAccessFile(slot, "rw")) {
			file.seek(file.length() - 33);
			file.writeByte(1);
			assertNull(format.read(slot));
			file.setLength(4);
			assertNull(format.read(slot));
		}
	}

	@Test public void failedReplacementPreservesPreviousStateAndCleansStagingFile() throws Exception {
		File slot = files.newFile();
		assertTrue(format.write(slot, payload));
		assertFalse(format.write(slot, new byte[payload.length + 1]));
		assertArrayEquals(payload, format.read(slot));
		File directory = files.newFolder();
		File child = new File(directory, "keep");
		assertTrue(child.createNewFile());
		assertFalse(format.write(directory, payload));
		assertTrue(child.isFile());
		assertEquals(2, files.getRoot().list().length);
	}
}
