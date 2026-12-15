# Keep Nano's object model, filters and enumerations, but route persistence to
# Android's RecordStore. Work only on the pinned source in the build directory.
set(original "${nano}/src/midp/nj_lib_rms.c")
list(REMOVE_ITEM runtime "${original}")
file(READ "${original}" rms)
function(replace_rms first after replacement)
    string(FIND "${rms}" "${first}" start)
    string(FIND "${rms}" "${after}" end)
    if(start LESS 0 OR end LESS_EQUAL start)
        message(FATAL_ERROR "NanoJ2ME RMS integration needs review at ${first}")
    endif()
    string(SUBSTRING "${rms}" 0 ${start} prefix)
    string(SUBSTRING "${rms}" ${end} -1 suffix)
    set(rms "${prefix}${replacement}${suffix}" PARENT_SCOPE)
endfunction()

replace_rms("typedef struct rs_writer" "static nj_ref rs_open_common_body" "#include \"android_rms.h\"\n")
replace_rms("    char path[320];" "    if (!name) {" "\n")
replace_rms("    rs_path(vm, nbuf" "    rs = nj_object_new(vm, NJ_C_RECORDSTORE)" "")
replace_rms("    if (exists) {" "static nj_ref rs_open_common(" [=[
    if (!android_read(vm, rs, name, recs, ids, create_if_missing)) {
        rs_seti(vm, rs, NJ_F_RS_OPEN, 0);
        return NULL;
    }
    return rs;
}

]=])
replace_rms("    rs_delete_file(vm, nbuf);" "NJFN(rs_close)" "    return android_delete(vm, name);\n}\n\n")
replace_rms("NJFN(rs_listNames)" "NJFN(rs_listener_noop)" "NJFN(rs_listNames) { return android_list(vm, ret); }\n\n")

# A close must never flush an old snapshot over a newer store.
string(REPLACE "        if (rs_save(vm, rs, 0) != NJ_OK) return NJ_ERR;" "" rms "${rms}")
replace_rms("    if (rs_save(vm, rs, 1) != NJ_OK) {" "    return id;" "")
string(REPLACE "    if (rs_save(vm, rs, 1) != NJ_OK) return NJ_ERR;" "" rms "${rms}")
string(REPLACE "    rs_seti(vm, rs, NJ_F_RS_NEXTID, id + 1);"
    "    if (!android_write(vm, rs, id, copy, 1)) return NJ_ERR;\n    rs_seti(vm, rs, NJ_F_RS_NEXTID, id + 1);" rms "${rms}")
string(REPLACE "        if (!vec_set(vm, recs, idx, copy))"
    "        if (!android_write(vm, rs, NJ_ARG_INT(args, 0), copy, 0)) return NJ_ERR;\n        if (!vec_set(vm, recs, idx, copy))" rms "${rms}")
string(REPLACE "    if (!vec_del(vm, recs, idx)"
    "    if (!android_write(vm, rs, NJ_ARG_INT(args, 0), NULL, 0)) return NJ_ERR;\n    if (!vec_del(vm, recs, idx)" rms "${rms}")
string(REPLACE "    FLD(NJ_F_RS_NAME," "    FLD(\"androidVersion\", \"I\", 0),\n    FLD(NJ_F_RS_NAME," rms "${rms}")
replace_rms("NJFN(rs_getVersion)" "static nj_s4 rs_do_add" [=[
NJFN(rs_getVersion)
{
    if (rs_require_open(vm, NJ_THIS(args)) != NJ_OK) return NJ_ERR;
    ret->i = rs_geti(vm, NJ_THIS(args), "androidVersion");
    return NJ_OK;
}

]=])
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/android_rms.c" "${rms}")
list(APPEND runtime "${CMAKE_CURRENT_BINARY_DIR}/android_rms.c")
