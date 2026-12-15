#pragma once

#include <jni.h>
#include <nj2me/nj_app.h>

typedef struct {
    nj_port port;
    nj_vm *vm;
    nj_app *app;
    jobject jar;
    JavaVM *host;
    jobject audio;
    nj_u4 frozen_at;
    nj_u4 offset;
    jlong screen_id;
    int frozen;
    int guest_paused;
    int jit_failed;
    nj_class *reference_class;
    int marked_reference;
} Runtime;

void android_media_init(Runtime *runtime);
int android_media_sync(nj_vm *vm);
