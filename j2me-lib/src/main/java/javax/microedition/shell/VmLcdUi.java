package javax.microedition.shell;

import android.graphics.Bitmap;
import android.os.SystemClock;
import android.util.LongSparseArray;

import java.util.ArrayList;

import javax.microedition.lcdui.Alert;
import javax.microedition.lcdui.Command;

/** Read and dispatch only on the MIDP event queue, with the guest locked. */
final class VmLcdUi {
	private final J2meSession session;
	private final ArrayList<LcdUiState.Command> commands = new ArrayList<>();
	private final ArrayList<LcdUiState.Option> options = new ArrayList<>();
	private final ArrayList<LcdUiState.Item> items = new ArrayList<>();
	private final LongSparseArray<Bitmap> images = new LongSparseArray<>();
	private final LongSparseArray<Long> imageVersions = new LongSparseArray<>();
	private Bitmap itemImage;

	private void clearImages() {
		images.clear();
		imageVersions.clear();
	}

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
				clearImages();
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
		if (state == null || id != state.getScreenId()) clearImages();
		items.clear();
		read(handle);
		LcdUiState.ScreenType type;
		switch (screenClass) {
			case "Form": type = LcdUiState.ScreenType.FORM; break;
			case "TextBox": type = LcdUiState.ScreenType.TEXT_BOX; break;
			case "List": type = LcdUiState.ScreenType.LIST; break;
			default: type = LcdUiState.ScreenType.ALERT;
		}
		LcdUiState.Item indicator = type == LcdUiState.ScreenType.ALERT && !items.isEmpty()
				? items.remove(0) : null;
		LcdUiState draft = new LcdUiState(id, revision + 1, type,
				"javax.microedition.lcdui." + screenClass, title, ticker, commands, items,
				options, choiceType, text, constraints, maxSize, itemImage, timeout, indicator,
				type == LcdUiState.ScreenType.ALERT && dismissCommand != 0, "");
		itemImage = null;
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
		int edit = 0;
		long value = 0;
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
				edit = 1;
				break;
			case SET_GAUGE:
				edit = 2;
				value = action.getIntValue();
				break;
			case SET_DATE:
				edit = 3;
				value = action.getLongValue();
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
		dispatch(handle, id, target, index, action.isSelected(), input, edit, value);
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

	private boolean image(long key, long version, int width, int[] pixels) {
		if (pixels == null) {
			itemImage = images.get(key);
			if (itemImage != null && imageVersions.get(key) != version) itemImage = null;
		} else {
			itemImage = Bitmap.createBitmap(pixels, width, pixels.length / width, Bitmap.Config.ARGB_8888);
			if (images.size() > 0 && (images.keyAt(0) >>> 32) != (key >>> 32)) clearImages();
			images.put(key, itemImage);
			imageVersions.put(key, version);
		}
		return itemImage != null;
	}

	// Native emits an item's options and commands first. Item copies both lists.
	private void item(long id, String name, String label, String text, int appearance,
			int constraints, int maxSize, int choiceType, int value, int maxValue,
			boolean interactive, long dateMillis, int dateMode, int width, int height) {
		LcdUiState.ItemType type;
		switch (name) {
			case "ChoiceGroup": type = LcdUiState.ItemType.CHOICE; break;
			case "Gauge": type = LcdUiState.ItemType.GAUGE; break;
			case "DateField": type = LcdUiState.ItemType.DATE; break;
			case "Spacer": type = LcdUiState.ItemType.SPACER; break;
			case "ImageItem": type = LcdUiState.ItemType.IMAGE; break;
			case "TextField": type = LcdUiState.ItemType.TEXT_FIELD; break;
			default: type = LcdUiState.ItemType.STRING;
		}
		items.add(new LcdUiState.Item(id, type, "javax.microedition.lcdui." + name,
				label, text, itemImage, options, commands, appearance, constraints, maxSize,
				choiceType, value, maxValue, interactive, dateMillis, dateMode, width, height));
		itemImage = null;
		options.clear();
		commands.clear();
		dismissCommand = 0;
	}

	private void option(String label, boolean selected) {
		options.add(new LcdUiState.Option(label, itemImage, selected));
		itemImage = null;
	}

	private void command(long id, String label, String full, int type, int priority, boolean primary) {
		// Only item commands have an owner in the upper 32 bits.
		boolean dismiss = primary && (id >>> 32) == 0;
		if (dismiss) label = Alert.DISMISS_COMMAND.getAndroidLabel();
		else if (label == null || label.isEmpty()) label = new Command("", type, priority).getAndroidLabel();
		commands.add(new LcdUiState.Command(id, label, full, type, priority, primary && !dismiss));
		if (dismissCommand == 0 && (dismiss || type == Command.BACK || type == Command.CANCEL)) {
			dismissCommand = id;
		}
	}

	private static native long current(long handle);
	private native void read(long handle);
	private static native void dispatch(long handle, long screenId, long target, int index,
			boolean selected, String text, int edit, long value);
}
