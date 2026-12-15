// Included after the LCDUI layout and command helpers. Return -1 to let
// the built-in handlers process the remaining content area.
static int screen_pointer(nj_vm *vm, nj_ref d, int x, int y, int kind) {
    if (kind != NJ_POINTER_DOWN) return 0;
    nj_surface *screen = nj_midp_screen(vm);
    if (!screen || x < 0 || y < 0 || x >= screen->width || y >= screen->height) return 0;
    if (y >= screen->height - UI_BAR_H) {
        nj_ref left, right;
        screen_commands(vm, d, &left, &right);
        nj_ref command = x < screen->width / 2 ? left : (right != left ? right : NULL);
        if (!command) return 0;
        int handled = command_dispatch(vm, d, command);
        if (!handled && isa(vm, d, NJ_C_ALERT)) handled = screen_activate(vm, d);
        nj_midp_repaint(vm);
        return handled;
    }
    if (isa(vm, d, NJ_C_LIST)) {
        nj_gfx g;
        ui_frame uf;
        nj_midp_gfx_init(vm, &g, screen);
        ui_setup(vm, &g, d, &uf);
        int row = uf.row_h + UI_ROW_GAP;
        int rows = uf.content_h / row;
        int dy = y - uf.content_y;
        if (dy < 0 || dy >= rows * row || dy % row >= uf.row_h) return 0;
        int count = fget(vm, d, NJ_C_LIST, "lsCount", D_INT);
        int selected = fget(vm, d, NJ_C_LIST, "lsIndex", D_INT);
        int index = list_scroll(count, selected, rows) + dy / row;
        if (index >= count) return 0;
        fput(vm, d, NJ_C_LIST, "lsIndex", D_INT, index);
        if (fget(vm, d, NJ_C_LIST, "lsType", D_INT) == NJ_CHOICE_IMPLICIT)
            screen_activate(vm, d);
        nj_midp_repaint(vm);
        return 1;
    }
    return -1;
}

#include "runtime.h"
#include <nj2me/nj_vm.h>

static jstring ui_string(JNIEnv *env, nj_ref s) {
    return s ? (*env)->NewString(env, (const jchar *)nj_string_chars(s), nj_string_len(s)) : NULL;
}

// Called on the MIDP event queue. Only expose screens we can represent completely.
static jlong ui_current(Runtime *rt) {
    nj_vm *vm = rt->vm;
    nj_ref d = nj_midp_current(vm);
    if (!d) return 0;
    if (isa(vm, d, NJ_C_LIST)) {
        int type = fget(vm, d, NJ_C_LIST, "lsType", D_INT);
        if (type != 1 && type != NJ_CHOICE_IMPLICIT) return 0;
        nj_ref images = rget(vm, d, NJ_C_LIST, "lsImages", D_IMGARR);
        if (images) {
            int count = fget(vm, d, NJ_C_LIST, "lsCount", D_INT);
            for (int i = 0; i < count; ++i)
                if (nj_array_get_ref(images, i)) return 0;
        }
    } else if (isa(vm, d, NJ_C_ALERT)) {
        if (rget(vm, d, NJ_C_ALERT, F_AL_IMAGE, D_IMAGE) ||
            rget(vm, d, NJ_C_ALERT, "alIndicator", NJ_C_GAUGE)) return 0;
    } else return 0;
    return rt->screen_id;
}

JNIEXPORT jlong JNICALL
Java_javax_microedition_shell_VmLcdUi_current(JNIEnv *env, jclass cls, jlong handle) {
    return ui_current((Runtime *)handle);
}

static jlong ui_command_id(nj_vm *vm, nj_ref c) {
    return (nj_u1 *)c - vm->heap.base;
}

JNIEXPORT void JNICALL
Java_javax_microedition_shell_VmLcdUi_read(JNIEnv *env, jobject self, jlong handle) {
    nj_vm *vm = ((Runtime *)handle)->vm;
    nj_ref d = nj_midp_current(vm);
    jclass cls = (*env)->GetObjectClass(env, self);
    jmethodID screen = (*env)->GetMethodID(env, cls, "screen",
            "(Ljava/lang/String;Ljava/lang/String;ILjava/lang/String;I)V");
    jmethodID command = (*env)->GetMethodID(env, cls, "command",
            "(JLjava/lang/String;Ljava/lang/String;IIZ)V");
    nj_ref title = rget(vm, d, NJ_C_DISPLAYABLE, F_D_TITLE, D_STR);
    nj_ref ticker = rget(vm, d, NJ_C_DISPLAYABLE, F_D_TICKER, D_TICKER);
    nj_ref tick = ticker ? rget(vm, ticker, NJ_C_TICKER, "tkString", D_STR) : NULL;
    int alert = isa(vm, d, NJ_C_ALERT);
    nj_ref text = alert ? rget(vm, d, NJ_C_ALERT, F_AL_STRING, D_STR) : NULL;
    (*env)->CallVoidMethod(env, self, screen, ui_string(env, title), ui_string(env, tick),
            alert ? 0 : fget(vm, d, NJ_C_LIST, "lsType", D_INT), ui_string(env, text),
            alert ? fget(vm, d, NJ_C_ALERT, F_AL_TIMEOUT, D_INT) : 0);
    if ((*env)->ExceptionCheck(env)) return;
    if (!alert) {
        jmethodID option = (*env)->GetMethodID(env, cls, "option", "(Ljava/lang/String;Z)V");
        nj_ref rows = rget(vm, d, NJ_C_LIST, "lsStrings", D_STRARR);
        int count = fget(vm, d, NJ_C_LIST, "lsCount", D_INT);
        int selected = fget(vm, d, NJ_C_LIST, "lsIndex", D_INT);
        for (int i = 0; i < count; ++i) {
            jstring label = ui_string(env, nj_array_get_ref(rows, i));
            (*env)->CallVoidMethod(env, self, option, label, i == selected);
            (*env)->DeleteLocalRef(env, label);
            if ((*env)->ExceptionCheck(env)) return;
        }
    }
    int n = cmd_count(vm, d);
    int dismiss = alert && !n;
    for (int i = 0; i < n + dismiss; ++i) {
        nj_ref c = dismiss ? rgets(vm, NJ_C_ALERT, "DISMISS_COMMAND", D_CMD) : cmd_at(vm, d, i);
        if (!c) continue;
        jstring label = ui_string(env, rget(vm, c, NJ_C_COMMAND, "cmdLabel", D_STR));
        jstring full = ui_string(env, rget(vm, c, NJ_C_COMMAND, "cmdLong", D_STR));
        (*env)->CallVoidMethod(env, self, command, ui_command_id(vm, c), label, full,
                fget(vm, c, NJ_C_COMMAND, "cmdType", D_INT),
                fget(vm, c, NJ_C_COMMAND, "cmdPriority", D_INT), dismiss);
        (*env)->DeleteLocalRef(env, label);
        (*env)->DeleteLocalRef(env, full);
        if ((*env)->ExceptionCheck(env)) return;
    }
}

JNIEXPORT void JNICALL
Java_javax_microedition_shell_VmLcdUi_dispatch(JNIEnv *env, jclass cls, jlong handle, jlong id,
                                              jint index, jlong command) {
    if (!id || id != ui_current((Runtime *)handle)) return;
    nj_vm *vm = ((Runtime *)handle)->vm;
    nj_ref d = nj_midp_current(vm);
    nj_vm_set_halt_after_ms(vm, 2000);
    vm->in_callback++;
    if (index >= 0) {
        if (isa(vm, d, NJ_C_LIST) && index < fget(vm, d, NJ_C_LIST, "lsCount", D_INT)) {
            fput(vm, d, NJ_C_LIST, "lsIndex", D_INT, index);
            if (fget(vm, d, NJ_C_LIST, "lsType", D_INT) == NJ_CHOICE_IMPLICIT)
                screen_activate(vm, d);
        }
    } else {
        int n = cmd_count(vm, d);
        int alert = isa(vm, d, NJ_C_ALERT);
        if (!n && alert) {
            nj_ref dismiss = rgets(vm, NJ_C_ALERT, "DISMISS_COMMAND", D_CMD);
            if (dismiss && ui_command_id(vm, dismiss) == command) screen_activate(vm, d);
        }
        for (int i = 0; i < n; ++i) {
            nj_ref c = cmd_at(vm, d, i);
            if (c && ui_command_id(vm, c) == command) {
                if (!command_dispatch(vm, d, c) && alert) screen_activate(vm, d);
                break;
            }
        }
    }
    nj_midp_repaint(vm);
    vm->in_callback--;
    nj_vm_set_halt_after_ms(vm, 0);
}
