include(FetchContent)
FetchContent_Declare(nanoj2me
    URL https://codeload.github.com/lucinhu/nano_j2me/tar.gz/98b07ee23b9c645614f5b8bdf70c6081a577a2a1
    URL_HASH SHA256=3fd7637be72e79d889109b584cd96ccb3f1af23685286d7ef431b122cd0aad63)
FetchContent_Populate(nanoj2me)
set(nano "${nanoj2me_SOURCE_DIR}")

FetchContent_Declare(lz4
    URL https://codeload.github.com/lz4/lz4/tar.gz/refs/tags/v1.10.0
    URL_HASH SHA256=537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b)
FetchContent_Populate(lz4)

# Same standalone Oaknut revision as Azahar's ARM64 shader compiler.
FetchContent_Declare(oaknut
    URL https://codeload.github.com/merryhime/oaknut/tar.gz/6b1d57ea7ed4882d32a91eeaa6557b0ecb4da152
    URL_HASH SHA256=9c2e195bc756615eda6f1c183c114acd77c06d5a1605dc744efd6171855d6ecd)
FetchContent_Populate(oaknut)

# Embed the interpreter without the standalone runner, client or platform ports.
file(GLOB runtime "${nano}/src/core/*.c" "${nano}/src/midp/*.c"
                  "${nano}/src/gfx/*.c" "${nano}/src/zip/*.c")
include(rms.cmake)
include(files.cmake)
include(builtins.cmake)
add_library(j2me_vm SHARED vm.c oak_method.cpp "${lz4_SOURCE_DIR}/lib/lz4.c" ${runtime} "${nano}/src/port/common/nj_system_amr.c")
target_sources(j2me_vm PRIVATE "${nano}/src/port/gles2/nj_gl_api.c")
target_include_directories(j2me_vm PRIVATE "${nano}/src/port/gles2")
target_compile_features(j2me_vm PRIVATE cxx_std_20)
target_include_directories(j2me_vm PRIVATE "${oaknut_SOURCE_DIR}/include" "${lz4_SOURCE_DIR}/lib" "${CMAKE_CURRENT_SOURCE_DIR}" "${nano}/include" "${nano}/src/core" "${nano}/src/midp" "${nano}/src/gfx")
target_compile_definitions(j2me_vm PRIVATE NJ_PIXFMT=2 NJ_ENABLE_JIT=1 NJ_ENABLE_JPEG=1
    # Built-ins, game classes and lazily resolved array types share the table.
    NJ_MAX_CLASSES=1024
    # Keep active game methods and their compiled blocks resident across frames.
    NJ_JIT_MAX_BLOCK_INSNS=128 NJ_JIT_MAX_FAULTS=16
    NJ_JIT_CACHE_ENTRIES=512 NJ_JIT_CACHE_WAYS=4
    NJ_JIT_METHOD_ENTRIES=512 NJ_JIT_METHOD_ARENA_BYTES=262144 NJ_JIT_HOT_THRESHOLD=128
    NJ_ENABLE_AMR=0 NJ_ENABLE_SYSTEM_AMR=0 NJ_ENABLE_VIDEO=0 NJ_ENABLE_MP3=0
    NJ_ENABLE_MIDI=0 NJ_ENABLE_GFX_ACCEL=1 NJ_ENABLE_M3G=1 NJ_ENABLE_MASCOT=1)
target_compile_options(j2me_vm PRIVATE -fvisibility=hidden)
target_link_options(j2me_vm PRIVATE -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384)
target_link_libraries(j2me_vm PRIVATE log m z EGL GLESv3)

configure_file("${lz4_SOURCE_DIR}/lib/LICENSE" "${J2ME_LICENSE_DIR}/LZ4-BSD-2-Clause.txt" COPYONLY)
configure_file("${oaknut_SOURCE_DIR}/LICENSE" "${J2ME_LICENSE_DIR}/Oaknut-MIT.txt" COPYONLY)
configure_file("${nano}/LICENSE" "${J2ME_LICENSE_DIR}/NanoJ2ME-MIT.txt" COPYONLY)
foreach(notice third-party-code-MIT Liberation-Fonts-OFL source-han-sans-OFL)
    configure_file("${nano}/docs/licenses/${notice}.txt"
                   "${J2ME_LICENSE_DIR}/NanoJ2ME-${notice}.txt" COPYONLY)
endforeach()
