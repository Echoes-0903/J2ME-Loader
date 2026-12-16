#include <jni.h>
#include <lz4.h>
#include <android/log.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include <nj2me/nj.h>
#include <nj2me/nj_app.h>
#include "nj_midp.h"
#include "runtime.h"
#include "android_m3g.h"

void android_jit_begin_frame(nj_vm *vm);
void android_bt_init(Runtime *rt);

// The port gives each block its own mapping. Linux rounds lengths to the device page size.
static void *code_alloc(void *ud, nj_size size) {
    Runtime *runtime = ud;
    if (runtime->jit_failed) return NULL;
    void *code = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code != MAP_FAILED) return code;
    runtime->jit_failed = 1;
    return NULL;
}

static int code_commit(void *ud, void *code, nj_size size) {
    __builtin___clear_cache((char *)code, (char *)code + size);
    if (mprotect(code, size, PROT_READ | PROT_EXEC) == 0) return 0;
    ((Runtime *)ud)->jit_failed = 1;
    return -1;
}

static void code_free(void *ud, void *code, nj_size size) {
    munmap(code, size);
}

static void log_stats(nj_vm *vm) {
    // Both Micro3D and M3G contribute to the rasterizer counter.
    if (vm->tris) {
        __android_log_print(ANDROID_LOG_DEBUG, "J2meVm", "3D triangles=%llu",
                            (unsigned long long)vm->tris);
    }
    if (vm->m3g_renders) {
        __android_log_print(ANDROID_LOG_DEBUG, "J2meVm", "M3G render calls=%llu",
                            (unsigned long long)vm->m3g_renders);
    }
    nj_jit_stats stats;
    if (nj_jit_get_stats(vm, &stats)) {
        __android_log_print(ANDROID_LOG_DEBUG, "J2meVm",
                "ARM64 JIT compiled=%llu executed=%llu bytecodes=%llu faults=%llu code=%zu evicted=%llu maps_evicted=%llu total_bytecodes=%llu collections=%u",
                (unsigned long long)stats.compiled_blocks, (unsigned long long)stats.executed_blocks,
                (unsigned long long)stats.bytecodes, (unsigned long long)stats.faults,
                (size_t)stats.code_bytes, (unsigned long long)stats.code_evictions,
                (unsigned long long)stats.method_map_evictions,
                (unsigned long long)vm->insns, (unsigned)vm->heap.gc_count);
    }
}

static nj_u4 monotonic_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (nj_u4)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

static void sleep_ms(void *ud, nj_u4 ms) {
    struct timespec delay = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&delay, NULL);
}

static nj_u4 millis(void *ud) {
    Runtime *runtime = ud;
    return runtime->frozen ? runtime->frozen_at : monotonic_ms() - runtime->offset;
}

// Do not charge host pause time to Thread.sleep, wait or Timer deadlines.
static void freeze(Runtime *runtime) {
    runtime->frozen_at = millis(runtime);
    runtime->frozen = 1;
}

static void thaw(Runtime *runtime) {
    if (runtime->frozen) runtime->offset = monotonic_ms() - runtime->frozen_at;
    runtime->frozen = 0;
}

static void log_message(void *ud, int level, const char *message) {
    __android_log_write(ANDROID_LOG_DEBUG, "J2meVm", message);
}

static void dispose(JNIEnv *env, Runtime *runtime) {
    if (!runtime) return;
    if (runtime->vm) {
        log_stats(runtime->vm);
        nj_jit_disable(runtime->vm); // join before releasing the app's class data
    }
    if (runtime->app) nj_app_close(runtime->vm, runtime->app);
    if (runtime->vm) nj_vm_destroy(runtime->vm);
    m3g_destroy(runtime);
    if (runtime->bluetooth) {
        jclass cls = (*env)->GetObjectClass(env, runtime->bluetooth);
        (*env)->CallVoidMethod(env, runtime->bluetooth, (*env)->GetMethodID(env, cls, "close", "()V"));
        (*env)->DeleteGlobalRef(env, runtime->bluetooth);
    }
    if (runtime->audio) {
        jclass cls = (*env)->GetObjectClass(env, runtime->audio);
        (*env)->CallVoidMethod(env, runtime->audio, (*env)->GetMethodID(env, cls, "close", "()V"));
        (*env)->DeleteGlobalRef(env, runtime->audio);
    }
    if (runtime->jar) (*env)->DeleteGlobalRef(env, runtime->jar);
    free((void *)runtime->port.fs_dir);
    free(runtime);
}

// Input is pushed by the host Canvas, so the port has no input_poll callback.
static void set_touch(nj_vm *vm, jboolean enabled) {
    if (enabled) vm->midp_flags |= NJ_MIDP_HAS_POINTER;
    else vm->midp_flags &= ~NJ_MIDP_HAS_POINTER;
}

static Runtime *create(JNIEnv *env, jobject jar, int width, int height, int touch, int jit,
                       const char *fs_dir) {
    Runtime *runtime = calloc(1, sizeof(*runtime));
    if (!runtime) return NULL;
    runtime->port.fs_dir = strdup(fs_dir);
    if (!runtime->port.fs_dir) goto fail;
    runtime->port.ud = runtime;
    runtime->port.width = width;
    runtime->port.height = height;
    runtime->port.millis = millis;
    runtime->port.sleep_ms = sleep_ms;
    runtime->port.log = log_message;
    if ((*env)->GetJavaVM(env, &runtime->host) != JNI_OK) goto fail;
    jclass audio = (*env)->FindClass(env, "javax/microedition/shell/VmAudio");
    if (!audio) goto fail;
    jobject output = (*env)->NewObject(env, audio, (*env)->GetMethodID(env, audio, "<init>", "()V"));
    if (!output) goto fail;
    runtime->audio = (*env)->NewGlobalRef(env, output);
    if (!runtime->audio) goto fail;
    android_media_init(runtime);
    // nj_vm_create installs the baseline JIT only when all three callbacks exist.
    if (jit) {
        runtime->port.code_alloc = code_alloc;
        runtime->port.code_commit = code_commit;
        runtime->port.code_free = code_free;
    }
    // The ZIP reader retains the mapped bytes until nj_app_close.
    runtime->jar = (*env)->NewGlobalRef(env, jar);
    if (!runtime->jar) goto fail;
    // Start at the default 16 MiB and grow on demand for decoded ARGB assets.
    nj_vm *vm = runtime->vm = nj_vm_create_with_heap_limit(&runtime->port, 0, 64u * 1024u * 1024u);
    if (!vm) goto fail;
    if (jit && !nj_jit_get_stats(vm, NULL))
        __android_log_write(ANDROID_LOG_WARN, "J2meVm", "JIT unavailable, using interpreter");
    if (!nj_midp_screen(vm)) goto fail;
    set_touch(vm, touch);
    nj_vm_set_device(vm, nj_device_default());
    nj_vm_set_frame_cap(vm, 0);
    runtime->app = nj_app_open(vm, (*env)->GetDirectBufferAddress(env, jar),
                              (nj_u4)(*env)->GetDirectBufferCapacity(env, jar));
    if (!runtime->app) goto fail;
    runtime->abs_float = nj_native_find(vm, "java/lang/Math", "abs", "(F)F");
    runtime->byte_read = nj_native_find(vm, "java/io/ByteArrayInputStream", "read", "()I");
    runtime->byte_write = nj_native_find(vm, "java/io/ByteArrayOutputStream", "write", "(I)V");
    runtime->vector_size = nj_native_find(vm, "java/util/Vector", "size", "()I");
    runtime->vector_at = nj_native_find(vm, "java/util/Vector", "elementAt", "(I)Ljava/lang/Object;");
    return runtime;
fail:
    dispose(env, runtime);
    return NULL;
}

// Older saves have no M3G static slots. Append them only after the original
// classes have been linked and verified. New saves already include the slots.
static int link_m3g(nj_vm *vm) {
    for (int i = 0; i < nj_lib_m3g_class_count; i++) {
        nj_class *c = nj_class_find(vm, nj_lib_m3g_classes[i].name);
        if (!c || nj_class_link(vm, c) != NJ_OK) return 0;
    }
    return nj_m3g_late_init(vm) == NJ_OK;
}

JNIEXPORT jlong JNICALL
Java_javax_microedition_shell_PrivateMidlet_open(JNIEnv *env, jclass cls, jobject jar,
                                                jstring name, jint width, jint height, jboolean touch,
                                                jboolean jit, jboolean gpu, jstring fs_dir, jobject bluetooth) {
    const char *path = (*env)->GetStringUTFChars(env, fs_dir, NULL);
    if (!path) return 0;
    Runtime *runtime = create(env, jar, width, height, touch, jit, path);
    (*env)->ReleaseStringUTFChars(env, fs_dir, path);
    if (!runtime) return 0;
    nj_vm *vm = runtime->vm;
    runtime->gpu_disabled = !gpu;
    if (bluetooth) {
        runtime->bluetooth = (*env)->NewGlobalRef(env, bluetooth);
        if (!runtime->bluetooth) goto fail;
        android_bt_init(runtime);
    }
    if (!link_m3g(vm)) goto fail;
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

static jboolean lifecycle(Runtime *runtime, jboolean pause) {
    nj_vm *vm = runtime->vm;
    // A host menu suspends the VM at its current frame. Calling pauseApp
    // here can discard the level before the host asks us to save it.
    if (pause) {
        freeze(runtime);
        return JNI_TRUE;
    }
    thaw(runtime);
    // Older snapshots may have already delivered pauseApp to the MIDlet.
    if (!runtime->guest_paused) return JNI_TRUE;
    nj_vm_set_halt_after_ms(vm, 2000);
    nj_status status = nj_call(vm, vm->app, NJ_C_MIDLET, "startApp", "()V", NULL, NULL);
    if (nj_vm_set_halt_after_ms(vm, 0) || status != NJ_OK) return JNI_FALSE;
    runtime->guest_paused = 0;
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_javax_microedition_shell_PrivateMidlet_lifecycle(JNIEnv *env, jclass cls, jlong handle,
                                                     jboolean pause) {
    return lifecycle((Runtime *)handle, pause);
}

JNIEXPORT void JNICALL
Java_javax_microedition_shell_PrivateMidlet_close(JNIEnv *env, jclass cls, jlong handle) {
    Runtime *runtime = (Runtime *)handle;
    thaw(runtime);
    nj_vm_set_halt_after_ms(runtime->vm, 1000);
    nj_midp_destroy_app(runtime->vm, 1);
    dispose(env, runtime);
}

// A silent screen alone does not mean the guest is idle. Poll at least every
// 100 ms for LCDUI fallback paint and media events that have no Java deadline.
static int idle_ms(nj_vm *vm) {
    if (vm->repaint_pending || vm->fresh_paint || nj_midp_serially_pending(vm)) return 0;
    nj_s8 now = nj_now_ms(vm);
    nj_s8 wake = now + 100;
    for (nj_u2 i = 0; i < vm->nthreads; ++i) {
        nj_thread *t = vm->threads[i];
        if (!t || t->state == NJ_THREAD_DEAD) continue;
        if (t->state == NJ_THREAD_RUNNING && t->nframes) return 0;
        if (t->state == NJ_THREAD_SLEEPING && t->wake_at_ms < wake) wake = t->wake_at_ms;
        if (t->state == NJ_THREAD_WAITING) {
            if (t->wait_ready) return 0;
            if (t->wait_deadline && t->wait_deadline < wake) wake = t->wait_deadline;
        }
    }
    return wake > now ? (int)(wake - now) : 0;
}

JNIEXPORT jint JNICALL
Java_javax_microedition_shell_PrivateMidlet_frame(JNIEnv *env, jclass cls, jlong handle,
                                                 jobject pixels, jboolean touch) {
    Runtime *runtime = (Runtime *)handle;
    nj_vm *vm = runtime->vm;
    // Some titles sleep for two seconds inside paint(). Leave room for drawing
    // and scheduling, but still return before the host lifecycle timeout (5 s).
    nj_vm_set_halt_after_ms(vm, 4000);
    set_touch(vm, touch);
    if (runtime->gpu) runtime->gpu->presented = 0;
    android_jit_begin_frame(vm);
    runtime->rendering = 1;
    nj_status status = nj_midp_frame(vm);
    m3g_end(runtime);
    runtime->rendering = 0;
    // A rejected block already fell back to interpretation. Tear down only after dispatch returns.
    if (runtime->jit_failed) {
        __android_log_write(ANDROID_LOG_WARN, "J2meVm", "JIT code mapping failed, using interpreter");
        nj_jit_disable(vm);
        runtime->jit_failed = 0;
    }
    if (nj_vm_set_halt_after_ms(vm, 0) || status != NJ_OK) return -1;
    if (!nj_vm_running(vm)) return nj_vm_exit_code(vm) == 0 ? 0 : -1;
    nj_surface *screen = nj_midp_screen(vm);
    jlong bytes = (*env)->GetDirectBufferCapacity(env, pixels);
    void *previous = (*env)->GetDirectBufferAddress(env, pixels);
    if (!previous || !screen || screen->format != NJ_PIXFMT_ARGB8888 ||
        screen->stride != screen->width * 4 || screen->stride * screen->height != bytes) return -1;
    M3gGpu *gpu = runtime->gpu;
    if (gpu && gpu->failed) return -1;
    if (gpu && gpu->texture) {
        gpu->delivered = 1;
        return (idle_ms(vm) << 2) | (gpu->presented ? 3 : 2);
    }
    int changed = (gpu && gpu->delivered) || memcmp(previous, screen->pixels, bytes) != 0;
    if (gpu) gpu->delivered = 0;
    if (changed) memcpy(previous, screen->pixels, bytes);
    // A changed frame can also leave every guest thread asleep.
    return (idle_ms(vm) << 2) | (changed ? 1 : 2);
}

JNIEXPORT jlong JNICALL
Java_javax_microedition_shell_PrivateMidlet_acquireFrame(JNIEnv *env, jclass cls, jlong handle) {
    M3gGpu *g = ((Runtime *)handle)->gpu;
    if (!g || !g->texture || !bind_gpu(g)) return 0;
    return (jlong)(((uint64_t)android_screen_serial(g->backend) << 32) | g->texture);
}

JNIEXPORT void JNICALL
Java_javax_microedition_shell_PrivateMidlet_releaseFrame(JNIEnv *env, jclass cls, jlong handle,
                                                        jobject pixels, jboolean consumed) {
    Runtime *rt = (Runtime *)handle;
    M3gGpu *g = rt->gpu;
    if (!g) return;
    if (!consumed) {
        g->cpu_only = 1;
        android_observe(rt->vm);
        read_screen(g);
        nj_surface *screen = &rt->vm->screen;
        memcpy((*env)->GetDirectBufferAddress(env, pixels), screen->pixels,
               (size_t)screen->height * screen->stride);
        g->delivered = 0;
    } else g->frames++;
    detach_gpu(g);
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
    if (!key) {
        // A tap can switch Displayables. Never release it on the new screen.
        if (phase == NJ_POINTER_DOWN || vm->ptr_owner_plus1)
            nj_midp_pointer_multi(vm, 0, x, y, phase);
    } else if (phase == 2) nj_midp_key_repeat(vm, key_id(key));
    else nj_midp_key(vm, key_id(key), phase);
    nj_vm_set_halt_after_ms(vm, 0);
}

// These runtime-owned Vectors survive after the last active registration is removed.
static int active(nj_vm *vm, nj_ref registry) {
    if (!registry) return 0;
    nj_field *count = NJ_F(vm, "java/util/Vector", "elementCount", "I");
    return !count || nj_field_read_int(vm, registry, count) != 0;
}

// No boundary-save relaxation: callbacks and native frames must have unwound.
static int snapshot_ready(nj_vm *vm) {
    return nj_vm_running(vm) && vm->app && !vm->in_frame && !vm->in_callback &&
           !vm->paint_active && nj_vm_can_save(vm) && !vm->pcm_owner &&
           !active(vm, vm->sensor_conns) && !active(vm, vm->bt_jobs);
}

// J2S v3: lifecycle flag, packed screen length and raw VM length (little-endian),
// followed by independent LZ4 blocks. The screen dimensions come from the session.
enum { STATE_HEADER = 1 + 2 * sizeof(nj_u4) };

JNIEXPORT jint JNICALL
Java_javax_microedition_shell_PrivateMidlet_payloadLimit(JNIEnv *env, jclass cls, jlong handle) {
    nj_vm *vm = ((Runtime *)handle)->vm;
    return STATE_HEADER + LZ4_compressBound(vm->screen.stride * vm->screen.height)
           + LZ4_compressBound(nj_vm_blob_max(vm));
}

JNIEXPORT jbyteArray JNICALL
Java_javax_microedition_shell_PrivateMidlet_snapshot(JNIEnv *env, jclass cls, jlong handle) {
    Runtime *runtime = (Runtime *)handle;
    nj_vm *vm = runtime->vm;
    if (!snapshot_ready(vm)) return NULL;
    M3gGpu *gpu = runtime->gpu;
    if (gpu) {
        android_observe(vm);
        if (gpu->texture) {
            if (!bind_gpu(gpu) || !android_read_screen(gpu->backend)) gpu->failed = 1;
        }
        detach_gpu(gpu);
        if (gpu->failed) return NULL;
    }
    nj_u1 *blob = NULL;
    nj_size size = 0;
    if (!android_media_sync(vm)) return NULL;
    if (nj_vm_save_mem(vm, &blob, &size) != NJ_OK) return NULL;
    nj_surface *screen = &vm->screen;
    jsize bytes = screen->stride * screen->height;
    int frame_bound = LZ4_compressBound(bytes);
    int blob_bound = LZ4_compressBound(size);
    char *packed = malloc(STATE_HEADER + frame_bound + blob_bound);
    nj_u4 frame = packed ? LZ4_compress_fast(screen->pixels, packed + STATE_HEADER,
                                             bytes, frame_bound, 4) : 0;
    int body = frame ? LZ4_compress_fast((const char *)blob, packed + STATE_HEADER + frame,
                                         size, blob_bound, 4) : 0;
    free(blob);
    jbyteArray result = NULL;
    if (body) {
        packed[0] = runtime->guest_paused;
        memcpy(packed + 1, &frame, sizeof(frame));
        memcpy(packed + 1 + sizeof(frame), &size, sizeof(size));
        jsize length = STATE_HEADER + frame + body;
        result = (*env)->NewByteArray(env, length);
        if (result) (*env)->SetByteArrayRegion(env, result, 0, length, (const jbyte *)packed);
    }
    free(packed);
    return result;
}

JNIEXPORT jlong JNICALL
Java_javax_microedition_shell_PrivateMidlet_restore(JNIEnv *env, jclass cls, jlong handle,
                                                   jbyteArray state, jobject pixels,
                                                   jboolean running, jboolean touch) {
    Runtime *old = (Runtime *)handle;
    nj_surface *screen = &old->vm->screen;
    jsize bytes = screen->stride * screen->height;
    jsize size = (*env)->GetArrayLength(env, state) - STATE_HEADER;
    void *output = (*env)->GetDirectBufferAddress(env, pixels);
    if (size <= 0 || !output || bytes != (*env)->GetDirectBufferCapacity(env, pixels) ||
        !snapshot_ready(old->vm)) return 0;

    // A failed load can invalidate the target. Never load into the live VM.
    // Preserve the current engine choice, never the old VM's compiled code or counters.
    Runtime *next = create(env, old->jar, screen->width, screen->height, touch,
                           nj_jit_get_stats(old->vm, NULL), old->port.fs_dir);
    if (!next) return 0;
    next->gpu_disabled = old->gpu_disabled;
    nj_vm *vm = next->vm;
    jbyte *data = (*env)->GetByteArrayElements(env, state, NULL);
    if (!data) goto fail;
    next->guest_paused = data[0];
    nj_u4 frame, raw;
    memcpy(&frame, data + 1, sizeof(frame));
    memcpy(&raw, data + 1 + sizeof(frame), sizeof(raw));
    const char *packed = (const char *)data + STATE_HEADER;
    nj_u1 *blob = frame > 0 && frame < (nj_u4)size && raw > 0 && raw <= nj_vm_blob_max(vm)
                  ? malloc(raw) : NULL;
    // Loading replaces class metadata, including any fields used during bootstrap.
    next->vector_data = next->vector_count = NULL;
    next->affine_class = NULL;
    memset(next->mesh_fields, 0, sizeof(next->mesh_fields));
    int ok = blob && LZ4_decompress_safe(packed + frame, (char *)blob, size - frame, raw) == (int)raw
             && nj_vm_load_mem(vm, blob, raw) == NJ_OK;
    free(blob);
    ok = ok && vm->screen.stride * vm->screen.height == bytes
         && LZ4_decompress_safe(packed, vm->screen.pixels, frame, bytes) == bytes;
    (*env)->ReleaseByteArrayElements(env, state, data, JNI_ABORT);
    if (!ok || !link_m3g(vm) || !snapshot_ready(vm)) goto fail;

    set_touch(vm, touch);
    if (!running) freeze(next);
    else if (!lifecycle(next, JNI_FALSE) || !nj_vm_running(vm)) goto fail;
    memcpy(output, vm->screen.pixels, bytes);
    // Do not call the discarded guest's destroyApp: it can write stale progress.
    next->screen_id = old->screen_id + 1;
    dispose(env, old);
    return (jlong)next;
fail:
    dispose(env, next);
    return 0;
}
