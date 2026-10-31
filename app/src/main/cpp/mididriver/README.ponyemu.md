# MidiDriver source integration

Source: https://github.com/billthefarmer/mididriver, tag `v1.21`.
Pinned commit: `ce52b068ae3525edf6a8a946c396f9ce08d1dd69`.
Downloaded archive SHA-256:
`df8ae64cfb48cdab6165664bc309281c9f49c54e83bf4afbfd29373d0373868b`.

This directory contains `library/src/main/jni` from that commit. Its four Java
API files are under `app/src/main/java/org/billthefarmer/mididriver`. Existing
copyright and license headers are retained. `upstream-files.sha256` records the
original bytes and destination paths of all 101 imported source/license files.
`Apache-2.0.txt` is the upstream license text.
The hashes describe archive bytes, before local edits or Git line-ending conversion.

The shared J2ME `Android.mk` includes this build for both app and embedding AAR.
Sonivox is statically linked into `libmidi.so`; audio still uses OpenSL ES.
The external MidiDriver AAR is removed. No Oboe library is introduced.

Local build adaptation: the `midi` target in `Android.mk` explicitly sets both
16 KiB ELF linker page-size options. Other upstream source files are unchanged.
The embedding build also enables `APP_SUPPORT_FLEXIBLE_PAGE_SIZES` and currently
uses NDK `30.0.16248370`. Preserve the existing JNI names and Java API when
updating this vendored source.
