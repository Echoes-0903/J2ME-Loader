package javax.microedition.shell;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.lang.reflect.InvocationTargetException;
import java.util.LinkedHashMap;
import java.util.Map;

import javax.microedition.midlet.MIDlet;

import ru.playsoftware.j2meloader.config.Config;
import ru.woesss.j2me.jar.Descriptor;

/** Embedded loader variant that does not require the launcher application's ACRA setup. */
final class EmbeddedMicroLoader extends MicroLoader {
	private final J2meInstaller.PreparedApp app;
	private final boolean jit;
	private final PrivateMidlet.Failure failure;

	EmbeddedMicroLoader(Context context, J2meInstaller.PreparedApp app, boolean jit, PrivateMidlet.Failure failure) {
		super(context, app.directory.getAbsolutePath());
		this.app = app;
		this.jit = jit;
		this.failure = failure;
	}

	@Override
	MIDlet loadMIDlet(String mainClass) throws ClassNotFoundException, InstantiationException,
			IllegalAccessException, NoSuchMethodException, InvocationTargetException, IOException {
		if (app.rawJar == null) return super.loadMIDlet(mainClass);
		AppClassLoader.setDataDir(app.directory);
		return new PrivateMidlet(app.rawJar, mainClass, jit, failure);
	}

	@Override
	LinkedHashMap<String, String> loadMIDletList() throws IOException {
		Descriptor descriptor = app.rawJar != null ? app.descriptor :
				new Descriptor(new File(app.directory, Config.MIDLET_MANIFEST_FILE), false);
		Map<String, String> attributes = descriptor.getAttrs();
		MIDlet.initProps(attributes);
		LinkedHashMap<String, String> midlets = new LinkedHashMap<>();
		for (int index = 1; ; index++) {
			String value = attributes.get("MIDlet-" + index);
			if (value == null) {
				break;
			}
			String className = value.substring(value.lastIndexOf(',') + 1).trim();
			String title = value.substring(0, value.indexOf(',')).trim();
			midlets.put(className, title);
		}
		return midlets;
	}
}
