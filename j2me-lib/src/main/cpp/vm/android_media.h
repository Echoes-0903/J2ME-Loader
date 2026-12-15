// Included in nj_lib_media.c. The Player is rooted by the pump while playing.
// Its address is only a key in this VM's Java map, never part of the snapshot.
#include "runtime.h"

static const char *sniff_media(const nj_u1 *bytes, nj_u4 len);
static const char *mime_for_container(const char *what);

static JNIEnv *audio_env(Runtime *runtime) {
    JNIEnv *env = NULL;
    (*runtime->host)->GetEnv(runtime->host, (void **)&env, JNI_VERSION_1_6);
    return env;
}

static jmethodID audio_method(JNIEnv *env, Runtime *runtime, const char *name, const char *sig) {
    jclass cls = (*env)->GetObjectClass(env, runtime->audio);
    jmethodID method = (*env)->GetMethodID(env, cls, name, sig);
    (*env)->DeleteLocalRef(env, cls);
    return method;
}

static int audio_level(nj_vm *vm, nj_ref p) {
    return r_z(vm, p, F_P_MUTED) ? 0 : r_i(vm, p, F_P_VOLUME);
}

static int audio_start(void *ud, void *handle, int loop) {
    Runtime *runtime = ud;
    nj_vm *vm = runtime->vm;
    nj_ref p = handle;
    nj_ref data = r_r(vm, p, F_P_DATA, "[B");
    nj_u4 size = barray_len(data);
    if (!size) return -1;
    JNIEnv *env = audio_env(runtime);
    jbyteArray bytes = (*env)->NewByteArray(env, size);
    if (!bytes) {
        (*env)->ExceptionClear(env);
        return -1;
    }
    (*env)->SetByteArrayRegion(env, bytes, 0, size, (const jbyte *)barray_bytes(data));
    jstring type = (*env)->NewStringUTF(env, mime_for_container(sniff_media(barray_bytes(data), size)));
    jmethodID start = audio_method(env, runtime, "start", "(J[BLjava/lang/String;JZI)J");
    nj_s8 position = r_j(vm, p, F_P_TIME);
    nj_s8 end = r_j(vm, p, F_P_DURATION);
    if (end > 0 && position >= end) position = 0;
    jlong duration = (*env)->CallLongMethod(env, runtime->audio, start, (jlong)p, bytes, type,
                                            (jlong)position, loop, audio_level(vm, p));
    (*env)->DeleteLocalRef(env, type);
    (*env)->DeleteLocalRef(env, bytes);
    if (duration < 0) return -1;
    if (duration > 0) w_j(vm, p, F_P_DURATION, duration);
    w_z(vm, p, F_P_OPEN, 1);
    return 0;
}

static nj_u4 audio_time(void *ud, void *handle) {
    Runtime *runtime = ud;
    nj_vm *vm = runtime->vm;
    if (r_z(vm, handle, F_P_OPEN)) {
        JNIEnv *env = audio_env(runtime);
        jmethodID time = audio_method(env, runtime, "time", "(J)J");
        w_j(vm, handle, F_P_TIME, (*env)->CallLongMethod(env, runtime->audio, time, (jlong)handle));
    }
    return (nj_u4)(r_j(vm, handle, F_P_TIME) / 1000);
}

static void audio_stop(void *ud, void *handle) {
    Runtime *runtime = ud;
    if (!r_z(runtime->vm, handle, F_P_OPEN)) return;
    JNIEnv *env = audio_env(runtime);
    jmethodID stop = audio_method(env, runtime, "stop", "(J)J");
    w_j(runtime->vm, handle, F_P_TIME, (*env)->CallLongMethod(env, runtime->audio, stop, (jlong)handle));
    w_z(runtime->vm, handle, F_P_OPEN, 0);
}

static void audio_seek(void *ud, void *handle, nj_u4 ms) {
    Runtime *runtime = ud;
    if (!r_z(runtime->vm, handle, F_P_OPEN)) return;
    JNIEnv *env = audio_env(runtime);
    jmethodID seek = audio_method(env, runtime, "seek", "(JJ)V");
    (*env)->CallVoidMethod(env, runtime->audio, seek, (jlong)handle, (jlong)ms * 1000);
}

static void audio_volume(void *ud, void *handle, int level) {
    Runtime *runtime = ud;
    if (!r_z(runtime->vm, handle, F_P_OPEN)) return;
    JNIEnv *env = audio_env(runtime);
    jmethodID volume = audio_method(env, runtime, "volume", "(JI)V");
    (*env)->CallVoidMethod(env, runtime->audio, volume, (jlong)handle, audio_level(runtime->vm, handle));
}

static int audio_finished(void *ud, void *handle) {
    Runtime *runtime = ud;
    nj_vm *vm = runtime->vm;
    // Recreate only once the new VM has replaced the old one and resumed.
    if (!r_z(vm, handle, F_P_OPEN))
        return audio_start(ud, handle, r_i(vm, handle, F_P_LOOP) == -1);
    JNIEnv *env = audio_env(runtime);
    // During initial host pause Android defers prepare() until resume.
    nj_s8 duration = r_j(vm, handle, F_P_DURATION);
    jmethodID poll = audio_method(env, runtime, "poll", "(JZ)J");
    jlong result = (*env)->CallLongMethod(env, runtime->audio, poll, (jlong)handle, duration <= 0);
    if (result >= 0) {
        if (result > 0) w_j(vm, handle, F_P_DURATION, result);
        return 0;
    }
    w_z(vm, handle, F_P_OPEN, 0);
    if (result == -2) return -1; // Async start failed. Stop without restarting a finite loop.
    w_j(vm, handle, F_P_TIME, duration > 0 ? duration : 0);
    return 1;
}

int android_media_sync(nj_vm *vm) {
    nj_ref players = vm->media_players;
    if (!players) return 1;
    for (int i = vec_size(vm, players) - 1; i >= 0; --i) {
        nj_ref p = vec_at(vm, players, i);
        if (!p || !r_z(vm, p, F_P_PLAT)) return 0;
        audio_time(vm->port->ud, p);
    }
    return 1;
}

void android_media_init(Runtime *runtime) {
    runtime->port.midi_start = audio_start;
    runtime->port.midi_stop = audio_stop;
    runtime->port.midi_seek = audio_seek;
    runtime->port.midi_time = audio_time;
    runtime->port.midi_volume = audio_volume;
    runtime->port.midi_finished = audio_finished;
}
