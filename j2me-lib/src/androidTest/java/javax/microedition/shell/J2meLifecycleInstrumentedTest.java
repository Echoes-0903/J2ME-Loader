package javax.microedition.shell;

import static org.junit.Assert.*;

import android.app.Activity;
import android.app.Application;
import android.graphics.Bitmap;
import android.os.Looper;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.lang.reflect.Field;
import java.util.Collections;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicBoolean;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.event.EventQueue;
import javax.microedition.lcdui.event.RunnableEvent;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;
import javax.microedition.util.ContextHolder;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

/** Real Android Handler/MIDP queues; game behavior is controlled without loading a commercial ROM. */
@RunWith(AndroidJUnit4.class)
public class J2meLifecycleInstrumentedTest {
    private final BlockingQueue<Object> results = new LinkedBlockingQueue<>();
    private final BlockingQueue<Integer> vibrations = new LinkedBlockingQueue<>();
    private final AtomicBoolean vibrationOnMainThread = new AtomicBoolean(true);
    private final AtomicInteger frames = new AtomicInteger();
    private volatile boolean ignoreVibrationRequests;
    private boolean previousVibrationEnabled;
    private J2meSession session;
    private ProbeMidlet midlet;
    private ProbeCanvas canvas;

    @Before public void setUp() throws Exception {
        Application application = (Application) InstrumentationRegistry.getInstrumentation()
                .getTargetContext().getApplicationContext();
        ContextHolder.setApplication(application);
        Field vibrationEnabled = ContextHolder.class.getDeclaredField("vibrationEnabled");
        vibrationEnabled.setAccessible(true);
        previousVibrationEnabled = vibrationEnabled.getBoolean(null);
        ContextHolder.setVibration(false);
        EventQueue.setImmediate(false);
        Canvas.setHasTouchInput(true);
        MIDlet.initProps(Collections.emptyMap());
        Display.initDisplay();
        Displayable.setVirtualSize(240, 320);
        Activity[] created = new Activity[1];
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() ->
                created[0] = new ProbeActivity(application));
        Activity activity = created[0];
        session = new J2meSession(activity, new J2meSession.Callbacks() {
            @Override public void onStateChanged(J2meSession.State state) { results.add(state); }
            @Override public void onError(Throwable error) { results.add(error); }
            @Override public void onVibrationRequested(int durationMillis) {
                if (Looper.myLooper() != Looper.getMainLooper()) vibrationOnMainThread.set(false);
                if (!ignoreVibrationRequests) vibrations.add(durationMillis);
            }
        });
        ContextHolder.attachHost(activity, session, null);
        session.setVideoOutput(bitmap -> frames.incrementAndGet());
        midlet = new ProbeMidlet();
        canvas = new ProbeCanvas();
        session.setCurrent(canvas);
        MidletThread.create(new MicroLoader(application,
                application.getCacheDir() + "/lifecycle-probe/converted") {
            @Override MIDlet loadMIDlet(String ignored) { return midlet; }
        }, "probe");
        setField("state", J2meSession.State.PREPARING);
        setField("midletReady", true);
        session.resume();
        awaitState(J2meSession.State.RUNNING);
        flushEvents();
        assertEquals(1, canvas.shown.get());
    }

    @After public void tearDown() throws Exception {
        if (midlet != null) midlet.releaseStart.countDown();
        if (session != null) {
            if (session.getState() != J2meSession.State.STOPPED) {
                session.stop();
                awaitState(J2meSession.State.STOPPED);
            }
            session.close();
        }
        EventQueue.setImmediate(false);
        Canvas.setHasTouchInput(true);
        ContextHolder.setVibration(previousVibrationEnabled);
        assertTrue("Vibration callbacks must use the main thread", vibrationOnMainThread.get());
    }

    @Test public void pauseReleasesInputHidesCanvasAndDropsFrames() throws Exception {
        verifyPauseResume();
    }

    @Test public void immediateModeAlsoCompletesWithoutBlockingMainThread() throws Exception {
        EventQueue.setImmediate(true);
        verifyPauseResume();
    }

    private void verifyPauseResume() throws Exception {
        session.keyDown(Canvas.KEY_NUM5);
        session.pointerDown(0, 12, 25);
        flushEvents();
        assertEquals(1, canvas.keysDown.get());
        assertEquals(1, canvas.pointersDown.get());
        InstrumentationRegistry.getInstrumentation().runOnMainSync(session::pause);
        awaitState(J2meSession.State.PAUSED);
        assertEquals(1, canvas.hidden.get());
        assertEquals(1, canvas.keysUp.get());
        assertEquals(1, canvas.pointersUp.get());
        session.keyDown(Canvas.KEY_NUM6);
        session.pointerDown(0, 30, 40);
        Bitmap bitmap = Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888);
        int pausedFrames = frames.get();
        for (int i = 0; i < 5; i++) ContextHolder.getExternalVideoOutput().onFrame(bitmap);
        flushEvents();
        assertEquals(pausedFrames, frames.get());
        assertEquals(1, canvas.keysDown.get());
        assertEquals(1, canvas.pointersDown.get());
        InstrumentationRegistry.getInstrumentation().runOnMainSync(session::resume);
        awaitState(J2meSession.State.RUNNING);
        assertEquals(2, canvas.shown.get());
        int resumedFrames = frames.get();
        ContextHolder.getExternalVideoOutput().onFrame(bitmap);
        assertTrue(frames.get() > resumedFrames);
        bitmap.recycle();
    }

    @Test public void canvasChangedWhilePausedIsShownOnlyOnResume() throws Exception {
        session.pause();
        awaitState(J2meSession.State.PAUSED);
        ProbeCanvas next = new ProbeCanvas();
        session.setCurrent(next);
        flushEvents();
        assertEquals(0, next.shown.get());
        session.resume();
        awaitState(J2meSession.State.RUNNING);
        assertEquals(1, canvas.hidden.get());
        assertEquals(1, next.shown.get());
    }

    @Test public void rapidRequestsCannotCommitStaleResume() throws Exception {
        session.pause();
        awaitState(J2meSession.State.PAUSED);
        midlet.blockStart = true;
        session.resume();
        assertTrue(midlet.enteredStart.await(2, TimeUnit.SECONDS));
        session.pause();
        session.resume();
        midlet.releaseStart.countDown();
        awaitState(J2meSession.State.RUNNING);
        assertEquals(2, canvas.shown.get());
        assertEquals(1, canvas.hidden.get());
    }

    @Test public void rejectedResumeReportsPausedAndCanBeRetried() throws Exception {
        session.pause();
        awaitState(J2meSession.State.PAUSED);
        midlet.rejectStart = true;
        session.resume();
        awaitState(J2meSession.State.PAUSED);
        assertEquals(1, canvas.shown.get());
        midlet.rejectStart = false;
        session.resume();
        awaitState(J2meSession.State.RUNNING);
        assertEquals(2, canvas.shown.get());
    }

    @Test public void pauseWinsOverAnInFlightResumeCallback() throws Exception {
        session.pause();
        awaitState(J2meSession.State.PAUSED);
        midlet.blockStart = true;
        session.resume();
        assertTrue(midlet.enteredStart.await(2, TimeUnit.SECONDS));
        session.pause();
        midlet.releaseStart.countDown();
        awaitState(J2meSession.State.PAUSED);
        assertFalse(session.isVisible());
        assertEquals(1, canvas.shown.get());
    }

    @Test public void stalledCallbackReportsFailureWithoutBlockingMainThread() throws Exception {
        session.pause();
        awaitState(J2meSession.State.PAUSED);
        awaitVibration(0);
        midlet.blockStart = true;
        InstrumentationRegistry.getInstrumentation().runOnMainSync(session::resume);
        assertTrue(midlet.enteredStart.await(2, TimeUnit.SECONDS));
        Object first = results.poll(8, TimeUnit.SECONDS);
        Object second = results.poll(2, TimeUnit.SECONDS);
        assertTrue(first instanceof java.util.concurrent.TimeoutException
                || second instanceof java.util.concurrent.TimeoutException);
        assertTrue(first == J2meSession.State.FAILED || second == J2meSession.State.FAILED);
        assertEquals(J2meSession.State.FAILED, session.getState());
        awaitVibration(0);
        assertTrue(ContextHolder.vibrate(999));
        flushMain();
        assertTrue(vibrations.isEmpty());
        midlet.releaseStart.countDown();
    }

    @Test public void gameInitiatedPauseCanResumeOnlyWhileHostVisible() throws Exception {
        midlet.notifyPaused();
        awaitState(J2meSession.State.PAUSED);
        awaitVibration(0);
        midlet.resumeRequest();
        awaitState(J2meSession.State.RUNNING);
        session.pause();
        awaitState(J2meSession.State.PAUSED);
        midlet.resumeRequest();
        flushEvents();
        assertEquals(J2meSession.State.PAUSED, session.getState());
    }

    @Test public void midpAndVendorVibrationsReachHostWithOriginalDurationConversions() throws Exception {
        // The standalone preference is disabled in setUp; it must not suppress host output.
        assertTrue(Display.getDisplay(midlet).vibrate(125));
        awaitVibration(125);
        assertTrue(Display.getDisplay(midlet).vibrate(0));
        awaitVibration(0);
        com.nokia.mid.ui.DeviceControl.startVibra(50, 250);
        awaitVibration(250);
        com.nokia.mid.ui.DeviceControl.stopVibra();
        awaitVibration(0);
        com.siemens.mp.game.Vibrator.startVibrator();
        awaitVibration(3000);
        com.siemens.mp.game.Vibrator.triggerVibrator(75);
        awaitVibration(75);
        com.siemens.mp.game.Vibrator.stopVibrator();
        awaitVibration(0);
        com.samsung.util.Vibration.start(2, 3);
        awaitVibration(2000);
        com.samsung.util.Vibration.stop();
        awaitVibration(0);
        com.vodafone.v10.system.device.DeviceControl device =
                com.vodafone.v10.system.device.DeviceControl.getDefaultDeviceControl();
        device.setDeviceActive(com.vodafone.v10.system.device.DeviceControl.VIBRATION, true);
        awaitVibration(2000);
        device.setDeviceActive(com.vodafone.v10.system.device.DeviceControl.VIBRATION, false);
        awaitVibration(0);
    }

    @Test public void ignoredHostVibrationsNeverFallBackToAndroidVibrator() throws Exception {
        Application application = (Application) ContextHolder.getAppContext();
        Field vibrator = ContextHolder.class.getDeclaredField("vibrationController");
        vibrator.setAccessible(true);
        Object previousVibrator = vibrator.get(null);
        vibrator.set(null, null);
        ContextHolder.setApplication(new Application() {
            @Override public Object getSystemService(String name) {
                if (VIBRATOR_SERVICE.equals(name)) {
                    throw new AssertionError("Embedded vibration must never access Android vibrator");
                }
                return application.getSystemService(name);
            }
        });
        ContextHolder.setVibration(true);
        ignoreVibrationRequests = true;
        try {
            assertTrue(ContextHolder.vibrate(600));
            ContextHolder.vibratePeriodically(100, 100);
            assertTrue(ContextHolder.vibrate(0));
            session.pause();
            awaitState(J2meSession.State.PAUSED);
            assertTrue(ContextHolder.vibrate(800));
            flushMain();
            assertTrue(vibrations.isEmpty());
        } finally {
            ContextHolder.setVibration(false);
            ContextHolder.setApplication(application);
            vibrator.set(null, previousVibrator);
            ignoreVibrationRequests = false;
        }
    }

    @Test public void pauseCancelsVibrationAndResumeDoesNotReplayIt() throws Exception {
        assertTrue(ContextHolder.vibrate(5000));
        awaitVibration(5000);
        session.pause();
        awaitState(J2meSession.State.PAUSED);
        awaitVibration(0);
        assertTrue(ContextHolder.vibrate(777));
        assertTrue(ContextHolder.vibrate(0));
        awaitVibration(0);
        session.resume();
        awaitState(J2meSession.State.RUNNING);
        flushMain();
        assertTrue(vibrations.isEmpty());
        assertTrue(ContextHolder.vibrate(888));
        awaitVibration(888);
    }

    @Test public void queuedVibrationCannotLeakAcrossPauseResume() throws Exception {
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            assertTrue(ContextHolder.vibrate(444));
            session.pause();
            session.resume();
        });
        awaitState(J2meSession.State.RUNNING);
        awaitVibration(0);
        assertTrue(ContextHolder.vibrate(555));
        awaitVibration(555);
        flushMain();
        assertTrue(vibrations.isEmpty());
    }

    @Test public void queuedCancellationSurvivesNewLifecycleRequest() throws Exception {
        assertTrue(ContextHolder.vibrate(5000));
        awaitVibration(5000);
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            assertTrue(ContextHolder.vibrate(0));
            session.resume();
        });
        awaitState(J2meSession.State.RUNNING);
        awaitVibration(0);
        flushMain();
        assertTrue(vibrations.isEmpty());
    }

    @Test public void stopCancelsVibrationAndFinishedSessionStaysSilent() throws Exception {
        verifyVibrationShutdown(false);
    }

    @Test public void closeCancelsVibrationAndFinishedSessionStaysSilent() throws Exception {
        verifyVibrationShutdown(true);
    }

    private void verifyVibrationShutdown(boolean close) throws Exception {
        assertTrue(ContextHolder.vibrate(5000));
        awaitVibration(5000);
        if (close) session.close(); else session.stop();
        awaitState(J2meSession.State.STOPPED);
        awaitVibration(0);
        Integer remaining;
        while ((remaining = vibrations.poll()) != null) assertEquals(Integer.valueOf(0), remaining);
        assertTrue(session.requestVibration(999));
        assertTrue(session.requestVibration(0));
        session.close();
        flushMain();
        assertTrue(vibrations.isEmpty());
    }

    @Test public void negativeVibrationIsRejectedWithoutHostOutput() {
        assertThrows(IllegalStateException.class, () -> ContextHolder.vibrate(-1));
        flushMain();
        assertTrue(vibrations.isEmpty());
    }

    @Test public void touchSwitchReleasesPointersAndKeepsKeys() throws Exception {
        verifyTouchSwitch();
    }

    @Test public void immediateModeTouchSwitchReleasesPointersAndKeepsKeys() throws Exception {
        EventQueue.setImmediate(true);
        verifyTouchSwitch();
    }

    private void verifyTouchSwitch() throws Exception {
        session.keyDown(Canvas.KEY_NUM5);
        session.pointerDown(0, 12, 25);
        session.pointerMove(0, 45, 50);
        flushEvents();
        assertEquals(1, canvas.pointersDown.get());
        assertEquals(1, canvas.pointersMoved.get());
        assertTrue(session.setTouchInputEnabled(false));
        flushTouchChange();
        assertFalse(canvas.hasPointerEvents());
        assertFalse(canvas.hasPointerMotionEvents());
        assertEquals(1, canvas.pointersUp.get());
        assertEquals(0, canvas.keysUp.get());
        session.pointerDown(0, 1, 2);
        session.pointerMove(0, 3, 4);
        session.pointerUp(0, 3, 4);
        session.keyUp(Canvas.KEY_NUM5);
        flushEvents();
        assertEquals(1, canvas.pointersDown.get());
        assertEquals(1, canvas.pointersMoved.get());
        assertEquals(1, canvas.pointersUp.get());
        assertEquals(1, canvas.keysUp.get());
        assertTrue(session.setTouchInputEnabled(true));
        flushTouchChange();
        assertTrue(canvas.hasPointerEvents());
        assertTrue(canvas.hasPointerMotionEvents());
        session.pointerMove(0, 5, 6);
        session.pointerUp(0, 5, 6);
        flushEvents();
        assertEquals(1, canvas.pointersMoved.get());
        assertEquals(1, canvas.pointersUp.get());
        session.pointerDown(0, 7, 8);
        session.pointerUp(0, 7, 8);
        flushEvents();
        assertEquals(2, canvas.pointersDown.get());
        assertEquals(2, canvas.pointersUp.get());
        assertEquals(1, canvas.shown.get());
        assertEquals(0, canvas.hidden.get());
    }

    @Test public void pausedTouchChangesApplyWithoutResumingCanvas() throws Exception {
        session.pause();
        awaitState(J2meSession.State.PAUSED);
        assertTrue(session.setTouchInputEnabled(false));
        flushTouchChange();
        assertFalse(canvas.hasPointerEvents());
        assertEquals(J2meSession.State.PAUSED, session.getState());
        assertTrue(session.setTouchInputEnabled(true));
        flushTouchChange();
        assertTrue(canvas.hasPointerEvents());
        session.pointerDown(0, 1, 2);
        flushEvents();
        assertEquals(0, canvas.pointersDown.get());
        assertEquals(1, canvas.shown.get());
        assertEquals(1, canvas.hidden.get());
        session.resume();
        awaitState(J2meSession.State.RUNNING);
        session.pointerDown(0, 3, 4);
        session.pointerUp(0, 3, 4);
        flushEvents();
        assertEquals(1, canvas.pointersDown.get());
        assertEquals(1, canvas.pointersUp.get());
    }

    @Test public void rapidTouchToggleDropsQueuedInputAndOldGesture() throws Exception {
        session.pointerDown(0, 1, 2);
        flushEvents();
        CountDownLatch entered = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        Display.postEvent(RunnableEvent.getInstance(() -> {
            entered.countDown();
            try { release.await(3, TimeUnit.SECONDS); }
            catch (InterruptedException error) { Thread.currentThread().interrupt(); }
        }));
        assertTrue(entered.await(2, TimeUnit.SECONDS));
        try {
            session.pointerMove(0, 3, 4);
            session.pointerUp(0, 3, 4);
            session.pointerDown(0, 5, 6);
            assertTrue(session.setTouchInputEnabled(false));
            assertTrue(session.setTouchInputEnabled(true));
        } finally {
            release.countDown();
        }
        flushTouchChange();
        assertTrue(canvas.hasPointerEvents());
        assertEquals(1, canvas.pointersDown.get());
        assertEquals(0, canvas.pointersMoved.get());
        assertEquals(1, canvas.pointersUp.get());
        session.pointerMove(0, 7, 8);
        session.pointerUp(0, 7, 8);
        flushEvents();
        assertEquals(0, canvas.pointersMoved.get());
        assertEquals(1, canvas.pointersUp.get());
    }

    @Test public void touchSetterNeverWaitsOnBusyImmediateCallbackFromMain() throws Exception {
        CountDownLatch entered = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        Display.postEvent(RunnableEvent.getInstance(() -> {
            entered.countDown();
            try { release.await(3, TimeUnit.SECONDS); }
            catch (InterruptedException error) { Thread.currentThread().interrupt(); }
        }));
        assertTrue(entered.await(2, TimeUnit.SECONDS));
        EventQueue.setImmediate(true);
        try {
            InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
                assertTrue(session.setTouchInputEnabled(false));
                assertEquals(1L, release.getCount());
            });
            assertTrue("Callback must still be blocked", canvas.hasPointerEvents());
        } finally {
            release.countDown();
        }
        flushTouchChange();
        assertFalse(canvas.hasPointerEvents());
    }

    @Test public void stoppedSessionRejectsTouchChanges() throws Exception {
        session.stop();
        awaitState(J2meSession.State.STOPPED);
        assertFalse(session.setTouchInputEnabled(false));
    }

    private void flushTouchChange() throws Exception {
        Field worker = J2meSession.class.getDeclaredField("lifecycleWorker");
        worker.setAccessible(true);
        ((ExecutorService) worker.get(session)).submit(() -> { }).get(2, TimeUnit.SECONDS);
        flushEvents();
    }

    private void awaitVibration(int expected) throws Exception {
        assertEquals(Integer.valueOf(expected), vibrations.poll(2, TimeUnit.SECONDS));
    }

    private static void flushMain() {
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> { });
    }

    private void setField(String name, Object value) throws Exception {
        Field field = J2meSession.class.getDeclaredField(name);
        field.setAccessible(true);
        field.set(session, value);
    }

    private void awaitState(J2meSession.State expected) throws Exception {
        Object result = results.poll(8, TimeUnit.SECONDS);
        if (expected == J2meSession.State.STOPPED && result == J2meSession.State.STOPPING) {
            result = results.poll(8, TimeUnit.SECONDS);
        }
        assertEquals("Unexpected lifecycle callback: " + result, expected, result);
    }

    private static void flushEvents() throws Exception {
        CountDownLatch done = new CountDownLatch(1);
        Display.postEvent(RunnableEvent.getInstance(() ->
                Display.postEvent(RunnableEvent.getInstance(done::countDown))));
        assertTrue(done.await(2, TimeUnit.SECONDS));
    }

    private static final class ProbeActivity extends Activity {
        ProbeActivity(Application application) { attachBaseContext(application); }
        @Override public void setTitle(CharSequence title) { }
    }

    private static final class ProbeMidlet extends MIDlet {
        volatile boolean rejectStart, blockStart;
        final CountDownLatch enteredStart = new CountDownLatch(1);
        final CountDownLatch releaseStart = new CountDownLatch(1);
        @Override public void startApp() throws MIDletStateChangeException {
            if (rejectStart) throw new MIDletStateChangeException();
            if (blockStart) {
                enteredStart.countDown();
                try { releaseStart.await(10, TimeUnit.SECONDS); }
                catch (InterruptedException error) { Thread.currentThread().interrupt(); }
            }
        }
        @Override public void pauseApp() { }
        @Override public void destroyApp(boolean unconditional) { }
    }

    private static final class ProbeCanvas extends Canvas {
        final AtomicInteger shown = new AtomicInteger(), hidden = new AtomicInteger();
        final AtomicInteger keysDown = new AtomicInteger(), keysUp = new AtomicInteger();
        final AtomicInteger pointersDown = new AtomicInteger(), pointersUp = new AtomicInteger();
        final AtomicInteger pointersMoved = new AtomicInteger();
        @Override protected void paint(Graphics graphics) { graphics.fillRect(0, 0, 10, 10); }
        @Override protected void showNotify() { shown.incrementAndGet(); }
        @Override protected void hideNotify() { hidden.incrementAndGet(); }
        @Override protected void keyPressed(int key) { keysDown.incrementAndGet(); }
        @Override protected void keyReleased(int key) { keysUp.incrementAndGet(); }
        @Override protected void pointerPressed(int x, int y) { pointersDown.incrementAndGet(); }
        @Override protected void pointerDragged(int x, int y) { pointersMoved.incrementAndGet(); }
        @Override protected void pointerReleased(int x, int y) { pointersUp.incrementAndGet(); }
    }
}
