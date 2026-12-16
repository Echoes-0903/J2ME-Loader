#pragma once

#include <jni.h>
#include <nj2me/nj_app.h>

// Retain one more receiver at polymorphic call sites. This cache is local
// to a running VM and holds class/method metadata only, never guest objects.
typedef struct {
    nj_class *caller;
    nj_u4 index;
    nj_class *receiver;
    nj_method *target;
} VirtualTarget;

typedef struct {
    nj_port port;
    struct M3gGpu *gpu;
    int gpu_disabled;
    nj_ref gpu_canvas;
    struct MascotGpu {
        unsigned program, buffer[3], vao[3];
        unsigned last_size, next_batch;
        struct MascotBatch {
            void *queue;
            unsigned size, segments;
            int clip[4], width_bit, len_mask;
        } batches[2];
        int fetch, disabled, capacity, size_location;
        nj_u8 last_flush;
        int heavy_hud;
        nj_s4 *segments;
        struct MascotAtlas {
            unsigned texture;
            int height;
            nj_u1 *pixels;
        } atlases[2];
    } mascot;
    int rendering;
    nj_vm *vm;
    nj_app *app;
    jobject jar;
    JavaVM *host;
    jobject audio;
    jobject bluetooth;
    int bt_pending;
    nj_u4 frozen_at;
    nj_u4 offset;
    jlong screen_id;
    int frozen;
    int guest_paused;
    _Atomic int jit_failed;
    VirtualTarget virtual_targets[64];
    struct CastHit { nj_class *target, *receiver; } casts[64];
    nj_native_fn vector_size, vector_at, byte_read, byte_write, abs_float;
    nj_field *vector_count, *vector_data;
    nj_class *affine_class;
    nj_field *affine_fields[12];
    nj_field *mesh_fields[80];
    nj_class *reference_class;
    int marked_reference;
} Runtime;

static inline VirtualTarget *virtual_slot(Runtime *rt, nj_u4 class_id, nj_u4 index) {
    return &rt->virtual_targets[(class_id * 31u + index) & 63u];
}

void android_media_init(Runtime *runtime);
int android_media_sync(nj_vm *vm);
