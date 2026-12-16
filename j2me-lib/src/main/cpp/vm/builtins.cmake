function(adapt_builtin unit)
    set(original "${nano}/src/${unit}.c")
    get_filename_component(name "${original}" NAME)
    list(REMOVE_ITEM runtime "${original}")
    file(READ "${original}" source)
    set(i 1)
    while(i LESS ARGC)
        set(before "${ARGV${i}}")
        math(EXPR i "${i}+1")
        string(REPLACE "${before}" "${ARGV${i}}" adapted "${source}")
        if(adapted STREQUAL source)
            message(FATAL_ERROR "NanoJ2ME adaptation needs review in ${unit}: ${before}")
        endif()
        set(source "${adapted}")
        math(EXPR i "${i}+1")
    endwhile()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/android_${name}" "${source}")
    list(APPEND runtime "${CMAKE_CURRENT_BINARY_DIR}/android_${name}")
    set(runtime "${runtime}" PARENT_SCOPE)
endfunction()

# Register M3G names immediately, but let the snapshot loader assign saved
# static slots before linking any classes absent from older snapshots.
adapt_builtin(core/nj_builtins
    [=[if (c && c->state < NJ_CLASS_LINKED) {]=]
    [=[if (c && c->state < NJ_CLASS_LINKED && strncmp(c->name, "javax/microedition/m3g/", sizeof("javax/microedition/m3g/") - 1) != 0) {]=])
# Sprint's System is a link-only stub with no carrier services on Android.
# Preserve direct bytecode links without advertising it in Class.forName.
adapt_builtin(core/nj_lib_object
    "    c = nj_class_lookup(vm, buf);"
    [=[    c = nj_class_lookup(vm, buf);
    if (c && !c->data && strcmp(c->name, "com/sprintpcs/util/System") == 0) c = NULL;]=])
adapt_builtin(core/nj_lib_system
    [=[    if (nj_m3g_late_init(vm) != NJ_OK) {
        return NJ_ERR;
    }]=] "")

adapt_builtin(midp/nj_lib_lcdui
    # A Canvas driving paint via serviceRepaints may publish transient layers.
    # Keep explicit requests from key/pointer callbacks, but do not synthesize
    # an extra paint between two application frames.
    "((vm->app_painted & 2u) && isa(vm, d, NJ_C_GAMECANVAS))"
    "(((vm->app_painted & 1u) && isa(vm, d, NJ_C_CANVAS)) ||
          ((vm->app_painted & 2u) && isa(vm, d, NJ_C_GAMECANVAS)))"
    [=[#include "nj_midp.h"]=] [=[#include "nj_midp.h"
#include "android_canvas.h"]=]
    "void nj_midp_present(nj_vm *vm)" [=[nj_ref android_canvas(nj_vm *vm) {
    nj_ref cur = nj_midp_current(vm);
    if (!cur || !isa(vm, cur, NJ_C_CANVAS)) return NULL;
    return rget(vm, cur, NJ_C_CANVAS, F_C_BUFFER, D_IMAGE);
}

void nj_midp_present(nj_vm *vm)]=]
    "    video_active = nj_media_video_overlay(vm);"
    [=[    video_active = nj_media_video_overlay(vm);
    if (android_present(vm, video_active)) return;]=]
    "            if (nj_midp_surface(vm, buf, &buf_surf)) {
                nj_gfx blit;"
    [=[            if (!android_present(vm, 0) && nj_midp_surface(vm, buf, &buf_surf)) {
                nj_gfx blit;]=]
    # Graphics state setters never read or write pixels. Keep the journal
    # resident through clip, colour and transform changes.
    # Figures only need the target dimensions and mirror scale. Share
    # target resolution and accounting, skip font, clip and style loads.
    "static int gfx_load(nj_vm *vm," "static int gfx_load_target(nj_vm *vm,"
    "    int tx, ty, cx, cy, cw, ch;

    if (!vm || !g_obj)" "    if (!vm || !g_obj)"
    "    nj_midp_gfx_init(vm, g, s);
    if (vm->port) {"
    [=[    nj_midp_gfx_init(vm, g, s);
    return 1;
}

static int gfx_load_state(nj_vm *vm, nj_ref g_obj, nj_gfx *g, nj_surface *scratch)
{
    int tx, ty, cx, cy, cw, ch;
    if (!gfx_load_target(vm, g_obj, g, scratch)) return 0;
    if (vm->port) {]=]
    "int nj_midp_gfx_load(nj_vm *vm,"
    [=[int android_mascot_setup(nj_vm *vm, nj_ref obj, nj_gfx *g, nj_surface *scratch)
{
    if (!((Runtime *)vm->port->ud)->gpu_canvas) nj_m3g_flush_why(vm, NJ_M3G_FLUSH_GFX);
    return gfx_load_target(vm, obj, g, scratch);
}

int android_mascot_load(nj_vm *vm, nj_ref obj, nj_gfx *g, nj_surface *scratch)
{
    if (((Runtime *)vm->port->ud)->gpu_canvas) return gfx_load_state(vm, obj, g, scratch);
    return gfx_load(vm, obj, g, scratch);
}

int nj_midp_gfx_load(nj_vm *vm,]=]
    "    /* A deferred Graphics3D batch may still be queued for this very surface;
     * any Graphics call can draw over it or read it back. */" ""
    "    nj_m3g_flush_why(vm, NJ_M3G_FLUSH_GFX);" ""
    "/* Write the mutated nj_gfx state back into the Java object. */"
    [=[static int gfx_load(nj_vm *vm, nj_ref obj, nj_gfx *g, nj_surface *scratch)
{
    nj_m3g_flush_why(vm, NJ_M3G_FLUSH_GFX);
    return gfx_load_state(vm, obj, g, scratch);
}

/* Write the mutated nj_gfx state back into the Java object. */]=]
    "NJFN(g_translate)" "#define gfx_load gfx_load_state
NJFN(g_translate)"
    "NJFN(g_drawLine)" "#undef gfx_load
NJFN(g_drawLine)"
    # Only these LCDUI methods exclusively use the accelerator hooks.
    "NJFN(g_fillRect)" [=[static int android_load(nj_vm *vm, nj_ref obj, nj_gfx *g, nj_surface *scratch)
{
    if (!((Runtime *)vm->port->ud)->gpu_canvas) return gfx_load(vm, obj, g, scratch);
    if (!gfx_load_state(vm, obj, g, scratch)) return 0;
    android_accelerate(vm, g);
    return 1;
}
#define gfx_load android_load
NJFN(g_fillRect)]=]
    "NJFN(g_drawRoundRect)" "#undef gfx_load
NJFN(g_drawRoundRect)"
    "NJFN(g_drawString)" "#define gfx_load android_load
NJFN(g_drawString)"
    "    nj_gfx_draw_text(&g," "    android_draw_text(vm, &g,"
    "NJFN(g_drawRGB)" "#undef gfx_load
NJFN(g_drawRGB)"
    # Explicit reads of a Canvas as a source image must see pending HUD draws.
    "    px = nj_midp_image_pixels(vm, img);"
    [=[    if (img == ((Runtime *)vm->port->ud)->gpu_canvas) android_observe(vm);
    px = nj_midp_image_pixels(vm, img);]=]
    "    d = nj_midp_current(vm);
    if (!d) {
        nj_surface_fill(scr,"
    [=[    d = nj_midp_current(vm);
    if (!d || !isa(vm, d, NJ_C_CANVAS)) android_cpu_screen(vm);
    if (!d) {
        nj_surface_fill(scr,]=]
    # Use the Item field for constructors, setLabel, and both renderers.
    [=[NJ_C_GAUGE, "gaLabel", D_STR]=] [=[NJ_C_ITEM, "itLabel", D_STR]=]
    [=[NJ_C_TEXTFIELD, "tfLabel", D_STR]=] [=[NJ_C_ITEM, "itLabel", D_STR]=]
    # Like ART List.setSelectCommand, register explicit selections as screen
    # commands. The implicit default alone does not create a toolbar button.
    [=[    if (!c) {
        return nj_throw(vm, "java/lang/NullPointerException", "command is null");
    }
    if (fget(vm, self, NJ_C_LIST, "lsType", D_INT) != NJ_CHOICE_IMPLICIT) {
        return nj_throw(vm, "java/lang/IllegalStateException",
                        "only an IMPLICIT List has a select command");
    }]=]
    [=[    nj_ref fallback = rgets(vm, NJ_C_LIST, "SELECT_COMMAND", D_CMD);
    nj_ref old = rget(vm, self, NJ_C_LIST, "lsSelect", D_CMD);
    if (old && old != fallback) {
        nj_value remove[2];
        remove[0].r = self;
        remove[1].r = old;
        if (d_removeCommand(vm, th, remove + 1, ret) != NJ_OK) return NJ_ERR;
    }
    if (!c) {
        rput(vm, self, NJ_C_LIST, "lsSelect", D_CMD, fallback);
        return NJ_OK;
    }]=]
    [=[    rput(vm, self, NJ_C_LIST, "lsSelect", D_CMD, c);
    return NJ_OK;]=]
    [=[    rput(vm, self, NJ_C_LIST, "lsSelect", D_CMD, c);
    return d_addCommand(vm, th, args, ret);]=]
    [=[nj_ref sel = rgets(vm, NJ_C_LIST, "SELECT_COMMAND", D_CMD);]=]
    [=[if (fget(vm, d, NJ_C_LIST, "lsType", D_INT) != NJ_CHOICE_IMPLICIT) return 0;
        nj_ref sel = rget(vm, d, NJ_C_LIST, "lsSelect", D_CMD);]=]

    # Put the implicit action and the default Alert dismiss command on the
    # same soft-key bar used for both keyboard and pointer dispatch.
    [=[    *left = *right = NULL;
    if (!arr) {]=]
    [=[    *left = *right = NULL;
    if (isa(vm, displayable, NJ_C_LIST) &&
        fget(vm, displayable, NJ_C_LIST, "lsType", D_INT) == NJ_CHOICE_IMPLICIT)
        *left = rget(vm, displayable, NJ_C_LIST, "lsSelect", D_CMD);
    if (!arr && isa(vm, displayable, NJ_C_ALERT))
        *left = rgets(vm, NJ_C_ALERT, "DISMISS_COMMAND", D_CMD);
    if (!arr) {]=]
    "        if (!c) { continue; }"
    "        if (!c || c == *left) { continue; }"
    [=[    *left = best[0] ? best[0] : best[1];]=]
    [=[    if (*left) {
        *right = best[1] ? best[1] : best[0];
        return;
    }
    *left = best[0] ? best[0] : best[1];]=]
    [=[        return 0;
    }
    return screen_command_activate(vm, d, 0);]=]
    [=[        nj_ref next = rget(vm, nj_midp_display(vm), NJ_C_DISPLAY, F_DISP_ALERT, D_DISPLAY);
        return next && next != d && nj_midp_set_current(vm, next) == NJ_OK;
    }
    return screen_command_activate(vm, d, 0);]=]

    # Hit testing must use the same scroll offset, fonts and ticker as list_render.
    "static void list_render(nj_vm *vm, nj_gfx *g, nj_ref list, ui_frame *uf)"
    [=[// List wraps each row in a private StringItem. A MULTIPLE selection
// belongs to that row, independent of the scrolling/key cursor.
static int ui_multiple(nj_vm *vm, nj_ref list) {
    return fget(vm, list, NJ_C_LIST, "lsType", D_INT) == NJ_CHOICE_MULTIPLE;
}

static nj_ref ui_row(nj_vm *vm, nj_ref list, int index) {
    nj_ref rows = rget(vm, list, NJ_C_FORM, "fmItems", D_ITEMARR);
    return rows && (nj_u4)index < rows->length ? nj_array_get_ref(rows, index) : NULL;
}

static int ui_checked(nj_vm *vm, nj_ref list, int index) {
    nj_ref row = ui_row(vm, list, index);
    return row && fget(vm, row, NJ_C_STRINGITEM, "siSelected", D_BOOL);
}

static void ui_check(nj_vm *vm, nj_ref list, int index, int on) {
    nj_ref row = ui_row(vm, list, index);
    if (row) fput(vm, row, NJ_C_STRINGITEM, "siSelected", D_BOOL, !!on);
}

static int list_scroll(int count, int selected, int rows)
{
    int first = selected - rows / 2;
    if (first > count - rows) first = count - rows;
    return first > 0 ? first : 0;
}

static void list_render(nj_vm *vm, nj_gfx *g, nj_ref list, ui_frame *uf)]=]
    [=[    int maxscroll = (int)n - maxrows;

    if (maxscroll < 0) {
        maxscroll = 0;
    }
    uf->scroll = (int)sel - maxrows / 2;
    if (uf->scroll > maxscroll) { uf->scroll = maxscroll; }
    if (uf->scroll < 0) { uf->scroll = 0; }]=]
    [=[    uf->scroll = list_scroll(n, sel, maxrows);]=]
    # Reuse the Displayable command vector for Item commands as well.
    [=[    FLD("itCmdType",     D_INT,   0),]=]
    [=[    FLD("itCmdType",     D_INT,   0),
    FLD("itCommands", D_VECTOR, 0),]=]
    "    return rget(vm, displayable, NJ_C_DISPLAYABLE, F_D_COMMANDS, D_VECTOR);"
    [=[    if (isa(vm, displayable, NJ_C_ITEM))
        return rget(vm, displayable, NJ_C_ITEM, "itCommands", D_VECTOR);
    return rget(vm, displayable, NJ_C_DISPLAYABLE, F_D_COMMANDS, D_VECTOR);]=]
    "    rput(vm, displayable, NJ_C_DISPLAYABLE, F_D_COMMANDS, D_VECTOR, v);"
    [=[    if (isa(vm, displayable, NJ_C_ITEM))
        rput(vm, displayable, NJ_C_ITEM, "itCommands", D_VECTOR, v);
    else rput(vm, displayable, NJ_C_DISPLAYABLE, F_D_COMMANDS, D_VECTOR, v);]=]
    "    v = cmd_vector_for(vm, self);"
    [=[    int count = cmd_count(vm, self);
    for (int i = 0; i < count; ++i)
        if (cmd_at(vm, self, i) == c) return NJ_OK;
    v = cmd_vector_for(vm, self);]=]
    [=[    fput(vm, self, NJ_C_ITEM, "itCmdType", D_INT, t);
    return NJ_OK;]=]
    [=[    fput(vm, self, NJ_C_ITEM, "itCmdType", D_INT, t);
    return d_addCommand(vm, th, args, ret);]=]
    [=[    rput(vm, self, NJ_C_ITEM, "itDefaultCmd", D_CMD, c);
    return NJ_OK;]=]
    [=[    rput(vm, self, NJ_C_ITEM, "itDefaultCmd", D_CMD, c);
    return c ? item_addCommand(vm, th, args, ret) : NJ_OK;]=]
    [=[NJFN(item_removeCommand)
{
    NJ_UNUSED(args);
    return NJ_OK;]=]
    [=[NJFN(item_removeCommand)
{
    nj_ref it = NJ_THIS(args);
    if (NJ_ARG_REF(args, 0) == rget(vm, it, NJ_C_ITEM, "itDefaultCmd", D_CMD))
        rput(vm, it, NJ_C_ITEM, "itDefaultCmd", D_CMD, NULL);
    return d_removeCommand(vm, th, args, ret);]=]
    [=[    rput(vm, self, NJ_C_STRINGITEM, "siCmd", D_CMD, c);
    return NJ_OK;]=]
    [=[    rput(vm, self, NJ_C_STRINGITEM, "siCmd", D_CMD, c);
    return item_addCommand(vm, th, args, ret);]=]
    [=[        rput(vm, self, NJ_C_STRINGITEM, "siCmd", D_CMD, NULL);
    }
    return NJ_OK;]=]
    [=[        rput(vm, self, NJ_C_STRINGITEM, "siCmd", D_CMD, NULL);
    }
    return item_removeCommand(vm, th, args, ret);]=]
    [=[    fput(vm, self, NJ_C_DATEFIELD, "dfInputMode", D_INT, t);]=]
    [=[    if (t < 1 || t > 3) return nj_throw(vm, "java/lang/IllegalArgumentException", "invalid date mode");
    fput(vm, self, NJ_C_DATEFIELD, "dfMode", D_INT, t);]=]
    [=[    ret->i = fget(vm, NJ_THIS(args), NJ_C_DATEFIELD, "dfInputMode", D_INT);]=]
    [=[    ret->i = fget(vm, NJ_THIS(args), NJ_C_DATEFIELD, "dfMode", D_INT);]=]
    [=[    FLD("siText", D_STR, 0),]=]
    [=[    FLD("siText", D_STR, 0),
    FLD("siSelected", D_BOOL, 0),]=]
    [=[    ret->i = fget(vm, NJ_THIS(args), NJ_C_LIST, "lsIndex", D_INT);]=]
    [=[    ret->i = ui_multiple(vm, NJ_THIS(args)) ||
        !fget(vm, NJ_THIS(args), NJ_C_LIST, "lsCount", D_INT) ? -1 :
        fget(vm, NJ_THIS(args), NJ_C_LIST, "lsIndex", D_INT);]=]
    [=[    fput(vm, self, NJ_C_LIST, "lsIndex", D_INT, at);]=]
    [=[    if (ui_multiple(vm, self)) ui_check(vm, self, at, 1);
    else fput(vm, self, NJ_C_LIST, "lsIndex", D_INT, at);]=]
    [=[    if (!on) {
        return NJ_OK;
    }
    if (at < 0 || at >= fget(vm, self, NJ_C_LIST, "lsCount", D_INT)) {]=]
    [=[    if (!on && at >= 0 && at < fget(vm, self, NJ_C_LIST, "lsCount", D_INT)) {
        if (ui_multiple(vm, self)) ui_check(vm, self, at, 0);
        return NJ_OK;
    }
    if (at < 0 || at >= fget(vm, self, NJ_C_LIST, "lsCount", D_INT)) {]=]
    [=[    /* List items carry no per-element flag of their own; the cursor is the
     * selection (MIDP keeps this consistent for all three list types). */
    ret->i = (at == fget(vm, self, NJ_C_LIST, "lsIndex", D_INT)) ? 1 : 0;]=]
    [=[    ret->i = ui_multiple(vm, self) ? ui_checked(vm, self, at) :
             at == fget(vm, self, NJ_C_LIST, "lsIndex", D_INT);]=]
    [=[    for (i = 0; i < n && (nj_u4)i < flags->length; i++) {
        if (flags->u.bytes[i]) {
            fput(vm, self, NJ_C_LIST, "lsIndex", D_INT, i);]=]
    [=[    if (flags->length < (nj_u4)n)
        return nj_throw(vm, "java/lang/IllegalArgumentException", "short flag array");
    if (ui_multiple(vm, self)) {
        for (i = 0; i < n; ++i) ui_check(vm, self, i, flags->u.bytes[i]);
        return NJ_OK;
    }
    if (n > 0) fput(vm, self, NJ_C_LIST, "lsIndex", D_INT, 0);
    for (i = 0; i < n; ++i) {
        if (flags->u.bytes[i]) {
            fput(vm, self, NJ_C_LIST, "lsIndex", D_INT, i);]=]
    [=[    for (i = 0; i < n && (nj_u4)i < flags->length; i++) {
        int on = (i == fget(vm, self, NJ_C_LIST, "lsIndex", D_INT)) ? 1 : 0;]=]
    [=[    if (flags->length < (nj_u4)n)
        return nj_throw(vm, "java/lang/IllegalArgumentException", "short flag array");
    if (flags->length > (nj_u4)n) memset(flags->u.bytes + n, 0, flags->length - n);
    for (i = 0; i < n; ++i) {
        int on = ui_multiple(vm, self) ? ui_checked(vm, self, i) :
                 i == fget(vm, self, NJ_C_LIST, "lsIndex", D_INT);]=]
    "        /* For an IMPLICIT List the select action is the List's own command. */"
    [=[        if (ui_multiple(vm, d)) {
            int i = fget(vm, d, NJ_C_LIST, "lsIndex", D_INT);
            ui_check(vm, d, i, !ui_checked(vm, d, i));
            nj_midp_repaint(vm);
            return 1;
        }
        /* For an IMPLICIT List the select action is the List's own command. */]=]
    "        ui_row_text(vm, g, uf->font, s, tx, sy + 1,"
    [=[        if (ui_multiple(vm, list)) {
            if (ui_checked(vm, list, i)) {
                nj_gfx_set_color(g, UI_DIM);
                nj_gfx_fill_rect(g, tx, sy + row / 2 - 3, 6, 6);
            }
            tx += 10;
        }
        ui_row_text(vm, g, uf->font, s, tx, sy + 1,]=]
    "static int nj_midp_pointer_inner(nj_vm *vm, int x, int y, int kind);"
    [=[#include "android_lcdui.h"
static int nj_midp_pointer_inner(nj_vm *vm, int x, int y, int kind);]=]
    "            /* A new screen must not inherit the previous game's flush rate. */"
    [=[            vm->ptr_owner_plus1 = 0;
            ((Runtime *)vm->port->ud)->screen_id++;
            /* A new screen must not inherit the previous game's flush rate. */]=]
    "    /* Built-in editors must focus the row under the finger."
    [=[    int handled = screen_pointer(vm, d, x, y, kind);
    if (handled >= 0) return handled;
    /* Built-in editors must focus the row under the finger.]=])

# Loader.load(String) may refer directly to a texture. Reuse the existing
# external-image path and return the single Image2D as an Object3D array.
# The last list at releaseTarget still tests and writes D24, but the next
# bind invalidates it. Only intermediate lists need a second pass to export Z.
file(READ "${nano}/src/port/gles2/nj_gfx_triangles_gles2.inc" triangles)
adapt_builtin(port/gles2/nj_gfx_gles2
    "typedef struct texture_storage {" "typedef struct texture_storage { unsigned serial; int opaque;"
    "    storage->width = w; storage->height = h; storage->format = format;"
    [=[    if (!reuse) storage->serial = ++s->serial;
    storage->width = w; storage->height = h; storage->format = format;]=]
    "struct nj_gles2 {" [=[#define ANDROID_OVERLAYS 8
struct nj_gles2 {
    int discard_depth, opaque;
    unsigned serial, swaps, copies;
    unsigned readbacks, sprite_hits, sprite_uploads, clears, border_bytes;
    struct overlay_slot {
        GLuint texture;
        texture_storage storage;
        nj_u1 *rgba;
        size_t capacity;
    } overlays[ANDROID_OVERLAYS + 1];
    unsigned next_overlay;
    nj_u1 *border;
    size_t border_capacity;
    int border_x, border_y, border_w, border_h;]=]
    "triangles_abandon(s); free(s->upload);" [=[triangles_abandon(s);
        for (unsigned i = 0; i <= ANDROID_OVERLAYS; ++i) free(s->overlays[i].rgba);
        free(s->border);
        free(s->upload);]=]
    "    s->gl.DeleteTextures(1, &s->source);" [=[    for (unsigned i = 0; i <= ANDROID_OVERLAYS; ++i)
        s->gl.DeleteTextures(1, &s->overlays[i].texture);
    s->gl.DeleteTextures(1, &s->source);]=]
    [=[#include "nj_gfx_triangles_gles2.inc"]=]
    "${triangles}
int android_last_begin(void *ud, const nj_gfx_triangles_session *session) {
    nj_gles2 *s = ud;
    s->discard_depth = 1;
    int rc = nj_gles2_triangles_begin(ud, session);
    s->discard_depth = 0;
    return rc;
}
int android_last_list(void *ud, const nj_gfx_triangles_list *list, nj_u4 *submitted) {
    nj_gles2 *s = ud;
    s->discard_depth = 1;
    int rc = nj_gles2_triangles_list_trusted(ud, list, submitted);
    s->discard_depth = 0;
    return rc;
}"
    # Count actual pixel transfers, excluding the one-time D24 capability test.
    "s->gl.ReadPixels(0,0,x1-x0" "s->readbacks++;s->gl.ReadPixels(0,0,x1-x0"
    "s->gl.ReadPixels(x-s->tri_session_x" "s->readbacks++;s->gl.ReadPixels(x-s->tri_session_x"
    "s->gl.ReadPixels(f->x0" "s->readbacks++;s->gl.ReadPixels(f->x0"
    # The release session and stateless path share one streamed vertex buffer.
    "    GLuint *textures;" [=[    GLuint *textures, vertex_buffer;
    nj_u1 *texels;
    size_t texel_capacity;
    int texels_valid;]=]
    "    if (t->seed_program) s->gl.DeleteProgram"
    [=[    if (t->vertex_buffer) s->gl.DeleteBuffers(1, &t->vertex_buffer);
    t->vertex_buffer = 0;
    if (t->seed_program) s->gl.DeleteProgram]=]
    "        free(s->geometry->textures);" [=[        triangle_state *t = s->geometry;
        free(t->views); free(t->indices); free(t->table); free(t->offsets);
        free(t->texels);
        free(s->geometry->textures);]=]
    "static int triangles_run(" [=[#include "android_resident.h"
static int triangles_run(]=]
    "    triangle_arrays(s,1);arrays=1;
    SESS_MARK(vbuf);"
    [=[    if (!android_vertices(s,base+total)) goto finish;
    arrays=1;
    if (s->discard_depth) any_write = 0;
    SESS_MARK(vbuf);]=]
    "    triangle_arrays(s,1);arrays=1;"
    [=[    if (!android_vertices(s,total)) goto finish;
    arrays=1;]=]
    # The journal copies textures. Only skip an upload for a byte-exact
    # match in a slot whose dimensions and format were reused.
    "Borrowed bytes are uploaded every call." "Unchanged slots retain their texels."
    "    for(i=0;i<n;++i) {
        const triangle_view *v=views+i;
        if(!t->textures[i])return 0;"
    [=[    int matches = reuse && t->texels_valid;
    t->texels_valid = 0;
    if (n && !reserve(&t->texels, &t->texel_capacity, sum * 4)) return 0;
    size_t offset = 0;
    for(i=0;i<n;++i) {
        const triangle_view *v=views+i;
        if(!t->textures[i])return 0;
        size_t bytes = (size_t)v->width * v->height * v->bpp;
        nj_u1 *last = t->texels + offset;
        offset += bytes;
        if (matches && !memcmp(last, v->pixels, bytes)) continue;
        memcpy(last, v->pixels, bytes);
        // Only changed RGBA slots need their alpha checked.
        t->slot_storage[i].opaque = 1;
        if (v->bpp == 4) {
            for (size_t k = 3; k < bytes; k += 4) {
                if (last[k] == 255) continue;
                t->slot_storage[i].opaque = 0;
                break;
            }
        }]=]
    # Reset at every pass. Texture changes still bind the actual slot
    # and its filter. Reuse only the remaining program and blend state.
    "    s->gl.Uniform1i(t->textured,m->texture!=NULL);" ""
    "static void triangle_material(nj_gles2 *s,const nj_gfx_triangle_cmd *m,GLuint tex,int depth_pass)"
    "static void triangle_material(nj_gles2 *s,const nj_gfx_triangle_cmd *m,GLuint tex,int depth_pass,
                              const nj_gfx_triangle_cmd *prev)"
    "    int sharp = m->filter == NJ_GFX_FILTER_SHARP;"
    [=[    if (prev && prev->texture && m->texture) {
        nj_gfx_triangle_cmd state = *prev;
        state.texture = m->texture;
        if (m->filter != NJ_GFX_FILTER_SHARP) {
            state.texture_width = m->texture_width;
            state.texture_height = m->texture_height;
        }
        if (triangle_same(m, &state)) return;
    }
    s->gl.Uniform1i(t->textured,m->texture!=NULL);
    int sharp = m->filter == NJ_GFX_FILTER_SHARP;]=]
    "        s->gl.Uniform1i(t->pass,pass);"
    "        const nj_gfx_triangle_cmd *prev = NULL;
        s->gl.Uniform1i(t->pass,pass);"
    # A replace blend can make the LCD translucent. Keep the original
    # force-opaque copy when we cannot prove the attachment is opaque.
    "            out->color[3]=(GLfloat)(v->color>>24)/255.0f;"
    [=[            if ((v->color >> 24) != 255) s->opaque = 0;
            out->color[3]=(GLfloat)(v->color>>24)/255.0f;]=]
    "                triangle_material(s,m,m->texture?t->textures[indices[flat]]:0,pass);"
    [=[                if (s->opaque && m->alpha_write && m->blend == 68 && m->alpha_threshold < 255 &&
                    m->texture && m->texture_function != 226 && !t->slot_storage[indices[flat]].opaque)
                    s->opaque = 0;
                triangle_material(s,m,m->texture?t->textures[indices[flat]]:0,pass,prev);
                prev = m;]=]
    "    *nviews=n;return clean_errors(s);" [=[    *nviews=n;
    t->texels_valid = clean_errors(s);
    return t->texels_valid;]=]
    "    texture(s,m->texture?tex:s->source);"
    "    s->gl.BindTexture(GL_TEXTURE_2D,m->texture?tex:s->source);"
    "    if(!have||x1<=x0||y1<=y0)return decline(s);"
    [=[    if(!have||x1<=x0||y1<=y0)return decline(s);
    if (s->discard_depth) any_write = 0;]=]
    "        for(i=0;i<(nj_u4)(y1-y0);++i)for(j=0;j<(nj_u4)(x1-x0);++j) {
            nj_u4 c=nj_surface_get(surf,x0+(int)j,y0+(int)i);"
    [=[        if (surf->format == NJ_PIXFMT_ARGB8888) {
            android_stage_color(s, surf, x0, y0, x1-x0, y1-y0);
        } else for(i=0;i<(nj_u4)(y1-y0);++i)for(j=0;j<(nj_u4)(x1-x0);++j) {
            nj_u4 c=nj_surface_get(surf,x0+(int)j,y0+(int)i);]=]
    "    for(i=0;i<(nj_u4)h;++i)for(j=0;j<(nj_u4)w;++j) {
        nj_u4 c=nj_surface_get(surf,x+(int)j,y+(int)i);"
    [=[    s->opaque = 0;
    if (surf->format == NJ_PIXFMT_ARGB8888) {
        if (s->discard_depth && android_solid_clear(s, surf, x, y, w, h, depth, stride))
            return clean_errors(s) && current(s);
        android_stage_color(s, surf, x, y, w, h);
    } else for(i=0;i<(nj_u4)h;++i)for(j=0;j<(nj_u4)w;++j) {
        nj_u4 c=nj_surface_get(surf,x+(int)j,y+(int)i);]=]
    # Session depth keys are big-endian RGBA, with a possibly padded input.
    [=[    for(i=0;i<(nj_u4)h;++i)for(j=0;j<(nj_u4)w;++j) {
        nj_u4 key=depth?(nj_u4)depth[(size_t)(y+(int)i)*(size_t)stride+
                                    (size_t)(x+(int)j)]:0;
        pack_key(s->upload+((size_t)i*(size_t)w+(size_t)j)*4u,key);
    }]=]
    [=[    if (!depth) memset(s->upload, 0, (size_t)w*h*4);
    else for (int row = 0; row < h; ++row) {
        const nj_s4 *src = depth + (size_t)(y+row)*stride + x;
        nj_u1 *restrict dst = s->upload + (size_t)row*w*4;
        for (int col = 0; col < w; ++col) {
            nj_u4 key = __builtin_bswap32((nj_u4)src[col]);
            memcpy(dst+4*col, &key, sizeof(key));
        }
    }]=]
    # Only releaseTarget starts a session. Intermediate flushes still use
    # the two-pass stateless path when software needs the depth values.
    "    if(!s->tri_session_fbo) {" "    if (!s->discard_depth) {
    if(!s->tri_session_fbo) {"
    "    SESS_MARK(setup);" "    }
    SESS_MARK(setup);"
    "    /* Same depth values again, this time packing"
    [=[    if (s->discard_depth) return clean_errors(s) && current(s);
    /* Same depth values again, this time packing]=]
    "    if(!texture_upload(s,&s->target_storage,w,h,GL_RGBA,s->upload))return 0;"
    [=[    if(!texture_upload(s,&s->target_storage,w,h,GL_RGBA,s->upload))return 0;
    if (s->discard_depth && android_depth_clear(depth, stride, x, y, w, h)) {
        s->gl.DepthMask(GL_TRUE);
        s->gl.ClearDepthf(1.0f);
        s->gl.Clear(GL_DEPTH_BUFFER_BIT);
        return clean_errors(s) && current(s);
    }]=]
    # Full ARGB seed preserves even the gaps between packet rectangles.
    "    for(rect=0;rect<s->tri_session_nrects;++rect) {"
    [=[    if (!s->tri_session_write && surf->format == NJ_PIXFMT_ARGB8888) {
        commit_rgba(surf,x,y,w,h,s->readback,w);
    } else for(rect=0;rect<s->tri_session_nrects;++rect) {]=])


adapt_builtin(midp/nj_lib_m3g
    # jr_setup asks for the same declared fields on every mesh. Give
    # each literal lookup its own VM-local slot, never cache guest values.
    "static int jr_setup(nj_vm *vm,"
    [=[static inline nj_field *android_mesh_field(nj_vm *vm, const char *cls,
                                            const char *name, const char *desc, unsigned i)
{
    Runtime *rt = vm->port->ud;
    if (!rt->mesh_fields[i]) rt->mesh_fields[i] = m3g_fof(vm, cls, name, desc);
    return rt->mesh_fields[i];
}
enum { android_mesh_base = __COUNTER__ + 1 };
#define m3g_fof(vm, cls, name, desc) android_mesh_field(vm, "" cls, "" name, "" desc, __COUNTER__ - android_mesh_base)
static int jr_setup(nj_vm *vm,]=]
    "static void jr_draw_walk(m3g_jr *r)"
    [=[#undef m3g_fof
_Static_assert(__COUNTER__ - android_mesh_base <= sizeof(((Runtime *)0)->mesh_fields) / sizeof(nj_field *),
               "Too many mesh field sites");
static void jr_draw_walk(m3g_jr *r)]=]
    # The collector owns its writable commands until append succeeds.
    # Reserve all texture storage before patching any command for replay.
    "c->capacity ? c->capacity * 2u : 128u"
    "c->capacity ? c->capacity * 2u : (r->icount > 96 ? 128u : 16u)"
    "m3g_journal_append(m3g_jr *r, const nj_gfx_triangles *p)"
    "m3g_journal_append(m3g_jr *r, const nj_gfx_triangles *p, nj_gfx_triangle_cmd *copy)"
    "m3g_journal_append(r, p);" "m3g_journal_append(r, p, copy);"
    "    nj_gfx_triangle_cmd *copy;
    nj_u4 i, k, new_tex = 0;" "    nj_u4 i, k, new_tex = 0;"
    [=[    copy = (nj_gfx_triangle_cmd *)nj_host_alloc(
        vm, (nj_size)p->count * sizeof(*copy));
    if (!copy) return 0;
    memset(copy, 0, (nj_size)p->count * sizeof(*copy));
    memcpy(copy, p->triangles, (nj_size)p->count * sizeof(*copy));]=] ""
    "m3g_journal_append(r, &packet)" "m3g_journal_append(r, &packet, c.triangles)"
    [=[                    /* The journal copied the commands; release the collector's
                     * array or every queued batch leaks one command block. */
                    nj_host_free(r->vm, c.triangles);]=]
    "                    /* Command storage now belongs to the journal. */"
    [=[#include "nj_midp.h"]=] [=[#include "nj_midp.h"
#include "android_canvas.h"]=]
    "    m3g_flush_dbg_count(why," [=[    if (why == NJ_M3G_FLUSH_GFX || why == NJ_M3G_FLUSH_READBACK ||
        why == NJ_M3G_FLUSH_SURF || why == NJ_M3G_FLUSH_OBSERVER)
        android_observe(vm);
    m3g_flush_dbg_count(why,]=]
    "        int bpp = surface->format == NJ_PIXFMT_RGB565 ? 2 :"
    [=[        android_clear(vm, surface, x0, y0, x1, y1);
        int bpp = surface->format == NJ_PIXFMT_RGB565 ? 2 :]=]
    # The viewport is already captured in each packet.
    "    nj_m3g_pump(vm);    /* queued packets already carry their own clip rect */" ""
    # Unset Texture2D wrap fields are zero. Match the software sampler's
    # default REPEAT before validating the native packet.
    "    t->wrap_s = sw->wrap_s;
    t->wrap_t = sw->wrap_t;"
    "    t->wrap_s = sw->wrap_s ? sw->wrap_s : 241;
    t->wrap_t = sw->wrap_t ? sw->wrap_t : 241;"
    [=[    nj_m3g_pump(vm);
#if NJ_ENABLE_FSR2]=]
    [=[    extern void android_m3g_release(nj_vm *vm);
    android_m3g_release(vm);
#if NJ_ENABLE_FSR2]=]
    "    int hd = 0;
    if (r->vm->render_quality.scale"
    [=[    extern void android_m3g_begin(nj_vm *vm);
    android_observe(r->vm);
    if (!r->vm->port->gfx_triangles) android_m3g_begin(r->vm);
    int hd = 0;
    if (r->vm->render_quality.scale]=]
    "static nj_u4 sw_span_flat_texargb("
    [=[#include "android_span.h"
static nj_u4 sw_span_flat_texargb(]=]
    [=[    const int fog_here = fog_state;

    if (!st_outer) {]=]
    [=[    const int fog_here = fog_state;

    // Match sw_near_texel's non-CLAMP default, including unset wrap fields.
    if (st_outer && sw->wrap_s != 240 && sw->wrap_t != 240 && bpp4 &&
        sw->texfunc == 228 && (flat >> 24) == 255 && !sw->athresh && !sw->fog &&
        !fog_here && dtest && dwrite && (sw->blend == 68 || (sw->blend == 64 && awrite)))
        return android_repeat_span(p);

    if (!st_outer) {]=]
    # ARM64 floor rounds in one instruction. Keep the upper-edge correction
    # for tiny negative coordinates that round back to 1.0f.
    [=[fs = s - (float)(nj_s4)s;
        if (fs < 0.0f) { fs += 1.0f; }]=] "fs = s - floorf(s);"
    [=[ft = t - (float)(nj_s4)t;
        if (ft < 0.0f) { ft += 1.0f; }]=] "ft = t - floorf(t);"
    [=[nj_status st = m3g_build_objects(vm, (const nj_u1 *)data, len, cname, ret);]=]
    [=[if ((len >= 8 && !memcmp(data, "\211PNG\r\n\032\n", 8)) ||
            (len >= 2 && !memcmp(data, "\377\330", 2))) {
            nj_host_free(vm, data);
            nj_ref image;
            nj_status st = m3g_external_image(vm, NULL, cname, &image);
            if (st != NJ_OK) return st;
            nj_u4 mark = nj_root_mark(vm);
            nj_root(vm, image);
            ret->r = nj_object_array_new(vm, NJ_C_O3D, 1);
            if (ret->r) nj_array_set_ref(ret->r, 0, image);
            nj_root_release(vm, mark);
            return ret->r ? NJ_OK : nj_throw_oom(vm);
        }
        nj_status st = m3g_build_objects(vm, (const nj_u1 *)data, len, cname, ret);]=]

    # A MorphingMesh extends Mesh with a count and (VertexBuffer, weight)
    # pairs. Keep the references contiguous for the root scan, and the float
    # bits in the unused tail of refs, as in the VertexBuffer decoder.
    "case NJ_M3G_T_MESH:"
    [=[case 15u: /* MorphingMesh */
    case NJ_M3G_T_MESH:]=]
    [=[len == base + 14u + 8u * nsub) {]=]
    [=[len >= base + 14u + 8u * nsub) {
                    nj_u4 end = base + 14u + 8u * nsub;
                    nj_u4 targets = 0;
                    if (type == 15u) {
                        if (len - end < 4u) break;
                        targets = le32(data + end);
                        if (targets > NJ_M3G_MAX_REFS / 2u - nsub ||
                            len - end != 4u + targets * 8u) break;
                    } else if (end != len) break;]=]
    [=[out->nrefs = 2u * nsub;
                        out->decoded = 1u;]=]
    [=[out->nrefs = 2u * nsub;
                        out->c = targets;
                        for (k = 0; k < targets; k++) {
                            out->refs[out->nrefs++] = le32(data + end + 4u + k * 8u);
                            out->refs[NJ_M3G_MAX_REFS - 1u - k] = le32(data + end + 8u + k * 8u);
                        }
                        out->decoded = 1u;]=]
    "objs[i].type != NJ_M3G_T_MESH &&"
    "objs[i].type != NJ_M3G_T_MESH && objs[i].type != 15u &&"
    "objs[i].type == NJ_M3G_T_MESH ||"
    "objs[i].type == NJ_M3G_T_MESH || objs[i].type == 15u ||"
    [=[        if (objs[i].type == NJ_M3G_T_SKINNED_MESH) {
            const nj_m3g_fields *f]=]
    [=[        if (objs[i].type == 15u) {
            const nj_m3g_fields *f = &objs[i].fields;
            nj_ref targets = nj_object_array_new(vm, NJ_C_VBUF, f->c);
            if (!targets) return nj_throw_oom(vm);
            nj_rput(vm, mesh, m3g_fof(vm, NJ_C_MORPH, "_nj_morphs", "[L" NJ_C_VBUF ";"), targets);
            nj_ref weights = nj_array_new(vm, "F", f->c);
            if (!weights) return nj_throw_oom(vm);
            nj_rput(vm, mesh, m3g_fof(vm, NJ_C_MORPH, "_nj_weights", "[F"), weights);
            nj_iput(vm, mesh, m3g_fof(vm, NJ_C_MORPH, "_nj_nmorph", "I"), f->c);
            for (k = 0; k < f->c; k++) {
                nj_array_set_ref(targets, k, m3g_resolve_ref(vm, arr, nobj, mesh,
                    f->refs[2u * nsub + k], mode));
                memcpy((float *)nj_array_data(weights) + k, &f->refs[NJ_M3G_MAX_REFS - 1u - k], 4);
            }
        }
        if (objs[i].type == NJ_M3G_T_SKINNED_MESH) {
            const nj_m3g_fields *f]=]

    # Match the ART loader: emit unreferenced objects in file order.
    [=[        if (world) {
            nj_array_set_ref(roots, at++, nj_array_get_ref(arr, world));
        }]=] ""
    "if (!o || i + 1u == world || (!fallback" "if (!o || (!fallback"

    # GL_COLOR_MATERIAL replaces both ambient and diffuse with vertex
    # colour. Start the software renderer's modulation from white.
    [=[if (vr > 0.0f || vg > 0.0f || vb > 0.0f) {
            mod[0] = vr; mod[1] = vg; mod[2] = vb;
        }]=]
    [=[mod[0] = vr; mod[1] = vg; mod[2] = vb;]=]
    [=[r.lit = (mat != 0 && r.nrm != NULL && r.ncomp >= 3 && r.nlights > 0);]=]
    [=[r.lit = (mat != 0 && r.nrm != NULL && r.ncomp >= 3 && r.nlights > 0);
    if (r.lit && r.vcolor) r.amb = r.dif = 0xffffffffu;]=])

# Keep the guest Player and the original encoded clip in the arena. The
# existing platform player pump handles completion and finite loop counts.
adapt_builtin(midp/nj_lib_media
    # audio_start already passes the muted/initial level. Repeating the
    # volume call here would wait for the sound effect to finish preparing.
    [=[            if (vm->port->midi_volume) {
                vm->port->midi_volume(vm->port->ud, mh,
                                      (int)r_i(vm, self, F_P_VOLUME));
            }]=]
    [=[            /* Initial volume is part of audio_start. */]=]
    # Android needs the WAV header, so bypass the PCM-only fast path.
    "nj_ref spcm = wav_stream_try(vm, in, &wi);"
    "nj_ref spcm = NULL;"
    [=[    if (!wav_parse(barray_bytes(data), barray_len(data), &wi)) {]=]
    [=[    const char *format = sniff_media(barray_bytes(data), barray_len(data));
    int midi = !strcmp(format, "MIDI");
    if (midi || !strcmp(format, "AMR") || !strcmp(format, "AMR-WB") ||
        (barray_len(data) >= 12 && !memcmp(barray_bytes(data), "RIFF", 4) &&
         !memcmp(barray_bytes(data) + 8, "WAVE", 4))) {
        w_r(vm, p, F_P_DATA, "[B", data);
        w_z(vm, p, F_P_PLAT, 1);
        w_z(vm, p, F_P_MIDIK, midi);
        if (wav_parse(barray_bytes(data), barray_len(data), &wi) && wi.rate > 0)
            w_j(vm, p, F_P_DURATION, (nj_s8)wi.frames * 1000000LL / wi.rate);
        nj_root_release(vm, mark);
        ret->r = p;
        return NJ_OK;
    }
    if (!wav_parse(barray_bytes(data), barray_len(data), &wi)) {]=]
    [=[static void *midi_handle(nj_vm *vm, nj_ref player)
{]=]
    [=[#include "android_media.h"
static void *midi_handle(nj_vm *vm, nj_ref player)
{
    if (r_z(vm, player, F_P_PLAT)) return player;]=]
    [=[            (void)media_register(vm, self);
        } else {
            return nj_throw(vm, NJ_C_MEXC, "MIDI output unavailable");]=]
    [=[            if (!media_register(vm, self)) {
                audio_stop(vm->port->ud, self);
                return nj_throw_oom(vm);
            }
        } else {
            return nj_throw(vm, NJ_C_MEXC, "Android audio unavailable");]=]
    [=[    media_midi_release(vm, self);]=]
    [=[    /* stop already released the backend; keep the encoded source for realize. */]=]
    [=[            int native_song = r_z(vm, player, F_P_STREAM) ||]=]
    [=[            if (r_z(vm, player, F_P_PLAT)) {
                w_z(vm, player, F_P_OPEN, 0);
                return;
            }
            int native_song = r_z(vm, player, F_P_STREAM) ||]=]
    [=[    /* Muting is not silence-by-volume:]=]
    [=[    if (r_z(vm, self, F_P_PLAT)) audio_volume(vm->port->ud, self, 0);
    /* Muting is not silence-by-volume:]=])

adapt_builtin(core/nj_save
    # GC folds the unallocated tail into the free list. Reuse the preflight
    # walk's unused count output to capture the end of the last allocated
    # block. Keep interior holes, object offsets and heap capacity unchanged.
    "nj_u4 *out_count)" "nj_size *image_end)"
    "nj_u4 count = 0u;" "nj_size last_end = 0u;"
    "            count++;" "            last_end = (nj_size)(p - vm->heap.base) + sz;"
    [=[if (out_count) {
        *out_count = count;]=]
    [=[if (image_end) {
        *image_end = last_end;]=]
    "nj_u4 objects = 0u;" "nj_size image_size = 0u;"
    "arena_walk(vm, NULL, NULL, &objects);" "arena_walk(vm, NULL, NULL, &image_size);"
    "nj_u8 midlet_ms)" "nj_u8 midlet_ms, nj_size image_size)"
    "save_header(hdr, vm, abi, arena_crc, midlet_ms);"
    "save_header(hdr, vm, abi, arena_crc, midlet_ms, image_size);"
    "put_u64(h + 32, (nj_u8)vm->heap.bump);" "put_u64(h + 32, (nj_u8)image_size);"
    "nj_crc_update(0u, vm->heap.base, vm->heap.bump)" "nj_crc_update(0u, vm->heap.base, image_size)"
    "sw_body(w, vm->heap.base, vm->heap.bump)" "sw_body(w, vm->heap.base, image_size)"

    # Use Android's IEEE CRC32 for bulk data. Keep tiny field writes inline.
    "static const nj_u4 nj_crc_nibble[16] = {"
    [=[#include <zlib.h>
static const nj_u4 nj_crc_nibble[16] = {]=]
    "    crc = ~crc;"
    [=[    if (n >= 64) return (nj_u4)crc32(crc, p, n);
    crc = ~crc;]=]

    [=[    /* Playback resources are deliberately not part of a snapshot. */
    vm->media_players = NULL;]=]
    [=[    /* The registry holds guest Players only. Output opens on the next frame. */]=])

# Match the ART Micro3D v3 surface using the pinned renderer and guest objects.
# Independent palette loads can overlap on ARM64. Keep the original
# fixed-point address calculation and scalar tail for short rows.
adapt_builtin(midp/nj_mascot_raster
    # Capture the original clipped, rounded edges before walking any pixels.
    "typedef struct mr_coverage {" "typedef struct mr_coverage {
    nj_s4 *segments;
    int palette;"
    "static void mr_triangle(nj_surface *dst,"
    "static inline __attribute__((always_inline)) void mr_triangle(nj_surface *dst,"
    "                    if (left_first) {
                        mr_fill_segment(&st,"
    [=[                    if (coverage && coverage->segments) {
                        // Mirror mr_fill_segment's one-subpixel seam correction.
                        nj_s4 du = left_first ? du_start : du_end;
                        nj_s4 dv = left_first ? dv_start : dv_end;
                        nj_s4 ds = left_first ? ds_start : ds_end;
                        nj_s4 info = has_tex ? tex->width_bit | ((st.key_idx == 0) << 4)
                                               | (st.tex_shaded << 5) : 0;
                        // Clipped queue Y coordinates are nonnegative signed shorts.
                        // Pack two rows and use palette zero to denote a flat colour.
                        nj_s4 segment[16] = {
                            left_first ? x_start : x_end, left_first ? dx_start : dx_end,
                            left_first ? x_end : x_start, left_first ? dx_end : dx_start,
                            has_tex ? (left_first ? u_start : u_end) + (du > 0) - (du < 0)
                                    : mr_flat_color(st.color, st.flat_shade),
                            (left_first ? v_start : v_end) + (dv > 0) - (dv < 0),
                            smooth ? (left_first ? s_start : s_end) + (ds > 0) - (ds < 0) : st.flat_shade,
                            y_start | (y_draw << 16),
                            du_across, dv_across, ds_across,
                            info | (blend << 6) | ((coverage->palette + 1) << 8),
                            du, dv, ds, has_tex ? tex->len_mask : 0
                        };
                        memcpy(coverage->segments + 16*coverage->any++, segment, sizeof(segment));
                    } else if (left_first) {
                        mr_fill_segment(&st,]=]
    "void nj_mascot_raster_triangle(nj_surface *dst,"
    [=[int android_mascot_edges(nj_surface *dst, int x1, int y1, int x2, int y2,
                         const nj_mascot_vertex *v, nj_u4 color, const nj_mascot_texture *tex,
                         int flags, int blend, int palette, nj_s4 *segments)
{
    mr_coverage capture = {.segments=segments, .palette=palette};
    if (flags == NJ_MR_TEXTURED)
        mr_triangle(dst, x1, y1, x2, y2, v, 0, tex, NULL, NJ_MR_TEXTURED, blend, 0, &capture);
    else
        mr_triangle(dst, x1, y1, x2, y2, v, color, tex, NULL, flags, blend, 0, &capture);
    return capture.any;
}

void nj_mascot_raster_triangle(nj_surface *dst,]=]
    [=[    if (has_tex || smooth || env_smooth) {
        subpixel = 1;
    }]=]
    [=[    if (has_tex || smooth || env_smooth) {
        subpixel = 1;
    }
#if NJ_MASCOT_RASTER_SPANS
    // Keep ARGB palette spans on a fixed four-byte stride. The lit paths
    // share the original shade and colour-key rules with the generic walk.
    if ((mode == MR_MODE_TEX_RAW_PUT || (fmt == NJ_PIXFMT_ARGB8888 &&
         (mode == MR_MODE_TEX_SMOOTH_PUT || mode == MR_MODE_TEX_FLAT_PUT)))
#if MR_ACCEL_COLLECT
        && !st->coverage
#endif
    ) {
        for (y = y_start; y < y_end; ++y) {
            nj_s4 left = (nj_s4)(x >> MR_FP);
            nj_s4 right = (nj_s4)(x2 >> MR_FP);
            nj_s4 start = left < clip_x1 ? clip_x1 : left;
            if (right > clip_x2) right = clip_x2;
            if (start < right) {
                nj_s4 t = MR_FP_ONE - (nj_s4)(x & (MR_FP_ONE - 1));
                nj_s4 uu = (nj_s4)u + (nj_s4)(((nj_s8)du * t) >> MR_FP) + du * (start - left);
                nj_s4 vv = (nj_s4)v + (nj_s4)(((nj_s8)dv * t) >> MR_FP) + dv * (start - left);
                nj_u1 *row = base + (nj_s8)y * stride + (nj_s8)start * 4;
                if (mode == MR_MODE_TEX_RAW_PUT) {
                    mr_span_tex_raw4(row, right - start, uu, vv, du, dv, t_raster, t_palette, t_wbit, t_mask);
                } else if (mode == MR_MODE_TEX_SMOOTH_PUT) {
                    nj_s4 ss = (nj_s4)s + (nj_s4)(((nj_s8)ds * t) >> MR_FP) + ds * (start - left);
                    mr_span_tex_smooth_put(row, start, right, uu, vv, ss, du, dv, ds,
                            t_raster, t_palette, t_wbit, t_mask, key_idx, flat_level, blend, NJ_PIXFMT_ARGB8888, 4);
                } else {
                    mr_span_tex_flat_put(row, start, right, uu, vv, 0, du, dv, 0,
                            t_raster, t_palette, t_wbit, t_mask, key_idx, flat_level, blend, NJ_PIXFMT_ARGB8888, 4);
                }
            }
            x += dx;
            x2 += dx2;
            u += du_row;
            v += dv_row;
            if (smooth) s += ds_row;
        }
        return;
    }
#endif]=]
    "static void mr_span_tex_raw4(nj_u1 *pp,"
    "static void mr_span_tex_raw4(nj_u1 *restrict pp,"
    "    while (n-- > 0) {
        nj_s4 ti = (nj_s4)raster["
    "    #pragma clang loop unroll_count(4)
    while (n-- > 0) {
        nj_s4 ti = (nj_s4)raster[")

file(READ "${nano}/src/midp/nj_mascot_scene.inc" mascot_scene)
file(READ "${nano}/src/midp/nj_mascot_commands.inc" mascot_commands)
adapt_builtin(midp/nj_lib_mascot
    # m3_get and m3_set exclusively resolve descriptor I.
    "nj_iget(vm, o, f)" "nj_field_read_int_fast(vm, o, f)"
    "nj_iput(vm, o, f, v)" "nj_field_write_int_fast(vm, o, f, v)"
    "nj_field_read_ref(vm, o, f)" "nj_field_read_ref_fast(vm, o, f)"
    "nj_rput(vm, o, f, v)" "nj_field_write_ref_fast(vm, o, f, v)"
    # Reuse the VM field memo. Only a direct owner hit can bypass
    # the receiver walk, since a subclass may shadow an inherited field.
    "    (void)vm;
    return o && o->cls ? nj_field_lookup_in(o->cls, name, desc, 0) : NULL;"
    [=[    if (!o || !o->cls) return NULL;
    nj_u4 key = (nj_u4)(uintptr_t)name ^ ((nj_u4)(uintptr_t)o->cls >> 4);
    nj_field **slot = &vm->fld_memo[key & (NJ_FIELD_CACHE_SLOTS - 1u)];
    nj_field *field = *slot;
    if (field && field->owner == o->cls && !(field->flags & NJ_ACC_STATIC) &&
        !strcmp(field->name, name) && !strcmp(field->desc, desc)) return field;
    field = nj_field_lookup_in(o->cls, name, desc, 0);
    if (field) *slot = field;
    return field;]=]
    "    for (i = 0; i < M3_NXF; i++) {
        m[i] = m3_get(vm, o, xf_name[i]);"
    [=[    nj_field **fields = android_affine_fields(vm, o);
    for (i = 0; i < M3_NXF; i++) {
        m[i] = fields ? nj_field_read_int_fast(vm, o, fields[i]) : m3_get(vm, o, xf_name[i]);]=]
    "    for (i = 0; i < M3_NXF; i++) {
        m3_set(vm, o, xf_name[i], m[i]);"
    [=[    nj_field **fields = android_affine_fields(vm, o);
    for (i = 0; i < M3_NXF; i++) {
        if (fields) nj_field_write_int_fast(vm, o, fields[i], m[i]);
        else m3_set(vm, o, xf_name[i], m[i]);]=]
    "static const nj_builtin_method xf_methods[] = {"
    [=[#include "android_mascot.h"
static const nj_builtin_method xf_methods[] = {
    M3_XF_METHODS(M3_DECLARE)]=]
    "static const nj_builtin_method fl_methods[] = {"
    [=[static const nj_builtin_method fl_methods[] = {
    M3_FL_METHODS(M3_DECLARE)]=]
    "static const nj_builtin_method fx_methods[] = {"
    [=[static const nj_builtin_method fx_methods[] = {
    M3_FX_METHODS(M3_DECLARE)]=]
    "const nj_native_entry nj_lib_mascot_table[] = {"
    [=[const nj_native_entry nj_lib_mascot_table[] = {
    M3_XF_METHODS(M3_BIND)
    M3_FL_METHODS(M3_BIND)
    M3_FX_METHODS(M3_BIND)]=]

    "static const nj_builtin_field fl_fields[] = {"
    [=[static const nj_builtin_field fl_fields[] = {
    { "_transforms", M3_XF_ARRAY, 0 },
    { "_width", "I", 0 }, { "_height", "I", 0 },
    { "_pw", "I", 0 }, { "_ph", "I", 0 },]=]
    [=[m3_set(vm, self, "_sy", M3_DEFAULT_SCALE);
    return NJ_OK;]=]
    [=[m3_set(vm, self, "_sy", M3_DEFAULT_SCALE);
    return fl_init_array(vm, th, args, ret);]=]
    [=[m3_set(vm, self, "_cy", NJ_ARG_INT(args, 4));
    return NJ_OK;]=]
    [=[m3_set(vm, self, "_cy", NJ_ARG_INT(args, 4));
    return fl_init_array(vm, th, args, ret);]=]

    # Scale and parallel size remain readable after switching projections.
    [=[m3_set(vm, NJ_THIS(args), "_sx", NJ_ARG_INT(args, 0));
    m3_set(vm, NJ_THIS(args), "_sy", NJ_ARG_INT(args, 1));]=]
    [=[if (NJ_ARG_INT(args, 0) < 0 || NJ_ARG_INT(args, 1) < 0)
        return nj_throw(vm, "java/lang/IllegalArgumentException", "parallel size");
    m3_set(vm, NJ_THIS(args), "_width", NJ_ARG_INT(args, 0));
    m3_set(vm, NJ_THIS(args), "_height", NJ_ARG_INT(args, 1));]=]
    [=[m3_set(vm,self,"_sx",w);m3_set(vm,self,"_sy",h);]=]
    [=[m3_set(vm,self,"_pw",w);m3_set(vm,self,"_ph",h);]=]
    [=[#include "nj_mascot_scene.inc"]=] "${mascot_scene}"
    "nj_midp_gfx_load(" "android_mascot_load("
    "NJFN(mascot_scene_flush)"
    [=[#include "android_mascot_gpu.h"
NJFN(mascot_scene_flush)]=]
    "static int m3_scene_setup("
    "int android_mascot_setup(nj_vm *, nj_ref, nj_gfx *, nj_surface *);
int android_mascot_load(nj_vm *, nj_ref, nj_gfx *, nj_surface *);
static int m3_scene_setup("
    "if (!android_mascot_load(vm, g, &gfx, &surface)"
    "if (!android_mascot_setup(vm, g, &gfx, &surface)"
    # A flush reads an immutable queue. Consecutive triangles often
    # use the same texture. Retain its validated view only for this flush.
    "    m3_order_sort(order,n,queue);"
    [=[    nj_ref last_texture = NULL;
    nj_mascot_texture view;
    if (!hd && android_mascot_draw(vm, gfx.surf, x1, y1, x2, y2, queue, order, n, refs)) {
        vm->tris += n;
        m3_scene_reset(vm,self);
        return NJ_OK;
    }
    android_observe(vm);
    m3_order_sort(order,n,queue);]=]
    "            raster_status=nj_mascot_raster_draw_accel(gfx.surf,x1,y1,x2,y2,v,&mat,"
    [=[            if (tex && !(mat.flags & NJ_MR_ENVMAP) && !vm->port->gfx_raster) {
                raster_status = NJ_MR_OK;
                if (tex != last_texture) {
                    raster_status = nj_mascot_texture_view(mat.texture, mat.texture_len, &view);
                    if (raster_status == NJ_MR_OK && !(view.flags & NJ_MR_TEX_MODEL))
                        raster_status = NJ_MR_ERR_ARG;
                    last_texture = tex;
                }
                if (raster_status == NJ_MR_OK)
                    nj_mascot_raster_triangle(gfx.surf,x1,y1,x2,y2,v,mat.color,
                                              &view,NULL,mat.flags,blend,mat.toon);
            } else raster_status=nj_mascot_raster_draw_accel(gfx.surf,x1,y1,x2,y2,v,&mat,]=]
    # Only depth clipping needs a writable copy of the three vertices.
    "    initial[0]=*a; initial[1]=*b; initial[2]=*c;" ""
    "        n=m3_clip_attributes(initial,3,sc->near_z,1,nearv);"
    "        initial[0]=*a; initial[1]=*b; initial[2]=*c;
        n=m3_clip_attributes(initial,3,sc->near_z,1,nearv);"
    "        p=farv;
    }"
    "        p=farv;
    } else {
        return m3_queue(sc,a,b,c,3,mat,color,tex,sort_z);
    }"
    [=[static void m3_order_sort(nj_u4 *order, nj_u4 n, const m3_qprim *q)
{]=]
    [=[// Stable byte passes preserve submission order for equal depths. Flipping
// the low 31 bits maps signed descending depth to unsigned ascending keys.
static __attribute__((noinline)) void android_sort_depth(nj_u4 *order, nj_u4 n, const m3_qprim *q)
{
    nj_u4 tmp[2048];
    nj_u4 *src = order, *dst = tmp;
    nj_u4 diff = 0;
    for (nj_u4 i = 0; i < n; ++i) {
        order[i] = i;
        diff |= (nj_u4)q[i].z ^ (nj_u4)q[0].z;
    }
    for (unsigned shift = 0; shift < 32; shift += 8) {
        if (!((diff >> shift) & 255u)) continue;
        nj_u4 counts[256] = {0};
        for (nj_u4 i = 0; i < n; ++i)
            ++counts[(((nj_u4)q[i].z ^ 0x7fffffffu) >> shift) & 255u];
        nj_u4 sum = 0;
        for (unsigned i = 0; i < 256; ++i) {
            nj_u4 count = counts[i];
            counts[i] = sum;
            sum += count;
        }
        for (nj_u4 i = 0; i < n; ++i) {
            nj_u4 index = src[i];
            unsigned bucket = (((nj_u4)q[index].z ^ 0x7fffffffu) >> shift) & 255u;
            dst[counts[bucket]++] = index;
        }
        nj_u4 *swap = src;
        src = dst;
        dst = swap;
    }
    if (src != order) memcpy(order, src, n * sizeof(*order));
}

static void m3_order_sort(nj_u4 *order, nj_u4 n, const m3_qprim *q)
{
    if (n >= 128 && n <= 2048) {
        android_sort_depth(order, n, q);
        return;
    }]=]
    # Cache the live int field and array storage only during this native
    # scene. A command can reset the count mid-list or grow the array.
    "typedef struct m3_scene {"
    "typedef struct m3_scene {
    nj_s4 *queue_count;
    m3_qprim *queue_data;
    nj_u4 queue_capacity;"
    "    sc->vm = vm; sc->self = self;"
    [=[    sc->vm = vm; sc->self = self;
    nj_field *field = m3_field(vm, self, "_count", "I");
    if (!field) return 0;
    sc->queue_count = (nj_s4 *)nj_field_addr_fast(vm, self, field);
    nj_ref queue = m3_ref(vm, self, "_queue", "[B");
    sc->queue_data = (m3_qprim *)nj_array_data(queue);
    sc->queue_capacity = nj_array_length(queue) / sizeof(m3_qprim);]=]
    [=[(nj_u4)m3_get(vm, sc->self, "_count")]=]
    "(nj_u4)*sc->queue_count"
    [=[    data = m3_buffer(vm, sc->self, "_queue", "[B", "B", (count+1u)*(nj_u4)sizeof(q));
    if (!data) return 0;]=]
    [=[    if (count >= sc->queue_capacity) {
        data = m3_buffer(vm, sc->self, "_queue", "[B", "B", (count+1u)*(nj_u4)sizeof(q));
        if (!data) return 0;
        sc->queue_data = (m3_qprim *)nj_array_data(data);
        sc->queue_capacity = nj_array_length(data) / sizeof(q);
    }]=]
    "queue=(m3_qprim *)nj_array_data(data);" "queue=sc->queue_data;"
    [=[m3_set(vm, sc->self, "_count", (nj_s4)count+1);]=]
    "*sc->queue_count = (nj_s4)count+1;"

    [=[nj_u4 near_scale=sc->perspective?(nj_u4)sc->near_z:1u;]=]
    [=[nj_u4 near_scale=sc->perspective?(nj_u4)sc->near_z:1u;
        sc->kx = m3_get(vm, layout, sc->perspective ? "_pw" : "_width");
        sc->ky = m3_get(vm, layout, sc->perspective ? "_ph" : "_height");]=]

    [=[#include "nj_mascot_commands.inc"]=] "${mascot_commands}"
    "case M3_CMD_FLUSH: {"
    [=[case M3_CMD_AFFINE_INDEX: {
            nj_ref array = m3_ref(vm, layout, "_transforms", M3_XF_ARRAY);
            nj_u4 index = command & 0xffffff;
            if (index < nj_array_length(array)) {
                nj_ref xf = nj_array_get_ref(array, index);
                if (xf) xf_read(vm, xf, sc.matrix);
            }
            break;
        }
        case M3_CMD_FLUSH: {]=])

# Reuse the scheduler's per-thread exception root and monitor reacquisition.
adapt_builtin(core/nj_lib_thread
    "NJFN(thread_sleep)"
    [=[#include "android_interrupt.h"
NJFN(thread_sleep)]=]
    "    return nj_thread_sleep(vm, th, ms);"
    [=[    if (take_interrupt(vm, th)) return nj_throw(vm, "java/lang/InterruptedException", NULL);
    return nj_thread_sleep(vm, th, ms);]=]
    "            /* Park the caller until that thread dies;"
    [=[            if (take_interrupt(vm, th)) return nj_throw(vm, "java/lang/InterruptedException", NULL);
            /* Park the caller until that thread dies;]=]
    [=[    nj_field *f = fld(vm, "interrupted", "Z");
    if (f) {
        nj_field_write_int(vm, NJ_THIS(args), f, 1);
    }
    return NJ_OK;]=]
    [=[    return interrupt_thread(vm, NJ_THIS(args));]=])

# A synchronous Java callback cannot yield its native caller across frames.
# Leave time for it to return before the frame watchdog expires. Ordinary
# scheduled threads and monitor waits keep their original deadlines.
adapt_builtin(core/nj_vm
    "            int stop_requested = 0;"
    [=[            int stop_requested = 0;
            if (vm->in_frame && th->state == NJ_THREAD_SLEEPING &&
                vm->halt_at_ms > start + 250 && th->wake_at_ms >= vm->halt_at_ms) {
                th->wake_at_ms = vm->halt_at_ms - 250;
            }]=])

adapt_builtin(core/nj_thread
    # A -> B -> A reuses A's existing slot. Exiting the inner A only
    # decrements recursion and does not release the outer monitor.
    "if ((int)t->nmonitors - 1 != i) {"
    "if (t->mon_depth[i] == 1u && (int)t->nmonitors - 1 != i) {"
    "nj_status nj_frame_push("
    "__attribute__((always_inline)) nj_status nj_frame_push("
    # A TimerTask that slept across frames ends with a zero-delay yield.
    # Allow one due wakeup before presenting, within the existing frame budget.
    [=[if (th && th->state == NJ_THREAD_RUNNING && th->nframes &&
                !th->in_c_call) {]=]
    [=[if (th && th->nframes && !th->in_c_call &&
                (th->state == NJ_THREAD_RUNNING ||
                 (rounds == 1u && !vm->repaint_pending && th->state == NJ_THREAD_SLEEPING &&
                  th->wake_at_ms <= nj_now_ms(vm)))) {]=]
    "nj_status nj_vm_monitor_wait(nj_vm *vm, nj_thread *t, nj_ref obj, nj_s8 timeout_ms)"
    [=[#include "android_interrupt.h"
nj_status nj_vm_monitor_wait(nj_vm *vm, nj_thread *t, nj_ref obj, nj_s8 timeout_ms)]=]
    "    t->wait_depth = t->mon_depth[i];"
    [=[    if (take_interrupt(vm, t)) return nj_throw(vm, "java/lang/InterruptedException", NULL);
    t->wait_depth = t->mon_depth[i];]=])

# The mark traversal already visits every superclass of each reachable instance.
# Only scan the arena for weak referents if a Reference survived marking.
adapt_builtin(core/nj_heap
    "static void nj_gc_mark_object(nj_vm *vm, nj_object *o);"
    [=[#include "runtime.h"
static void nj_gc_mark_object(nj_vm *vm, nj_object *o);]=]
    [=[int weak = strcmp(c->name, "java/lang/ref/Reference") == 0;]=]
    [=[Runtime *runtime = vm->port->ud;
            int weak = c == runtime->reference_class;
            if (weak) runtime->marked_reference = 1;]=]
    [=[    nj_gc_mark_roots(vm);
    nj_gc_clear_weak(vm);]=]
    [=[    Runtime *runtime = vm->port->ud;
    runtime->reference_class = nj_class_lookup(vm, "java/lang/ref/Reference");
    runtime->marked_reference = 0;
    nj_gc_mark_roots(vm);
    if (runtime->gpu_canvas) nj_gc_mark_ref(vm, runtime->gpu_canvas);
    if (runtime->marked_reference) nj_gc_clear_weak(vm);]=])

# Restrict LCDUI's temporary text mask to the actual font rows, including
# fallback glyphs and underlines. Reuse the same baseline as nj_gfx_draw_text.
adapt_builtin(gfx/nj_text
    "    if (gl->coverage) {" [=[    // Paint whole bitmap cells directly. Keep clipping, mirroring,
    // provider-supplied coverage and special drawing modes on the generic path.
    if (gl->coverage != 1 && g->surf && g->surf->format == NJ_PIXFMT_ARGB8888 &&
        !g->mirror && !g->use_xor && !g->fill_rect && !g->accel && (g->color >> 24) == 255) {
        int left = nj_gfx_dev_x(g, pen_x), first = nj_gfx_dev_y(g, top);
        if (left >= g->clip_x && first >= g->clip_y &&
            left <= g->clip_x + g->clip_w - gl->w && first <= g->clip_y + g->clip_h - gl->h) {
            extern void android_bitmap_cell(nj_gfx *, int, int, const nj_u1 *, int, int, int);
            android_bitmap_cell(g, left, first, gl->bits, gl->w, gl->h, gl->coverage);
            return;
        }
    }
    if (gl->coverage) {]=]
    "void nj_gfx_draw_text(nj_gfx *g,"
    [=[static int android_baseline(const nj_font *f, int y, int vert)
{
    if (vert & NJ_ANCHOR_TOP) return y + f->ascent;
    if (vert & NJ_ANCHOR_BOTTOM) return y - f->descent;
    if (vert & NJ_ANCHOR_VCENTER) return y + (f->ascent - f->descent) / 2;
    return y;
}

void android_text_band(const nj_font *f, const nj_u2 *s, int len, int y, int anchor,
                       int *top, int *height)
{
    if (!f || !s || len <= 0) return;
    int base = android_baseline(f, y, anchor);
    int low = base, high = base + ((f->style & NJ_FONT_STYLE_UNDERLINED) ? 2 : 0);
    for (int i = 0; i < len; ++i) {
        glyph gl;
        glyph_lookup(f, s[i], &gl, 0);
        if (!gl.bits) continue;
        int start = base - gl.ascent;
        if (start < low) low = start;
        if (start + gl.h > high) high = start + gl.h;
    }
    if (high > *top + *height) high = *top + *height;
    if (low > *top) *top = low;
    *height = high - *top;
}

void nj_gfx_draw_text(nj_gfx *g,]=]
    [=[    if (vert & NJ_ANCHOR_TOP) {
        baseline = y + f->ascent;
    } else if (vert & NJ_ANCHOR_BOTTOM) {
        baseline = y - f->descent;
    } else if (vert & NJ_ANCHOR_VCENTER) {
        baseline = y + (f->ascent - f->descent) / 2;
    } else {
        baseline = y;               /* BASELINE, and the default */
    }]=]
    "    baseline = android_baseline(f, y, vert);")

adapt_builtin(gfx/nj_gfx
    "#define NJ_GFX_BLIT_GROUP 8" [=[#include "android_blit.h"

void android_bitmap_cell(nj_gfx *g, int left, int top, const nj_u1 *bits, int w, int h, int coverage)
{
    int pitch = coverage == 2 ? (w + 3) / 4 : (w + 7) / 8;
    nj_u4 rgb = g->color & 0xffffffu;
    for (int y = 0; y < h; ++y, bits += pitch) {
        nj_u1 *dst = (nj_u1 *)g->surf->pixels + (nj_size)(top+y)*g->surf->stride + left*4;
        for (int x = 0; x < w; ++x) {
            unsigned a = coverage == 2 ? ((bits[x >> 2] >> (6 - (x & 3)*2)) & 3u) * 85
                                       : ((bits[x >> 3] >> (7 - (x & 7))) & 1u) * 255;
            if (a) nj_paint_argb_pixel(dst + x*4, rgb | (a << 24));
        }
    }
}

#define NJ_GFX_BLIT_GROUP 8]=]
    "            nj_u4 probe[NJ_GFX_BLIT_GROUP];"
    [=[            if (!opaque && n >= 4 && image_height > 0 &&
                ((uintptr_t)src <= (uintptr_t)dst
                    ? (uintptr_t)dst - (uintptr_t)src >= (nj_u8)src_stride_bytes * image_height
                    : (uintptr_t)src - (uintptr_t)dst >= (nj_u8)g->surf->stride * g->surf->height)) {
                android_sprite_row(dp, sp, 0, n, 4);
                continue;
            }
            nj_u4 probe[NJ_GFX_BLIT_GROUP];]=]
    "                /* Rotated sprites often have runs"
    [=[                if (grouped_width >= 4 && step == -4) {
                    android_sprite_row(dp, src, off, n, -4);
                    continue;
                }
                /* Rotated sprites often have runs]=])

# Reuse the Graphics view for a run of built-in sprites. A Java paint
# callback may change the clip, target or translation, so end the run there.
adapt_builtin(midp/nj_lib_game
    [=[#include "nj_midp.h"]=] [=[#include "nj_midp.h"
#include "android_canvas.h"]=]
    "        gc_blit(vm, buf, dst, x, y, x, y, w, h, 0, 0, dst->width,"
    [=[        android_cpu_screen(vm);
        gc_blit(vm, buf, dst, x, y, x, y, w, h, 0, 0, dst->width,]=]
    [=[NJFN(sprite_paint)
{
    nj_ref self = NJ_THIS(args);
    nj_ref gobj = NJ_ARG_REF(args, 0);
    nj_ref imgref;
    nj_surface scratch;]=]
    [=[static nj_status android_sprite(nj_vm *vm, nj_ref self, nj_ref gobj,
                                nj_gfx *batch, nj_surface *scratch);
NJFN(sprite_paint)
{
    nj_surface scratch;
    nj_gfx batch = {0};
    return android_sprite(vm, NJ_THIS(args), NJ_ARG_REF(args, 0), &batch, &scratch);
}

static nj_status android_sprite(nj_vm *vm, nj_ref self, nj_ref gobj,
                                nj_gfx *batch, nj_surface *scratch)
{
    nj_ref imgref;]=]
    [=[    if (!nj_midp_gfx_load(vm, gobj, &g, &scratch)) {
        return vm->exception ? NJ_ERR : NJ_OK;
    }

    /*
     * Cheap rejection]=]
    [=[    if (!batch->surf && !nj_midp_gfx_load(vm, gobj, batch, scratch))
        return vm->exception ? NJ_ERR : NJ_OK;
    g = *batch;

    /*
     * Cheap rejection]=]
    "    for (i = n - 1; i >= 0; i--) {"
    [=[    nj_class *sprite = nj_class_lookup(vm, NJ_C_SPRITE);
    nj_surface scratch;
    nj_gfx batch = {0};
    for (i = n - 1; i >= 0; i--) {]=]
    "        gv[0].r = gobj;"
    [=[        if (layer->cls == sprite) {
            st = android_sprite(vm, layer, gobj, &batch, &scratch);
            if (st != NJ_OK) break;
            continue;
        }
        batch.surf = NULL;
        gv[0].r = gobj;]=])

# Resolve Vector metadata lazily, once per VM. Restores create a fresh Runtime.
adapt_builtin(midp/nj_lib_util
    [=[#include "nj_internal.h"]=] [=[#include "nj_internal.h"
#include "runtime.h"]=]
    "{ return fld(vm, V_CLS, V_NAME, V_DESC); }"
    [=[{
    Runtime *rt = vm->port->ud;
    if (!rt->vector_data) rt->vector_data = fld(vm, V_CLS, V_NAME, V_DESC);
    return rt->vector_data;
}]=]
    [=[{ return fld(vm, V_CLS, "elementCount", "I"); }]=]
    [=[{
    Runtime *rt = vm->port->ud;
    if (!rt->vector_count) rt->vector_count = fld(vm, V_CLS, "elementCount", "I");
    return rt->vector_count;
}]=])

include(bluetooth.cmake)

adapt_builtin(core/nj_interp
    # Bluetooth I/O can span frames. Only the invoking guest sleeps; the next
    # attempt polls its existing future with the original operands and PC.
    "        st = nj_invoke_native(vm, th, target, argbase, total, ret);"
    [=[        st = nj_invoke_native(vm, th, target, argbase, total, ret);
        Runtime *rt = vm->port->ud;
        if (rt->bt_pending) {
            rt->bt_pending = 0;
            nj_thread_sleep(vm, th, 1);
            return NJ_ERR_YIELD;
        }]=]
    [=[            if (st == NJ_ERR_TIMEOUT) {
                /*
                 * A blocking native resumes]=]
    [=[            if (st == NJ_ERR_YIELD) {
                pc = op_pc;
                SAVE();
                return NJ_ERR_YIELD;
            }
            if (st == NJ_ERR_TIMEOUT) {
                /*
                 * A blocking native resumes]=]
    # Remember only a subtype the VM has successfully checked.
    [=[                    THROW("java/lang/ClassCastException", cn);
                }]=]
    [=[                    THROW("java/lang/ClassCastException", cn);
                }
                if (o->cls != c) {
                    Runtime *rt = vm->port->ud;
                    rt->casts[c->id & 63u] = (struct CastHit){c, o->cls};
                }]=]
    # Only known non-allocating byte stream operations can skip a native frame.
    "    memset(ret, 0, 2u * sizeof(nj_value));"
    [=[    memset(ret, 0, 2u * sizeof(nj_value));
    if (target->native && android_stream(vm, th, target, argbase, total, ret)) return NJ_OK;]=]
    "static nj_status interp_invoke(" "static inline __attribute__((always_inline)) nj_status interp_invoke("
    "nj_status nj_invoke_native(" "__attribute__((always_inline)) nj_status nj_invoke_native("
    [=[#include "nj_internal.h"]=]
    [=[#include "nj_internal.h"
#include "runtime.h"
#include "android_stream.h"
int android_push_java(nj_vm *, nj_thread *, nj_method *, nj_u2, nj_value **, nj_u4 *);]=]
    # Keep the existing monomorphic hit path. Exchange the two receiver
    # entries on a secondary hit, after the normal object validity checks.
    [=[nj_method *dm = nj_method_lookup(rc, target->name,
                                                     target->desc);]=]
    [=[VirtualTarget *alt = virtual_slot(vm->port->ud, e->cls->id, e->cp_index);
                    nj_method *dm = alt->caller == e->cls && alt->index == e->cp_index &&
                                    alt->receiver == recv->cls ? alt->target : NULL;
                    if (!dm) dm = nj_method_lookup(rc, target->name, target->desc);]=]
    "                    e->recv_cls = recv->cls;
                    e->ic_target = dm;"
    [=[                    *alt = (VirtualTarget){e->cls, e->cp_index, e->recv_cls, e->ic_target};
                    e->recv_cls = recv->cls;
                    e->ic_target = dm;]=]
    # Fast path for initialized, unsynchronized static Java methods. Keep the normal frame and unwind path.
    "if (op != 0xb8 && e->kind == NJ_LINK_METHOD_STATIC) {"
    [=[if (op == 0xb8 && e->kind == NJ_LINK_METHOD_STATIC && target->code &&
                target->owner->state == NJ_CLASS_READY && !(target->flags & NJ_ACC_SYNCHRONIZED)) {
                total = target->arg_slots;
                if (sp - stack < total) THROW("java/lang/VerifyError", "operand stack underflow");
                SAVE();
                goto push_java;
            }
            if (op != 0xb8 && e->kind == NJ_LINK_METHOD_STATIC) {]=]
    # Non-synchronized Java calls can push the frame directly after resolution.
    "            st = interp_invoke(vm, th, target, total, &sp, &pushed);"
    [=[            if (target->code && !(target->flags & NJ_ACC_SYNCHRONIZED)) {
            push_java:
                switch (android_push_java(vm, th, target, total, &sp, &quantum)) {
                case -1: goto do_unwind;
                case 1: DISPATCH();
                }
                RELOAD();
                DISPATCH();
            }
            st = interp_invoke(vm, th, target, total, &sp, &pushed);]=]
    # Only publish pc/sp for class initialization if it can still run Java.
    "if (njgf_e_->kind == NJ_LINK_FIELD_STATIC) {"
    "if (njgf_e_->kind == NJ_LINK_FIELD_STATIC && njgf_f_->owner->state != NJ_CLASS_READY) {"
    "if (e->kind == NJ_LINK_FIELD_STATIC) {"
    "if (e->kind == NJ_LINK_FIELD_STATIC && f->owner->state != NJ_CLASS_READY) {"
    [=[} else {
                /* invokespecial / invokestatic: initialise the owner first.]=]
    [=[} else if (target->owner->state != NJ_CLASS_READY) {
                /* invokespecial / invokestatic: initialise the owner first.]=]
    [=[    for (;;) {
        nj_u1 op;
        nj_u4 op_pc;]=]
    [=[    if (th->pending_exc) {
        vm->exception = th->pending_exc;
        th->pending_exc = NULL;
        goto do_unwind;
    }
    for (;;) {
        nj_u1 op;
        nj_u4 op_pc;]=])

# Link only compiled exits in the same method. Executable mappings stay RX.
# Allocate and seal the replacement before releasing an occupied slot.
set(jit_evict [=[    if (e->code) {
        jit_method_remove(jit, e);
        jit_map_forget(jit, e->method, e->pc);
        port->code_free(port->ud, e->code, e->block.size);
        jit->stats.code_bytes -= e->block.size;
        jit->stats.code_evictions++;
        memset(e, 0, sizeof(*e));
    }]=])
adapt_builtin(core/nj_jit
    # NJ_FUSION_ALLOWED compares the engine and JIT addresses.
    "struct nj_jit {" [=[#include "android_chain.h"
struct nj_jit {]=]
    "    struct nj_engine base;" "    struct nj_engine base;
    AndroidCompiler *compiler;"
    "        jit->vm = vm;" "        jit->vm = vm;
        jit->compiler = android_compiler_create(vm->port);"
    "    vm->jit = NULL;" "    if (jit->compiler) android_compiler_destroy(jit->compiler);
    vm->jit = NULL;"
    "static int jit_guard(struct nj_jit *jit, const nj_jit_block *b,"
    "static int jit_guard(struct nj_jit *jit, const nj_jit_entry *entry,"
    "    (void)jit;
    if (b->insns > budget) {"
    [=[    const nj_jit_block *b = &entry->block;
    // Validate every receiver before any side effect. Mismatches resume
    // at method entry, including nulls on an otherwise untaken branch.
    for (nj_u4 mask = entry->receivers; mask; mask &= mask - 1) {
        nj_ref obj = fr->locals[__builtin_ctz(mask)].r;
        if (!nj_heap_owns_object_fast(jit->vm, obj) || obj->cls != entry->method->owner) return 0;
    }
    for (nj_u4 mask = entry->arrays; mask; mask &= mask - 1) {
        nj_ref obj = fr->locals[__builtin_ctz(mask)].r;
        if (!nj_heap_owns_object_fast(jit->vm, obj) || obj->kind != NJ_OBJ_ARRAY) return 0;
    }
    if (b->insns > budget) {]=]
    "    nj_u4 code_methods[JIT_METHOD_BUCKETS];"
    "    nj_u4 code_methods[JIT_METHOD_BUCKETS];
    nj_jit_entry *whole[JIT_METHOD_BUCKETS];"
    "    jit->code_methods[bucket] = mask;"
    "    if (jit->whole[bucket] == remove) jit->whole[bucket] = NULL;
    jit->code_methods[bucket] = mask;"
    "    if (!NJ_JIT_COMPILE(jit->vm, m, pc, bytes, sizeof(bytes), &block)) {"
    "    nj_u4 receivers = 0, arrays = 0;
    int whole = pc == 0 && android_compile_method(jit->vm, m, bytes, sizeof(bytes), &block, &receivers, &arrays);
    if (!whole && !NJ_JIT_COMPILE(jit->vm, m, pc, bytes, sizeof(bytes), &block)) {"
    "    jit->stats.compiled_blocks++;"
    "    e->generation = (nj_u4)jit->stats.compiled_blocks;
    e->receivers = receivers;
    e->arrays = arrays;
    if (whole) jit->whole[jit_method_bucket(m)] = e;
    jit->stats.compiled_blocks++;"
    "nj_u4 nj_jit_method_probe_mask(" "__attribute__((always_inline)) nj_u4 nj_jit_method_probe_mask("
    # Keep the compiler's machine-code buffer out of every native invocation.
    "static nj_jit_entry *jit_compile(" "static __attribute__((noinline)) nj_jit_entry *jit_compile("
    # Keep map allocation and block analysis off the per-site probe's stack.
    "static nj_u2 *jit_map_for(" "static __attribute__((noinline)) nj_u2 *jit_map_for("
    "    if (m == jit->cur_method) return jit->cur_map;" ""
    "map = jit_map_for(jit, m);" "map = m == jit->cur_method ? jit->cur_map : jit_map_for(jit, m);"
    "int nj_jit_probe("
    [=[#if NJ_JIT_HOST_SUPPORTED
static __attribute__((noinline)) int android_probe_candidate(nj_vm *, const nj_frame *,
        nj_u4, nj_value *, nj_u4, nj_jit_ticket *);
static __attribute__((noinline)) int android_probe_hot(nj_vm *, const nj_method *,
        nj_u4, nj_u4, nj_u2 *, nj_jit_ticket *);
#endif

__attribute__((always_inline)) int nj_jit_probe(]=]
    "static int jit_guard(" "static inline __attribute__((always_inline)) int jit_guard("
    # Resolve current-map hits inline. Slot reuse still requires checking
    # the method and PC before publishing a guarded ticket.
    [=[    const nj_method *m;
    nj_u2 *cell, v;
    nj_u2 *map;]=] ""
    "    ticket->entry = NULL;"
    [=[    if (fr->m == jit->cur_method && jit->cur_map && !jit->allocation_backoff) {
        nj_u2 *cell = jit->cur_map + pc;
        nj_u2 v = *cell;
        if (v == JIT_CELL_REFUSED) {
            JIT_DETAIL(jit, negative_hits);
            return 0;
        }
        if ((v & JIT_CELL_COMPILED) && jit->mode == NJ_JIT_MODE_EXECUTE) {
            nj_u4 slot = v & JIT_CELL_SLOT_MASK;
            nj_jit_entry *e = &jit->entries[slot];
            if (e->code && e->method == fr->m && e->pc == pc && !jit->code_refused[slot]) {
                JIT_DETAIL(jit, code_hits);
                if (!jit_guard(jit, &e->block, fr, sp, budget)) return 0;
                ticket->entry = e;
                ticket->cell = cell;
                return 1;
            }
        }
    }
    return android_probe_candidate(vm, fr, pc, sp, budget, ticket);
}

static int android_probe_candidate(nj_vm *vm, const nj_frame *fr, nj_u4 pc,
                                   nj_value *sp, nj_u4 budget, nj_jit_ticket *ticket)
{
    struct nj_jit *jit = vm->jit;
    const nj_method *m;
    nj_u2 *cell, v, *map;
    ticket->entry = NULL;]=]
    "    if ((v & JIT_CELL_COMPILED) != 0u) {"
    [=[    if (v == JIT_CELL_PENDING) {
        android_collect(jit);
        v = *cell;
        if (v == JIT_CELL_PENDING) return 0;
    }
    if ((v & JIT_CELL_COMPILED) != 0u) {]=]
    # Leave hot sites retryable when this frame has spent its budget.
    # Cached code and allocation backoff take their usual paths.
    "    if ((v & JIT_CELL_STATE_MASK) == JIT_CELL_READY) {"
    "    if ((v & JIT_CELL_STATE_MASK) == JIT_CELL_READY) {
        if (android_compile_full(jit)) return 0;"
    "    if ((nj_u4)v + 1u < (nj_u4)NJ_JIT_HOT_THRESHOLD) {"
    [=[    if (!v) v = (nj_u2)(((vm->frames >> 2) & 127u) << 7);
    // At capacity, let less frequent internal sites earn a second heat
    // interval before evicting code. Keep counting in the same low bits.
    if (pc && (v & 127u) == 127u && v < JIT_CELL_REFUSED &&
        jit->stats.compiled_blocks >= NJ_JIT_CACHE_ENTRIES && android_heat_age(jit, v) >= 4) {
        *cell = JIT_CELL_PROBATION;
        return 0;
    }
    if ((v & 127u) + 1u < android_heat_threshold(jit, pc, v)) {]=]
    "        e = jit_compile(jit, ticket->cell, fr->m, *pc);"
    "        nj_u4 started = android_compile_clock();
        e = jit_compile(jit, ticket->cell, fr->m, *pc);
        android_charge_compile(jit, started, e != NULL);"
    "    /* Probe-only mode records"
    [=[    if (android_compile_full(jit)) return 0;
    if (android_defer_block(jit, m, pc, cell, v)) return 0;
    return android_probe_hot(vm, m, pc, budget, cell, ticket);
}

static int android_probe_hot(nj_vm *vm, const nj_method *m, nj_u4 pc, nj_u4 budget,
                             nj_u2 *cell, nj_jit_ticket *ticket)
{
    struct nj_jit *jit = vm->jit;
    /* Probe-only mode records]=]
    "    nj_u4 pc;" "    nj_u4 pc, last_use, receivers, arrays, generation;
    nj_u1 hot_exit, streak;
    struct nj_jit_entry *links[NJ_JIT_MAX_EXITS];"
    "    nj_u1 code_next[JIT_CODE_SETS];" "    nj_u4 clock, compile_ns, compiled_this_frame, frame_start, reserve_ns;"
    "        const nj_jit_entry *e = &jit->entries[i];"
    [=[        nj_jit_entry *e = &jit->entries[i];
        if (e->method == remove->method) {
            for (unsigned j = 0; j < e->block.nexits; ++j)
                if (e->links[j] == remove) e->links[j] = NULL;
        }]=]
    [=[static nj_jit_entry *jit_entry_find(struct nj_jit *jit, const nj_method *m,
                                    nj_u4 pc, nj_u4 *slot_out)
{
    nj_u4 set = jit_hash(m, pc) % JIT_CODE_SETS;
    unsigned i;
    for (i = 0; i < NJ_JIT_CACHE_WAYS; ++i) {
        nj_jit_entry *e = &jit->entries[set * NJ_JIT_CACHE_WAYS + i];
        if (e->code && e->method == m && e->pc == pc) {
            if (slot_out) *slot_out = (nj_u4)(e - jit->entries);
            return e;
        }
    }
    return NULL;
}]=]
    [=[#include "android_chain.h"
#include "android_cache.h"]=]
    "    nj_u4 set, slot = 0u;
    unsigned i, way;" "    nj_u4 slot = 0u;"
    "    set = jit_hash(m, pc) % JIT_CODE_SETS;
    way = jit->code_next[set];
    for (i = 0; i < NJ_JIT_CACHE_WAYS; ++i) {
        if (!jit->entries[set * NJ_JIT_CACHE_WAYS + i].code) { way = i; break; }
    }
    e = &jit->entries[set * NJ_JIT_CACHE_WAYS + way];
    slot = (nj_u4)(e - jit->entries);
${jit_evict}
    jit->code_next[set] = (nj_u1)((way + 1u) % NJ_JIT_CACHE_WAYS);" ""
    "    jit->code_refused[slot] = 0;"
    "    return android_install(jit, cell, m, pc, slot, block, code, whole, receivers, arrays);
}

static nj_jit_entry *android_install(struct nj_jit *jit, nj_u2 *cell, const nj_method *m,
        nj_u4 pc, nj_u4 slot, nj_jit_block block, void *code, int whole, nj_u4 receivers, nj_u4 arrays)
{
    nj_jit_entry *e = &jit->entries[slot];
    const nj_port *port = jit->vm->port;
${jit_evict}
    jit->code_refused[slot] = 0;"
    "nj_jit_fn fn;" "AndroidBlock fn;"
    "    memcpy(&fn, &e->code, sizeof(fn));"
    "    e->last_use = ++jit->clock;
    memcpy(&fn, &e->code, sizeof(fn));"
    [=[    r = fn(incoming, fr->locals, budget);
    JIT_COUNT(jit, executed_blocks, 1u);]=]
    [=[    AndroidChain chain = {android_finish, vm, fr, e, incoming, 0, 1, NULL};
    r = fn((uintptr_t)incoming, fr->locals, budget, &chain);
    JIT_COUNT(jit, executed_blocks, chain.blocks);
    JIT_COUNT(jit, bytecodes, chain.done);
    if (chain.done) {
        e = chain.entry;
        incoming = chain.sp;
        budget -= chain.done;
    }]=]
    # A fault in a linked successor must not disable the original probe cell.
    "if (ticket->cell) *ticket->cell = JIT_CELL_REFUSED;"
    "if (!chain.done && ticket->cell) *ticket->cell = JIT_CELL_REFUSED;"
    "            *sp = incoming;
            return 0u;"
    "            *sp = incoming;
            return chain.done;"
    "        return completed;" "        return chain.done + completed;"
    "        *sp = incoming + e->block.exits[which].sp_delta;"
    [=[        *sp = incoming + e->block.exits[which].sp_delta;
        if (chain.promote) {
            nj_u4 started = android_compile_clock();
            android_promote(jit, chain.promote);
            android_charge_compile(jit, started, 1);
        }]=]
    "jit_guard(jit, &e->block," "jit_guard(jit, e,")

# Allow Clang to inline frame pushes and JIT probes into the interpreter without combining
# the rest of the embedded VM into the same optimization unit.
set_source_files_properties(
    "${CMAKE_CURRENT_BINARY_DIR}/android_nj_interp.c"
    "${CMAKE_CURRENT_BINARY_DIR}/android_nj_jit.c"
    "${CMAKE_CURRENT_BINARY_DIR}/android_nj_thread.c"
    PROPERTIES COMPILE_OPTIONS "-flto=thin")

adapt_builtin(core/nj_jit_arm64
    "    int fp_used;" "    int fp_used, linkable, inlined;
    nj_u4 cold_pc, inverted;"
    # Preserve the original 64-instruction / 12-fault baseline. Only a
    # profiled edge may extend the window or skip a cold arm.
    "nj_u4 pc, a64_scan *s)" "nj_u4 pc, a64_scan *s, nj_u4 trace, nj_u4 end, int whole)"
    "    if (!a64_scan_build(vm, m, pc, &scan)) return 0;"
    "    if (!a64_scan_build(vm, m, pc, &scan, 0, m->code_len, 0)) return 0;"
    "while (pos < m->code_len && n < NJ_JIT_MAX_BLOCK_INSNS)"
    "while (pos < end && n < NJ_JIT_MAX_BLOCK_INSNS)"
    "        if (b.guarding && nfaults >= NJ_JIT_MAX_FAULTS) break;"
    [=[        if (b.guarding && nfaults >= (trace ? NJ_JIT_MAX_FAULTS : 12u)) break;
        if (b.branch && b.target == trace && trace > pos + b.length) {
            nj_u4 cold = pos + b.length;
            b.length = trace - pos;
            if (b.branch == 1) {
                // Negate the condition. The old fallthrough is now a side exit.
                s->inverted = n + 1u;
                s->cold_pc = b.target = cold;
            }
        }]=]
    "        if (a64_is_fp(&b)) s->fp_used = 1;"
    "        if (b.callee_insns || b.receiver_id >= 0) s->inlined = 1;
        if (a64_is_fp(&b)) s->fp_used = 1;"
    "    if (n == 0u) return 0;"
    "    if (n == 0u || (trace && (pos != end || loop))) return 0;"
    "    a64_branch_cond(w, cond, kind, target);"
    "    if (s->inverted == insn + 1u) cond ^= 1u;
    a64_branch_cond(w, cond, kind, target);"
    "    s->block.size = 0u;" [=[    s->block.size = 0u;
    for (i = 0; i < s->block.nexits; ++i) {
        nj_u4 dst = pc + s->block.exits[i].pc_off;
        if (dst != pc && dst < m->code_len && nj_jit_opcode_candidate(m->code[dst]))
            s->linkable = 1;
    }]=]
    "    unsigned nfixups;" "    unsigned nfixups;
    nj_u1 local_reg[32];
    nj_u4 write_back;"
    "    unsigned local;" "    unsigned local;
    unsigned callee_insns;
    int index_mask;
    int bounds_checked;
    int receiver_id, alt_receiver_id;
    int vector_data_offset;"
    "static int a64_decode(nj_vm"
    [=[#include "android_chain.h"
#include "android_jit.h"

static int a64_decode(nj_vm]=]
    "    b->local = 0u;" "    b->local = 0u;
    b->callee_insns = 0u;
    b->index_mask = -1;
    b->bounds_checked = 0;
    b->receiver_id = b->alt_receiver_id = -1;
    b->vector_data_offset = 0;"
    "    case 0x00: return 1;"
    [=[    case 0xc0:
        return vm && left >= 3 && android_checkcast(vm, m, ((unsigned)code[1] << 8) | code[2], b);
    case 0xb6: case 0xb7:
        return left >= 3 && android_instance(vm, m, ((unsigned)code[1] << 8) | code[2], b);
    case 0xb8:
        return left >= 3 && android_inline(vm, m, ((unsigned)code[1] << 8) | code[2], b);
    case 0x00: return 1;]=]

    [=[a64_guard_null(w, A64_T0, fault);
        a64_mem_sized(w, A64_T1, A64_T0, (int)f->offset,]=]
    [=[if (pair && pair->op == 0xc0) {
            android_cast_guard(w, pair, fault);
        } else {
            if (pair) {
                a64_guard_null(w, A64_T0, fault);
                a64_load(w, A64_T0, A64_T0, pair->field->offset, 1);
            }
            android_guard_receiver(w, b, fault);
        }
        a64_mem_sized(w, A64_T1, A64_T0, (int)f->offset,]=]
    [=[a64_guard_null(w, A64_T0, fault);
        if (size == 3) {]=]
    [=[android_guard_receiver(w, b, fault);
        if (size == 3) {]=]

    # Whole methods check budgets at IR loop headers, including non-entry targets.
    "            if (b.target < pos) {"
    "            if (whole && b.target < pos) {
                if (delta) return 0;
                s->jump_back[njumps] = 0u;
            } else if (b.target < pos) {"
    # A hot method entry can span early returns. End each such path at
    # its own return PC so normal frame removal and monitor release run once.
    "        if (!a64_decode(vm, m, pos, &b)) break;"
    [=[        if (!a64_decode(vm, m, pos, &b)) {
            unsigned op = m->code[pos];
            if (whole && (op == 0x30 || op == 0x51)) {
                b = (a64_bytecode){ .op = op, .length = 1, .need = op == 0x30 ? 2 : 3,
                                    .change = op == 0x30 ? -1 : -3 };
            } else {
                if (pc || !android_return(op) || njumps >= NJ_JIT_MAX_EXITS) break;
                for (i = 0; i < njumps && s->jump_target[i] <= pos; ++i) {}
                if (i == njumps) break;
                b = (a64_bytecode){ .op = op, .length = 1, .branch = 2, .target = pos };
            }
        }]=]
    "            } else if (b.target == pos) {"
    "            } else if (b.target == pos && !android_return(b.op)) {"
    "        if (s->jump_target[i] >= s->end) {"
    "        if (s->jump_target[i] >= s->end || (s->inverted && s->jump_target[i] == s->cold_pc) || android_return(s->ins[insn].op)) {"

    # Compute forward facts only for actual code generation.
    "int nj_arm64_compile(nj_vm *vm, const nj_method *m, nj_u4 pc, nj_u1 *buf,"
    [=[#include "android_flow.h"
#include "android_method.h"
#include "android_compiler.h"

int nj_arm64_compile(nj_vm *vm, const nj_method *m, nj_u4 pc, nj_u1 *buf,]=]
    "    a64_writer w;" ""
    [=[    memset(&w, 0, sizeof(w));
    w.buf = buf;
    w.used = 0u;
    w.capacity = capacity;
    w.failed = 0;
    w.nfixups = 0u;
    if (!a64_emit_block(&w, &scan, capacity)) return 0;
    if (w.used > capacity || w.failed) return 0;
    scan.block.size = w.used;]=]
    "    if (!android_emit_scan(&scan, buf, capacity)) return 0;"
    [=[        a64_mem_sized(w, A64_T2, A64_T0, A64_OBJ_LENGTH, 2, 1, 0);
        a64_guard_geu(w, A64_T1, A64_T2, fault);]=]
    [=[        if (!b->bounds_checked) {
            a64_mem_sized(w, A64_T2, A64_T0, A64_OBJ_LENGTH, 2, 1, 0);
            a64_guard_geu(w, A64_T1, A64_T2, fault);
        }]=]

    # The execution budget counts the call and the callee, including on
    # fault exits and back edges. The scan arrays still index caller PCs.
    "    unsigned n = 0u;" "    unsigned n = 0u, cost = 0u;"
    "        s->ins[n] = b;" "        if (cost + android_cost(&b) > (trace ? NJ_JIT_MAX_BLOCK_INSNS : 64u)) break;
        s->ins[n] = b;"
    "s->fault_completed[nfaults] = (nj_u1)n;" "s->fault_completed[nfaults] = (nj_u1)cost;"
    "        if (a64_is_fp(&b))" "        cost += android_cost(&b);
        if (a64_is_fp(&b))"
    "s->block.insns = n;" "s->block.insns = cost;"
    "a64_li32(w, A64_T4, (nj_u4)s->n);" "a64_li32(w, A64_T4, s->block.insns);"
    "        ++pending;" "        pending += android_cost(&s->ins[i]);"

    # Load cached locals before any branch target and commit them through the
    # common epilogue on every exit, including faults and budget exhaustion.
    "    int fp = s->fp_used;" "    int fp = s->fp_used;
    unsigned spills = (s->njumps || s->inlined) ? android_block_locals(w, s->ins, s->label, s->n, s->loop) : 0;"
    "    if (fp) reserve += 8u;" "    if (fp || spills || s->linkable) reserve += 4u + 4u * (fp + spills) + 8u * s->linkable;"
    "    if (fp) a64_fp_save(w);" "    if (fp) a64_fp_save(w);
    if (s->njumps || s->inlined) android_transfer_locals(w, 0);"
    [=[        if (fp)
            a64_branch(w, A64_FIX_EPILOGUE, 0u);]=]
    [=[        if (fp || spills || s->linkable)
            a64_branch(w, A64_FIX_EPILOGUE, 0u);]=]
    [=[    if (fp) {
        epilogue_at = w->used;
        a64_fp_restore(w);
        a64_u32(w, 0xd65f03c0u); /* ret x30 */]=]
    [=[    if (fp || spills || s->linkable) {
        epilogue_at = w->used;
        if (spills) android_transfer_locals(w, 1);
        if (fp) a64_fp_restore(w);
        if (s->linkable) {
            a64_u32(w, 0xaa1103e3u); // mov x3, x17
            a64_load(w, 16, 17, offsetof(AndroidChain, finish), 1);
            a64_u32(w, 0xd61f0200u); // br x16, preserving the original return address
        } else a64_u32(w, 0xd65f03c0u);]=]
    "    int local = (int)b->local * A64_SLOT_BYTES;"
    "    int local = (int)b->local * A64_SLOT_BYTES;
    if (android_emit_local(w, b, top)) return;"

    "static void a64_emit(a64_writer *w, const a64_bytecode *b, int delta,"
    "static void a64_emit(a64_writer *w, const a64_bytecode *b, const a64_bytecode *pair,
                     const a64_bytecode *store, int delta,"
    [=[    a64_load(w, A64_T0, A64_SP_ARG, top - 16, 0);
    a64_load(w, A64_T1, A64_SP_ARG, top - 8, 0);
    a64_r3(w, opcode, A64_T0, A64_T0, A64_T1);]=]
    [=[    unsigned lhs = A64_T0, rhs = A64_T1;
    if (pair) {
        unsigned left = android_local_reg(w, pair[0].local);
        if (pair[0].op != 0x15) a64_li32(w, lhs, (nj_u4)pair[0].immediate);
        else if (left) lhs = left;
        else a64_load(w, lhs, A64_LOCALS_ARG, pair[0].local * A64_SLOT_BYTES, 0);
        if (pair[1].op == 0x15) {
            unsigned right = android_local_reg(w, pair[1].local);
            if (right) rhs = right;
            else a64_load(w, rhs, A64_LOCALS_ARG, pair[1].local * A64_SLOT_BYTES, 0);
        } else a64_li32(w, rhs, (nj_u4)pair[1].immediate);
    } else {
        a64_load(w, A64_T0, A64_SP_ARG, top - 16, 0);
        a64_load(w, A64_T1, A64_SP_ARG, top - 8, 0);
    }
    unsigned dest = store ? android_local_reg(w, store->local) : 0;
    a64_r3(w, opcode, dest ? dest : A64_T0, lhs, rhs);
    if (dest) return;]=]
    "            a64_emit(w, &s->ins[i], s->delta[i], fault);"
    [=[            const a64_bytecode *pair = NULL;
            if (i + 2 < s->n && !s->label[i + 1] && !s->label[i + 2] &&
                android_pair(&s->ins[i])) {
                pair = &s->ins[i];
                i += 2;
                pending += 2 + s->ins[i].callee_insns;
            } else if (i + 1 < s->n && !s->label[i + 1] && android_field_pair(&s->ins[i])) {
                pair = &s->ins[i++];
                ++pending;
            }
            const a64_bytecode *store = NULL;
            if (i + 1 < s->n && !s->label[i + 1] && s->ins[i + 1].op == 0x36 &&
                android_int_call(&s->ins[i])) store = &s->ins[i + 1];
            a64_emit(w, &s->ins[i], pair, store, s->delta[i], fault);
            if (store) { ++i; ++pending; }]=]
    "/* bti c */" "/* bti c */
    if (s->linkable) a64_u32(w, 0xaa0303f1u); /* mov x17, x3 */
    a64_load(w, A64_VM, 3, offsetof(AndroidChain, vm), 1);"

    # ARM64 checks the divisor before writing either operand. Its fault exit
    # already records the exact PC, stack delta and completed bytecode count.
    [=[        /* A throwing division may not follow mutations: the interpreter has to
         * observe the incoming stack when it re-executes the instruction. */
        if ((b.op == 0x6cu || b.op == 0x70u) && n != 0u) break;]=] ""
    [=[static int a64_terminates(const a64_bytecode *b)
{
    return b->op == 0x6cu || b->op == 0x70u;
}]=] ""
    "        if (a64_terminates(&b)) break;" ""

    # Math.abs(float) clears the sign bit, including for -0 and NaN.
    "a64_r3(w, is_double ? 0xca000000u : 0x4a000000u,"
    "a64_r3(w, is_double ? 0xca000000u : b->immediate ? 0x0a200000u : 0x4a000000u,"
    "Toggle only the sign:" "Change only the sign:"
    # Single-slot conversions. Use the same saved FPCR as for arithmetic.
    [=[    case 0x76:
        b->need = 1;]=]
    [=[    case 0x86: case 0x8b: case 0x76:
        b->need = 1;]=]
    [=[    switch (b->op) {
    case 0x62:]=]
    [=[    switch (b->op) {
    case 0x86: case 0x8b:
    case 0x62:]=]
    [=[    case 0x91: case 0x92: case 0x93:
        a64_load]=]
    [=[    case 0x86: case 0x8b: android_convert(w, op, top); return;
    case 0x91: case 0x92: case 0x93:
        a64_load]=]

    # Never run class initializers in generated code.
    "case 0xb4: /* getfield */"
    [=[case 0xb2: case 0xb3: {
        if (left < 3u) return 0;
        const nj_field *f = nj_jit_static_field(vm, m->owner, ((unsigned)code[1] << 8) | code[2]);
        if (!f || f->owner->state != NJ_CLASS_READY) return 0;
        b->field = f;
        b->length = 3u;
        b->need = op == 0xb3 ? f->width : 0;
        b->change = op == 0xb3 ? -(int)f->width : f->width;
        return 1;
    }
    case 0xb4: /* getfield */]=]
    "case 0xb4: { /* getfield:"
    "case 0xc0:
        a64_load(w, A64_T0, A64_SP_ARG, top - 8, 1);
        android_cast_guard(w, b, fault);
        return;
    case 0xb2: case 0xb3: android_static(w, b, top); return;
    case 0xb4: { /* getfield:"

    # Extend both the decoder and emitter. Keep aastore's assignability check in Java dispatch.
    "case 0x2e:" "case 0x32: case 0x33: case 0x34: case 0x35: case 0x2e:"
    "case 0x4f:" "case 0x54: case 0x55: case 0x56: case 0x4f:"
    [=[a64_guard_null(w, A64_T0, fault);
        a64_load(w, A64_T1, A64_SP_ARG, top -]=]
    [=[android_heap_guard(w, fault);
        unsigned kind = android_array_kind(op);
        unsigned shift = android_array_shift(kind);
        a64_load(w, A64_T1, A64_SP_ARG, top -]=]
    [=[case 0x2e: { /* iaload: index, array -> value */
        a64_load(w, A64_T0, A64_SP_ARG, top - 16, 1);]=]
    [=[case 0x2e: { /* iaload: index, array -> value */
        if (b->vector_data_offset) {
            // elementAt must check the logical count before the backing array capacity.
            a64_load(w, A64_T0, A64_SP_ARG, top - 16, 1);
            android_guard_receiver(w, b, fault);
            a64_load(w, A64_T1, A64_SP_ARG, top - 8, 0);
            a64_load(w, A64_T2, A64_T0, b->field->offset, 0);
            a64_cmp_reg(w, A64_T1, A64_T2);
            a64_bcond(w, 10u, fault); // signed index >= count, array guard rejects negative indices
            a64_load(w, A64_T0, A64_T0, b->vector_data_offset, 1);
        } else if (b->field) {
            a64_load(w, A64_T0, A64_VM, offsetof(nj_vm, statics), 1);
            a64_load(w, A64_T0, A64_T0, b->field->offset * A64_SLOT_BYTES, 1);
        } else a64_load(w, A64_T0, A64_SP_ARG, top - 16, 1);]=]
    "/* index, zero-extended */"
    [=[/* index, zero-extended */
        if (b->immediate) {
            a64_li32(w, A64_T2, (nj_u4)b->immediate);
            a64_r3(w, 0x0b000000u, A64_T1, A64_T1, A64_T2);
        }
        if (b->index_mask != -1) {
            a64_li32(w, A64_T2, (nj_u4)b->index_mask);
            a64_r3(w, 0x0a000000u, A64_T1, A64_T1, A64_T2);
        }]=]
    "a64_guard_eq(w, A64_T2, NJ_ARRAY_T_INT, fault);" "android_array_type(w, kind, fault);"
    "a64_add_shifted(w, A64_T2, A64_T2, A64_T1, 2);" "a64_add_shifted(w, A64_T2, A64_T2, A64_T1, shift);"
    [=[a64_load(w, A64_T0, A64_T2, 0, 0);
        a64_store(w, A64_T0, A64_SP_ARG, top - 16, 0);]=]
    [=[a64_mem_sized(w, A64_T0, A64_T2, 0, shift, 1, kind == NJ_ARRAY_T_BYTE || kind == NJ_ARRAY_T_SHORT);
        if (kind == NJ_ARRAY_T_BYTE) android_byte_result(w);
        if (b->field && !b->vector_data_offset) android_result(w, store, A64_T0, top - 8);
        else a64_store(w, A64_T0, A64_SP_ARG, top - 16, kind == NJ_ARRAY_T_REF);]=]
    "a64_store(w, A64_T0, A64_SP_ARG, top - 8, 0);"
    "android_result(w, store, A64_T0, top - 8);"
    "a64_store(w, A64_T0, A64_SP_ARG, top - 16, 0);"
    "android_result(w, store, A64_T0, top - 16);"
    "a64_store(w, A64_T1, A64_SP_ARG, top - 8, 0);"
    "android_result(w, store, A64_T1, top - 8);"
    "a64_store(w, A64_T1, A64_T2, 0, 0);" "a64_mem_sized(w, A64_T1, A64_T2, 0, shift, 0, 0);")
