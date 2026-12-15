package com.ponyemu.j2me.probe;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.ponyemu.j2me.api.J2mePlugin;

import java.io.File;
import java.io.InputStream;
import java.util.Collections;

import javax.microedition.shell.LcdUiAction;
import javax.microedition.shell.LcdUiState;

public final class ProbeActivity extends Activity implements J2mePlugin.Callbacks {
    private static final String TAG = "J2mePluginProbe";
    private static final int OPEN_APK = 1;

    private LocalPlugin localPlugin;
    private J2mePlugin.Session session;
    private TextView status;
    private FrameLayout body;
    private ImageView canvas;
    private Button fireButton;
    private boolean exiting;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        localPlugin = new LocalPlugin(this);
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        status = new TextView(this);
        status.setText("J2ME Plugin Probe");
        status.setGravity(Gravity.CENTER);
        column.addView(status);

        body = new FrameLayout(this);
        column.addView(body, new LinearLayout.LayoutParams(-1, 0, 1));
        canvas = new ImageView(this);
        canvas.setScaleType(ImageView.ScaleType.FIT_CENTER);
        body.addView(canvas, new FrameLayout.LayoutParams(-1, -1));

        LinearLayout controls = new LinearLayout(this);
        column.addView(controls);
        fireButton = button("5", () -> {
            if (session != null) {
                session.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_5));
                session.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_5));
            }
        });
        fireButton.setEnabled(false);
        controls.addView(fireButton, new LinearLayout.LayoutParams(0, -2, 1));
        if ("private".equals(getIntent().getStringExtra(J2mePlugin.EXECUTION_ENGINE))) {
            controls.addView(button("Save", () -> transfer(false)), new LinearLayout.LayoutParams(0, -2, 1));
            controls.addView(button("Load", () -> transfer(true)), new LinearLayout.LayoutParams(0, -2, 1));
        }
        controls.addView(button("Exit", this::exit), new LinearLayout.LayoutParams(0, -2, 1));
        setContentView(column);

        if (localPlugin.apk.isFile()) startProbe();
        else body.addView(button("Choose local plugin APK", this::pickApk));
    }

    private boolean transferring;

    private void transfer(boolean load) {
        if (transferring || session == null || !session.supportsSaveStates()) return;
        transferring = true;
        File slot = new File(getFilesDir(), BuildConfig.PROBE_NAME + ".state");
        new Thread(() -> {
            boolean ok = load ? session.loadState(slot) : session.saveState(slot);
            runOnUiThread(() -> {
                transferring = false;
                String result = (load ? "Load" : "Save") + (ok ? " OK" : " failed");
                status.setText(result);
                Log.i(TAG, result);
            });
        }, "ProbeState").start();
    }

    private Button button(String text, Runnable tap) {
        Button button = new Button(this);
        button.setText(text);
        button.setOnClickListener(view -> tap.run());
        return button;
    }

    private void pickApk() {
        Intent choose = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        choose.addCategory(Intent.CATEGORY_OPENABLE);
        choose.setType("*/*");
        startActivityForResult(choose, OPEN_APK);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != OPEN_APK || result != RESULT_OK || data == null) return;
        try {
            localPlugin.importApk(data.getData());
            restoreCanvas();
            startProbe();
        } catch (Exception error) {
            onError(error);
        }
    }

    private void startProbe() {
        try {
            File jar = new File(getCacheDir(), "plugin-probe.jar");
            try (InputStream fixture = getAssets().open(jar.getName())) {
                LocalPlugin.copy(fixture, jar, false);
            }
            session = localPlugin.open(this, this);
            // AppClassLoader expects converted apps under a root alongside its RMS data directory.
            File conversion = new File(getFilesDir(), "midlets/" + BuildConfig.PROBE_NAME);
            session.setExternalOutput(this::onFrame);
            session.setOptions(Collections.singletonMap("ShowKeyboard", "false"));
            String engine = getIntent().getStringExtra(J2mePlugin.EXECUTION_ENGINE);
            if (engine != null) {
                session.setOptions(Collections.singletonMap(J2mePlugin.EXECUTION_ENGINE, engine));
            }
            String jit = getIntent().getStringExtra(J2mePlugin.ARM64_JIT);
            if (jit != null) session.setOptions(Collections.singletonMap(J2mePlugin.ARM64_JIT, jit));
            session.startGame(jar.getAbsolutePath(), conversion.getAbsolutePath());
            session.resume();
            fireButton.setEnabled(true);
        } catch (Exception | LinkageError error) {
            onError(error);
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int key = event.getKeyCode();
        if (!BuildConfig.PROBE_NAME.equals("plugin-probe") && session != null && canvas.isShown() && (key == KeyEvent.KEYCODE_DPAD_UP
                || key == KeyEvent.KEYCODE_ENTER || key == KeyEvent.KEYCODE_5)
                && session.dispatchKeyEvent(event)) return true;
        return super.dispatchKeyEvent(event);
    }

    public void onFrame(Bitmap bitmap) {
        Bitmap snapshot = bitmap.copy(Bitmap.Config.ARGB_8888, false);
        runOnUiThread(() -> {
            if (!exiting && !isDestroyed()) canvas.setImageBitmap(snapshot);
        });
    }

    @Override
    public void onLcdUiStateChanged(LcdUiState state) {
        Log.i(TAG, "LCDUI " + state.getTitle());
        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        TextView heading = new TextView(this);
        heading.setTextSize(22);
        heading.setText(state.getTitle());
        form.addView(heading);
        for (LcdUiState.Item item : state.getItems()) {
            TextView field = new TextView(this);
            field.setText(item.getText());
            form.addView(field);
        }
        for (LcdUiState.Command command : state.getCommands()) {
            form.addView(button(command.getLabel(), () -> session.dispatchUiAction(
                    LcdUiAction.command(state.getScreenId(), command.getId()))));
        }
        body.removeAllViews();
        body.addView(form);
    }

    @Override
    public void onLcdUiClosed(long screenId) {
        restoreCanvas();
    }

    private void restoreCanvas() {
        body.removeAllViews();
        body.addView(canvas, new FrameLayout.LayoutParams(-1, -1));
    }

    @Override
    public void onSessionFinished() {
        Log.i(TAG, "Session finished");
        finish();
    }

    @Override
    public void onError(Throwable error) {
        Log.e(TAG, "J2ME probe failed", error);
        status.setText(error.toString());
    }

    @Override
    public void onBackPressed() {
        exit();
    }

    private void exit() {
        exiting = true;
        if (session == null) finish();
        else session.close();
    }

    @Override
    protected void onDestroy() {
        if (session != null) session.close();
        super.onDestroy();
    }
}
