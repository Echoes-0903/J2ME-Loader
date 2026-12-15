package javax.microedition.shell;

import android.graphics.Bitmap;
import android.os.SystemClock;
import android.util.LongSparseArray;

import java.util.ArrayList;

import javax.microedition.lcdui.Command;

/** Read and dispatch only on the MIDP event queue, with the guest locked. */
final class VmLcdUi {
	private final J2meSession session;
	private final ArrayList<LcdUiState.Command> commands = new ArrayList<>();
	private final ArrayList<LcdUiState.Option> options = new ArrayList<>();
	private final ArrayList<LcdUiState.Item> items = new ArrayList<>();
	private final LongSparseArray<Bitmap> images = new LongSparseArray<>();
	private Bitmap itemImage;
	private String title, ticker, text, screenClass;
	private int choiceType, timeout, constraints, maxSize;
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
				images.clear();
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
		if (state == null || id != state.getScreenId()) images.clear();
		items.clear();
		read(handle);
		LcdUiState.ScreenType type;
		switch (screenClass) {
			case "Form": type = LcdUiState.ScreenType.FORM; break;
			case "TextBox": type = LcdUiState.ScreenType.TEXT_BOX; break;
			case "List": type = LcdUiState.ScreenType.LIST; break;
			default: type = LcdUiState.ScreenType.ALERT;
		}
		LcdUiState draft = new LcdUiState(id, revision + 1, type,
				"javax.microedition.lcdui." + screenClass, title, ticker, commands, items,
				options, choiceType, text, constraints, maxSize, null, timeout, null,
				type == LcdUiState.ScreenType.ALERT && dismissCommand != 0, "");
		LcdUiState next = LcdUiBridge.withFingerprint(draft);
		if (state != null && next.contentFingerprint().equals(state.contentFingerprint())) return;
		revision++;
		state = next;
		session.publishVmUi(next);
	}

	void apply(long handle, LcdUiAction action) {
		long id = action.getScreenId();
		if (state == null || id != state.getScreenId()) return;
		long target = action.getTargetId();
		int index = -1;
		String input = null;
		boolean itemDefault = false;
		switch (action.getType()) {
			case SELECT:
				index = action.getIndex();
				if (index < 0) return;
				break;
			case SET_TEXT:
				input = action.getText();
				if (input == null) return;
				break;
			case ITEM_DEFAULT:
				itemDefault = true;
				break;
			case COMMAND:
				break;
			case DISMISS:
				if (!state.isDismissible()) return;
				target = dismissCommand;
				break;
			default:
				return;
		}
		dispatch(handle, id, target, index, action.isSelected(), input, itemDefault);
		refresh(handle, true);
	}

	private void screen(String name, String title, String ticker, int choiceType, String text,
			int timeout, int constraints, int maxSize) {
		this.screenClass = name;
		this.constraints = constraints;
		this.maxSize = maxSize;
		this.title = title;
		this.ticker = ticker;
		this.choiceType = choiceType;
		this.text = text;
		this.timeout = timeout;
	}

	private boolean image(long key, int width, int[] pixels) {
		if (pixels == null) {
			itemImage = images.get(key);
		} else {
			itemImage = Bitmap.createBitmap(pixels, width, pixels.length / width, Bitmap.Config.ARGB_8888);
			if (images.size() > 0 && (images.keyAt(0) >>> 32) != (key >>> 32)) images.clear();
			images.put(key, itemImage);
		}
		return itemImage != null;
	}

	// Native emits an item's options and commands first. Item copies both lists.
	private void item(long id, String name, String label, String text, int appearance,
			int constraints, int maxSize, int choiceType) {
		LcdUiState.ItemType type;
		switch (name) {
			case "ChoiceGroup": type = LcdUiState.ItemType.CHOICE; break;
			case "ImageItem": type = LcdUiState.ItemType.IMAGE; break;
			case "TextField": type = LcdUiState.ItemType.TEXT_FIELD; break;
			default: type = LcdUiState.ItemType.STRING;
		}
		items.add(new LcdUiState.Item(id, type, "javax.microedition.lcdui." + name,
				label, text, itemImage, options, commands, appearance, constraints, maxSize,
				choiceType, 0, 0, false, 0, 0, 0, 0));
		itemImage = null;
		options.clear();
		commands.clear();
		dismissCommand = 0;
	}

	private void option(String label, boolean selected) {
		options.add(new LcdUiState.Option(label, null, selected));
	}

	private void command(long id, String label, String full, int type, int priority, boolean primary) {
		commands.add(new LcdUiState.Command(id, label, full, type, priority, primary));
		if (primary || type == Command.BACK || type == Command.CANCEL) dismissCommand = id;
	}

	private static native long current(long handle);
	private native void read(long handle);
	private static native void dispatch(long handle, long screenId, long target, int index,
			boolean selected, String text, boolean itemDefault);
}
