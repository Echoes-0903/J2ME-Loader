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
