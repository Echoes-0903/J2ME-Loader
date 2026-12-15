# J2ME embedding library

This module packages the emulator runtime as an Android AAR. The host owns the
`Activity` and `SurfaceView`, receives software video frames through the external
output API, and forwards input and lifecycle events through `NativeLibrary`.
The embedding API does not accept or attach a host `ViewGroup` or `OverlayView`.

Create the facade with only the host activity and callbacks, set an
`ExternalVideoOutput`, then start the game with host-provided paths:

```java
NativeLibrary runtime = new NativeLibrary(activity, callbacks);
runtime.setExternalOutput(videoOutput);
runtime.setAudioEnabled(true);
runtime.setFrameCallbackEnable(true);
runtime.startGame(midletJarPath, conversionDirectoryPath);
```

Canvas content is emitted exclusively through `ExternalVideoOutput`. Non-Canvas
LCDUI screens such as `Form`, `List`, `TextBox`, and `Alert` are delivered as
immutable semantic `LcdUiState` snapshots through
`Callbacks.onLcdUiStateChanged`. The host renders them with Compose, Views, or
another UI toolkit and returns interactions through
`NativeLibrary.dispatchUiAction(LcdUiAction)`. The embedding API never creates or
returns an Android `View` or `Dialog`.

`setFrameCallbackEnable(true)` opts into
`Callbacks.onFrameCallback(long sequence)`. The callback runs synchronously after
one visible Canvas bitmap is complete and before that bitmap is forwarded to the
external video output, so hosts can publish input for the next emulated frame.
The sequence is one-based per session and remains monotonic across disable/enable.
Paused, stopped, failed, closed, and hidden sessions do not emit callbacks. The
callback runs while the Canvas buffer is locked: keep it bounded, do not perform UI
or lifecycle work, and never wait for the Android main thread.

```java
callbacks.onLcdUiStateChanged(state);
runtime.dispatchUiAction(LcdUiAction.command(state.getScreenId(), commandId));
runtime.dispatchUiAction(LcdUiAction.setText(state.getScreenId(), itemId, text));
```

## Host-owned overlay font (since 1.8.2-external-output.9-lan.8)

The embedding AAR no longer includes `Roboto-Regular.ttf`. Load the font once in
the host's application startup and inject the cached `Typeface` before creating
any J2ME Canvas:

```java
J2meRuntime.setOverlayTypeface(cachedRobotoRegular);
```

`CanvasWrapper` retains this same object for keyboard, soft-key and FPS text;
it does not load fonts or retain an Activity. Without injection Android's default
typeface is used. The standalone J2ME application keeps its own font asset and
injects it during startup.

## Native 16 KiB dependencies (since 1.8.2-external-output.9-lan.6)

MidiDriver v1.21 Java/JNI/Sonivox sources are vendored in the shared `app` source
tree and built by the existing native build. The pinned commit and source hashes
are recorded in `app/src/main/cpp/mididriver/README.ponyemu.md`. Sonivox remains
statically linked into `libmidi.so`, with the original OpenSL ES backend and JNI
API. No external MidiDriver AAR or Oboe dependency is used.

All CameraX modules use 1.4.2. Its arm64 image-processing and surface utility
libraries support 16 KiB ELF alignment. CI checks our built AAR and every AAR in
the resolved release runtime classpath using `collectReleaseRuntimeAars` and
`j2me-lib/tools/verify_native_alignment.py`; inspecting our own AAR alone does
not cover transitive native libraries.

## ADPCM audio (since 1.8.2-external-output.9-lan.5)

WAV IMA/DVI ADPCM (4-bit, tags `0x0011`/`0x0069`), WAV Yamaha ADPCM, and
SMAF/MMF Yamaha ADPCM audio tracks are converted to 16 kHz PCM-U8 WAV in Java.
Mono/stereo decoding is streamed with bounded buffers; resampling includes a
low-pass filter. Ordinary audio and MIDI-like MMF tracks retain their existing
playback paths. Failed conversions retain the original input and remove partial
output. `MMFConverter` remains responsible for the separate KDDI MIDI-event path.

Mobile-FFmpeg and its native libraries are no longer runtime dependencies.
Offline FFmpeg-generated fixtures test decoded PCM, sample counts, stereo layout,
and resampling; FFmpeg is not required to build or run the tests.

## Canvas touch input (since 1.8.2-external-output.9)

`NativeLibrary.setTouchInputEnabled(boolean)` updates a loaded session while
running or paused. It returns whether the request was accepted; the lifecycle
worker applies it on the MIDP event queue without blocking the caller, including
in ImmediateMode. Startup `J2meConfig.TouchInput` also gates external pointers.

A change invalidates queued pointer input, releases held pointers, and updates
`Canvas.hasPointerEvents()` / `hasPointerMotionEvents()`. Re-enabling requires a
fresh pointer down. Keys and semantic LCDUI actions are unaffected. Games that
cache capabilities at startup may still need a game restart to detect enabling.
`setConfig` / `overrideConfig` remain startup configuration APIs.

## Host pause and resume (since 1.8.2-external-output.7)

`NativeLibrary.pause()` / `resume()` remain asynchronous and safe to call from an
Activity lifecycle callback. `Callbacks.onStateChanged(PAUSED/RUNNING)` now reports
completion of the MIDlet lifecycle and external Canvas visibility callbacks, not
just submission to a Handler. Callbacks run on the Android main thread. Never block
that thread waiting for them. A rejected `startApp()` reports `PAUSED`; failed or
timed-out callbacks report an error. Superseded requests cannot reopen output.

Pause releases tracked keys/pointers, sends `hideNotify`, invokes `pauseApp`, and
holds external frame delivery. Resume invokes `startApp`, sends `showNotify` to
the current Canvas, and reopens output. A Canvas selected while paused stays
hidden. The host keeps its Surface and the last displayed frame. Hosts should
only block new gameplay input after releasing previously held inputs. Game-owned
LCDUI is still part of the game, not a reason to pause it by itself.

Host audio pause is separate from the player's requested state and user mute:
normal media playback is paused at the backend; new starts are deferred; players
stopped/closed by the game are not restarted. Raw MIDI/Tone synthesizer output is
muted while paused: that backend has no playback-cursor pause API, and an already
submitted tone is not replayed on resume.

This is cooperative MIDP pause, **not a VM freeze**. Arbitrary game Threads,
Timers and wall-clock time still advance unless the game suspends them. A game
may show its own pause menu on `hideNotify` and require its own Continue command.

## Host vibration output (since 1.8.2-external-output.7)

`J2meSession.Callbacks.onVibrationRequested(int durationMillis)` forwards game
vibration requests on the Android main thread. A positive duration (milliseconds)
replaces the current effect; `0` cancels it. The default callback is intentionally
empty: embedded sessions never fall back to the Android vibrator, even when the
host ignores a request. The game-facing return value indicates host ownership,
not the presence of a phone/controller motor. The standalone vibration preference
does not suppress this output; the host owns device selection and haptic settings.

Only a visible, running session forwards positive requests. Pause, failure and
shutdown send cancellation; obsolete queued requests are discarded and effects
are not replayed on resume. Cancellation can repeat and must be idempotent. A final
cancellation precedes `onSessionFinished`, with no vibration callbacks afterwards.

The existing MIDP/Nokia/Siemens/Samsung/Vodafone paths share this bridge. Existing
vendor duration conversion is unchanged; strength/frequency is not exposed. This
does not implement previously stubbed vendor APIs or virtual-keyboard feedback.

## Consume a release

Public GitHub Releases can be consumed directly, without Maven Local or GitHub
Packages credentials. Add this to `dependencyResolutionManagement.repositories`:

```groovy
exclusiveContent {
    forRepository {
        ivy {
            name = 'j2meGitHubReleases'
            url = uri('https://github.com/Echoes-0903/J2ME-Loader/releases/download')
            patternLayout {
                artifact 'j2me-lib-v[revision]/[artifact]-[revision](-[classifier]).[ext]'
            }
            metadataSources {
                gradleMetadata()
            }
        }
    }
    filter {
        includeModule 'ru.playsoftware.j2meloader', 'j2me-loader'
    }
}
```

Then add the fixed release dependency:

```groovy
implementation 'ru.playsoftware.j2meloader:j2me-loader:1.8.2-external-output.8'
```

This requires the published `.module` metadata, preserving transitive dependencies
and variants; do not append `@aar` or use an artifact-only/flat-directory fallback.
Release `1.8.2-external-output.7` was built locally from its tagged source and
uploaded after validation, not built by GitHub Actions.
The frame-callback API starts with `1.8.2-external-output.8`. During pre-release
validation, hosts can resolve the locally published Maven artifact first.

Tags named `j2me-lib-v<version>` publish canonical `j2me-loader-<version>` AAR,
module metadata, POM, sources JAR and SHA-256 files to GitHub Releases before
attempting a GitHub Packages mirror. Published versions must not be overwritten.
Workflow dispatch with an explicit version remains available for Maven publishing.

## Build locally

```text
gradlew.bat -Pj2meEmbeddingBuild -Pj2meNdkVersion=27.1.12297006 :j2me-lib:assembleRelease
```

For a manual release, also pass `-Pj2meVersion=<new-version>` and run
`:j2me-lib:testDebugUnitTest :j2me-lib:publishReleasePublicationToIntegrationRepository`.
Upload the four artifacts and their `.sha256` files from
`j2me-lib/build/repo/ru/playsoftware/j2meloader/j2me-loader/<new-version>/` to the
matching verified release tag. Preserve the actual filenames (not just asset
labels), record source provenance, and disclose when a build was produced locally.
