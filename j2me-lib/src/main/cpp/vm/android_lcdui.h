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

static int text_change(nj_vm *vm, const nj_u2 *insert, int count, int edit);
static nj_status cg_set_selected(nj_vm *vm, nj_ref self, nj_s4 at, int on);

static int ui_has_images(nj_ref images, int count) {
    for (int i = 0; images && i < count; ++i)
        if (nj_array_get_ref(images, i)) return 1;
    return 0;
}

// Called on the MIDP event queue. Fall back as a unit for mixed forms.
static jlong ui_current(Runtime *rt) {
    nj_vm *vm = rt->vm;
    nj_ref d = nj_midp_current(vm);
    if (!d) return 0;
    if (isa(vm, d, NJ_C_LIST)) {
        int type = fget(vm, d, NJ_C_LIST, "lsType", D_INT);
        if (type != NJ_CHOICE_EXCLUSIVE && type != NJ_CHOICE_IMPLICIT) return 0;
        if (ui_has_images(rget(vm, d, NJ_C_LIST, "lsImages", D_IMGARR),
                          fget(vm, d, NJ_C_LIST, "lsCount", D_INT))) return 0;
    } else if (isa(vm, d, NJ_C_ALERT)) {
        if (rget(vm, d, NJ_C_ALERT, F_AL_IMAGE, D_IMAGE) ||
            rget(vm, d, NJ_C_ALERT, "alIndicator", NJ_C_GAUGE)) return 0;
    } else if (isa(vm, d, NJ_C_FORM)) {
        nj_ref items = rget(vm, d, NJ_C_FORM, "fmItems", D_ITEMARR);
        int count = fget(vm, d, NJ_C_FORM, "fmCount", D_INT);
        for (int i = 0; i < count; ++i) {
            nj_ref it = nj_array_get_ref(items, i);
            if (isa(vm, it, NJ_C_CHOICEGROUP)) {
                if (ui_has_images(rget(vm, it, NJ_C_CHOICEGROUP, "cgImages", D_IMGARR),
                                  fget(vm, it, NJ_C_CHOICEGROUP, "cgCount", D_INT))) return 0;
            } else if (isa(vm, it, NJ_C_IMAGEITEM)) {
                nj_ref img = rget(vm, it, NJ_C_IMAGEITEM, "iiImage", D_IMAGE);
                if (img && fget(vm, img, NJ_C_IMAGE, F_IMG_MUT, D_BOOL)) return 0;
            } else if (!isa(vm, it, NJ_C_TEXTFIELD) && !isa(vm, it, NJ_C_STRINGITEM)) return 0;
        }
    } else if (!isa(vm, d, NJ_C_TEXTBOX)) return 0;
    return rt->screen_id;
}

JNIEXPORT jlong JNICALL
Java_javax_microedition_shell_VmLcdUi_current(JNIEnv *env, jclass cls, jlong handle) {
    return ui_current((Runtime *)handle);
}

static jlong ui_id(nj_vm *vm, nj_ref obj) {
    return (nj_u1 *)obj - vm->heap.base;
}

// The same command can belong to multiple items or to the displayable.
static void ui_command(JNIEnv *env, jobject self, jmethodID method, nj_vm *vm,
                       jlong owner, nj_ref c, int primary) {
    if (!c) return;
    jstring label = ui_string(env, rget(vm, c, NJ_C_COMMAND, "cmdLabel", D_STR));
    jstring full = ui_string(env, rget(vm, c, NJ_C_COMMAND, "cmdLong", D_STR));
    (*env)->CallVoidMethod(env, self, method, (owner << 32) | ui_id(vm, c), label, full,
            fget(vm, c, NJ_C_COMMAND, "cmdType", D_INT),
            fget(vm, c, NJ_C_COMMAND, "cmdPriority", D_INT), primary);
    (*env)->DeleteLocalRef(env, label);
    (*env)->DeleteLocalRef(env, full);
}

static void ui_options(JNIEnv *env, jobject self, jmethodID method, nj_vm *vm, nj_ref obj, int list) {
    nj_ref rows = list ? rget(vm, obj, NJ_C_LIST, "lsStrings", D_STRARR)
                       : rget(vm, obj, NJ_C_CHOICEGROUP, "cgStrings", D_STRARR);
    int count = list ? fget(vm, obj, NJ_C_LIST, "lsCount", D_INT)
                     : fget(vm, obj, NJ_C_CHOICEGROUP, "cgCount", D_INT);
    int selected = list ? fget(vm, obj, NJ_C_LIST, "lsIndex", D_INT) : -1;
    nj_ref flags = list ? NULL : rget(vm, obj, NJ_C_CHOICEGROUP, "cgSelected", "[Z");
    for (int i = 0; i < count; ++i) {
        jstring label = ui_string(env, nj_array_get_ref(rows, i));
        (*env)->CallVoidMethod(env, self, method, label, flags ? flags->u.bytes[i] : i == selected);
        (*env)->DeleteLocalRef(env, label);
        if ((*env)->ExceptionCheck(env)) return;
    }
}

JNIEXPORT void JNICALL
Java_javax_microedition_shell_VmLcdUi_read(JNIEnv *env, jobject self, jlong handle) {
    nj_vm *vm = ((Runtime *)handle)->vm;
    nj_ref d = nj_midp_current(vm);
    jclass cls = (*env)->GetObjectClass(env, self);
    jmethodID screen = (*env)->GetMethodID(env, cls, "screen",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;ILjava/lang/String;III)V");
    jmethodID command = (*env)->GetMethodID(env, cls, "command",
            "(JLjava/lang/String;Ljava/lang/String;IIZ)V");
    jmethodID option = (*env)->GetMethodID(env, cls, "option", "(Ljava/lang/String;Z)V");
    nj_ref title = rget(vm, d, NJ_C_DISPLAYABLE, F_D_TITLE, D_STR);
    nj_ref ticker = rget(vm, d, NJ_C_DISPLAYABLE, F_D_TICKER, D_TICKER);
    nj_ref tick = ticker ? rget(vm, ticker, NJ_C_TICKER, "tkString", D_STR) : NULL;
    int alert = isa(vm, d, NJ_C_ALERT), box = isa(vm, d, NJ_C_TEXTBOX), list = isa(vm, d, NJ_C_LIST);
    const char *name = alert ? "Alert" : box ? "TextBox" : list ? "List" : "Form";
    nj_ref text = alert ? rget(vm, d, NJ_C_ALERT, F_AL_STRING, D_STR) :
                  box ? rget(vm, d, NJ_C_TEXTBOX, "tbText", D_STR) : NULL;
    (*env)->CallVoidMethod(env, self, screen, (*env)->NewStringUTF(env, name),
            ui_string(env, title), ui_string(env, tick),
            list ? fget(vm, d, NJ_C_LIST, "lsType", D_INT) : 0, ui_string(env, text),
            alert ? fget(vm, d, NJ_C_ALERT, F_AL_TIMEOUT, D_INT) : 0,
            box ? fget(vm, d, NJ_C_TEXTBOX, "tbConstraints", D_INT) : 0,
            box ? fget(vm, d, NJ_C_TEXTBOX, "tbMax", D_INT) : 0);
    if ((*env)->ExceptionCheck(env)) return;
    if (list) {
        ui_options(env, self, option, vm, d, 1);
        if ((*env)->ExceptionCheck(env)) return;
    } else if (isa(vm, d, NJ_C_FORM)) {
        jmethodID item = (*env)->GetMethodID(env, cls, "item",
                "(JLjava/lang/String;Ljava/lang/String;Ljava/lang/String;IIII)V");
        jmethodID image = (*env)->GetMethodID(env, cls, "image", "(JI[I)Z");
        nj_ref items = rget(vm, d, NJ_C_FORM, "fmItems", D_ITEMARR);
        int count = fget(vm, d, NJ_C_FORM, "fmCount", D_INT);
        for (int i = 0; i < count; ++i) {
            if ((*env)->PushLocalFrame(env, 8) < 0) return;
            nj_ref it = nj_array_get_ref(items, i);
            jlong id = ui_id(vm, it);
            nj_ref label = rget(vm, it, NJ_C_ITEM, "itLabel", D_STR);
            nj_ref value = NULL;
            int mode = 0, constraints = 0, max = 0, choice = 0;
            nj_ref primary = rget(vm, it, NJ_C_ITEM, "itDefaultCmd", D_CMD);
            ui_command(env, self, command, vm, id, primary, 1);
            if ((*env)->ExceptionCheck(env)) return;
            if (isa(vm, it, NJ_C_CHOICEGROUP)) {
                name = "ChoiceGroup";
                choice = fget(vm, it, NJ_C_CHOICEGROUP, "cgType", D_INT);
                ui_options(env, self, option, vm, it, 0);
            } else if (isa(vm, it, NJ_C_TEXTFIELD)) {
                name = "TextField";
                if (!label) label = rget(vm, it, NJ_C_TEXTFIELD, "tfLabel", D_STR);
                value = rget(vm, it, NJ_C_TEXTFIELD, "tfText", D_STR);
                constraints = fget(vm, it, NJ_C_TEXTFIELD, "tfConstraints", D_INT);
                max = fget(vm, it, NJ_C_TEXTFIELD, "tfMax", D_INT);
            } else if (isa(vm, it, NJ_C_IMAGEITEM)) {
                name = "ImageItem";
                value = rget(vm, it, NJ_C_IMAGEITEM, "iiAlt", D_STR);
                mode = fget(vm, it, NJ_C_IMAGEITEM, "iiAppearance", D_INT);
                nj_ref img = rget(vm, it, NJ_C_IMAGEITEM, "iiImage", D_IMAGE);
                if (img) {
                    // Immutable image offsets are reusable only until the next collection.
                    jlong key = ((jlong)vm->heap.gc_count << 32) | ui_id(vm, img);
                    jboolean cached = (*env)->CallBooleanMethod(env, self, image, key, 0, NULL);
                    if ((*env)->ExceptionCheck(env)) return;
                    nj_image view;
                    if (!cached && nj_midp_image_view(vm, img, &view)) {
                        int size = view.width * view.height;
                        jintArray pixels = (*env)->NewIntArray(env, size);
                        if (!pixels) return;
                        (*env)->SetIntArrayRegion(env, pixels, 0, size, (const jint *)view.pixels);
                        (*env)->CallBooleanMethod(env, self, image, key, view.width, pixels);
                    }
                }
            } else {
                name = "StringItem";
                value = rget(vm, it, NJ_C_STRINGITEM, "siText", D_STR);
                mode = fget(vm, it, NJ_C_STRINGITEM, "siMode", D_INT);
                nj_ref extra = rget(vm, it, NJ_C_STRINGITEM, "siCmd", D_CMD);
                if (extra != primary) ui_command(env, self, command, vm, id, extra, 0);
            }
            if ((*env)->ExceptionCheck(env)) return;
            (*env)->CallVoidMethod(env, self, item, id, (*env)->NewStringUTF(env, name),
                    ui_string(env, label), ui_string(env, value), mode, constraints, max, choice);
            (*env)->PopLocalFrame(env, NULL);
            if ((*env)->ExceptionCheck(env)) return;
        }
    }
    int n = cmd_count(vm, d);
    if (alert && !n)
        ui_command(env, self, command, vm, 0, rgets(vm, NJ_C_ALERT, "DISMISS_COMMAND", D_CMD), 1);
    for (int i = 0; i < n; ++i) {
        ui_command(env, self, command, vm, 0, cmd_at(vm, d, i), 0);
        if ((*env)->ExceptionCheck(env)) return;
    }
}

static void ui_replace_text(JNIEnv *env, nj_vm *vm, jstring text) {
    const jchar *chars = (*env)->GetStringChars(env, text, NULL);
    if (!chars) return;
    // The native editor's complete replacement path owns constraints, caret and listener.
    text_change(vm, chars, (*env)->GetStringLength(env, text), -1);
    (*env)->ReleaseStringChars(env, text, chars);
}

static void ui_form_action(JNIEnv *env, nj_vm *vm, nj_ref d, jlong owner, jlong command,
                           int index, int selected, jstring text) {
    nj_ref items = rget(vm, d, NJ_C_FORM, "fmItems", D_ITEMARR);
    int count = fget(vm, d, NJ_C_FORM, "fmCount", D_INT);
    for (int i = 0; i < count; ++i) {
        nj_ref it = nj_array_get_ref(items, i);
        if (ui_id(vm, it) != owner) continue;
        if (text) {
            if (!isa(vm, it, NJ_C_TEXTFIELD)) return;
            fput(vm, d, NJ_C_FORM, "fmIndex", D_INT, i);
            ui_replace_text(env, vm, text);
        } else if (index >= 0) {
            if (!isa(vm, it, NJ_C_CHOICEGROUP) ||
                index >= fget(vm, it, NJ_C_CHOICEGROUP, "cgCount", D_INT)) return;
            nj_ref flags = rget(vm, it, NJ_C_CHOICEGROUP, "cgSelected", "[Z");
            if (!flags || flags->u.bytes[index] == selected ||
                (!selected && fget(vm, it, NJ_C_CHOICEGROUP, "cgType", D_INT) != NJ_CHOICE_MULTIPLE)) return;
            fput(vm, d, NJ_C_FORM, "fmIndex", D_INT, i);
            if (cg_set_selected(vm, it, index, selected) == NJ_OK) item_state_changed(vm, it);
        } else {
            nj_ref c = rget(vm, it, NJ_C_ITEM, "itDefaultCmd", D_CMD);
            if (command && (!c || ui_id(vm, c) != command) && isa(vm, it, NJ_C_STRINGITEM))
                c = rget(vm, it, NJ_C_STRINGITEM, "siCmd", D_CMD);
            if (c && (!command || ui_id(vm, c) == command)) item_command_dispatch(vm, it, c);
        }
        return;
    }
}

JNIEXPORT void JNICALL
Java_javax_microedition_shell_VmLcdUi_dispatch(JNIEnv *env, jclass cls, jlong handle, jlong id,
                                              jlong target, jint index, jboolean selected,
                                              jstring text, jboolean item_default) {
    if (!id || id != ui_current((Runtime *)handle)) return;
    nj_vm *vm = ((Runtime *)handle)->vm;
    nj_ref d = nj_midp_current(vm);
    nj_vm_set_halt_after_ms(vm, 2000);
    vm->in_callback++;
    int item_command = index < 0 && !text && !item_default && (target >> 32);
    if (isa(vm, d, NJ_C_FORM) && (index >= 0 || text || item_default || item_command)) {
        ui_form_action(env, vm, d, item_command ? target >> 32 : target,
                       item_command ? (nj_u4)target : 0, index, selected, text);
    } else if (text) {
        if (target == id && isa(vm, d, NJ_C_TEXTBOX)) ui_replace_text(env, vm, text);
    } else if (index >= 0) {
        if (selected && target == id && isa(vm, d, NJ_C_LIST) &&
            index < fget(vm, d, NJ_C_LIST, "lsCount", D_INT)) {
            fput(vm, d, NJ_C_LIST, "lsIndex", D_INT, index);
            if (fget(vm, d, NJ_C_LIST, "lsType", D_INT) == NJ_CHOICE_IMPLICIT)
                screen_activate(vm, d);
        }
    } else if (!item_default) {
        int n = cmd_count(vm, d);
        int alert = isa(vm, d, NJ_C_ALERT);
        if (!n && alert) {
            nj_ref dismiss = rgets(vm, NJ_C_ALERT, "DISMISS_COMMAND", D_CMD);
            if (dismiss && ui_id(vm, dismiss) == target) screen_activate(vm, d);
        }
        for (int i = 0; i < n; ++i) {
            nj_ref c = cmd_at(vm, d, i);
            if (c && ui_id(vm, c) == target) {
                if (!command_dispatch(vm, d, c) && alert) screen_activate(vm, d);
                break;
            }
        }
    }
    nj_midp_repaint(vm);
    vm->in_callback--;
    nj_vm_set_halt_after_ms(vm, 0);
}
