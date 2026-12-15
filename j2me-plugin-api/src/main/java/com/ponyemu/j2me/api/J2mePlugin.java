package com.ponyemu.j2me.api;

import android.app.Activity;
import android.content.res.Resources;
import android.graphics.Typeface;
import android.view.KeyEvent;

import java.io.File;
import java.io.IOException;
import java.util.Map;

import javax.microedition.shell.ExternalVideoOutput;
import javax.microedition.shell.LcdUiAction;
import javax.microedition.shell.LcdUiState;

/** The host defines these types. A plugin implements them with the same API version. */
public interface J2mePlugin {
    int API_VERSION = 2;
    String ENTRY_CLASS = "com.ponyemu.j2me.plugin.PluginEntry";
    String TOUCH_INPUT = "TouchInput";
    /** Optional startup setting for builds with the interpreter. Values are "art" (default) and "private". */
    String EXECUTION_ENGINE = "ExecutionEngine";
    String ARM64_JIT = "Arm64Jit";
    String PRIVATE_M3G_GPU = "PrivateM3gGpu";
    String PRIVATE_LCD_UI = "PrivateLcdUi";

    int apiVersion();

    Session open(Activity activity, Resources resources, Typeface overlayTypeface, Callbacks callbacks);

    File prepareMidiSoundBank(File bank, File cacheDirectory) throws IOException;

    enum State { IDLE, PREPARING, RUNNING, PAUSED, STOPPING, STOPPED, FAILED }

    interface Session extends AutoCloseable {
        void setOptions(Map<String, String> options);
        boolean isTouchInputEnabled();
        boolean setTouchInputEnabled(boolean enabled);
        void setAudioEnabled(boolean enabled);
        void setFrameCallbackEnable(boolean enabled);
        void setExternalOutput(ExternalVideoOutput output);
        void setMidiSoundBank(File bank);
        void connectBluetooth(String host, int port, String key, String address, String name, boolean owner)
                throws IOException;
        void startGame(String jar, String conversionDirectory);
        /** Call off the UI and frame callback threads. Serialize with pause, resume and stop. */
        default boolean supportsSaveStates() { return false; }
        default boolean saveState(File destination) { return false; }
        default boolean loadState(File source) { return false; }
        void pause();
        void resume();
        void stop();
        State getState();
        boolean dispatchKeyEvent(KeyEvent event);
        void pointerDown(int pointer, int x, int y);
        void pointerMove(int pointer, int x, int y);
        void pointerUp(int pointer, int x, int y);
        void dispatchUiAction(LcdUiAction action);
        void close();
    }

    interface Callbacks {
        default void onFrameCallback(long sequence) {}
        default void onStateChanged(State state) {}
        default void onTitleChanged(String title) {}
        default void onError(Throwable error) {}
        default void onExitRequested() {}
        default void onOptionsMenuRequested() {}
        default void onVibrationRequested(int durationMillis) {}
        default void onLcdUiStateChanged(LcdUiState state) {}
        default void onLcdUiClosed(long screenId) {}
        default void onSessionFinished() {}
    }
}
