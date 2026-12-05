package com.ponyemu.j2me.probe;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.Resources;
import android.graphics.Typeface;
import android.net.Uri;
import android.util.Log;

import com.ponyemu.j2me.api.J2mePlugin;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.DigestInputStream;
import java.security.MessageDigest;
import java.util.Enumeration;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

import dalvik.system.DexClassLoader;

final class LocalPlugin {
    private static final String NATIVE_PREFIX = "lib/arm64-v8a/";
    private static J2mePlugin loadedPlugin;
    private static Resources loadedResources;

    private final Context context;
    private final File directory;
    final File apk;

    LocalPlugin(Context context) {
        this.context = context;
        directory = new File(context.getFilesDir(), "plugin-" + BuildConfig.PLUGIN_SHA256);
        apk = new File(directory, "j2me.apk");
    }

    void importApk(Uri uri) throws Exception {
        if (BuildConfig.PLUGIN_SHA256.isEmpty()) {
            throw new IOException("Build the probe with -Pj2meProbePluginSha256");
        }
        ensureDirectory(directory);
        File staging = File.createTempFile("j2me-", ".apk", directory);
        try {
            MessageDigest hash = MessageDigest.getInstance("SHA-256");
            try (InputStream source = context.getContentResolver().openInputStream(uri);
                 DigestInputStream verified = new DigestInputStream(source, hash)) {
                copy(verified, staging, true);
            }
            StringBuilder hex = new StringBuilder();
            for (byte value : hash.digest()) hex.append(String.format(Locale.ROOT, "%02x", value & 0xff));
            if (!BuildConfig.PLUGIN_SHA256.equalsIgnoreCase(hex.toString())) {
                throw new IOException("The selected APK does not match this probe's SHA-256");
            }
            extractNativeLibraries(staging);
            if (!staging.renameTo(apk)) throw new IOException("Cannot publish the local plugin APK");
        } finally {
            staging.delete();
        }
    }

    J2mePlugin.Session open(ProbeActivity activity, J2mePlugin.Callbacks callbacks) throws Exception {
        if (loadedPlugin == null) load();
        return loadedPlugin.open(activity, loadedResources, Typeface.DEFAULT, callbacks);
    }

    private void load() throws Exception {
        PackageManager packages = context.getPackageManager();
        PackageInfo archive = packages.getPackageArchiveInfo(apk.getAbsolutePath(), 0);
        if (archive == null) throw new IOException("Cannot read the plugin APK resources");
        ApplicationInfo application = archive.applicationInfo;
        application.sourceDir = apk.getAbsolutePath();
        application.publicSourceDir = application.sourceDir;

        ClassLoader parent = J2mePlugin.class.getClassLoader();
        DexClassLoader loader = new DexClassLoader(application.sourceDir,
                context.getCodeCacheDir().getAbsolutePath(), nativeDirectory().getAbsolutePath(), parent);
        J2mePlugin plugin = loader.loadClass(J2mePlugin.ENTRY_CLASS).asSubclass(J2mePlugin.class)
                .getConstructor().newInstance();
        if (plugin.getClass().getClassLoader() != loader || plugin.apiVersion() != J2mePlugin.API_VERSION) {
            throw new IOException("Unexpected J2ME plugin class loader or API version");
        }
        loadedResources = packages.getResourcesForApplication(application);
        loadedPlugin = plugin;
        Log.i("J2mePluginProbe", "DEX entry loaded through plugin class loader, API=" + plugin.apiVersion());
    }

    private File nativeDirectory() {
        return new File(directory, "arm64-v8a");
    }

    private void extractNativeLibraries(File staging) throws IOException {
        File target = nativeDirectory();
        ensureDirectory(target);
        try (ZipFile zip = new ZipFile(staging)) {
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();
                String path = entry.getName();
                if (path.startsWith(NATIVE_PREFIX) && path.endsWith(".so")) {
                    try (InputStream library = zip.getInputStream(entry)) {
                        copy(library, new File(target, new File(path).getName()), false);
                    }
                }
            }
        }
    }

    static void copy(InputStream input, File destination, boolean readOnly) throws IOException {
        try (FileOutputStream output = new FileOutputStream(destination)) {
            if (readOnly && !destination.setReadOnly()) throw new IOException("Cannot mark plugin APK read-only");
            byte[] buffer = new byte[16 * 1024];
            for (int count; (count = input.read(buffer)) != -1; ) output.write(buffer, 0, count);
        }
    }

    private static void ensureDirectory(File directory) throws IOException {
        if (!directory.isDirectory() && !directory.mkdirs()) {
            throw new IOException("Cannot create " + directory);
        }
    }
}
