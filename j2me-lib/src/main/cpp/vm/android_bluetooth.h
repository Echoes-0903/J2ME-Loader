#pragma once
#include "runtime.h"
#include <stdio.h>

// All JNI calls originate on the attached VM thread. The Java workers only
// hold Java buffers and opaque operation keys, never guest memory.
enum { BT_PENDING = -2, BT_PHONE = 0x400204 };

static JNIEnv *bt_env(Runtime *rt) {
    JNIEnv *env;
    (*rt->host)->GetEnv(rt->host, (void **)&env, JNI_VERSION_1_6);
    (*env)->PushLocalFrame(env, 16);
    return env;
}

static jmethodID bt_method(JNIEnv *env, Runtime *rt, const char *name, const char *sig) {
    return (*env)->GetMethodID(env, (*env)->GetObjectClass(env, rt->bluetooth), name, sig);
}

static int bt_finish(JNIEnv *env, int value) {
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        value = -1;
    }
    (*env)->PopLocalFrame(env, NULL);
    return value;
}

static int bt_result(Runtime *rt, JNIEnv *env, int value) {
    value = bt_finish(env, value);
    if (value != BT_PENDING) return value;
    rt->bt_pending = 1;
    return 0;
}

static void bt_string(JNIEnv *env, jobjectArray rows, int i, char *dst, size_t size) {
    jstring s = (*env)->GetObjectArrayElement(env, rows, i);
    if (!s) return;
    const char *text = (*env)->GetStringUTFChars(env, s, NULL);
    if (text) {
        snprintf(dst, size, "%s", text);
        (*env)->ReleaseStringUTFChars(env, s, text);
    }
    (*env)->DeleteLocalRef(env, s);
}

static nj_status android_bt_local(void *ud, nj_bt_local *out) {
    Runtime *rt = ud;
    JNIEnv *env = bt_env(rt);
    jobjectArray rows = (*env)->CallObjectMethod(env, rt->bluetooth,
            bt_method(env, rt, "local", "()[Ljava/lang/String;"));
    if (rows) {
        bt_string(env, rows, 0, out->address, sizeof out->address);
        bt_string(env, rows, 1, out->name, sizeof out->name);
        out->device_class = BT_PHONE;
        out->discoverable = (*env)->CallIntMethod(env, rt->bluetooth, bt_method(env, rt, "discoverable", "()I"));
    }
    return bt_finish(env, rows != NULL) == 1 ? NJ_OK : NJ_ERR;
}

static int android_bt_visible(void *ud, int mode, nj_u4 seconds) {
    Runtime *rt = ud;
    JNIEnv *env = bt_env(rt);
    int n = (*env)->CallIntMethod(env, rt->bluetooth, bt_method(env, rt, "visible", "(JI)I"),
                                 (jlong)(intptr_t)rt->vm->cur, mode);
    return bt_result(rt, env, n);
}

static void uuid_bytes(nj_vm *vm, nj_ref u, nj_u1 out[16]);

static int android_bt_search(Runtime *rt, nj_ref job, nj_bt_device *devices, nj_bt_service *services,
                             int max, const char *address, nj_ref filters) {
    JNIEnv *env = bt_env(rt);
    nj_u1 uuid[16] = {0};
    jobjectArray ids = NULL;
    if (address) {
        int n = filters ? (int)nj_array_length(filters) : 0;
        ids = (*env)->NewObjectArray(env, n, (*env)->FindClass(env, "java/lang/String"), NULL);
        if (!ids) return bt_finish(env, -1);
        for (int i = 0; i < n; ++i) {
            char hex[33];
            nj_ref u = nj_array_get_ref(filters, i);
            if (!u) return bt_finish(env, -1);
            uuid_bytes(rt->vm, u, uuid);
            for (int k = 0; k < 16; ++k) snprintf(hex + k*2, 3, "%02x", uuid[k]);
            jstring id = (*env)->NewStringUTF(env, hex);
            (*env)->SetObjectArrayElement(env, ids, i, id);
            (*env)->DeleteLocalRef(env, id);
        }
    }
    jobjectArray rows = (*env)->CallObjectMethod(env, rt->bluetooth,
            bt_method(env, rt, "discover", "(JLjava/lang/String;[Ljava/lang/String;)[Ljava/lang/String;"),
            (jlong)(intptr_t)job, address ? (*env)->NewStringUTF(env, address) : NULL,
            ids);
    if (!rows) return bt_finish(env, BT_PENDING);
    int count = (*env)->GetArrayLength(env, rows) / (devices ? 2 : 1);
    if (count > max) count = max;
    for (int i = 0; i < count; ++i) {
        if (devices) {
            nj_bt_device *d = devices + i;
            *d = (nj_bt_device){.device_class = BT_PHONE};
            bt_string(env, rows, 2*i, d->address, sizeof d->address);
            bt_string(env, rows, 2*i+1, d->name, sizeof d->name);
        } else {
            nj_bt_service *s = services + i;
            *s = (nj_bt_service){0};
            snprintf(s->address, sizeof s->address, "%s", address);
            memcpy(s->uuid, uuid, sizeof s->uuid);
            bt_string(env, rows, i, s->url, sizeof s->url);
        }
    }
    return bt_finish(env, count);
}

static void android_bt_cancel(Runtime *rt, nj_ref job) {
    JNIEnv *env = bt_env(rt);
    (*env)->CallVoidMethod(env, rt->bluetooth, bt_method(env, rt, "cancel", "(J)V"), (jlong)(intptr_t)job);
    bt_finish(env, 0);
}

static void *android_bt_open(Runtime *rt, void *listener, const char *url) {
    JNIEnv *env = bt_env(rt);
    int id = (*env)->CallIntMethod(env, rt->bluetooth,
            bt_method(env, rt, "open", "(JILjava/lang/String;)I"),
            (jlong)(intptr_t)rt->vm->cur, (jint)(intptr_t)listener,
            url ? (*env)->NewStringUTF(env, url) : NULL);
    id = bt_result(rt, env, id);
    return id > 0 ? (void *)(intptr_t)id : NULL;
}

static void *android_bt_listen(void *ud, const char *url, char *err, nj_size cap) {
    return android_bt_open(ud, NULL, url);
}

static void *android_bt_connect(void *ud, const char *url, nj_u4 timeout, char *err, nj_size cap) {
    return android_bt_open(ud, NULL, url);
}

static void *android_bt_accept(void *ud, void *listener, nj_u4 timeout) {
    return android_bt_open(ud, listener, NULL);
}

static int android_bt_io(Runtime *rt, void *handle, nj_u1 *dst, const nj_u1 *src, int len) {
    JNIEnv *env = bt_env(rt);
    jbyteArray bytes = (*env)->NewByteArray(env, len);
    if (!bytes) return bt_finish(env, -1);
    if (src && len) (*env)->SetByteArrayRegion(env, bytes, 0, len, (const jbyte *)src);
    int count = (*env)->CallIntMethod(env, rt->bluetooth,
            bt_method(env, rt, src ? "write" : "read", "(JI[B)I"),
            (jlong)(intptr_t)rt->vm->cur, (jint)(intptr_t)handle, bytes);
    if (dst && count > 0 && count <= len) (*env)->GetByteArrayRegion(env, bytes, 0, count, (jbyte *)dst);
    return bt_result(rt, env, count);
}

static int android_bt_read(void *ud, void *handle, nj_u1 *buf, int len, nj_u4 timeout) {
    return android_bt_io(ud, handle, buf, NULL, len);
}

static int android_bt_write(void *ud, void *handle, const nj_u1 *buf, int len) {
    return android_bt_io(ud, handle, NULL, buf, len);
}

static int android_bt_available(Runtime *rt, nj_s8 id) {
    JNIEnv *env = bt_env(rt);
    int value = (*env)->CallIntMethod(env, rt->bluetooth, bt_method(env, rt, "available", "(I)I"), (jint)id);
    return bt_finish(env, value);
}

static int android_bt_mtu(Runtime *rt, nj_s8 id, int receive) {
    JNIEnv *env = bt_env(rt);
    int value = (*env)->CallIntMethod(env, rt->bluetooth, bt_method(env, rt, "mtu", "(IZ)I"), (jint)id, receive);
    return bt_finish(env, value);
}

static void android_bt_close(void *ud, void *handle) {
    Runtime *rt = ud;
    JNIEnv *env = bt_env(rt);
    (*env)->CallVoidMethod(env, rt->bluetooth, bt_method(env, rt, "release", "(I)V"), (jint)(intptr_t)handle);
    bt_finish(env, 0);
}

void android_bt_init(Runtime *rt) {
    rt->port.bt_local = android_bt_local;
    rt->port.bt_discoverable = android_bt_visible;
    rt->port.bt_listen = android_bt_listen;
    rt->port.bt_connect = android_bt_connect;
    rt->port.bt_accept = android_bt_accept;
    rt->port.bt_read = android_bt_read;
    rt->port.bt_write = android_bt_write;
    rt->port.bt_close = android_bt_close;
}
