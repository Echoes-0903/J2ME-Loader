import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Form;
import javax.microedition.lcdui.Graphics;
import javax.microedition.m3g.Transform;
import javax.microedition.midlet.MIDlet;
import javax.microedition.rms.RecordStore;
import javax.microedition.rms.RecordStoreException;

public final class PluginProbeMidlet extends MIDlet {
    private int count;
    private boolean ready;
    private final Canvas canvas = new Canvas() {
        protected void paint(Graphics graphics) {
            graphics.setColor(0x123b59);
            graphics.fillRect(0, 0, getWidth(), getHeight());
            graphics.setColor(0xffffff);
            graphics.drawString("PLUGIN CANVAS", 10, 20, Graphics.TOP | Graphics.LEFT);
            graphics.drawString("RMS count: " + count, 10, 50, Graphics.TOP | Graphics.LEFT);
            graphics.drawString("Press 5 for LCDUI", 10, 80, Graphics.TOP | Graphics.LEFT);
            System.out.println("J2ME_PLUGIN_PROBE CANVAS count=" + count);
        }

        protected void keyPressed(int keyCode) {
            if (keyCode == KEY_NUM5) showForm();
        }
    };

    public void startApp() {
        if (!ready) {
            float[] matrix = new float[16];
            new Transform().get(matrix);
            if (matrix[0] != 1.0f || matrix[15] != 1.0f) {
                throw new IllegalStateException("M3G transform is not identity");
            }
            System.out.println("J2ME_PLUGIN_PROBE JNI identity OK");
            try {
                RecordStore store = RecordStore.openRecordStore("plugin-probe", true);
                try {
                    count = store.getNumRecords() == 0 ? 0 : store.getRecord(1)[0] & 0xff;
                } finally {
                    store.closeRecordStore();
                }
            } catch (RecordStoreException error) {
                throw new IllegalStateException(error);
            }
            System.out.println("J2ME_PLUGIN_PROBE RMS read=" + count);
            ready = true;
        }
        canvas.setFullScreenMode(true);
        Display.getDisplay(this).setCurrent(canvas);
    }

    private void showForm() {
        Form form = new Form("Plugin LCDUI form");
        form.append("RMS count: " + count);
        Command save = new Command("Save and return", Command.OK, 1);
        form.addCommand(save);
        form.setCommandListener(new CommandListener() {
            public void commandAction(Command command, Displayable displayable) {
                if (command == save) saveAndReturn();
            }
        });
        Display.getDisplay(this).setCurrent(form);
    }

    private void saveAndReturn() {
        int next = (count + 1) & 0xff;
        try {
            RecordStore store = RecordStore.openRecordStore("plugin-probe", true);
            try {
                byte[] record = {(byte) next};
                if (store.getNumRecords() == 0) store.addRecord(record, 0, record.length);
                else store.setRecord(1, record, 0, record.length);
            } finally {
                store.closeRecordStore();
            }
        } catch (RecordStoreException error) {
            throw new IllegalStateException(error);
        }
        count = next;
        System.out.println("J2ME_PLUGIN_PROBE RMS write=" + count);
        Display.getDisplay(this).setCurrent(canvas);
    }

    public void pauseApp() {
    }

    public void destroyApp(boolean unconditional) {
    }
}
