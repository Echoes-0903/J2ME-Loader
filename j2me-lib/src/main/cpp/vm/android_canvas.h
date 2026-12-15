#pragma once
#include "runtime.h"

nj_ref android_canvas(nj_vm *vm);
int android_present(nj_vm *vm, int video);
void android_observe(nj_vm *vm);
void android_cpu_screen(nj_vm *vm);
void android_accelerate(nj_vm *vm, nj_gfx *g);
void android_clear(nj_vm *vm, nj_surface *s, int x0, int y0, int x1, int y1);
void android_draw_text(nj_vm *, nj_gfx *, const nj_u2 *, int, int, int, int);
