package javax.microedition.shell;

import android.os.SystemClock;

import java.util.ArrayList;
import java.util.Collections;

import javax.microedition.lcdui.Command;

/** Read and dispatch only on the MIDP event queue, with the guest locked. */
final class VmLcdUi {
	private final J2meSession session;
	private final ArrayList<LcdUiState.Command> commands = new ArrayList<>();
	private final ArrayList<LcdUiState.Option> options = new ArrayList<>();
	private String title, ticker, text;
	private int choiceType, timeout;
	private long dismissCommand;
	private long nextRead, revision;
	private volatile LcdUiState state;

	VmLcdUi(J2meSession session) {
		this.session = session;
	}

	boolean visible() {
		return state != null;
	}

	void refresh(long handle, boolean force) {
		long id = current(handle);
		if (id == 0) {
			if (state != null) {
				state = null;
				session.publishVmUi(null);
			}
			return;
		}
		long now = SystemClock.uptimeMillis();
		if (!force && state != null && id == state.getScreenId() && now < nextRead) return;
		nextRead = now + J2meSession.LCDUI_REFRESH_INTERVAL_MS;
		commands.clear();
		options.clear();
		dismissCommand = 0;
		read(handle);
		boolean alert = choiceType == 0;
		LcdUiState draft = new LcdUiState(id, revision + 1,
				alert ? LcdUiState.ScreenType.ALERT : LcdUiState.ScreenType.LIST,
				alert ? "javax.microedition.lcdui.Alert" : "javax.microedition.lcdui.List",
				title, ticker, commands, Collections.emptyList(), options, choiceType, text,
				0, 0, null, timeout, null, alert && dismissCommand != 0, "");
		LcdUiState next = LcdUiBridge.withFingerprint(draft);
		if (state != null && next.contentFingerprint().equals(state.contentFingerprint())) return;
		revision++;
		state = next;
		session.publishVmUi(next);
	}

	void apply(long handle, LcdUiAction action) {
		long id = action.getScreenId();
		if (state == null || id != state.getScreenId()) return;
		switch (action.getType()) {
			case SELECT:
				if (action.getTargetId() != id || action.getIndex() < 0 || !action.isSelected()) return;
				dispatch(handle, id, action.getIndex(), 0);
				break;
			case COMMAND:
				dispatch(handle, id, -1, action.getTargetId());
				break;
			case DISMISS:
				if (!state.isDismissible()) return;
				dispatch(handle, id, -1, dismissCommand);
				break;
			default:
				return;
		}
		refresh(handle, true);
	}

	private void screen(String title, String ticker, int choiceType, String text, int timeout) {
		this.title = title;
		this.ticker = ticker;
		this.choiceType = choiceType;
		this.text = text;
		this.timeout = timeout;
	}

	private void option(String label, boolean selected) {
		options.add(new LcdUiState.Option(label, null, selected));
	}

	private void command(long id, String label, String full, int type, int priority, boolean dismiss) {
		commands.add(new LcdUiState.Command(id, label, full, type, priority, dismiss));
		if (dismiss || type == Command.BACK || type == Command.CANCEL) dismissCommand = id;
	}

	private static native long current(long handle);
	private native void read(long handle);
	private static native void dispatch(long handle, long screenId, int index, long command);
}
