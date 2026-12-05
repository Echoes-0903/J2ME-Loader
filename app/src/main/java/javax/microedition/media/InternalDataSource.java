/*
 * Copyright 2012 Kulikov Dmitriy
 * Copyright 2017-2018 Nikita Shakarun
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package javax.microedition.media;

import android.util.Log;
import android.webkit.MimeTypeMap;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

import javax.microedition.media.protocol.DataSource;
import javax.microedition.media.protocol.SourceStream;
import javax.microedition.util.ContextHolder;

import ru.playsoftware.j2meloader.util.IOUtils;

public class InternalDataSource extends DataSource {
	private static final String TAG = InternalDataSource.class.getName();

	private File mediaFile;
	private File midiWithSoundBank;
	private String type;

	public InternalDataSource(InputStream stream, String type) throws IllegalArgumentException, IOException {
		super(null);

		String extension = "." + MimeTypeMap.getSingleton().getExtensionFromMimeType(type);
		this.mediaFile = File.createTempFile("media", extension, ContextHolder.getCacheDir());
		this.type = type;

		try (InputStream input = stream; FileOutputStream output = new FileOutputStream(mediaFile)) {
			IOUtils.copy(input, output);
		} catch (IOException e) {
			mediaFile.delete();
			throw e;
		}

		try {
			File converted = AdpcmAudioConverter.convert(mediaFile);
			if (converted != mediaFile) {
				mediaFile.delete();
				mediaFile = converted;
				this.type = "audio/wav";
			}
		} catch (IOException e) {
			Log.w(TAG, "ADPCM conversion failed; retaining original media", e);
		}

		File bank = MediaRuntimeAudio.getDlsBank();
		if (bank != null && isMidi(this.type)) {
			midiWithSoundBank = wrapMidi(bank);
		}
	}

	static boolean isMidi(String type) {
		return "audio/midi".equalsIgnoreCase(type) || "audio/x-midi".equalsIgnoreCase(type);
	}

	private File wrapMidi(File bank) {
		File wrapped = null;
		try (DataInputStream midi = new DataInputStream(new BufferedInputStream(new FileInputStream(mediaFile)))) {
			midi.mark(4);
			if (midi.readInt() != 0x4d546864) { // MThd
				return null;
			}
			midi.reset();
			wrapped = File.createTempFile("media", ".mxmf", mediaFile.getParentFile());
			MidiSoundBank.write(wrapped, bank, midi, mediaFile.length());
			return wrapped;
		} catch (IOException e) {
			if (wrapped != null) wrapped.delete();
			Log.w(TAG, "Could not apply the DLS bank; retaining original MIDI", e);
			return null;
		}
	}

	File getMidiWithSoundBank() {
		return midiWithSoundBank;
	}

	@Override
	public String getLocator() {
		return mediaFile.getAbsolutePath();
	}

	@Override
	public String getContentType() {
		return type;
	}

	@Override
	public void connect() throws IOException {
	}

	@Override
	public void disconnect() {
		if (midiWithSoundBank != null) midiWithSoundBank.delete();
		if (mediaFile.delete()) {
			Log.d(TAG, "Temp file deleted: " + mediaFile.getAbsolutePath());
		}
	}

	@Override
	public void start() throws IOException {
	}

	@Override
	public void stop() throws IOException {
	}

	@Override
	public SourceStream[] getStreams() {
		return new SourceStream[0];
	}

	@Override
	public Control[] getControls() {
		return new Control[0];
	}

	@Override
	public Control getControl(String control) {
		return null;
	}

}
