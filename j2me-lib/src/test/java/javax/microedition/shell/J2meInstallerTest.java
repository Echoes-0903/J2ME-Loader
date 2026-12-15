package javax.microedition.shell;

import static org.junit.Assert.*;

import java.io.File;
import java.nio.file.Files;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public class J2meInstallerTest {
	@Rule public TemporaryFolder files = new TemporaryFolder();

	@Test public void scratchpadSeedsOnlyTheMatchingTitleAndKeepsProgress() throws Exception {
		File jar = files.newFile("Game.one.jar");
		File drive = files.newFolder();
		File target = new File(drive, "scratchpad/Game.one/0/Game.one.sp");
		files.newFile("Other.sp");
		J2meInstaller.importScratchpad(jar, drive);
		assertFalse(target.exists());

		File source = files.newFile("Game.one.sp");
		Files.write(source.toPath(), new byte[]{1, 2});
		J2meInstaller.importScratchpad(jar, drive);
		assertArrayEquals(new byte[]{1, 2}, Files.readAllBytes(target.toPath()));
		Files.write(target.toPath(), new byte[]{3});
		J2meInstaller.importScratchpad(jar, drive);
		assertArrayEquals(new byte[]{3}, Files.readAllBytes(target.toPath()));
		assertArrayEquals(new byte[]{1, 2}, Files.readAllBytes(source.toPath()));
	}
}
