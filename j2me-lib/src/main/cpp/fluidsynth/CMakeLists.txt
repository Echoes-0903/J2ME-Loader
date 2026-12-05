cmake_minimum_required(VERSION 3.22)
project(J2meSoundFont LANGUAGES C CXX)

include(FetchContent)

# J2ME supplies the audio device and only loads uncompressed SF2 banks.
foreach(feature alsa aufile dbus ipv6 jack ladspa libsndfile midishare native-dls
                network oboe openmp opensles oss pipewire pulseaudio readline sdl3 signalsmith)
    set(enable-${feature} OFF CACHE BOOL "" FORCE)
endforeach()
set(enable-floats ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_link_options(-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384)

# FluidSynth 2.6.3
FetchContent_Declare(fluidsynth
    URL https://codeload.github.com/FluidSynth/fluidsynth/tar.gz/cd8b576ae6d33b805378356e5b33ec9f9c5b2e1b
    URL_HASH SHA256=2a0ddb3563ae72830f0020923186e505260544031a285cc37699833eb9908813)
FetchContent_MakeAvailable(fluidsynth)
# Android's native library packaging expects an unversioned SONAME.
set_property(TARGET libfluidsynth PROPERTY VERSION)
set_property(TARGET libfluidsynth PROPERTY SOVERSION)
file(MAKE_DIRECTORY "${J2ME_FLUID_LICENSE_DIR}")
configure_file("${fluidsynth_SOURCE_DIR}/LICENSE"
               "${J2ME_FLUID_LICENSE_DIR}/FluidSynth-LGPL-2.1.txt" COPYONLY)

add_library(j2me_soundfont SHARED soundfont.c)
target_link_libraries(j2me_soundfont PRIVATE libfluidsynth)
