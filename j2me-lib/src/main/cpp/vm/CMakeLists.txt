include(FetchContent)
FetchContent_Declare(nanoj2me
    URL https://codeload.github.com/lucinhu/nano_j2me/tar.gz/98b07ee23b9c645614f5b8bdf70c6081a577a2a1
    URL_HASH SHA256=3fd7637be72e79d889109b584cd96ccb3f1af23685286d7ef431b122cd0aad63)
FetchContent_Populate(nanoj2me)
set(nano "${nanoj2me_SOURCE_DIR}")

# Embed the interpreter without the standalone runner, client or platform ports.
file(GLOB runtime "${nano}/src/core/*.c" "${nano}/src/midp/*.c"
                  "${nano}/src/gfx/*.c" "${nano}/src/zip/*.c")
include(rms.cmake)
include(files.cmake)
include(builtins.cmake)
add_library(j2me_vm SHARED vm.c ${runtime} "${nano}/src/port/common/nj_system_amr.c")
target_include_directories(j2me_vm PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${nano}/include" "${nano}/src/core" "${nano}/src/midp")
target_compile_definitions(j2me_vm PRIVATE NJ_PIXFMT=2 NJ_ENABLE_JIT=1 NJ_ENABLE_JPEG=1
    NJ_ENABLE_AMR=0 NJ_ENABLE_SYSTEM_AMR=0 NJ_ENABLE_VIDEO=0 NJ_ENABLE_MP3=0
    NJ_ENABLE_MIDI=0 NJ_ENABLE_M3G=1 NJ_ENABLE_MASCOT=1)
target_compile_options(j2me_vm PRIVATE -fvisibility=hidden)
target_link_options(j2me_vm PRIVATE -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384)
target_link_libraries(j2me_vm PRIVATE log m)

configure_file("${nano}/LICENSE" "${J2ME_LICENSE_DIR}/NanoJ2ME-MIT.txt" COPYONLY)
foreach(notice third-party-code-MIT Liberation-Fonts-OFL source-han-sans-OFL)
    configure_file("${nano}/docs/licenses/${notice}.txt"
                   "${J2ME_LICENSE_DIR}/NanoJ2ME-${notice}.txt" COPYONLY)
endforeach()
