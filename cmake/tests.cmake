# Smoke tests.
#
# Included from the top-level CMakeLists.txt after sources.cmake. Every target
# here is a standalone binary: it compiles the module it exercises straight from
# source.

include(CTest)

if(NOT BUILD_TESTING)
    return()
endif()

# The smoke tests drive their setup from assert(), so NDEBUG must not remove
# those calls in optimizing builds.
add_compile_options(-UNDEBUG)

# vita2native_add_smoke(<name>
#     SOURCES <source>...
#     [LIBS <library>...]        link libraries
#     [INCLUDES <directory>...]  extra include directories
#     [DEFINES <define>...]      extra compile definitions
#     [ARGUMENTS <argument>...]  ctest arguments
#     [NO_TEST])                 build only, do not register with ctest
#
# `include` and `external/vita-headers/include` as well as `_GNU_SOURCE=1` are
# implied: every test needs them and 31 copies of the same block was the reason
# this helper exists. source/settings.c is added to every test as well, because
# almost every module reads a knob through it.
function(vita2native_add_smoke name)
    cmake_parse_arguments(SMOKE "NO_TEST" "" "SOURCES;LIBS;INCLUDES;DEFINES;ARGUMENTS" ${ARGN})

    add_executable(${name} ${SMOKE_SOURCES} ${CMAKE_SOURCE_DIR}/source/settings.c)
    target_include_directories(${name} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/external/vita-headers/include
        ${CMAKE_SOURCE_DIR}/external/Vita3K/external/stb
        "${CMAKE_BINARY_DIR}/generated"
        ${SMOKE_INCLUDES}
    )
    target_compile_definitions(${name} PRIVATE _GNU_SOURCE=1 ${SMOKE_DEFINES})

    target_include_directories(${name} PRIVATE ${SDL2_INCLUDE_DIRS})
    if(SDL2_LIBRARY_DIRS)
        target_link_directories(${name} PRIVATE ${SDL2_LIBRARY_DIRS})
    endif()

    target_link_libraries(${name} PRIVATE ${SMOKE_LIBS} ${SDL2_LIBRARIES})

    if(NOT SMOKE_NO_TEST)
        add_test(NAME ${name} COMMAND ${name} ${SMOKE_ARGUMENTS})
    endif()
endfunction()

# Every test builds here, but one group only runs where there is a display:
#
#   needs a GL/EGL context : gfx_smoke gl_thread_smoke egl_window_smoke
#                            gxm_draw_smoke display_egl_smoke
#
# The rest emulate guest structs by putting host pointers in 32-bit fields, which
# is sound because this project only ever builds for 32-bit ARM.

vita2native_add_smoke(settings_smoke
    SOURCES tests/settings_smoke.c
    ARGUMENTS ${CMAKE_SOURCE_DIR})

vita2native_add_smoke(frame_skip_smoke
    SOURCES tests/frame_skip_smoke.c source/frame_skip.c)

vita2native_add_smoke(frame_profile_smoke
    SOURCES tests/frame_profile_smoke.c source/frame_profile.c
    LIBS pthread)

vita2native_add_smoke(cli_smoke
    SOURCES tests/cli_smoke.c source/cli.c external/argparse/argparse.c
    INCLUDES external/argparse)

vita2native_add_smoke(host_smoke
    SOURCES
        tests/host_smoke.c
        source/host/host_fs.c
        source/host/host_thread.c
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread)

vita2native_add_smoke(mspace_smoke
    SOURCES tests/mspace_smoke.c source/mspace.c)

vita2native_add_smoke(ctrl_script_smoke
    SOURCES
        tests/ctrl_script_smoke.c
        source/modules/SceCtrl_sdl.c
        source/modules/SceCtrl_common.c
        source/modules/SceCtrl_script.c
        source/host/host_video_sdl.c
    LIBS pthread ${CMAKE_DL_LIBS})

vita2native_add_smoke(regmgr_smoke
    SOURCES tests/regmgr_smoke.c source/modules/SceRegistryMgr.c)

vita2native_add_smoke(extra_imports_smoke
    SOURCES
        tests/extra_imports_smoke.c
        source/module.c
        source/modules/SceAdhoc.c
        source/modules/SceMediaExport.c
        source/modules/ScePromoterUtil.c
        source/modules/SceUsbMtp.c
    LIBS pthread)

vita2native_add_smoke(jpeg_smoke
    SOURCES
        tests/jpeg_smoke.c
        source/module.c
        source/modules/SceJpeg.c
        source/stb_image_impl.c
        source/stb_image_write_impl.c
    INCLUDES external/Vita3K/external/stb
    LIBS pthread m)

vita2native_add_smoke(camera_smoke
    SOURCES tests/camera_smoke.c source/module.c source/modules/SceCamera.c
    LIBS pthread)

vita2native_add_smoke(gfx_smoke
    SOURCES tests/gfx_smoke.c ${VITA2NATIVE_HOST_GFX_SOURCES}
    INCLUDES external/khronos/include
    LIBS ${CMAKE_DL_LIBS} m)

vita2native_add_smoke(gpu_bench
    SOURCES tests/gpu_bench.c ${VITA2NATIVE_HOST_GFX_SOURCES}
    INCLUDES source/host external/khronos/include
    LIBS ${CMAKE_DL_LIBS} m
    NO_TEST)

vita2native_add_smoke(gl_thread_smoke
    SOURCES tests/gl_thread_smoke.c ${VITA2NATIVE_HOST_GFX_SOURCES}
    INCLUDES source/host external/khronos/include
    LIBS pthread ${CMAKE_DL_LIBS} m)

# Interactive display check: presents a moving pattern through DRM/KMS or
# fbdev. Not a ctest entry because it needs a real panel and runs until the
# requested duration expires.
vita2native_add_smoke(present_probe
    SOURCES tests/present_probe.c source/host/host_video_sdl.c
    DEFINES _FILE_OFFSET_BITS=64
    NO_TEST)

# Virtual gamepad used to validate the evdev input path without touching the
# hardware (needs /dev/uinput and usually root).
vita2native_add_smoke(uinput_pad
    SOURCES tests/uinput_pad.c
    NO_TEST)

vita2native_add_smoke(audio_smoke
    SOURCES
        tests/audio_smoke.c
        source/modules/SceAudio.c
        ${VITA2NATIVE_AUDIO_SOURCE}
        source/host/host_thread.c
        source/log.c
        source/netlog.c
    INCLUDES source/modules
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m)

vita2native_add_smoke(sync_smoke
    SOURCES
        tests/sync_smoke.c
        source/modules/SceKernelSync.c
        source/host/host_thread.c
        source/log.c
        source/netlog.c
    INCLUDES source/modules external/mlib
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m)

vita2native_add_smoke(threadmgr_smoke
    SOURCES
        tests/threadmgr_smoke.c
        source/modules/SceKernelThreadMgr.c
        source/modules/SceKernelSync.c
        source/modules/SceKernelLocks.c
        source/modules/SceKernelEvent.c
        source/host/host_thread.c
        source/log.c
        source/netlog.c
    INCLUDES source/modules external/mlib
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m)

vita2native_add_smoke(audiodec_smoke
    SOURCES
        tests/audiodec_smoke.c
        source/modules/SceAudiodec.c
        source/minimp3_impl.c
        source/log.c
        source/netlog.c
        source/host/host_thread.c
        ${VITA2NATIVE_ATRAC9_SOURCES}
    INCLUDES
        source/modules external/minimp3
        external/Vita3K/external/LibAtrac9/C/src
        external/mlib external/faad2/include
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m faad)

vita2native_add_smoke(atrac_smoke
    SOURCES
        tests/atrac_smoke.c
        source/modules/SceAtrac.c
        source/log.c
        source/netlog.c
        source/host/host_thread.c
        ${VITA2NATIVE_ATRAC9_SOURCES}
    INCLUDES source/modules external/Vita3K/external/LibAtrac9/C/src external/mlib
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m)

vita2native_add_smoke(apputil_smoke
    SOURCES
        tests/apputil_smoke.c
        source/modules/SceAppUtil.c
        source/host/host_fs.c
        source/log.c
        source/netlog.c
        source/host/host_thread.c
    INCLUDES source/modules
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m)

vita2native_add_smoke(libc_format_smoke
    SOURCES
        tests/libc_format_smoke.c
        source/modules/SceLibc.c
        source/module.c
        source/host/host_fs.c
        source/host/host_psarc.c
        source/host/host_thread.c
        source/mspace.c
        source/log.c
        source/netlog.c
        external/Vita3K/external/miniz/miniz.c
    INCLUDES source/modules external/Vita3K/external
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m)

vita2native_add_smoke(fios2_smoke
    SOURCES
        tests/fios2_smoke.c
        source/modules/SceFios2.c
        source/host/host_fs.c
        source/log.c
        source/netlog.c
        source/host/host_thread.c
    INCLUDES source/modules
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m)

vita2native_add_smoke(fiber_smoke
    SOURCES
        tests/fiber_smoke.c
        source/modules/SceFiber.c
        source/log.c
        source/netlog.c
        source/host/host_thread.c
    LIBS pthread)

vita2native_add_smoke(pgf_smoke
    SOURCES tests/pgf_smoke.c source/modules/ScePgf.c
    INCLUDES external/font8x8
    LIBS m)

vita2native_add_smoke(appmgr_smoke
    SOURCES tests/appmgr_smoke.c source/modules/SceAppMgr.c source/host/host_fs.c)

vita2native_add_smoke(aeabi_smoke
    SOURCES tests/aeabi_smoke.c source/modules/SceLibKernelAeabi.c)

vita2native_add_smoke(sqlite_smoke
    SOURCES
        tests/sqlite_smoke.c
        source/modules/SceSqlite.c
        external/sqlite/sqlite3.c
        source/host/host_fs.c
        source/host/host_thread.c
    INCLUDES source/modules external/sqlite
    DEFINES _FILE_OFFSET_BITS=64
    LIBS pthread m)

vita2native_add_smoke(net_smoke
    SOURCES
        tests/net_smoke.c
        source/modules/SceNet.c
        source/modules/SceNetCtl.c
        source/host/host_thread.c
    LIBS pthread m)

vita2native_add_smoke(processmgr_smoke
    SOURCES
        tests/processmgr_smoke.c
        source/module.c
        source/modules/SceProcessmgr.c
        source/host/host_fs.c
        source/host/host_thread.c
    LIBS pthread m)

# Stores guest pointers in 32-bit struct fields, which is sound on a 32-bit target.
vita2native_add_smoke(dialog_smoke
    SOURCES
        tests/dialog_smoke.c
        tests/dialog_deps_stub.c
        source/modules/SceCommonDialog.c
        source/host/host_thread.c
    LIBS pthread)

vita2native_add_smoke(dialog_overlay_smoke
    SOURCES
        tests/dialog_overlay_smoke.c
        tests/dialog_deps_stub.c
        source/module.c
        source/modules/SceCommonDialog.c
        source/modules/common_dialog_overlay.c
        source/host/host_thread.c
    INCLUDES external/font8x8
    LIBS pthread)

vita2native_add_smoke(avplayer_smoke
    SOURCES
        tests/avplayer_smoke.c
        source/module.c
        source/modules/SceAvPlayer.c
        source/host/host_fs.c
        source/host/host_thread.c
    INCLUDES ${VITA2NATIVE_FFMPEG_INCLUDE_DIR}
    DEFINES _FILE_OFFSET_BITS=64
    ARGUMENTS
        "${CMAKE_SOURCE_DIR}/tests/assets/avplayer-fixture.mp4"
        "${CMAKE_SOURCE_DIR}"
    LIBS ${VITA2NATIVE_FFMPEG_LIBRARIES} pthread m)

vita2native_add_smoke(touch_smoke
    SOURCES
        tests/touch_smoke.c
        source/modules/SceTouch_linux.c
        source/host/host_thread.c
        source/host/host_video_sdl.c
    LIBS pthread m ${CMAKE_DL_LIBS})

vita2native_add_smoke(http_smoke
    SOURCES tests/http_smoke.c source/modules/SceHttp.c source/modules/SceSsl.c
    LIBS pthread dl m)

vita2native_add_smoke(ngs_smoke
    SOURCES
        tests/ngs_smoke.c
        source/modules/SceNgs.c
        source/modules/SceNgs_render.c
        ${VITA2NATIVE_ATRAC9_SOURCES}
    INCLUDES external/Vita3K/external/LibAtrac9/C/src
    LIBS pthread)

vita2native_add_smoke(overlay_smoke
    SOURCES
        tests/overlay_smoke.c
        source/overlay.c
        "${VITA2NATIVE_SERIF_FONT_HEADER}"
    ARGUMENTS "${CMAKE_SOURCE_DIR}/tests/assets/overlay-fixture.png"
    LIBS m)

vita2native_add_smoke(egl_window_smoke
    SOURCES tests/egl_window_smoke.c ${VITA2NATIVE_HOST_GFX_SOURCES}
    INCLUDES source/host external/khronos/include
    LIBS ${CMAKE_DL_LIBS} m)
if(VITA2NATIVE_OVERLAY_PNG)
    target_compile_definitions(egl_window_smoke PRIVATE V2N_TEST_CUSTOM_OVERLAY=1)
endif()

vita2native_add_smoke(display_egl_smoke
    SOURCES
        tests/display_egl_smoke.c
        source/modules/SceDisplay.c
        source/modules/SceCommonDialog.c
        source/modules/common_dialog_overlay.c
        source/modules/fps_overlay.c
        ${VITA2NATIVE_HOST_GFX_SOURCES}
        source/host/host_video_sdl.c
        source/host/host_thread.c
        source/log.c
        source/netlog.c
    INCLUDES
        source/host
        external/khronos/include
        external/Vita3K/external/LibAtrac9/C/src
        external/font8x8
        DEFINES _FILE_OFFSET_BITS=64
    LIBS ${CMAKE_DL_LIBS} m pthread)

# shader_smoke takes a .gxp path, so it registers one ctest entry per fixture
# instead of through the helper's ARGUMENTS.
vita2native_add_smoke(shader_smoke
    SOURCES
        tests/shader_smoke.c
        source/glsl_lod.cpp
        source/spirv_cross_glsl_es.cpp
        source/vita3k_shader_recompiler_iface_c.cpp
    LIBS shader glslang spirv-cross-glsl spirv-cross-core fmt-header-only m
    NO_TEST)
add_test(NAME shader_smoke_clear
    COMMAND shader_smoke
        ${CMAKE_SOURCE_DIR}/external/Vita3K/tools/native-tool/src/shaders/clear_v.gxp)
add_test(NAME shader_smoke_texture
    COMMAND shader_smoke
        ${CMAKE_SOURCE_DIR}/external/Vita3K/tools/native-tool/src/shaders/texture_f.gxp)

vita2native_add_smoke(glsl_lod_smoke
    SOURCES tests/glsl_lod_smoke.c source/glsl_lod.cpp)

vita2native_add_smoke(texture_smoke
    SOURCES tests/texture_smoke.c ${VITA2NATIVE_GXM_TEXTURE_SOURCES}
    INCLUDES external/Vita3K/vita3k/renderer/include)

vita2native_add_smoke(texture_u1555_smoke
    SOURCES tests/texture_u1555_smoke.c ${VITA2NATIVE_GXM_TEXTURE_SOURCES}
    INCLUDES external/Vita3K/vita3k/renderer/include)

vita2native_add_smoke(gxm_draw_smoke
    SOURCES
        tests/gxm_draw_smoke.c
        ${VITA2NATIVE_HOST_GFX_SOURCES}
        source/host/host_thread.c
        source/host/host_fs.c
        ${VITA2NATIVE_GXM_TEXTURE_SOURCES}
        source/modules/SceGxm.c
        source/glsl_lod.cpp
        source/spirv_cross_glsl_es.cpp
        source/vita3k_shader_recompiler_iface_c.cpp
        source/stb_image_write_impl.c
    INCLUDES
        source/host
        external/khronos/include
        external/Vita3K/external/stb
        external/Vita3K/external/LibAtrac9/C/src
        external/Vita3K/vita3k/renderer/include
    LIBS
        shader glslang spirv-cross-glsl spirv-cross-core fmt-header-only
        m pthread ${CMAKE_DL_LIBS}
    ARGUMENTS ${CMAKE_SOURCE_DIR}/external/Vita3K/tools/native-tool/src/shaders)
