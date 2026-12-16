/*
 * Copyright 2026
 * Licensed under the Apache License, Version 2.0.
 */
package javax.microedition.shell;

import android.app.Activity;
import android.app.Application;
import android.content.Intent;
import android.graphics.Bitmap;
import android.os.Handler;
import android.os.Looper;
import android.view.KeyEvent;

import java.io.File;
import java.io.IOException;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.FutureTask;
import java.util.concurrent.Executors;
import java.util.concurrent.RejectedExecutionException;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.concurrent.atomic.AtomicLong;

import javax.microedition.lcdui.Alert;
import javax.microedition.lcdui.ArtFrame;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.event.CanvasEvent;
import javax.microedition.lcdui.event.Event;
import javax.microedition.lcdui.event.RunnableEvent;
import javax.microedition.lcdui.keyboard.KeyMapper;
import javax.microedition.media.MediaRuntimeAudio;
import javax.microedition.util.ContextHolder;

/** A single embedded MIDlet session owned by an ordinary Android Activity. */
public final class J2meSession implements J2meHost, AutoCloseable {
	static final long LCDUI_REFRESH_INTERVAL_MS = 100;
	private static final long LIFECYCLE_TIMEOUT_SECONDS = 5;

	public enum State {
		IDLE,
		PREPARING,
		RUNNING,
		PAUSED,
		STOPPING,
		STOPPED,
		FAILED
	}

	public interface Callbacks {
		default void onStateChanged(State state) {
		}

		default void onTitleChanged(String title) {
		}

		default void onError(Throwable error) {
		}

		default void onOptionsMenuRequested() {
		}

		/**
		 * Main-thread vibration request: positive milliseconds replace the current effect;
		 * zero cancels it. The default is a no-op, never an Android vibrator fallback.
		 */
		default void onVibrationRequested(int durationMillis) {
		}

		/** Delivers an immutable semantic snapshot of the current non-Canvas LCDUI screen. */
		default void onLcdUiStateChanged(LcdUiState state) {
		}

		/** Tells the host to remove a semantic LCDUI screen. */
		default void onLcdUiClosed(long screenId) {
		}

		default void onExitRequested(J2meSession session) {
			session.stop();
		}

		default void onSessionFinished() {
		}

		/**
		 * Runs synchronously after one visible Canvas bitmap is complete and before it is forwarded to
		 * the external video output. Implementations may update input for the next frame, but must not
		 * wait for the Android main thread or perform lifecycle work.
		 */
		default void onFrameCallback(long sequence) {
		}
	}

	private final Activity activity;
	private final Callbacks callbacks;
	private final Handler mainHandler = new Handler(Looper.getMainLooper());
	private final ExecutorService worker = Executors.newSingleThreadExecutor(r -> {
		Thread thread = new Thread(r, "J2mePrepare");
		thread.setDaemon(true);
		return thread;
	});
	private final ExecutorService lifecycleWorker = Executors.newSingleThreadExecutor(r ->
			new Thread(r, "J2meLifecycle"));
	private final SessionLifecycleGate lifecycleGate = new SessionLifecycleGate();
	private final AtomicLong frameCallbackSequence = new AtomicLong();
	private volatile boolean frameCallbackEnabled;
	private volatile boolean midletReady;
	// Only the serial lifecycle worker changes the externally shown Canvas.
	private Canvas shownCanvas;
	// These maps are accessed only inside MIDP events (also serialized in ImmediateMode).
	private final Map<Integer, Canvas> pressedKeys = new LinkedHashMap<>();
	private final Map<Integer, PointerPress> pressedPointers = new LinkedHashMap<>();
	private final AtomicLong touchInputRevision = new AtomicLong();
	// Applied on the MIDP queue, independently of the paused/running lifecycle state.
	private long appliedTouchInputRevision;
	private boolean touchInputEnabled = true;
	private ArtFrame artFrame;

	@Override public ArtFrame getArtFrame() { return artFrame; }

	private final ExternalVideoOutput gatedVideoOutput = new ExternalVideoOutput() {
		@Override public void onFrame(Bitmap bitmap) {
			ExternalVideoOutput output = videoOutput;
			// Pause closes admission before the VM step. Finish delivering an admitted
			// frame before the lifecycle worker drains LCDUI and reports PAUSED.
			Displayable target = current;
			PrivateMidlet.VmCanvas vm = target instanceof PrivateMidlet.VmCanvas
					? (PrivateMidlet.VmCanvas) target : null;
			boolean active = visible && lifecycleGate.acceptsOutput();
			if (vm == null ? !active : state != State.RUNNING || !vm.frameReady) return;
			// Frame-driven input must keep ticking even when the bitmap did not change.
			if (active && frameCallbackEnabled) {
				try {
					callbacks.onFrameCallback(frameCallbackSequence.incrementAndGet());
				} catch (Throwable error) {
					frameCallbackEnabled = false;
					mainHandler.post(() -> callbacks.onError(error));
				}
			}
			if (vm != null) vm.publish(output, bitmap);
			else if (output != null && (artFrame == null || !artFrame.present(output, bitmap))) {
				output.onFrame(bitmap);
			}
		}
		@Override public void onVideoSizeChanged(int width, int height) {
			ExternalVideoOutput output = videoOutput;
			if (output != null && !closed && !finished) output.onVideoSizeChanged(width, height);
		}
	};

	private volatile State state = State.IDLE;
	javax.bluetooth.VirtualBluetooth bluetooth;
	private File midiSoundBank;

	synchronized void setMidiSoundBank(File bank) {
		if (state != State.IDLE || closed) {
			throw new IllegalStateException("MIDI sound bank must be configured before starting the MIDlet");
		}
		midiSoundBank = bank;
	}

	public synchronized void setVirtualBluetooth(javax.bluetooth.VirtualBluetooth value) {
		if (state != State.IDLE || closed || bluetooth != null)
			throw new IllegalStateException("Virtual Bluetooth must be configured before starting the MIDlet");
		bluetooth = java.util.Objects.requireNonNull(value, "bluetooth");
		javax.bluetooth.VirtualBluetooth.install(value);
	}
	private volatile boolean visible;
	private volatile boolean closed;
	private volatile boolean finished;
	private volatile Displayable current;
	private LcdUiBridge.Capture currentUiCapture;
	VmLcdUi vmUi;
	boolean m3gGpu;
	private long publishedVmScreen;
	private String currentUiFingerprint;
	private long uiRevision;
	private volatile ExternalVideoOutput videoOutput;
	private String appName = "J2ME";
	private final Runnable uiRefresh = new Runnable() {
		@Override
		public void run() {
			Displayable displayable = current;
			if (!lifecycleGate.acceptsOutput() || displayable == null || displayable instanceof Canvas) {
				return;
			}
			emitLcdUi(displayable, false);
			if (!closed && !finished && current == displayable) {
				mainHandler.postDelayed(this, LCDUI_REFRESH_INTERVAL_MS);
			}
		}
	};

	J2meSession(Activity activity, Callbacks callbacks) {
		if (activity == null) {
			throw new NullPointerException("Activity is required");
		}
		this.activity = activity;
		this.callbacks = callbacks == null ? new Callbacks() { } : callbacks;
	}

	public void setVideoOutput(ExternalVideoOutput output) {
		videoOutput = output;
		if (ContextHolder.getHost() == this) {
			ContextHolder.setExternalVideoOutput(gatedVideoOutput);
		}
	}

	/** Enables the optional completed-Canvas frame callback. Disabled by default. */
	public void setFrameCallbackEnable(boolean enabled) {
		frameCallbackEnabled = enabled;
	}

	/** Enables or mutes all media players owned by the embedded MIDlet process. */
	public void setAudioEnabled(boolean enabled) {
		MediaRuntimeAudio.setHostMuted(!enabled);
	}

	/**
	 * Queues a touch capability change for a loaded session, including while paused.
	 * Invalidates queued pointer input immediately; completion runs on the MIDP queue.
	 */
	public boolean setTouchInputEnabled(boolean enabled) {
		if (!midletReady || isTerminal()) return false;
		long revision = touchInputRevision.incrementAndGet();
		// Posting directly can run game callbacks on the caller in ImmediateMode.
		executeLifecycle(() -> Display.postEvent(RunnableEvent.getInstance(() -> {
			if (isTerminal() || revision != touchInputRevision.get()) return;
			releasePointers();
			touchInputEnabled = enabled;
			Canvas.setHasTouchInput(enabled);
			appliedTouchInputRevision = revision;
		})));
		return true;
	}

	public synchronized void start(File midletJar, File conversionDirectory, J2meConfig config) {
		if (closed) {
			throw new IllegalStateException("Session is closed");
		}
		if (state != State.IDLE) {
			throw new IllegalStateException("Session has already been started");
		}
		if (midletJar == null || conversionDirectory == null || config == null) {
			throw new NullPointerException(
					"MIDlet JAR, conversion directory, and configuration are required");
		}
		if (videoOutput == null) {
			throw new IllegalStateException(
					"ExternalVideoOutput must be set before starting an embedded session");
		}
		frameCallbackSequence.set(0L);

		Application application = activity.getApplication();
		ContextHolder.setApplication(application);
		ContextHolder.attachHost(activity, this, gatedVideoOutput);
		MediaRuntimeAudio.setMidiSoundBank(midiSoundBank);
		MediaRuntimeAudio.setHostPaused(true);
		boolean privateVm = config.isPrivateVmEnabled();
		m3gGpu = privateVm && config.isPrivateM3gGpuEnabled();
		if (!privateVm && config.isPrivateM3gGpuEnabled()) artFrame = new ArtFrame();
		boolean jit = privateVm && config.isArm64JitEnabled();
		if (privateVm && config.isPrivateLcdUiEnabled()) vmUi = new VmLcdUi(this);
		setState(State.PREPARING);

		worker.execute(() -> {
			try {
				J2meInstaller.PreparedApp prepared = J2meInstaller.prepare(
						midletJar, conversionDirectory, config, privateVm);
				mainHandler.post(() -> startPrepared(prepared, jit));
			} catch (Throwable error) {
				mainHandler.post(() -> fail(error));
			}
		});
	}

	private void startPrepared(J2meInstaller.PreparedApp prepared, boolean jit) {
		if (closed || finished || state != State.PREPARING) {
			return;
		}
		try {
			appName = prepared.name;
			MicroLoader loader = new EmbeddedMicroLoader(activity, prepared, jit, this);
			loader.setConfiguration(prepared.profile);
			if (!loader.init()) {
				throw new IllegalStateException("MIDlet configuration was not created");
			}
			loader.applyConfiguration();
			touchInputEnabled = prepared.profile.touchInput;
			LinkedHashMap<String, String> midlets = loader.loadMIDletList();
			if (midlets.isEmpty()) {
				throw new IllegalArgumentException("No MIDlet entry found in manifest");
			}
			String mainClass = midlets.keySet().iterator().next();
			MidletThread.create(loader, mainClass);
			midletReady = true;
			requestLifecycle();
		} catch (Throwable error) {
			fail(error);
		}
	}

	boolean canAdvanceFrame() {
		return state == State.RUNNING && visible && lifecycleGate.acceptsOutput();
	}

	public boolean supportsSaveStates() {
		return (state == State.RUNNING || state == State.PAUSED) && bluetooth == null && current instanceof PrivateMidlet.VmCanvas;
	}

	public boolean saveState(File destination) {
		return transferState(destination, false);
	}

	public boolean loadState(File source) {
		return transferState(source, true);
	}

	// The caller owns disk I/O. Serialize only the VM operation with LCDUI and lifecycle callbacks.
	private boolean transferState(File file, boolean load) {
		Displayable target = current;
		if (!(target instanceof PrivateMidlet.VmCanvas) || !supportsSaveStates() || file == null) return false;
		PrivateMidlet midlet = ((PrivateMidlet.VmCanvas) target).owner();
		VmStateFile states = midlet.states();
		long revision = lifecycleGate.revision();
		try {
			byte[] payload = load ? states.read(file) : null;
			if (load && payload == null) return false;
			FutureTask<byte[]> operation = new FutureTask<>(() -> {
				if (target != current || !lifecycleGate.isCurrent(revision)) return null;
				if (!load) return midlet.snapshot();
				if (!midlet.restore(payload)) return null;
				pressedKeys.clear();
				pressedPointers.clear();
				return payload;
			});
			Display.postEvent(RunnableEvent.getInstance(() -> {
				synchronized (operation) {
					operation.run();
				}
			}));
			byte[] result;
			try {
				result = operation.get(LIFECYCLE_TIMEOUT_SECONDS, TimeUnit.SECONDS);
			} catch (InterruptedException | TimeoutException e) {
				if (e instanceof InterruptedException) Thread.currentThread().interrupt();
				// Cancel an unclaimed request. Never report failure while a swap is committing.
				synchronized (operation) {
					if (operation.cancel(false)) return false;
					result = operation.get();
				}
			}
			return result != null && (load || states.write(file, result));
		} catch (IOException | ExecutionException e) {
			return false;
		} catch (InterruptedException e) {
			Thread.currentThread().interrupt();
			return false;
		}
	}

	public synchronized void resume() {
		if (isTerminal()) return;
		visible = true;
		requestLifecycle();
	}

	public synchronized void pause() {
		if (isTerminal()) return;
		visible = false;
		requestLifecycle();
	}

	private synchronized void requestLifecycle() {
		requestLifecycle(visible);
	}

	private synchronized void requestLifecycle(boolean resume) {
		long request = lifecycleGate.request(resume);
		if (request < 0) return;
		if (!resume) cancelVibration();
		if (!midletReady) return;
		executeLifecycle(() -> {
			if (!lifecycleGate.isCurrent(request)) return;
			try {
				// Keep audio held until both MIDlet and Canvas callbacks have completed.
				MediaRuntimeAudio.setHostPaused(true);
				if (!resume) {
					releaseInputs();
					reconcileCanvas(false);
				}
				CountDownLatch completed = new CountDownLatch(1);
				boolean[] paused = {true};
				Throwable[] failure = {null};
				MidletThread.requestLifecycle(this, !resume, (actualPaused, error) -> {
					paused[0] = actualPaused;
					failure[0] = error;
					completed.countDown();
				});
				awaitCallback(completed);
				if (!lifecycleGate.isCurrent(request)) return;
				if (failure[0] != null) throw new IllegalStateException("MIDlet lifecycle failed", failure[0]);
				boolean resumed = resume && visible && !paused[0];
				reconcileCanvas(resumed);
				if (!lifecycleGate.complete(request, resumed)) return;
				MediaRuntimeAudio.setHostPaused(!resumed);
				State settled = resumed ? State.RUNNING : State.PAUSED;
				state = settled;
				mainHandler.post(() -> {
					if (lifecycleGate.isCurrent(request) && state == settled) {
						callbacks.onStateChanged(settled);
					}
				});
				if (resumed) {
					Canvas canvas = currentCanvas();
					if (canvas != null) canvas.repaint();
					mainHandler.post(() -> {
						mainHandler.removeCallbacks(uiRefresh);
						uiRefresh.run();
					});
				}
			} catch (Exception error) {
				if (error instanceof InterruptedException) Thread.currentThread().interrupt();
				if (lifecycleGate.isCurrent(request)) mainHandler.post(() -> {
					if (lifecycleGate.isCurrent(request)) fail(error);
				});
			}
		});
	}

	private void reconcileCanvas(boolean active) throws InterruptedException, TimeoutException {
		Canvas next = active && visible ? currentCanvas() : null;
		if (shownCanvas == next) return;
		releaseInputs();
		if (shownCanvas != null) shownCanvas.hideExternal();
		shownCanvas = next;
		if (next != null) next.showExternal();
		CountDownLatch completed = new CountDownLatch(1);
		Display.postEvent(RunnableEvent.getInstance(completed::countDown));
		awaitCallback(completed);
	}

	private static void awaitCallback(CountDownLatch completed)
			throws InterruptedException, TimeoutException {
		if (!completed.await(LIFECYCLE_TIMEOUT_SECONDS, TimeUnit.SECONDS)) {
			throw new TimeoutException("J2ME lifecycle callback did not complete within 5 seconds");
		}
	}

	private void executeLifecycle(Runnable operation) {
		try {
			lifecycleWorker.execute(operation);
		} catch (RejectedExecutionException error) {
			if (!isTerminal()) throw error;
		}
	}

	private boolean isTerminal() {
		return closed || finished || state == State.STOPPING || state == State.STOPPED
				|| state == State.FAILED;
	}

	public synchronized void stop() {
		if (state == State.STOPPED || state == State.STOPPING) {
			return;
		}
		visible = false;
		lifecycleGate.close();
		cancelVibration();
		setState(State.STOPPING);
		if (!midletReady) {
			finishSession();
			return;
		}
		stopMidlet();
	}

	private void stopMidlet() {
		executeLifecycle(() -> {
			try {
				MediaRuntimeAudio.setHostPaused(true);
				reconcileCanvas(false);
			} catch (Exception ignored) {
				// Teardown must still reach destroyApp if a visibility callback failed.
			} finally {
				MidletThread.destroyApp();
			}
		});
	}

	public boolean dispatchKeyEvent(KeyEvent event) {
		Canvas canvas = currentCanvas();
		if (canvas == null || event == null || !lifecycleGate.acceptsOutput()) {
			return false;
		}
		int keyCode = KeyMapper.convertAndroidKeyCode(event.getKeyCode(), event);
		if (keyCode == KeyMapper.KEY_OPTIONS_MENU) {
			if (event.getAction() == KeyEvent.ACTION_UP) {
				openOptionsMenu();
			}
			return true;
		}
		if (keyCode == 0) {
			return false;
		}
		switch (event.getAction()) {
			case KeyEvent.ACTION_DOWN:
				if (event.getRepeatCount() == 0) {
					keyDown(keyCode);
				} else {
					postInput(() -> {
						if (pressedKeys.get(keyCode) == canvas) canvas.postKeyRepeated(keyCode);
					});
				}
				return true;
			case KeyEvent.ACTION_UP:
				keyUp(keyCode);
				return true;
			default:
				return false;
		}
	}

	public void keyDown(int midpKeyCode) {
		postInput(() -> {
			Canvas canvas = currentCanvas();
			if (canvas != null && !pressedKeys.containsKey(midpKeyCode)) {
				pressedKeys.put(midpKeyCode, canvas);
				canvas.postKeyPressed(midpKeyCode);
			}
		});
	}

	public void keyUp(int midpKeyCode) {
		Display.postEvent(RunnableEvent.getInstance(() -> {
			Canvas canvas = pressedKeys.remove(midpKeyCode);
			if (canvas != null) canvas.postKeyReleased(midpKeyCode);
		}));
	}

	public void pointerDown(int pointer, int x, int y) {
		long revision = touchInputRevision.get();
		postInput(() -> {
			if (!acceptsPointerInput(revision)) return;
			Canvas canvas = currentCanvas();
			if (canvas != null && !pressedPointers.containsKey(pointer)) {
				pressedPointers.put(pointer, new PointerPress(canvas, x, y, revision));
				dispatchPointerEvent(canvas, CanvasEvent.POINTER_PRESSED, pointer, x, y);
			}
		});
	}

	public void pointerMove(int pointer, int x, int y) {
		long revision = touchInputRevision.get();
		postInput(() -> {
			if (!acceptsPointerInput(revision)) return;
			PointerPress press = pressedPointers.get(pointer);
			if (press != null && press.revision == revision) {
				press.x = x;
				press.y = y;
				dispatchPointerEvent(press.canvas, CanvasEvent.POINTER_DRAGGED, pointer, x, y);
			}
		});
	}

	public void pointerUp(int pointer, int x, int y) {
		long revision = touchInputRevision.get();
		Display.postEvent(RunnableEvent.getInstance(() -> {
			PointerPress press = pressedPointers.get(pointer);
			if (press != null && press.revision == revision) {
				pressedPointers.remove(pointer);
				dispatchPointerEvent(press.canvas, CanvasEvent.POINTER_RELEASED, pointer, x, y);
			}
		}));
	}

	private boolean acceptsPointerInput(long revision) {
		return touchInputEnabled && revision == touchInputRevision.get()
				&& revision == appliedTouchInputRevision;
	}

	private static void dispatchPointerEvent(Canvas canvas, int type, int pointer, int x, int y) {
		// Already inside a MIDP event. Re-queuing would let a callback outlive its input revision.
		Event event = CanvasEvent.getInstance(canvas, type, pointer, x, y);
		try {
			event.process();
		} finally {
			event.recycle();
		}
	}

	private void releasePointers() {
		Map<Integer, PointerPress> released = new LinkedHashMap<>(pressedPointers);
		pressedPointers.clear();
		for (Map.Entry<Integer, PointerPress> pointer : released.entrySet()) {
			PointerPress press = pointer.getValue();
			dispatchPointerEvent(press.canvas, CanvasEvent.POINTER_RELEASED,
					pointer.getKey(), press.x, press.y);
		}
	}

	private void postInput(Runnable input) {
		if (!lifecycleGate.acceptsOutput()) return;
		long revision = lifecycleGate.revision();
		Displayable target = current;
		Display.postEvent(RunnableEvent.getInstance(() -> {
			if (lifecycleGate.isCurrent(revision) && lifecycleGate.acceptsOutput()
					&& current == target) input.run();
		}));
	}

	private void releaseInputs() throws InterruptedException, TimeoutException {
		CountDownLatch completed = new CountDownLatch(1);
		Display.postEvent(RunnableEvent.getInstance(() -> {
			for (Map.Entry<Integer, Canvas> key : pressedKeys.entrySet()) {
				key.getValue().postKeyReleased(key.getKey());
			}
			pressedKeys.clear();
			releasePointers();
			Display.postEvent(RunnableEvent.getInstance(completed::countDown));
		}));
		awaitCallback(completed);
	}

	private static final class PointerPress {
		final Canvas canvas;
		final long revision;
		int x, y;
		PointerPress(Canvas canvas, int x, int y, long revision) {
			this.canvas = canvas;
			this.revision = revision;
			this.x = x;
			this.y = y;
		}
	}

	public void dispatchActivityResult(int requestCode, int resultCode, Intent data) {
		ContextHolder.notifyOnActivityResult(requestCode, resultCode, data);
	}

	/** Sends a host-rendered UI action back to the MIDP event queue. */
	public void dispatchUiAction(LcdUiAction action) {
		if (action == null) {
			throw new NullPointerException("LCDUI action is required");
		}
		long revision = lifecycleGate.revision();
		Displayable target = current;
		if (vmUi != null && target instanceof PrivateMidlet.VmCanvas) {
			Display.postEvent(RunnableEvent.getInstance(() -> {
				if (target == current && lifecycleGate.isCurrent(revision) && canAdvanceFrame())
					((PrivateMidlet.VmCanvas) target).owner().dispatchUiAction(action);
			}));
			return;
		}
		mainHandler.post(() -> {
			if (!lifecycleGate.isCurrent(revision) || !lifecycleGate.acceptsOutput()) return;
			if (LcdUiBridge.dispatch(currentUiCapture, action)) {
				Displayable displayable = current;
				LcdUiAction.Type type = action.getType();
				boolean directlyChangesState = type == LcdUiAction.Type.SELECT
						|| type == LcdUiAction.Type.SET_TEXT
						|| type == LcdUiAction.Type.SET_GAUGE
						|| type == LcdUiAction.Type.SET_DATE;
				if (directlyChangesState && displayable != null
						&& !(displayable instanceof Canvas)) {
					emitLcdUi(displayable, true);
				}
			}
		});
	}

	public State getState() {
		return state;
	}

	boolean isClosed() {
		return closed;
	}

	@Override
	public Activity getActivity() {
		return activity;
	}

	@Override
	public void setCurrent(Displayable displayable) {
		if (isTerminal()) return;
		Displayable previous = current;
		current = displayable;
		mainHandler.post(() -> {
			if (isTerminal() || current != displayable) return;
			closeLcdUi();
			if (previous != null) {
				previous.clearDisplayableView();
			}
			String title = displayable == null || displayable.getTitle() == null
					? appName : displayable.getTitle();
			if (displayable instanceof Canvas && videoOutput != null) {
				Canvas canvas = (Canvas) displayable;
				videoOutput.onVideoSizeChanged(canvas.getWidth(), canvas.getHeight());
			} else if (displayable != null) {
				emitLcdUi(displayable, true);
				mainHandler.postDelayed(uiRefresh, LCDUI_REFRESH_INTERVAL_MS);
			}
			activity.setTitle(title);
			callbacks.onTitleChanged(title);
		});
		executeLifecycle(() -> {
			if (isTerminal()) return;
			try {
				reconcileCanvas(lifecycleGate.acceptsOutput());
			} catch (Exception error) {
				if (!isTerminal()) mainHandler.post(() -> fail(error));
			}
		});
	}

	@Override
	public Displayable getCurrent() {
		return current;
	}

	@Override
	public boolean isVisible() {
		return visible;
	}

	@Override
	public synchronized void onMidletPaused() {
		if (!isTerminal()) requestLifecycle(false);
	}

	@Override
	public synchronized boolean requestMidletResume() {
		if (visible && !isTerminal()) requestLifecycle(true);
		return true;
	}

	@Override
	public synchronized boolean requestVibration(int durationMillis) {
		if (durationMillis < 0) throw new IllegalStateException("Negative vibration duration");
		// Always consume embedded requests, even when inactive or using the empty callback.
		if (isTerminal()) return true;
		if (durationMillis == 0) {
			cancelVibration();
			return true;
		}
		if (!visible || !lifecycleGate.acceptsOutput()) return true;
		long revision = lifecycleGate.revision();
		mainHandler.post(() -> {
			if (lifecycleGate.isCurrent(revision) && visible && lifecycleGate.acceptsOutput()) {
				callbacks.onVibrationRequested(durationMillis);
			}
		});
		return true;
	}

	private void cancelVibration() {
		mainHandler.post(() -> {
			// finishSession sends a final cancellation before releasing this session.
			if (!finished) callbacks.onVibrationRequested(0);
		});
	}

	@Override
	public void finishSession() {
		mainHandler.post(() -> {
			if (finished) {
				return;
			}
			finished = true;
			visible = false;
			lifecycleGate.close();
			callbacks.onVibrationRequested(0);
			lifecycleWorker.shutdownNow();
			worker.shutdownNow();
			Displayable old = current;
			current = null;
			closeLcdUi();
			if (old != null) {
				old.clearDisplayableView();
			}
			ContextHolder.detachHost(this);
			if (artFrame != null) artFrame.close();
			if (bluetooth != null) {
				bluetooth.close();
				if (javax.bluetooth.VirtualBluetooth.current() == bluetooth) javax.bluetooth.VirtualBluetooth.install(null);
				bluetooth = null;
			}
			MediaRuntimeAudio.closeHostPlayers();
			setState(State.STOPPED);
			callbacks.onSessionFinished();
			J2meRuntime.release(this);
		});
	}

	@Override
	public void showExitConfirmation() {
		mainHandler.post(() -> callbacks.onExitRequested(this));
	}

	@Override
	public void openOptionsMenu() {
		mainHandler.post(callbacks::onOptionsMenuRequested);
	}

	@Override
	public String getAppName() {
		return appName;
	}

	@Override
	public boolean requestAlert(Alert alert) {
		return alert != null;
	}

	@Override
	public synchronized void close() {
		if (closed) {
			return;
		}
		closed = true;
		visible = false;
		lifecycleGate.close();
		cancelVibration();
		worker.shutdownNow();
		if (midletReady && state != State.STOPPED) {
			setState(State.STOPPING);
			stopMidlet();
		} else {
			finishSession();
		}
	}

	private Canvas currentCanvas() {
		Displayable displayable = current;
		return displayable instanceof Canvas ? (Canvas) displayable : null;
	}

	private void emitLcdUi(Displayable displayable, boolean force) {
		if (displayable != current || displayable instanceof Canvas) {
			return;
		}
		try {
			LcdUiBridge.Capture capture = LcdUiBridge.capture(displayable, uiRevision + 1);
			String fingerprint = capture.state.contentFingerprint();
			currentUiCapture = capture;
			if (force || !fingerprint.equals(currentUiFingerprint)) {
				uiRevision++;
				currentUiFingerprint = fingerprint;
				callbacks.onLcdUiStateChanged(capture.state);
			}
		} catch (IndexOutOfBoundsException ignored) {
			// A MIDlet mutated a Form/List while it was snapshotted; retry next tick.
		}
	}

	void publishVmUi(LcdUiState screen) {
		mainHandler.post(() -> {
			if (isTerminal() || !(current instanceof PrivateMidlet.VmCanvas)) return;
			if (screen == null) {
				closeLcdUi();
			} else {
				publishedVmScreen = screen.getScreenId();
				callbacks.onLcdUiStateChanged(screen);
			}
		});
	}

	private void closeLcdUi() {
		if (publishedVmScreen != 0) {
			callbacks.onLcdUiClosed(publishedVmScreen);
			publishedVmScreen = 0;
		}
		mainHandler.removeCallbacks(uiRefresh);
		LcdUiBridge.Capture capture = currentUiCapture;
		currentUiCapture = null;
		currentUiFingerprint = null;
		if (capture != null) {
			callbacks.onLcdUiClosed(capture.state.getScreenId());
		}
	}

	void fail(Throwable error) {
		if (isTerminal()) {
			return;
		}
		lifecycleGate.close();
		visible = false;
		cancelVibration();
		MediaRuntimeAudio.setHostPaused(true);
		setState(State.FAILED);
		callbacks.onError(error);
	}

	private void setState(State newState) {
		state = newState;
		mainHandler.post(() -> {
			if (state == newState) callbacks.onStateChanged(newState);
		});
	}
}
