#include <jni.h>
#include <android/log.h>
#include <stdlib.h>
#include <time.h>
#include <nj2me/nj.h>
#include <nj2me/nj_app.h>
#include "nj_midp.h"

typedef struct {
    nj_port port;
    nj_vm *vm;
    nj_app *app;
    jobject jar;
} Runtime;

static nj_u4 millis(void *ud) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (nj_u4)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

static void log_message(void *ud, int level, const char *message) {
    __android_log_write(ANDROID_LOG_DEBUG, "J2meVm", message);
}

static void dispose(JNIEnv *env, Runtime *runtime) {
    if (!runtime) return;
    if (runtime->app) nj_app_close(runtime->vm, runtime->app);
    if (runtime->vm) nj_vm_destroy(runtime->vm);
    if (runtime->jar) (*env)->DeleteGlobalRef(env, runtime->jar);
    free(runtime);
}

// Input is pushed by the host Canvas, so the port has no input_poll callback.
static void set_touch(nj_vm *vm, jboolean enabled) {
    if (enabled) vm->midp_flags |= NJ_MIDP_HAS_POINTER;
    else vm->midp_flags &= ~NJ_MIDP_HAS_POINTER;
}

JNIEXPORT jlong JNICALL
Java_javax_microedition_shell_PrivateMidlet_open(JNIEnv *env, jclass cls, jobject jar,
                                                jstring name, jint width, jint height, jboolean touch) {
    Runtime *runtime = calloc(1, sizeof(*runtime));
    if (!runtime) return 0;
    runtime->port.width = width;
    runtime->port.height = height;
    runtime->port.millis = millis;
    runtime->port.log = log_message;
    // The ZIP reader retains the mapped bytes until nj_app_close.
    runtime->jar = (*env)->NewGlobalRef(env, jar);
    if (!runtime->jar) goto fail;
    nj_vm *vm = runtime->vm = nj_vm_create(&runtime->port, 0);
    if (!vm) goto fail;
    if (!nj_midp_screen(vm)) goto fail;
    set_touch(vm, touch);
    nj_vm_set_device(vm, nj_device_default());
    nj_vm_set_frame_cap(vm, 0);
    runtime->app = nj_app_open(vm, (*env)->GetDirectBufferAddress(env, jar),
                              (nj_u4)(*env)->GetDirectBufferCapacity(env, jar));
    if (!runtime->app) goto fail;
    const char *class_name = (*env)->GetStringUTFChars(env, name, NULL);
    if (!class_name) goto fail;
    nj_vm_set_halt_after_ms(vm, 2000);
    nj_ref midlet = nj_vm_new_midlet(vm, class_name, NULL);
    (*env)->ReleaseStringUTFChars(env, name, class_name);
    if (nj_vm_set_halt_after_ms(vm, 0) || !midlet) goto fail;
    if (nj_vm_start_app_async(vm, midlet) != NJ_OK) goto fail;
    return (jlong)runtime;

fail:
    dispose(env, runtime);
    return 0;
}

JNIEXPORT jboolean JNICALL
Java_javax_microedition_shell_PrivateMidlet_lifecycle(JNIEnv *env, jclass cls, jlong handle,
                                                     jboolean pause) {
    nj_vm *vm = ((Runtime *)handle)->vm;
    nj_vm_set_halt_after_ms(vm, 2000);
    nj_status status = nj_call(vm, vm->app, NJ_C_MIDLET, pause ? "pauseApp" : "startApp",
                               "()V", NULL, NULL);
    return !nj_vm_set_halt_after_ms(vm, 0) && status == NJ_OK;
}

JNIEXPORT void JNICALL
Java_javax_microedition_shell_PrivateMidlet_close(JNIEnv *env, jclass cls, jlong handle) {
    Runtime *runtime = (Runtime *)handle;
    nj_vm_set_halt_after_ms(runtime->vm, 1000);
    nj_midp_destroy_app(runtime->vm, 1);
    dispose(env, runtime);
}

JNIEXPORT jint JNICALL
Java_javax_microedition_shell_PrivateMidlet_frame(JNIEnv *env, jclass cls, jlong handle,
                                                 jintArray pixels, jboolean touch) {
    nj_vm *vm = ((Runtime *)handle)->vm;
    nj_vm_set_halt_after_ms(vm, 2000);
    set_touch(vm, touch);
    nj_status status = nj_midp_frame(vm);
    if (nj_vm_set_halt_after_ms(vm, 0) || status != NJ_OK) return -1;
    if (!nj_vm_running(vm)) return nj_vm_exit_code(vm) == 0 ? 0 : -1;
    nj_surface *screen = nj_midp_screen(vm);
    jsize count = (*env)->GetArrayLength(env, pixels);
    if (!screen || screen->format != NJ_PIXFMT_ARGB8888 ||
        screen->stride != screen->width * 4 || screen->width * screen->height != count) return -1;
    (*env)->SetIntArrayRegion(env, pixels, 0, count, (const jint *)screen->pixels);
    return 1;
}

// Canvas sends MIDP codes. NanoJ2ME's input layer accepts physical key IDs.
static int key_id(int code) {
    switch (code) {
        case NJ_MIDP_KEY_UP: return NJ_KEY_UP;
        case NJ_MIDP_KEY_DOWN: return NJ_KEY_DOWN;
        case NJ_MIDP_KEY_LEFT: return NJ_KEY_LEFT;
        case NJ_MIDP_KEY_RIGHT: return NJ_KEY_RIGHT;
        case NJ_MIDP_KEY_FIRE: return NJ_KEY_FIRE;
        case NJ_MIDP_KEY_SOFT1: return NJ_KEY_SOFT_LEFT;
        case NJ_MIDP_KEY_SOFT2: return NJ_KEY_SOFT_RIGHT;
        case NJ_MIDP_KEY_SOFT3: return NJ_KEY_CLEAR;
        case '*': return NJ_KEY_STAR;
        case '#': return NJ_KEY_POUND;
        default: return code >= '0' && code <= '9' ? NJ_KEY_0 + code - '0' : code;
    }
}

JNIEXPORT void JNICALL
Java_javax_microedition_shell_PrivateMidlet_input(JNIEnv *env, jclass cls, jlong handle,
                                                 jint phase, jint key, jint x, jint y) {
    nj_vm *vm = ((Runtime *)handle)->vm;
    nj_vm_set_halt_after_ms(vm, 2000);
    if (!key) nj_midp_pointer(vm, x, y, phase);
    else if (phase == 2) nj_midp_key_repeat(vm, key_id(key));
    else nj_midp_key(vm, key_id(key), phase);
    nj_vm_set_halt_after_ms(vm, 0);
}
