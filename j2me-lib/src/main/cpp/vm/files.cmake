# Adapt only the drive names in the pinned JSR 75 implementation. Keep its
# segment checks, stream positions and FileConnection operations intact.
set(original "${nano}/src/midp/nj_lib_fc.c")
list(REMOVE_ITEM runtime "${original}")
file(READ "${original}" fc)
string(FIND "${fc}" "    /* Only \"file:///root/" start)
string(FIND "${fc}" "    /* Walk the remainder" end)
if(start LESS 0 OR end LESS_EQUAL start)
    message(FATAL_ERROR "NanoJ2ME FileConnection integration needs review")
endif()
string(SUBSTRING "${fc}" 0 ${start} prefix)
string(SUBSTRING "${fc}" ${end} -1 suffix)
set(drives [=[
    char drive;
    if (!strncmp(url, "file:///C:/", 11) || !strncmp(url, "file:///c:/", 11)) {
        drive = 'c';
        p = url + 11;
    } else if (!strncmp(url, "file:///E:/", 11) || !strncmp(url, "file:///e:/", 11)) {
        drive = 'e';
        p = url + 11;
    } else if (!strncmp(url, "file:///root/", 13)) {
        drive = 'c';
        p = url + 13;
    } else {
        return -1;
    }
    int len = snprintf(out, cap, "%s/%c/", root, drive);
    if (len < 0 || (nj_size)len >= cap) return -1;
    n = (nj_size)len;

]=])
set(fc "${prefix}${drives}${suffix}")
string(REPLACE [=[    s = fc_root(vm) ? nj_string_new(vm, NJ_FC_ROOT_NAME) : NULL;
    if (s) {]=]
    [=[    for (int i = 0; fc_root(vm) && i < 2; i++) {
        s = nj_string_new(vm, i ? "e:/" : "c:/");
        if (!s) return NJ_ERR;]=] fc "${fc}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/android_fc.c" "${fc}")
list(APPEND runtime "${CMAKE_CURRENT_BINARY_DIR}/android_fc.c")
