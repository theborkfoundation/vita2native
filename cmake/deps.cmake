# Third-party dependencies, backends and vendored source lists.
#
# Included from the top-level CMakeLists.txt after the project() call. Nothing
# here creates our own targets apart from the vendored static libraries.

include(GNUInstallDirs)

# --- Platform backends -------------------------------------------------------
#
# One backend pair for every target: SceDisplay hands the GPU's render target to
# the host video layer, which picks the scanout (KMS) or window (EGL) surface,
# and SceCtrl takes its input from that same layer, which samples SDL pads and
# keyboards on the video thread.
#
# SDL is linked, in the version the target's own packages ship, so the build
# needs a sysroot per Debian architecture (tools/debian-sysroot.py). The
# packages are the ones the devices run, so the headers, the ABI and the SONAME
# the binary records cannot disagree with the runtime.

if(VITA2NATIVE_SYSROOT)
    # PKG_CONFIG_LIBDIR points at the sysroot's .pc files, but
    # PKG_CONFIG_SYSROOT_DIR is deliberately left unset: zig applies --sysroot to
    # absolute -L paths itself, so pre-prefixing them here would search inside
    # the sysroot twice.
    set(ENV{PKG_CONFIG_LIBDIR}
        "${VITA2NATIVE_SYSROOT}/usr/lib/${VITA2NATIVE_MULTIARCH}/pkgconfig:${VITA2NATIVE_SYSROOT}/usr/lib/pkgconfig:${VITA2NATIVE_SYSROOT}/usr/share/pkgconfig")
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)

if(VITA2NATIVE_SYSROOT)
    # zig applies --sysroot to -L but not to -I, so include directories have to
    # be made absolute here while library directories stay as the .pc file wrote
    # them. /usr/include is skipped: the toolchain already adds it as -isystem,
    # and naming it again puts glibc ahead of zig's libc++ wrapper headers.
    set(_v2n_sdl_includes "")
    foreach(_v2n_include IN LISTS SDL2_INCLUDE_DIRS)
        if(NOT "${_v2n_include}" STREQUAL "/usr/include")
            list(APPEND _v2n_sdl_includes "${VITA2NATIVE_SYSROOT}${_v2n_include}")
        endif()
    endforeach()
    set(SDL2_INCLUDE_DIRS "${_v2n_sdl_includes}")
endif()

set(VITA2NATIVE_DISPLAY_SOURCE source/modules/SceDisplay.c)
set(VITA2NATIVE_CTRL_SOURCE source/modules/SceCtrl_sdl.c)
set(VITA2NATIVE_AUDIO_SOURCE source/modules/SceAudio_sdl.c)

# --- FFmpeg (LGPL, minimal static armhf build) ------------------------------
#
# SceAvPlayer decodes H.264/AAC through a pinned minimal FFmpeg built by
# tools/ffmpeg-armhf.py into build/ffmpeg-armhf. Only the MOV demuxer, H.264/AAC
# decoders/parsers and libswresample are enabled; there is no system libav*
# dependency.

set(VITA2NATIVE_FFMPEG_PREFIX "${CMAKE_SOURCE_DIR}/build/ffmpeg-armhf"
    CACHE PATH "Minimal static armhf FFmpeg prefix (tools/ffmpeg-armhf.py)")
set(VITA2NATIVE_FFMPEG_INCLUDE_DIR "${VITA2NATIVE_FFMPEG_PREFIX}/include")
set(VITA2NATIVE_FFMPEG_LIB_DIR "${VITA2NATIVE_FFMPEG_PREFIX}/lib")
if(NOT EXISTS "${VITA2NATIVE_FFMPEG_INCLUDE_DIR}/libavcodec/avcodec.h")
    message(FATAL_ERROR
        "No armhf FFmpeg at ${VITA2NATIVE_FFMPEG_PREFIX}.\n"
        "Build it once with:\n"
        "    tools/ffmpeg-armhf.py")
endif()
foreach(_v2n_avlib avformat avcodec swresample avutil)
    if(NOT EXISTS "${VITA2NATIVE_FFMPEG_LIB_DIR}/lib${_v2n_avlib}.a")
        message(FATAL_ERROR
            "Missing ${VITA2NATIVE_FFMPEG_LIB_DIR}/lib${_v2n_avlib}.a; run tools/ffmpeg-armhf.py")
    endif()
endforeach()
set(VITA2NATIVE_FFMPEG_LIBRARIES
    "${VITA2NATIVE_FFMPEG_LIB_DIR}/libavformat.a"
    "${VITA2NATIVE_FFMPEG_LIB_DIR}/libavcodec.a"
    "${VITA2NATIVE_FFMPEG_LIB_DIR}/libswresample.a"
    "${VITA2NATIVE_FFMPEG_LIB_DIR}/libavutil.a"
    m
    pthread)

# --- FAAD2 (GPLv2) -----------------------------------------------------------
#
# Provides the AAC decoder. Bundled as a static library and treated as
# third-party code for warning and sanitizer purposes.

file(GLOB FAAD2_SOURCES external/faad2/libfaad/*.c)
add_library(faad STATIC ${FAAD2_SOURCES})
target_include_directories(faad PUBLIC external/faad2/include PRIVATE external/faad2/libfaad)
target_compile_definitions(faad PRIVATE
    APPLY_DRC
    HAVE_INTTYPES_H=1
    HAVE_MEMCPY=1
    HAVE_STRING_H=1
    HAVE_STRINGS_H=1
    HAVE_SYS_STAT_H=1
    HAVE_SYS_TYPES_H=1
    STDC_HEADERS=1
    PACKAGE_VERSION="2.11.1"
)
target_compile_options(faad PRIVATE -w)
target_link_libraries(faad PUBLIC m)
set_source_files_properties(${FAAD2_SOURCES} PROPERTIES COMPILE_OPTIONS "-fno-sanitize=undefined")

# --- Vendored translation units ---------------------------------------------
#
# Third-party code with its own warning hygiene: the sqlite amalgamation, the
# dlmalloc copy and stb_image_write (which shifts a signed accumulator into the
# sign bit; well-defined on the target compilers in release builds, but Zig's
# debug instrumentation traps it).

set_source_files_properties(external/sqlite/sqlite3.c PROPERTIES COMPILE_OPTIONS "-w")
set_source_files_properties(external/argparse/argparse.c PROPERTIES COMPILE_OPTIONS "-w")
set_source_files_properties(source/mspace.c PROPERTIES COMPILE_OPTIONS "-w")
set_source_files_properties(
    source/stb_image_impl.c
    source/stb_image_write_impl.c
    PROPERTIES COMPILE_OPTIONS "-fno-sanitize=undefined"
)

# --- Vendored source lists ---------------------------------------------------
#
# Shared by the emulator target and the smoke tests that exercise them, so the
# file list exists once. LibAtrac9 alone was repeated in three targets.

set(VITA2NATIVE_ATRAC9_SOURCES
    external/Vita3K/external/LibAtrac9/C/src/band_extension.c
    external/Vita3K/external/LibAtrac9/C/src/bit_allocation.c
    external/Vita3K/external/LibAtrac9/C/src/bit_reader.c
    external/Vita3K/external/LibAtrac9/C/src/decinit.c
    external/Vita3K/external/LibAtrac9/C/src/decoder.c
    external/Vita3K/external/LibAtrac9/C/src/huffCodes.c
    external/Vita3K/external/LibAtrac9/C/src/imdct.c
    external/Vita3K/external/LibAtrac9/C/src/libatrac9.c
    external/Vita3K/external/LibAtrac9/C/src/quantization.c
    external/Vita3K/external/LibAtrac9/C/src/scale_factors.c
    external/Vita3K/external/LibAtrac9/C/src/tables.c
    external/Vita3K/external/LibAtrac9/C/src/unpack.c
    external/Vita3K/external/LibAtrac9/C/src/utility.c
)

set(VITA2NATIVE_GXM_TEXTURE_SOURCES
    source/gxm_texture.c
    source/gxm_texture_pvrtc.cpp
    source/gxm_texture_pvrtc_fast.c
    external/Vita3K/vita3k/renderer/src/texture/pvrt-dec.cpp
)

# Embed the presentation artwork in every target using the GL presenter. The
# default is the shipped banner; an empty value falls back to the generated
# blue-gray placeholder, which is useful for A/B comparisons.
set(VITA2NATIVE_OVERLAY_PNG "${CMAKE_SOURCE_DIR}/source/host/overlay-landscape.png"
    CACHE FILEPATH "PNG to embed in the presentation border")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(VITA2NATIVE_OVERLAY_HEADER "${CMAKE_BINARY_DIR}/generated/v2n_overlay_png.h")
set(_v2n_overlay_args "")
set(_v2n_overlay_deps "${CMAKE_SOURCE_DIR}/tools/embed-overlay.py")
if(VITA2NATIVE_OVERLAY_PNG)
    get_filename_component(_v2n_overlay_png "${VITA2NATIVE_OVERLAY_PNG}" ABSOLUTE
                           BASE_DIR "${CMAKE_SOURCE_DIR}")
    if(NOT EXISTS "${_v2n_overlay_png}")
        message(FATAL_ERROR "Overlay PNG not found: ${_v2n_overlay_png}")
    endif()
    list(APPEND _v2n_overlay_args --png "${_v2n_overlay_png}")
    list(APPEND _v2n_overlay_deps "${_v2n_overlay_png}")
endif()
add_custom_command(OUTPUT "${VITA2NATIVE_OVERLAY_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/embed-overlay.py"
            "${VITA2NATIVE_OVERLAY_HEADER}" ${_v2n_overlay_args}
    DEPENDS ${_v2n_overlay_deps}
    VERBATIM)

# The stats banner uses JetBrains Mono Nerd Font (ASCII + degree sign subset)
# at 10 px for both keys and values.
set(VITA2NATIVE_STATS_FONT_HEADER "${CMAKE_BINARY_DIR}/generated/v2n_stats_font.h")
add_custom_command(OUTPUT "${VITA2NATIVE_STATS_FONT_HEADER}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/generated"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/source/launcher/embed_asset.py"
            "${CMAKE_SOURCE_DIR}/source/launcher/assets/JetBrainsMonoNerdFontMono-Regular.ttf"
            "${VITA2NATIVE_STATS_FONT_HEADER}" v2n_stats_font
    DEPENDS "${CMAKE_SOURCE_DIR}/source/launcher/assets/JetBrainsMonoNerdFontMono-Regular.ttf"
            "${CMAKE_SOURCE_DIR}/source/launcher/embed_asset.py"
    VERBATIM)
set(VITA2NATIVE_STATS_BOLD_HEADER "${CMAKE_BINARY_DIR}/generated/v2n_stats_bold_font.h")
add_custom_command(OUTPUT "${VITA2NATIVE_STATS_BOLD_HEADER}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/generated"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/source/launcher/embed_asset.py"
            "${CMAKE_SOURCE_DIR}/source/launcher/assets/JetBrainsMonoNerdFontMono-Bold.ttf"
            "${VITA2NATIVE_STATS_BOLD_HEADER}" v2n_stats_bold_font
    DEPENDS "${CMAKE_SOURCE_DIR}/source/launcher/assets/JetBrainsMonoNerdFontMono-Bold.ttf"
            "${CMAKE_SOURCE_DIR}/source/launcher/embed_asset.py"
    VERBATIM)

# The virtual touch pointer uses Kenney's CC0 hand_point outline PNG (32x32).
set(VITA2NATIVE_POINTER_PNG_HEADER "${CMAKE_BINARY_DIR}/generated/v2n_pointer_png.h")
add_custom_command(OUTPUT "${VITA2NATIVE_POINTER_PNG_HEADER}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/generated"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/source/launcher/embed_asset.py"
            "${CMAKE_SOURCE_DIR}/source/launcher/assets/kenney_cursor_hand_point.png"
            "${VITA2NATIVE_POINTER_PNG_HEADER}" v2n_pointer_png
    DEPENDS "${CMAKE_SOURCE_DIR}/source/launcher/assets/kenney_cursor_hand_point.png"
            "${CMAKE_SOURCE_DIR}/source/launcher/embed_asset.py"
    VERBATIM)

# The modern Ukiyo-e banner sets the title in Liberation Serif Bold.
set(VITA2NATIVE_SERIF_FONT_HEADER "${CMAKE_BINARY_DIR}/generated/v2n_serif_font.h")
add_custom_command(OUTPUT "${VITA2NATIVE_SERIF_FONT_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/source/launcher/embed_asset.py"
            "${CMAKE_SOURCE_DIR}/source/launcher/assets/LiberationSerif-Bold.ttf"
            "${VITA2NATIVE_SERIF_FONT_HEADER}" v2n_serif_font
    DEPENDS "${CMAKE_SOURCE_DIR}/source/launcher/assets/LiberationSerif-Bold.ttf"
            "${CMAKE_SOURCE_DIR}/source/launcher/embed_asset.py"
    VERBATIM)

set(VITA2NATIVE_HOST_GFX_SOURCES
    source/frame_profile.c
    source/frame_skip.c
    source/overlay.c
    source/host/host_gfx.c
    source/host/host_gfx_gl.c
    source/host/host_gfx_readback.c
    source/host/host_overlay_image.c
    "${VITA2NATIVE_OVERLAY_HEADER}"
    "${VITA2NATIVE_STATS_FONT_HEADER}"
    "${VITA2NATIVE_STATS_BOLD_HEADER}"
    "${VITA2NATIVE_SERIF_FONT_HEADER}"
    "${VITA2NATIVE_POINTER_PNG_HEADER}"
    source/host/host_kms_present.c
    source/host/host_gfx_null.c
)
