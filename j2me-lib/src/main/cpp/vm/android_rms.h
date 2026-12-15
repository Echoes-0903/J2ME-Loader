// Included in the pinned RMS implementation so the guest keeps its own objects and enumerations.
#include <jni.h>

static JavaVM *host;

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
    host = vm;
    return JNI_VERSION_1_6;
}

static JNIEnv *begin_rms(nj_vm *vm) {
    JNIEnv *env = NULL;
    if ((*host)->GetEnv(host, (void **)&env, JNI_VERSION_1_6) != JNI_OK ||
        (*env)->PushLocalFrame(env, 16) != 0) {
        nj_throw_oom(vm);
        return NULL;
    }
    return env;
}

static int end_rms(JNIEnv *env, nj_vm *vm, int ok) {
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        nj_throw(vm, "javax/microedition/rms/RecordStoreException", "Android RMS operation failed");
        ok = 0;
    }
    (*env)->PopLocalFrame(env, NULL);
    return ok;
}

#define RMS_CLASS "javax/microedition/shell/VmRms"

static jstring rms_name(JNIEnv *env, nj_ref name) {
    return (*env)->NewString(env, nj_string_data(name), nj_string_length(name));
}

static int android_read(nj_vm *vm, nj_ref rs, nj_ref name, nj_ref recs, nj_ref ids, int create) {
    JNIEnv *env = begin_rms(vm);
    if (!env) return 0;
    jclass cls = (*env)->FindClass(env, RMS_CLASS);
    jmethodID read = (*env)->GetStaticMethodID(env, cls, "read", "(Ljava/lang/String;Z)L" RMS_CLASS ";");
    jobject store = (*env)->CallStaticObjectMethod(env, cls, read, rms_name(env, name), create);
    if (!store) return end_rms(env, vm, 0);
    jintArray keys = (*env)->GetObjectField(env, store, (*env)->GetFieldID(env, cls, "ids", "[I"));
    jobjectArray values = (*env)->GetObjectField(env, store, (*env)->GetFieldID(env, cls, "records", "[[B"));
    int n = (*env)->GetArrayLength(env, keys);
    for (int i = 0; i < n; i++) {
        jint key;
        (*env)->GetIntArrayRegion(env, keys, i, 1, &key);
        jbyteArray data = (*env)->GetObjectArrayElement(env, values, i);
        jsize len = data ? (*env)->GetArrayLength(env, data) : 0;
        nj_u4 mark = nj_root_mark(vm);
        nj_ref record = nj_byte_array_new(vm, len);
        if (!record || !rs_root(vm, record)) {
            nj_throw_oom(vm);
            return end_rms(env, vm, 0);
        }
        if (len) (*env)->GetByteArrayRegion(env, data, 0, len, (jbyte *)record->u.bytes);
        (*env)->DeleteLocalRef(env, data);
        nj_ref id = rs_int_obj(vm, key);
        if (!id || !rs_root(vm, id) || !vec_add(vm, recs, record) || !vec_add(vm, ids, id))
            return end_rms(env, vm, 0);
        nj_root_release(vm, mark);
    }
    rs_seti(vm, rs, NJ_F_RS_NEXTID, (*env)->GetIntField(env, store, (*env)->GetFieldID(env, cls, "nextId", "I")));
    rs_seti(vm, rs, "androidVersion", (*env)->GetIntField(env, store, (*env)->GetFieldID(env, cls, "version", "I")));
    rs_setl(vm, rs, NJ_F_RS_LASTMOD, (*env)->GetLongField(env, store, (*env)->GetFieldID(env, cls, "modified", "J")));
    return end_rms(env, vm, 1);
}

static int android_write(nj_vm *vm, nj_ref rs, int id, nj_ref record, int add) {
    JNIEnv *env = begin_rms(vm);
    if (!env) return 0;
    jclass cls = (*env)->FindClass(env, RMS_CLASS);
    jmethodID write = (*env)->GetStaticMethodID(env, cls, "write", "(Ljava/lang/String;IJI[BZ)J");
    nj_ref name = rs_get(vm, rs, NJ_F_RS_NAME, "Ljava/lang/String;");
    int version = rs_geti(vm, rs, "androidVersion");
    jbyteArray data = NULL;
    if (record) {
        data = (*env)->NewByteArray(env, record->length);
        if (!data) return end_rms(env, vm, 0);
        if (record->length) (*env)->SetByteArrayRegion(env, data, 0, record->length, (const jbyte *)record->u.bytes);
    }
    jlong modified = (*env)->CallStaticLongMethod(env, cls, write, rms_name(env, name),
            version, (jlong)rs_getl(vm, rs, NJ_F_RS_LASTMOD), id, data, add);
    if (!end_rms(env, vm, 1)) return 0;
    rs_setl(vm, rs, NJ_F_RS_LASTMOD, modified);
    rs_seti(vm, rs, "androidVersion", version + 1);
    return 1;
}

static nj_status android_delete(nj_vm *vm, nj_ref name) {
    JNIEnv *env = begin_rms(vm);
    if (!env) return NJ_ERR;
    jclass cls = (*env)->FindClass(env, RMS_CLASS);
    jmethodID remove = (*env)->GetStaticMethodID(env, cls, "delete", "(Ljava/lang/String;)Z");
    jboolean deleted = (*env)->CallStaticBooleanMethod(env, cls, remove, rms_name(env, name));
    if (!end_rms(env, vm, 1)) return NJ_ERR;
    if (!deleted)
        return nj_throw(vm, "javax/microedition/rms/RecordStoreNotFoundException", "record store not found");
    return NJ_OK;
}

static nj_status android_list(nj_vm *vm, nj_value *ret) {
    JNIEnv *env = begin_rms(vm);
    if (!env) return NJ_ERR;
    jclass cls = (*env)->FindClass(env, RMS_CLASS);
    jmethodID list = (*env)->GetStaticMethodID(env, cls, "list", "()[Ljava/lang/String;");
    jobjectArray names = (*env)->CallStaticObjectMethod(env, cls, list);
    ret->r = NULL;
    if (!names) return end_rms(env, vm, 1) ? NJ_OK : NJ_ERR;
    int count = (*env)->GetArrayLength(env, names);
    nj_u4 mark = nj_root_mark(vm);
    nj_ref out = nj_object_array_new(vm, "java/lang/String", count);
    if (out && rs_root(vm, out)) {
        for (int i = 0; i < count; i++) {
            jstring str = (*env)->GetObjectArrayElement(env, names, i);
            const jchar *chars = (*env)->GetStringChars(env, str, NULL);
            if (!chars) break;
            out->u.refs[i] = nj_string_new_chars(vm, chars, (*env)->GetStringLength(env, str));
            (*env)->ReleaseStringChars(env, str, chars);
            (*env)->DeleteLocalRef(env, str);
            if (!out->u.refs[i]) break;
        }
        ret->r = out;
    } else nj_throw_oom(vm);
    nj_root_release(vm, mark);
    return end_rms(env, vm, !nj_has_exception(vm)) ? NJ_OK : NJ_ERR;
}
