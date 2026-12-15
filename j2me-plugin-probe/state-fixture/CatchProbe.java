import java.util.Timer;
import java.util.TimerTask;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.midlet.MIDlet;

/** Two-lane catch game. Press 5 to switch lanes. The trail exists only in the mutable image. */
public final class CatchProbe extends MIDlet {
    private static int moves;
    private final Board board = new Board();
    private final Timer timer = new Timer();

    public CatchProbe() {
        timer.schedule(new TimerTask() {
            public void run() { board.tick(); }
        }, 200, 200);
    }

    public void startApp() {
        Display.getDisplay(this).setCurrent(board);
    }

    public void pauseApp() {}
    public void destroyApp(boolean unconditional) { timer.cancel(); }

    private static final class Board extends Canvas {
        private final Image trail = Image.createImage(200, 8);
        private int lane, ticks, score;

        Board() {
            setFullScreenMode(true);
        }

        synchronized void tick() {
            if (++ticks % 20 == 0 && lane == ((ticks / 20 - 1) & 1)) score++;
            repaint();
        }

        protected synchronized void keyPressed(int key) {
            if (key != KEY_NUM5) return;
            lane ^= 1;
            Graphics pen = trail.getGraphics();
            pen.setColor(lane == 0 ? 0x39C9B3 : 0xFFB94D);
            pen.fillRect((moves++ % 20) * 10, 0, 10, 8);
            repaint();
        }

        protected synchronized void paint(Graphics g) {
            g.setColor(0x102438);
            g.fillRect(0, 0, getWidth(), getHeight());
            g.setColor(0xFFFFFF);
            g.drawString("Catch " + score + "   Moves " + moves + "   Tick " + ticks, 8, 8, 0);
            g.drawImage(trail, 20, 40, Graphics.TOP | Graphics.LEFT);
            g.setColor(0xFFB94D);
            g.fillRect(54 + 120 * ((ticks / 20) & 1), 58 + 10 * (ticks % 20), 12, 12);
            g.setColor(0x39C9B3);
            g.fillRect(28 + 120 * lane, 260, 64, 10);
            g.drawString("5  Switch lanes", 20, 280, 0);
        }
    }
}
