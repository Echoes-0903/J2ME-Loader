/*
 * Copyright 2012 Kulikov Dmitriy
 * Copyright 2017-2023 Nikita Shakarun
 * Copyright 2019-2025 Yury Kharchenko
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

package javax.microedition.util;

import android.app.Application;
import android.app.Activity;
import android.content.Context;
import android.content.res.Resources;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.view.Display;
import android.view.WindowManager;

import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.lang.ref.WeakReference;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.Objects;

import javax.microedition.lcdui.keyboard.VirtualKeyboard;
import javax.microedition.shell.AppClassLoader;
import javax.microedition.shell.ExternalVideoOutput;
import javax.microedition.shell.J2meHost;

import ru.playsoftware.j2meloader.BuildConfig;
import ru.playsoftware.j2meloader.config.Config;

public class ContextHolder {
	private static Display display;
	private static VirtualKeyboard vk;
	private static WeakReference<Activity> currentActivity;
	private static WeakReference<J2meHost> currentHost;
	private static ExternalVideoOutput externalVideoOutput;
	private static VibrationController vibrationController;
	private static Context appContext;
	private static Resources runtimeResources;
	private static volatile Typeface overlayTypeface = Typeface.DEFAULT;
	private static final ArrayList<ActivityResultListener> resultListeners = new ArrayList<>();
	private static boolean vibrationEnabled;

	public static Context getAppContext() {
		return appContext;
	}

	public static void setApplication(Application application) {
		appContext = application;
	}

	public static void setOverlayTypeface(Typeface typeface) {
		overlayTypeface = Objects.requireNonNull(typeface, "typeface");
	}

	public static Typeface getOverlayTypeface() {
		return overlayTypeface;
	}

	public static VirtualKeyboard getVk() {
		return vk;
	}

	public static void setVk(VirtualKeyboard vk) {
		ContextHolder.vk = vk;
	}

	private static Display getDisplay() {
		if (display == null) {
			display = ((WindowManager) Objects.requireNonNull(getAppContext().getSystemService(Context.WINDOW_SERVICE))).getDefaultDisplay();
		}
		return display;
	}

	public static int getDisplayWidth() {
		return getDisplay().getWidth();
	}

	public static int getDisplayHeight() {
		return getDisplay().getHeight();
	}

	public static void setCurrentActivity(Activity activity, J2meHost host) {
		attachHost(activity, host, null);
	}

	public static void attachHost(Activity activity, J2meHost host, ExternalVideoOutput output) {
		currentActivity = new WeakReference<>(activity);
		currentHost = new WeakReference<>(host);
		externalVideoOutput = output;
	}

	public static void detachHost(J2meHost host) {
		if (currentHost != null && currentHost.get() == host) {
			currentHost.clear();
			currentHost = null;
			if (currentActivity != null) {
				currentActivity.clear();
				currentActivity = null;
			}
			externalVideoOutput = null;
			vk = null;
		}
	}

	public static J2meHost getHost() {
		return currentHost == null ? null : currentHost.get();
	}

	public static ExternalVideoOutput getExternalVideoOutput() {
		return externalVideoOutput;
	}

	public static void setExternalVideoOutput(ExternalVideoOutput output) {
		externalVideoOutput = output;
	}

	public static void addActivityResultListener(ActivityResultListener listener) {
		if (!resultListeners.contains(listener)) {
			resultListeners.add(listener);
		}
	}

	public static void removeActivityResultListener(ActivityResultListener listener) {
		resultListeners.remove(listener);
	}

	public static void notifyOnActivityResult(int requestCode, int resultCode, Intent data) {
		J2meHost host = getHost();
		if (host != null) host.setPauseSuppressed(false);
		for (ActivityResultListener listener : resultListeners) {
			listener.onActivityResult(requestCode, resultCode, data);
		}
	}

	public static InputStream getResourceAsStream(Class<?> resClass, String resName) {
		return AppClassLoader.getResourceAsStream(resClass, resName);
	}

	public static FileOutputStream openFileOutput(String name) throws FileNotFoundException {
		File dir = new File(AppClassLoader.getDataDir());
		File file = new File(dir, name);
		if (!dir.isDirectory() && !dir.mkdirs()) {
			throw new FileNotFoundException("Can't create directory: " + dir);
		}
		return new FileOutputStream(file);
	}

	public static FileInputStream openFileInput(String name) throws FileNotFoundException {
		return new FileInputStream(getFileByName(name));
	}

	public static boolean deleteFile(String name) {
		return getFileByName(name).delete();
	}

	public static File getFileByName(String name) {
		return new File(AppClassLoader.getDataDir(), name);
	}

	public static File getCacheDir() {
		if (BuildConfig.FULL_EMULATOR) {
			File dir = new File(Config.getEmulatorDir() + "/cache");
			if (dir.isDirectory() || dir.mkdirs())
				return dir;
		}
		return getAppContext().getCacheDir();
	}

	public static boolean requestPermission(String permission) {
		Activity context = getActivity();
		if (context == null) {
			return false;
		}
		if (ContextCompat.checkSelfPermission(context, permission) != PackageManager.PERMISSION_GRANTED) {
			ActivityCompat.requestPermissions(context, new String[]{permission}, 0);
			return false;
		} else {
			return true;
		}
	}

	public static boolean requestPermissions(String[] permissions) {
		Activity context = getActivity();
		if (context == null) {
			return false;
		}
		if (!hasPermissions(context, permissions)) {
			ActivityCompat.requestPermissions(context, permissions, 0);
			return false;
		} else {
			return true;
		}
	}

	public static void startActivityForResult(Intent intent, int requestCode) {
		Activity context = getActivity();
		J2meHost host = getHost();
		if (host != null) host.setPauseSuppressed(true);
		context.startActivityForResult(intent, requestCode);
	}

	private static boolean hasPermissions(Context context, String... permissions) {
		if (context != null && permissions != null) {
			for (String permission : permissions) {
				if (ActivityCompat.checkSelfPermission(context, permission) != PackageManager.PERMISSION_GRANTED) {
					return false;
				}
			}
		}
		return true;
	}

	public static String getAssetAsString(String fileName) {
		StringBuilder sb = new StringBuilder();

		//noinspection CharsetObjectCanBeUsed
		try (InputStream is = getRuntimeResources(getAppContext()).getAssets().open(fileName);
			 BufferedReader br = new BufferedReader(new InputStreamReader(is, Charset.forName("UTF-8")))) {
			String str;
			while ((str = br.readLine()) != null) {
				sb.append(str).append('\n');
			}
		} catch (IOException e) {
			throw new RuntimeException(e);
		}
		return sb.toString();
	}

	public static Activity getActivity() {
		return currentActivity == null ? null : currentActivity.get();
	}

	/** Supplies the resource table when the embedded runtime is loaded from another APK. */
	public static void setRuntimeResources(Resources resources) {
		runtimeResources = resources;
	}

	public static Resources getRuntimeResources(Context context) {
		return runtimeResources == null ? context.getResources() : runtimeResources;
	}

	public static boolean vibrate(int duration) {
		J2meHost host = getHost();
		if (host != null && host.requestVibration(duration)) {
			return true;
		}
		if (!vibrationEnabled) {
			return false;
		}
		if (vibrationController == null) {
			vibrationController = new VibrationController(getAppContext());
		}
		return vibrationController.vibrate(duration);
	}

	public static void vibratePeriodically(int durationOn, int durationOff) {
		// The embedded host accepts timed pulses only. Keep the device vibrator host-owned.
		J2meHost host = getHost();
		if (host != null && host.requestVibration(durationOn)) {
			return;
		}
		if (!vibrationEnabled) {
			return;
		}
		if (vibrationController == null) {
			vibrationController = new VibrationController(getAppContext());
		}
		vibrationController.vibratePeriodically(durationOn, durationOff);
	}

	public static void vibrateKey(int duration) {
		if (vibrationController == null) {
			vibrationController = new VibrationController(getAppContext());
		}
		vibrationController.vibrate(duration);
	}

	public static void setVibration(boolean vibrationEnabled) {
		ContextHolder.vibrationEnabled = vibrationEnabled;
	}
}
