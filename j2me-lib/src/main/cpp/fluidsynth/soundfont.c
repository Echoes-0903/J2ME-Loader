#include <fluidsynth.h>
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct {
    fluid_settings_t *settings;
    fluid_synth_t *synth;
    fluid_player_t *player;
} SoundFont;

static void close_sound_font(SoundFont *font) {
    if (font->player) delete_fluid_player(font->player);
    if (font->synth) delete_fluid_synth(font->synth);
    if (font->settings) delete_fluid_settings(font->settings);
    free(font);
}

JNIEXPORT jlong JNICALL Java_javax_microedition_media_SoundFontSynth_open(
        JNIEnv *env, jclass type, jstring bank_path, jint sample_rate) {
    SoundFont *font = calloc(1, sizeof(*font));
    if (!font) return 0;
    font->settings = new_fluid_settings();
    if (font->settings) {
        fluid_settings_setnum(font->settings, "synth.sample-rate", sample_rate);
        fluid_settings_setstr(font->settings, "player.timing-source", "sample");
        font->synth = new_fluid_synth(font->settings);
    }
    if (font->synth) {
        const char *bank = (*env)->GetStringUTFChars(env, bank_path, NULL);
        if (bank) {
            int loaded = fluid_synth_sfload(font->synth, bank, 1);
            (*env)->ReleaseStringUTFChars(env, bank_path, bank);
            if (loaded != FLUID_FAILED) return (jlong)(intptr_t)font;
        }
    }
    close_sound_font(font);
    return 0;
}

JNIEXPORT jboolean JNICALL Java_javax_microedition_media_SoundFontSynth_loadMidi(
        JNIEnv *env, jclass type, jlong handle, jbyteArray midi_data, jint tick) {
    SoundFont *font = (SoundFont *)(intptr_t)handle;
    if (font->player) delete_fluid_player(font->player);
    font->player = new_fluid_player(font->synth);
    if (!font->player) return JNI_FALSE;
    fluid_synth_system_reset(font->synth);
    jbyte *midi = (*env)->GetByteArrayElements(env, midi_data, NULL);
    if (!midi) return JNI_FALSE;
    int loaded = fluid_player_add_mem(font->player, midi, (*env)->GetArrayLength(env, midi_data));
    (*env)->ReleaseByteArrayElements(env, midi_data, midi, JNI_ABORT);
    return loaded == FLUID_OK
            && (tick == 0 || fluid_player_seek(font->player, tick) == FLUID_OK)
            && fluid_player_play(font->player) == FLUID_OK;
}

JNIEXPORT jboolean JNICALL Java_javax_microedition_media_SoundFontSynth_render(
        JNIEnv *env, jclass type, jlong handle, jfloatArray samples, jint frames) {
    SoundFont *font = (SoundFont *)(intptr_t)handle;
    jfloat *pcm = (*env)->GetFloatArrayElements(env, samples, NULL);
    if (!pcm) return JNI_FALSE;
    int result = fluid_synth_write_float(font->synth, frames, pcm, 0, 2, pcm, 1, 2);
    (*env)->ReleaseFloatArrayElements(env, samples, pcm, 0);
    return result == FLUID_OK;
}

JNIEXPORT void JNICALL Java_javax_microedition_media_SoundFontSynth_close(
        JNIEnv *env, jclass type, jlong handle) {
    close_sound_font((SoundFont *)(intptr_t)handle);
}
