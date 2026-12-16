package javax.microedition.shell;

import android.graphics.Bitmap;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

/** The guest owns its MIDlet and displayables. This host Canvas shares the existing event/output path. */
final class PrivateMidlet extends MIDlet {
	private final Handler main = new Handler(Looper.getMainLooper());
	private final Handler midletThread = new Handler(Looper.myLooper());
	private final File jar;
	private final String mainClass;
	private final boolean jit;
	private final J2meSession session;
	private final VmCanvas canvas = new VmCanvas();
	private final Runnable repaint = canvas::repaint;

	// Lifecycle and LCDUI run on different threads. Only enter or dispose the VM under this monitor.
	private long handle;
	private boolean running;
	private boolean restoredFrame;
	private VmStateFile states;

	VmStateFile states() {
		return states;
	}

	synchronized byte[] snapshot() {
		return handle == 0 ? null : snapshot(handle);
	}

	synchronized boolean restore(byte[] payload) {
		if (handle == 0) return false;
		long replacement = restore(handle, payload, canvas.pixels, running, canvas.hasPointerEvents());
		if (replacement == 0) return false;
		handle = replacement;
		canvas.glKeys[0] = canvas.glKeys[1] = 0;
		if (session.vmUi != null) session.vmUi.refresh(handle, true);
		restoredFrame = true;
		canvas.wakeAt = canvas.nextTick = 0;
		if (running) {
			canvas.cancelFrame();
			midletThread.post(repaint);
		}
		return true;
	}

	PrivateMidlet(File jar, String mainClass, boolean jit, J2meSession session) {
		this.jar = jar;
		this.jit = jit;
		this.mainClass = mainClass.replace('.', '/');
		this.session = session;
	}

	@Override
	public synchronized void startApp() {
		if (handle == 0) {
			System.loadLibrary("j2me_vm");
			canvas.glKeys[0] = canvas.glKeys[1] = 0;
			try (FileInputStream input = new FileInputStream(jar)) {
				FileChannel channel = input.getChannel();
				ByteBuffer bytes = channel.map(FileChannel.MapMode.READ_ONLY, 0, channel.size());
				handle = open(bytes, mainClass, canvas.getWidth(), canvas.getHeight(), canvas.hasPointerEvents(), jit, session.m3gGpu,
						J2meInstaller.fileSystemRoot().getAbsolutePath(),
						session.bluetooth == null ? null : new javax.bluetooth.VmBluetooth(session.bluetooth));
				if (handle != 0) {
					states = new VmStateFile(bytes, canvas.getWidth(), canvas.getHeight(), payloadLimit(handle));
				}
			} catch (IOException e) {
				throw new IllegalStateException("Cannot read MIDlet JAR", e);
			}
			if (handle == 0) throw new IllegalStateException("Cannot start guest MIDlet " + mainClass);
		} else if (!lifecycle(handle, false)) {
			destroyApp(true);
			throw new IllegalStateException("Guest startApp failed");
		}
		running = true;
		canvas.lastOutput = null;
		canvas.wakeAt = canvas.nextTick = 0;
		Display.getDisplay(this).setCurrent(canvas);
		canvas.repaint();
	}

	@Override
	public synchronized void pauseApp() {
		running = false;
		canvas.cancelFrame();
		if (handle != 0 && !lifecycle(handle, true)) throw new IllegalStateException("Guest pauseApp failed");
	}

	@Override
	public synchronized void destroyApp(boolean unconditional) {
		running = false;
		canvas.cancelFrame();
		if (handle != 0) {
			close(handle);
			handle = 0;
		}
	}

	synchronized void dispatchUiAction(LcdUiAction action) {
		if (!running || handle == 0) return;
		session.vmUi.apply(handle, action);
		canvas.wakeAt = 0;
	}

	private synchronized void send(int phase, int key, int x, int y) {
		if (!running) return;
		input(handle, phase, key, x, y);
		canvas.wakeAt = 0;
	}

	final class VmCanvas extends Canvas {
		PrivateMidlet owner() {
			return PrivateMidlet.this;
		}

		// Paint and external delivery run in the same LCDUI event.
		private static final int UNCHANGED = 2;
		private static final int GL_FRAME = 3;
		private static final int TICKS_PER_SECOND = 60;
		private long wakeAt;
		private long nextTick; // uptimeMillis * TICKS_PER_SECOND
		private ExternalVideoOutput lastOutput;
		private boolean changed;
		boolean frameReady;

		void publish(ExternalVideoOutput output, Bitmap target) {
			if (session.vmUi != null && session.vmUi.visible()) {
				lastOutput = null;
				return;
			}
			if (!changed && lastOutput == output) return;
			lastOutput = output;
			if (output == null) return;
			if (glFrame) {
				synchronized (PrivateMidlet.this) {
					if (handle == 0 || restoredFrame) return;
					long frame = acquireFrame(handle);
					boolean consumed = false;
					try {
						consumed = frame != 0 && publishTexture(output, frame);
					} catch (NoSuchMethodError legacy) {
						// API 2 hosts predating the optional GL callback.
					} finally {
						releaseFrame(handle, pixels, consumed);
					}
					if (consumed) return;
					glFrame = false;
				}
			}
			if (direct) {
				try {
					if (output.onXrgbFrame(pixels, getWidth(), getHeight())) return;
				} catch (NoSuchMethodError legacy) {
					// Earlier API 2 hosts only expose onFrame(Bitmap).
					direct = false;
				}
			}
			if (colors == null) colors = new int[getWidth() * getHeight()];
			pixels.asIntBuffer().get(colors);
			if (target.hasAlpha()) target.setHasAlpha(false);
			target.setPixels(colors, 0, getWidth(), 0, 0, getWidth(), getHeight());
			output.onFrame(target);
		}

		private boolean publishTexture(ExternalVideoOutput output, long frame) {
			// The high word changes on reallocation, even for the same GL name.
			int texture = (int) frame;
			int slot = glKeys[0] == frame ? 0 : glKeys[1] == frame ? 1 : nextStorage++ & 1;
			if (glKeys[slot] != frame) {
				glKeys[slot] = frame;
				glStorage[slot] = new Object();
			}
			try {
				return output.onGlFrame(texture, getWidth(), getHeight(), glStorage[slot]);
			} catch (NoSuchMethodError legacy) {
				return output.onGlFrame(texture, getWidth(), getHeight());
			}
		}

		// The snapshot also serves as the previous frame for exact duplicate detection.
		private final ByteBuffer pixels = ByteBuffer.allocateDirect(getWidth() * getHeight() * 4)
				.order(ByteOrder.nativeOrder());
		private boolean glFrame;
		private final long[] glKeys = new long[2];
		private final Object[] glStorage = new Object[2];
		private int nextStorage;
		private boolean direct = true;
		private int[] colors;

		void cancelFrame() {
			scheduleRepaint(0);
			midletThread.removeCallbacks(repaint);
		}

		VmCanvas() {
			super(true);
		}

		@Override
		protected boolean isPaintBufferDirty() {
			// publish() materializes the Bitmap only for legacy outputs.
			return false;
		}

		@Override
		protected void paint(Graphics g) {
			synchronized (PrivateMidlet.this) {
				frameReady = false;
				if (!running || !session.canAdvanceFrame()) return;
				// Carry fractional milliseconds at 60 Hz. Drop missed ticks after a slow paint.
				long now = SystemClock.uptimeMillis();
				long tick = now * TICKS_PER_SECOND;
				if (nextTick > tick + TICKS_PER_SECOND || tick - nextTick >= 1000) nextTick = tick;
				nextTick += 1000;
				// An early catch-up can miss a 16 ms TimerTask and stall it for another tick.
				long nextFrame = Math.max(now + 1000 / TICKS_PER_SECOND, nextTick / TICKS_PER_SECOND);
				// Keep input callbacks ticking on the cached canvas while guest threads sleep.
				int result = UNCHANGED;
				boolean advance = now >= wakeAt;
				if (advance) {
					result = restoredFrame ? 1 : frame(handle, pixels, hasPointerEvents());
					// Positive results carry the next guest deadline above the two status bits.
					if (result > 0) {
						int delay = result >>> 2;
						wakeAt = delay > 0 ? SystemClock.uptimeMillis() + delay : 0;
						result &= 3;
						if (result != UNCHANGED) glFrame = result == GL_FRAME;
					}
				}
				if (result <= 0) {
					destroyApp(true);
					if (result == 0) main.post(PrivateMidlet.this::notifyDestroyed);
					else main.post(() -> session.fail(new IllegalStateException("Guest frame failed")));
					return;
				}

				// Align the nearest tick to a pending timer instead of missing it by a millisecond.
				if (wakeAt > nextFrame && wakeAt - nextFrame <= 500 / TICKS_PER_SECOND) nextFrame = wakeAt;
				if (!scheduleRepaint(nextFrame)) {
					midletThread.removeCallbacks(repaint);
					midletThread.postAtTime(repaint, nextFrame);
				}
				if (advance && session.vmUi != null) session.vmUi.refresh(handle, false);
				changed = (result != UNCHANGED || lastOutput == null)
						&& (session.vmUi == null || !session.vmUi.visible());
				restoredFrame = false;
			}
			frameReady = true;
		}

		@Override protected void keyPressed(int key) { send(1, key, 0, 0); }
		@Override protected void keyReleased(int key) { send(0, key, 0, 0); }
		@Override protected void keyRepeated(int key) { send(2, key, 0, 0); }
		@Override protected void pointerPressed(int x, int y) { send(1, 0, x, y); }
		@Override protected void pointerReleased(int x, int y) { send(0, 0, x, y); }
		@Override protected void pointerDragged(int x, int y) { send(2, 0, x, y); }
	}

	private static native int payloadLimit(long handle);
	private static native byte[] snapshot(long handle);
	private static native long restore(long handle, byte[] payload, ByteBuffer pixels, boolean running, boolean touch);
	private static native long open(ByteBuffer jar, String name, int width, int height, boolean touch, boolean jit, boolean gpu, String fsDir, javax.bluetooth.VmBluetooth bluetooth);
	private static native boolean lifecycle(long handle, boolean pause);
	private static native void close(long handle);
	private static native long acquireFrame(long handle);
	private static native void releaseFrame(long handle, ByteBuffer pixels, boolean consumed);
	private static native int frame(long handle, ByteBuffer pixels, boolean touch);
	private static native void input(long handle, int phase, int key, int x, int y);
}
