package javax.microedition.lcdui;

import android.graphics.Bitmap;
import android.graphics.Rect;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLUtils;

import java.nio.ByteBuffer;

import javax.microedition.shell.ExternalVideoOutput;

import static android.opengl.EGL14.*;
import static android.opengl.GLES30.*;

/** One embedded Canvas. The renderer owns its pbuffer, this context owns the completed LCD. */
public final class ArtFrame {
	private EGLDisplay display;
	private EGLContext context = EGL_NO_CONTEXT;
	private EGLSurface scratch = EGL_NO_SURFACE;
	private final int[] names = new int[3];
	private static final int LCD = 0, HUD = 1, FBO = 2;
	private int width, height, generation;
	private Object storage;
	private Bitmap layer;
	private boolean resident, disabled;
	private int captures, reads, uploads, delivered;

	void attach(Graphics g) {
		Bitmap bitmap = g.getBitmapFor3D();
		if (bitmap != layer) {
			read();
			layer = bitmap;
		}
		g.frame = disabled ? null : this;
	}

	boolean owns(Bitmap bitmap) {
		return !disabled && layer == bitmap;
	}

	public boolean layerEmpty() {
		return layer.getGenerationId() == generation;
	}

	public void discard() {
		resident = false;
	}

	public boolean resident() {
		return resident;
	}

	private static int shader(int type, String source) {
		int id = glCreateShader(type);
		glShaderSource(id, source);
		glCompileShader(id);
		return id;
	}

	private boolean init(EGLSurface surface) {
		display = eglGetCurrentDisplay();
		int[] value = new int[1];
		if (!eglQuerySurface(display, surface, EGL_CONFIG_ID, value, 0)) return false;
		EGLConfig[] config = new EGLConfig[1];
		int[] match = {EGL_CONFIG_ID, value[0], EGL_NONE};
		if (!eglChooseConfig(display, match, 0, config, 0, 1, value, 0) || value[0] == 0) return false;
		context = eglCreateContext(display, config[0], EGL_NO_CONTEXT,
				new int[]{EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, 0);
		if (context == EGL_NO_CONTEXT) return false;
		scratch = eglCreatePbufferSurface(display, config[0],
				new int[]{EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE}, 0);
		if (scratch == EGL_NO_SURFACE || !eglMakeCurrent(display, scratch, scratch, context)) return false;
		int vs = shader(GL_VERTEX_SHADER, "#version 300 es\n"
				+ "void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);"
				+ " gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }");
		int fs = shader(GL_FRAGMENT_SHADER, "#version 300 es\n"
				+ "precision highp float; uniform sampler2D hud; out vec4 color;"
				+ "void main() { color = texelFetch(hud, ivec2(gl_FragCoord.xy), 0); }");
		int program = glCreateProgram();
		glAttachShader(program, vs);
		glAttachShader(program, fs);
		glLinkProgram(program);
		glDeleteShader(vs);
		glDeleteShader(fs);
		glGetProgramiv(program, GL_LINK_STATUS, value, 0);
		if (value[0] == 0) return false;
		glUseProgram(program);
		glGenFramebuffers(1, names, FBO);
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
		return true;
	}

	private boolean allocate() {
		width = layer.getWidth();
		height = layer.getHeight();
		glDeleteTextures(2, names, 0);
		glGenTextures(2, names, 0);
		for (int i = 0; i < 2; ++i) {
			glBindTexture(GL_TEXTURE_2D, names[i]);
			glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		}
		glBindFramebuffer(GL_FRAMEBUFFER, names[FBO]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, names[LCD], 0);
		glViewport(0, 0, width, height);
		storage = new Object();
		return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
	}

	private void clearLayer() {
		layer.setHasAlpha(true);
		layer.eraseColor(0);
		generation = layer.getGenerationId();
	}

	// Android Canvas draws premultiplied HUD pixels over the retained 3D scene.
	private void compose() {
		if (layerEmpty()) return;
		glBindFramebuffer(GL_FRAMEBUFFER, names[FBO]);
		glBindTexture(GL_TEXTURE_2D, names[HUD]);
		GLUtils.texSubImage2D(GL_TEXTURE_2D, 0, 0, 0, layer);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		uploads++;
		clearLayer();
	}

	// M3G's pbuffer is bottom-up. Mascot already puts LCD row zero at GL row zero.
	public boolean restore(boolean bottomUp) {
		return resident && transfer(true, bottomUp, null);
	}

	public boolean capture(boolean bottomUp, Rect clip) {
		if (!resident && clip != null && (clip.left != 0 || clip.top != 0
				|| clip.right != layer.getWidth() || clip.bottom != layer.getHeight())) return false;
		return transfer(false, bottomUp, clip);
	}

	// The renderer has made its pbuffer current. Borrow it only for the blit,
	// leaving the GLES 1.x / 2.x renderer's bindings and shaders untouched.
	private boolean transfer(boolean restore, boolean flip, Rect clip) {
		EGLContext owner = eglGetCurrentContext();
		EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
		if (owner == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE) return false;
		try {
			if (context == EGL_NO_CONTEXT && !init(surface)) {
				disabled = true;
				return false;
			}
			if (!eglMakeCurrent(display, surface, surface, context)) return false;
			if ((width != layer.getWidth() || height != layer.getHeight()) && !allocate()) {
				disabled = true;
				return false;
			}
			if (restore) compose();
			int x = clip == null ? 0 : clip.left, y = clip == null ? 0 : clip.top;
			int r = clip == null ? width : clip.right, b = clip == null ? height : clip.bottom;
			glBindFramebuffer(GL_READ_FRAMEBUFFER, restore ? names[FBO] : 0);
			glBindFramebuffer(GL_DRAW_FRAMEBUFFER, restore ? 0 : names[FBO]);
			glBlitFramebuffer(x, y, r, b, x, flip ? b : y, r, flip ? y : b, GL_COLOR_BUFFER_BIT, GL_NEAREST);
			glBindFramebuffer(GL_FRAMEBUFFER, names[FBO]);
			if (glGetError() != GL_NO_ERROR) return false;
			if (!restore) {
				captures++;
				resident = true;
				clearLayer();
			}
			return true;
		} finally {
			eglMakeCurrent(display, surface, surface, owner);
		}
	}

	public boolean present(ExternalVideoOutput output, Bitmap bitmap) {
		if (!resident || layer != bitmap || !bindScratch()) return false;
		try {
			compose();
			if (output.onGlFrame(names[LCD], width, height, storage)) {
				delivered++;
				return true;
			}
		} catch (NoSuchMethodError legacy) {
			// API 2 hosts predating texture delivery use the Bitmap below.
		} finally {
			eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		}
		read();
		disabled = true;
		return false;
	}

	private boolean bindScratch() {
		if (eglMakeCurrent(display, scratch, scratch, context)) return true;
		// A lost EGL context cannot supply the old LCD. Continue rendering on CPU.
		disabled = true;
		resident = false;
		return false;
	}

	void read() {
		if (!resident) return;
		EGLContext owner = eglGetCurrentContext();
		EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
		if (!bindScratch()) return;
		try {
			compose();
			ByteBuffer pixels = ByteBuffer.allocateDirect(width * height * 4);
			glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
			layer.copyPixelsFromBuffer(pixels);
			layer.setHasAlpha(false);
			reads++;
			resident = false;
		} finally {
			eglMakeCurrent(display, surface, surface, owner);
		}
	}

	public void close() {
		if (context != EGL_NO_CONTEXT) {
			if (scratch != EGL_NO_SURFACE) eglDestroySurface(display, scratch);
			eglDestroyContext(display, context);
		}
		layer = null;
		disabled = true;
		resident = false;
		if (captures != 0) android.util.Log.d("J2meVm", "ART GL captured=" + captures + " delivered=" + delivered
				+ " reads=" + reads + " overlays=" + uploads);
	}
}
