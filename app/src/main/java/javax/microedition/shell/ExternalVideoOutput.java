/*
 * Copyright 2026
 * Licensed under the Apache License, Version 2.0.
 */
package javax.microedition.shell;

import android.graphics.Bitmap;

import java.nio.ByteBuffer;

/**
 * Receives complete LCD frames when J2ME Loader is embedded in another renderer.
 *
 * <p>The bitmap is owned by J2ME Loader and is only guaranteed to remain unchanged for the
 * duration of {@link #onFrame(Bitmap)}. Implementations that retain a frame must copy it.</p>
 */
public interface ExternalVideoOutput {
	void onFrame(Bitmap bitmap);

	/** Optional tightly packed native XRGB8888 frame. Consume synchronously, without
	 * modifying or retaining the buffer. Return false to request the Bitmap instead. */
	default boolean onXrgbFrame(ByteBuffer pixels, int width, int height) {
		return false;
	}

	/** Borrowed GL_TEXTURE_2D in the calling thread's current EGL context.
	 * Row zero is the top. Consume synchronously or return false for XRGB. */
	default boolean onGlFrame(int texture, int width, int height) {
		return false;
	}

	/** The same non-null storage token identifies one texture allocation, even if its name is reused. */
	default boolean onGlFrame(int texture, int width, int height, Object storage) {
		return onGlFrame(texture, width, height);
	}

	default void onVideoSizeChanged(int width, int height) {
	}
}
