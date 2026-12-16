#include "runtime.h"

// Public AffineTrans entries can change between calls. Cache only the
// resolved fields for this receiver class, including any inherited entries.
static nj_field **android_affine_fields(nj_vm *vm, nj_ref o) {
    Runtime *rt = vm->port->ud;
    if (!o || !o->cls) return NULL;
    if (rt->affine_class != o->cls) {
        rt->affine_class = NULL;
        for (int i = 0; i < M3_NXF; ++i) {
            rt->affine_fields[i] = m3_field(vm, o, xf_name[i], "I");
            if (!rt->affine_fields[i]) return NULL;
        }
        rt->affine_class = o->cls;
    }
    return rt->affine_fields;
}

// Included by nj_lib_mascot.c. Keep the Java declarations and native bindings in sync.
#define M3_DECLARE(cls, name, desc, fn) M(name, desc, 0),
#define M3_BIND(cls, name, desc, fn) {cls, name, desc, fn},
#define M3_XF_METHODS(X) \
    X(NJ_C_XF, "<init>", "([II)V", mascot_xf_set_arr_at) \
    X(NJ_C_XF, "rotationV", "(L" NJ_C_V3 ";I)V", mascot_xf_set_rotation)

#define M3_XF_ARRAY "[L" NJ_C_XF ";"
#define M3_FL_METHODS(X) \
    X(NJ_C_FL, "setAffineTrans", "(" M3_XF_ARRAY ")V", fl_set_array) \
    X(NJ_C_FL, "setAffineTransArray", "(" M3_XF_ARRAY ")V", fl_set_array) \
    X(NJ_C_FL, "selectAffineTrans", "(I)V", fl_select) \
    X(NJ_C_FL, "getParallelWidth", "()I", fl_width) \
    X(NJ_C_FL, "getParallelHeight", "()I", fl_height)

#define M3_FX_METHODS(X) \
    X(NJ_C_FX, "getSphereMap", "()L" NJ_C_TEX ";", mascot_fx_get_sphere_texture) \
    X(NJ_C_FX, "getShading", "()I", fx_shading) \
    X(NJ_C_FX, "getShadingType", "()I", fx_shading) \
    X(NJ_C_FX, "isSemiTransparentEnabled", "()Z", fx_transparent) \
    X(NJ_C_FX, "isTransparency", "()Z", fx_transparent) \
    X(NJ_C_FX, "getThreshold", "()I", fx_threshold) \
    X(NJ_C_FX, "getToonThreshold", "()I", fx_threshold) \
    X(NJ_C_FX, "getThresholdHigh", "()I", fx_high) \
    X(NJ_C_FX, "getToonHigh", "()I", fx_high) \
    X(NJ_C_FX, "getThresholdLow", "()I", fx_low) \
    X(NJ_C_FX, "getToonLow", "()I", fx_low)

NJFN(mascot_fl_get_xf);

// As on ART, index zero initially refers to the constructor's transform.
// Keep the array in the guest heap so later element changes and saves see the same objects.
NJFN(fl_init_array) {
    nj_value xf;
    if (mascot_fl_get_xf(vm, th, args, &xf) != NJ_OK) return NJ_ERR;
    nj_ref array = nj_object_array_new(vm, NJ_C_XF, 1);
    if (!array) return nj_throw_oom(vm);
    nj_array_set_ref(array, 0, xf.r);
    m3_set_ref(vm, NJ_THIS(args), "_transforms", M3_XF_ARRAY, array);
    return NJ_OK;
}

NJFN(fl_set_array) {
    nj_ref array = NJ_ARG_REF(args, 0);
    if (!array) return nj_throw(vm, "java/lang/NullPointerException", "transforms");
    for (nj_u4 i = 0; i < nj_array_length(array); ++i) {
        if (!nj_array_get_ref(array, i))
            return nj_throw(vm, "java/lang/NullPointerException", "transform");
    }
    m3_set_ref(vm, NJ_THIS(args), "_transforms", M3_XF_ARRAY, array);
    return NJ_OK;
}

NJFN(fl_select) {
    nj_ref self = NJ_THIS(args);
    nj_ref array = m3_ref(vm, self, "_transforms", M3_XF_ARRAY);
    nj_u4 index = (nj_u4)NJ_ARG_INT(args, 0);
    if (index >= nj_array_length(array))
        return nj_throw(vm, "java/lang/IllegalArgumentException", "transform index");
    m3_set_ref(vm, self, "_xf", "L" NJ_C_XF ";", nj_array_get_ref(array, index));
    return NJ_OK;
}

NJFN(fl_width)  { ret->i = m3_get(vm, NJ_THIS(args), "_width"); return NJ_OK; }
NJFN(fl_height) { ret->i = m3_get(vm, NJ_THIS(args), "_height"); return NJ_OK; }
NJFN(fx_transparent) { ret->i = m3_get(vm, NJ_THIS(args), "_semi"); return NJ_OK; }

// NJ_MR_TOON_PACK stores shading in bit zero, followed by three unsigned bytes.
NJFN(fx_shading)   { ret->i = m3_get(vm, NJ_THIS(args), "_sh") & 1; return NJ_OK; }
NJFN(fx_threshold) { ret->i = ((nj_u4)m3_get(vm, NJ_THIS(args), "_sh") >> 8) & 255; return NJ_OK; }
NJFN(fx_high)      { ret->i = ((nj_u4)m3_get(vm, NJ_THIS(args), "_sh") >> 16) & 255; return NJ_OK; }
NJFN(fx_low)       { ret->i = (nj_u4)m3_get(vm, NJ_THIS(args), "_sh") >> 24; return NJ_OK; }
