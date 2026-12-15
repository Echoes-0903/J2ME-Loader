package com.ponyemu.j2me.plugin;

import android.app.Activity;
import android.content.res.Resources;
import android.graphics.Typeface;
import android.view.KeyEvent;

import com.ponyemu.j2me.api.J2mePlugin;

import java.io.File;
import java.io.IOException;
import java.util.LinkedHashMap;
import java.util.Map;

import javax.bluetooth.VirtualBluetooth;
import javax.microedition.shell.ExternalVideoOutput;
import javax.microedition.shell.J2meConfig;
import javax.microedition.shell.J2meRuntime;
import javax.microedition.shell.J2meSession;
import javax.microedition.shell.LcdUiAction;
import javax.microedition.shell.LcdUiState;
import javax.microedition.shell.NativeLibrary;
import javax.microedition.util.ContextHolder;

public final class PluginEntry implements J2mePlugin {
    @Override
    public int apiVersion() {
        return API_VERSION;
    }

    @Override
    public Session open(Activity activity, Resources resources, Typeface overlayTypeface, Callbacks callbacks) {
        NativeLibrary.initialize(activity.getApplication());
        ContextHolder.setRuntimeResources(resources);
        J2meRuntime.setOverlayTypeface(overlayTypeface);
        return new PluginSession(new NativeLibrary(activity, new J2meSession.Callbacks() {
            @Override public void onFrameCallback(long sequence) { callbacks.onFrameCallback(sequence); }
            @Override public void onStateChanged(J2meSession.State state) { callbacks.onStateChanged(toState(state)); }
            @Override public void onTitleChanged(String title) { callbacks.onTitleChanged(title); }
            @Override public void onError(Throwable error) { callbacks.onError(error); }
            @Override public void onExitRequested(J2meSession session) { callbacks.onExitRequested(); }
            @Override public void onOptionsMenuRequested() { callbacks.onOptionsMenuRequested(); }
            @Override public void onVibrationRequested(int millis) { callbacks.onVibrationRequested(millis); }
            @Override public void onLcdUiStateChanged(LcdUiState state) { callbacks.onLcdUiStateChanged(state); }
            @Override public void onLcdUiClosed(long screenId) { callbacks.onLcdUiClosed(screenId); }
            @Override public void onSessionFinished() { callbacks.onSessionFinished(); }
        }));
    }

    @Override
    public File prepareMidiSoundBank(File bank, File cacheDirectory) throws IOException {
        return NativeLibrary.prepareMidiSoundBank(bank, cacheDirectory);
    }

    private static State toState(J2meSession.State state) {
        return State.valueOf(state.name());
    }

    private static final class PluginSession implements Session {
        private final NativeLibrary runtime;
        private final J2meConfig config = new J2meConfig();
        private VirtualBluetooth bluetooth;

        PluginSession(NativeLibrary runtime) {
            this.runtime = runtime;
            runtime.overrideConfig(config);
        }

        @Override public void setOptions(Map<String, String> options) {
            Map<String, String> profile = new LinkedHashMap<>(options);
            String engine = profile.remove(EXECUTION_ENGINE);
            String jit = profile.remove(ARM64_JIT);
            String gpu = profile.remove(PRIVATE_M3G_GPU);
            String lcdUi = profile.remove(PRIVATE_LCD_UI);
            if (engine != null && !"art".equals(engine) && !"private".equals(engine)) {
                throw new IllegalArgumentException("Unknown execution engine: " + engine);
            }
            if (jit != null && !"true".equals(jit) && !"false".equals(jit)) {
                throw new IllegalArgumentException("Invalid ARM64 JIT setting: " + jit);
            }
            config.setAll(profile);
            if (engine != null) config.setPrivateVmEnabled("private".equals(engine));
            if (gpu != null) config.setPrivateM3gGpuEnabled(Boolean.parseBoolean(gpu));
            if (lcdUi != null) config.setPrivateLcdUiEnabled(Boolean.parseBoolean(lcdUi));
            if (jit != null) config.setArm64JitEnabled(Boolean.parseBoolean(jit));
        }
        @Override public boolean isTouchInputEnabled() { return Boolean.TRUE.equals(config.get(TOUCH_INPUT)); }
        @Override public boolean setTouchInputEnabled(boolean enabled) { return runtime.setTouchInputEnabled(enabled); }
        @Override public void setAudioEnabled(boolean enabled) { runtime.setAudioEnabled(enabled); }
        @Override public void setFrameCallbackEnable(boolean enabled) { runtime.setFrameCallbackEnable(enabled); }
        @Override public void setExternalOutput(ExternalVideoOutput output) { runtime.setExternalOutput(output); }
        @Override public void setMidiSoundBank(File bank) { runtime.setMidiSoundBank(bank); }

        @Override
        public void connectBluetooth(String host, int port, String key, String address, String name, boolean owner)
                throws IOException {
            VirtualBluetooth room = new VirtualBluetooth(host, port, key, address, name, owner);
            try {
                runtime.setVirtualBluetooth(room);
                bluetooth = room;
            } catch (RuntimeException error) {
                room.close();
                throw error;
            }
        }

        @Override public void startGame(String jar, String directory) { runtime.startGame(jar, directory); }
        @Override public boolean supportsSaveStates() { return runtime.supportsSaveStates(); }
        @Override public boolean saveState(File destination) { return runtime.saveState(destination); }
        @Override public boolean loadState(File source) { return runtime.loadState(source); }
        @Override public void pause() { runtime.pause(); }
        @Override public void resume() { runtime.resume(); }
        @Override
        public void stop() {
            try {
                closeBluetooth();
            } finally {
                runtime.stop();
            }
        }
        @Override public State getState() { return toState(runtime.getState()); }
        @Override public boolean dispatchKeyEvent(KeyEvent event) { return runtime.dispatchKeyEvent(event); }
        @Override public void pointerDown(int pointer, int x, int y) { runtime.pointerDown(pointer, x, y); }
        @Override public void pointerMove(int pointer, int x, int y) { runtime.pointerMove(pointer, x, y); }
        @Override public void pointerUp(int pointer, int x, int y) { runtime.pointerUp(pointer, x, y); }
        @Override public void dispatchUiAction(LcdUiAction action) { runtime.dispatchUiAction(action); }

        @Override
        public void close() {
            try {
                closeBluetooth();
            } finally {
                runtime.close();
            }
        }

        private void closeBluetooth() {
            VirtualBluetooth room = bluetooth;
            bluetooth = null;
            if (room != null) room.close();
        }
    }
}
