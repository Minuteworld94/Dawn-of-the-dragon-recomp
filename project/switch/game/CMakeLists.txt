# SpyroNX - the Switch build of the game (phase 2: WORK_LOG 166; phase 3, graphics: WORK_LOG 167).
# Configure with TOOLS\switch\toolchain-switch.cmake (project\switch\build-game.ps1).
#   nxsdk     the reXglue runtime for Horizon: the SDK's portable code + its POSIX files where newlib
#             covers them + our Switch replacements (project\switch\sdk_platform)
#   spyronx   the recompiled game + our hooks + Switch stand-ins for what is not there yet (renderer,
#             overlays) -> spyronx.nro
cmake_minimum_required(VERSION 3.20)
project(spyronx C CXX ASM)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")
# As the SDK's own builds (its CMakeLists: -fno-strict-aliasing -ffp-model=strict): no type-based
# alias assumptions, and no fusing of a multiply and an add into one rounding (the PowerPC code
# says exactly when it wants that).
add_compile_options(-fno-strict-aliasing -ffp-contract=off)

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(SDK "${ROOT}/TOOLS/src/rexglue-sdk")
set(GAME "${ROOT}/project/spyro_recomp")
set(NXP "${CMAKE_CURRENT_LIST_DIR}/../sdk_platform")

# ---- helper libraries the SDK uses ----
add_library(nx_fmt STATIC "${SDK}/thirdparty/fmt/src/format.cc" "${SDK}/thirdparty/fmt/src/os.cc")
target_include_directories(nx_fmt PUBLIC "${SDK}/thirdparty/fmt/include")

file(GLOB SPDLOG_SOURCES "${SDK}/thirdparty/spdlog/src/*.cpp")
add_library(nx_spdlog STATIC ${SPDLOG_SOURCES})
target_include_directories(nx_spdlog PUBLIC "${SDK}/thirdparty/spdlog/include")
target_compile_definitions(nx_spdlog PUBLIC SPDLOG_COMPILED_LIB SPDLOG_FMT_EXTERNAL SPDLOG_NO_TLS SPDLOG_NO_TZ_OFFSET)
target_link_libraries(nx_spdlog PUBLIC nx_fmt)

set(MSPACK "${SDK}/thirdparty/libmspack/libmspack/mspack")
add_library(nx_mspack STATIC "${MSPACK}/lzxd.c" "${MSPACK}/system.c")
target_include_directories(nx_mspack PUBLIC "${MSPACK}")

file(GLOB AES_SOURCES "${SDK}/thirdparty/aes_128/*.c")
add_library(nx_aes STATIC ${AES_SOURCES})
target_include_directories(nx_aes PUBLIC "${SDK}/thirdparty/aes_128")

add_library(nx_o1heap STATIC "${SDK}/thirdparty/o1heap/o1heap/o1heap.c")
target_include_directories(nx_o1heap PUBLIC "${SDK}/thirdparty/o1heap/o1heap")
target_compile_definitions(nx_o1heap PRIVATE "O1HEAP_CONFIG_HEADER=\"${SDK}/include/rex/o1heap_config.h\"")
target_compile_options(nx_o1heap PRIVATE -w)

# ---- the reXglue runtime ----
set(CORE "${SDK}/src/core")
set(NXSDK_SOURCES
  # core, portable
  ${CORE}/arena.cpp ${CORE}/bit_map.cpp ${CORE}/bit_stream.cpp ${CORE}/byte_stream.cpp ${CORE}/clock.cpp
  ${CORE}/cvar.cpp ${CORE}/exception_handler.cpp ${CORE}/filesystem.cpp ${CORE}/filesystem_wildcard.cpp
  ${CORE}/hash.cpp ${CORE}/logging.cpp ${CORE}/memory.cpp ${CORE}/mutex.cpp ${CORE}/ring_buffer.cpp
  ${CORE}/string_buffer.cpp ${CORE}/threading.cpp ${CORE}/timer_queue.cpp ${CORE}/utf8.cpp ${CORE}/vec128.cpp
  # core, POSIX files that newlib covers
  ${CORE}/atomic_posix.cpp ${CORE}/clock_posix.cpp ${CORE}/math_gcc.cpp ${CORE}/platform/console_posix.cpp
  ${CORE}/platform/env_posix.cpp ${CORE}/system_posix.cpp ${CORE}/filesystem_posix.cpp
  ${CORE}/threading_posix.cpp ${CORE}/dbg_posix.cpp ${CORE}/fiber_posix.cpp ${CORE}/socket_posix.cpp
  # core, Switch replacements: memory_posix / mapped_memory_posix / dynlib_posix (memory_switch),
  # seh_posix / exception_handler_posix (misc_switch); controllers (input_switch) and sound
  # (audio_switch: silent driver + XMA contexts without FFmpeg)
  ${NXP}/memory_switch.cpp ${NXP}/misc_switch.cpp ${NXP}/input_switch.cpp ${NXP}/audio_switch.cpp
  # Xenos data formats (part of rexcore)
  ${SDK}/src/graphics/xenos.cpp ${SDK}/src/graphics/pipeline/texture/info.cpp
  ${SDK}/src/graphics/pipeline/texture/info_formats.cpp ${SDK}/src/graphics/pipeline/texture/extent.cpp
  ${SDK}/src/graphics/pipeline/texture/util.cpp ${SDK}/src/graphics/pipeline/texture/conversion.cpp
)
file(GLOB_RECURSE FS_SOURCES "${SDK}/src/filesystem/*.cpp")
list(FILTER FS_SOURCES EXCLUDE REGEX "vfs_dump\\.cpp$")  # not built by the SDK either
file(GLOB_RECURSE KERNEL_SOURCES "${SDK}/src/kernel/*.cpp")
list(FILTER KERNEL_SOURCES EXCLUDE REGEX "(cert_monitor|debug_monitor|xboxkrnl_usbcam)\\.cpp$")  # not built by the SDK
file(GLOB SYSTEM_SOURCES "${SDK}/src/system/*.cpp" "${SDK}/src/system/util/*.cpp" "${SDK}/src/system/xam/*.cpp")
set(INPUT_SOURCES "${SDK}/src/input/input_system.cpp" "${SDK}/src/input/device_assignment.cpp"
                  "${SDK}/src/input/state_merge.cpp" "${SDK}/src/input/nop/nop_input_driver.cpp")
# The XMA decoder runs on our FFmpeg-less contexts (audio_switch.cpp); xma_context.cpp needs FFmpeg.
set(AUDIO_SOURCES "${SDK}/src/audio/audio_system.cpp" "${SDK}/src/audio/audio_driver.cpp"
                  "${SDK}/src/audio/downmix.cpp" "${SDK}/src/audio/nop/nop_audio_system.cpp"
                  "${SDK}/src/audio/xma_register_file.cpp" "${SDK}/src/audio/xma_decoder.cpp")
list(APPEND NXSDK_SOURCES ${FS_SOURCES} ${KERNEL_SOURCES} ${SYSTEM_SOURCES} ${INPUT_SOURCES} ${AUDIO_SOURCES})

add_library(nxsdk STATIC ${NXSDK_SOURCES})
target_include_directories(nxsdk PUBLIC
  "${NXP}/include" "${SDK}/include" "${SDK}/thirdparty/xxHash" "${SDK}/thirdparty/simde"
  "${SDK}/thirdparty/tomlplusplus/include" "${SDK}/thirdparty/imgui")
target_include_directories(nxsdk PRIVATE "${SDK}/thirdparty" "${SDK}/src" "${SDK}/thirdparty/cli11/include"
  "${SDK}/thirdparty/disruptorplus/include" "${SDK}/thirdparty/utfcpp/source")
# Same language settings as the SDK's own builds (-fno-char8_t), + what newlib lacks (switch_compat.h).
target_compile_options(nxsdk PUBLIC $<$<COMPILE_LANGUAGE:CXX>:-fno-char8_t>
  "SHELL:-include \"${NXP}/include/switch_compat.h\"")
target_compile_options(nxsdk PRIVATE -Wno-unused-parameter -Wno-attributes)
target_compile_definitions(nxsdk PUBLIC SPDLOG_NO_TZ_OFFSET)
set_source_files_properties("${SDK}/src/system/gpu_plugin_loader.cpp"
  PROPERTIES COMPILE_DEFINITIONS "REXGLUE_BUILD_CONFIG=\"$<CONFIG>\"")  # as the SDK's CMakeLists
set_source_files_properties("${SDK}/src/kernel/xam/xam_net.cpp" "${SDK}/src/system/xsocket.cpp"
  PROPERTIES COMPILE_OPTIONS "-include;${NXP}/include/switch_net_compat.h")
set_source_files_properties("${SDK}/src/audio/xma_decoder.cpp"
  PROPERTIES INCLUDE_DIRECTORIES "${NXP}/ffmpeg_stub")
target_link_libraries(nxsdk PUBLIC nx_spdlog nx_fmt PRIVATE nx_mspack nx_aes nx_o1heap)

# ---- the game ----
# Recompiled code (generated by the PC build's codegen; never regenerated here), with the
# generated precompiled header as on PC - wrapped by recomp_pch_switch.h (GCC needs its function
# macro written differently; see that file).
set(GSRC "${GAME}/src")
set(NXG "${CMAKE_CURRENT_LIST_DIR}/source")
include("${GAME}/generated/default/sources.cmake")  # GENERATED_SOURCES
add_library(spyronx_recomp OBJECT ${GENERATED_SOURCES})
target_include_directories(spyronx_recomp PRIVATE "${GAME}/generated/default" "${GAME}" "${GAME}/src")
target_link_libraries(spyronx_recomp PRIVATE nxsdk)
target_precompile_headers(spyronx_recomp PRIVATE "${NXG}/recomp_pch_switch.h")
target_compile_options(spyronx_recomp PRIVATE -w)
add_executable(spyronx
  # our hooks and the code they need (as in the PC build)
  ${GSRC}/plume_hooks.cpp ${GSRC}/spyro_drawdist.cpp ${GSRC}/spyro_hooks.cpp ${GSRC}/spyro_lockon.cpp
  ${GSRC}/spyro_sound.cpp ${GSRC}/test_input.cpp ${GSRC}/spyro_settings.cpp ${GSRC}/guest_memory.cpp
  ${GSRC}/spyro_kxe.cpp
  # the renderer (phase 3, WORK_LOG 167): plume as on PC, on its deko3d backend (plume_deko3d.cpp)
  ${GSRC}/plume_renderer.cpp ${GSRC}/spyro_ui.cpp ${GSRC}/xenos_texture.cpp ${NXG}/plume_deko3d.cpp
  # the Switch app, and stand-ins for the PC-only parts (overlays, platform layer)
  ${NXG}/main_switch.cpp ${NXG}/game_start.cpp ${NXG}/switch_stats.cpp ${NXG}/stubs_switch.cpp)
target_include_directories(spyronx PRIVATE "${GAME}/generated/default" "${GAME}" "${GSRC}" "${NXG}"
  "${ROOT}/TOOLS/src/plume")
target_compile_options(spyronx PRIVATE -Wno-unused-parameter -Wno-attributes)
# deko3d: the release build since test 7 (test 6 ran with the debug build, libdeko3dd, and it
# reported no problem - WORK_LOG 167; the debug build checks every call, which costs CPU time).
# -DSPYRONX_DEKO3D_DEBUG_LIB=ON for the debug one: it reports problems by message to our log
# (plume_deko3d.cpp DebugCallback), where the release build just aborts with a bare code (test 3).
# (A new name: the old SPYRONX_DEKO3D_DEBUG=ON stays in existing build folders' caches.)
option(SPYRONX_DEKO3D_DEBUG_LIB "link the debug build of deko3d" OFF)
if(SPYRONX_DEKO3D_DEBUG_LIB)
  target_link_libraries(spyronx PRIVATE spyronx_recomp nxsdk deko3dd)
else()
  target_link_libraries(spyronx PRIVATE spyronx_recomp nxsdk deko3d)
endif()
# Every abort leaves its result code in the log first (main_switch.cpp __wrap_diagAbortWithResult).
# abort() and failed checks too (they printed to the text console only; test 4, WORK_LOG 167).
target_link_options(spyronx PRIVATE "-Wl,--wrap=diagAbortWithResult" "-Wl,--wrap=abort" "-Wl,--wrap=__assert_func")
# Test 14 (WORK_LOG 167): the shader pack goes inside the .nro (its romfs), so a player needs only
# the .nro and the game's files (unpacked from the ISO on the PC by SpyroNX-Setup.exe,
# project\switch\setup). The pack is made on the PC from the game's shaders
# (project\switch\shaders\build_switch_shaders.py) and is never in the repository - like the PC
# release's pre-translated bin\spyro_shaders.bin.
set(SPYRONX_SHADER_PACK "${ROOT}/project/run/switch_shaders/spyro_shaders_nx.bin" CACHE FILEPATH
    "Switch shader pack packed into spyronx.nro")
if(EXISTS "${SPYRONX_SHADER_PACK}")
  set(SPYRONX_ROMFS "${CMAKE_CURRENT_BINARY_DIR}/romfs")
  add_custom_command(OUTPUT "${SPYRONX_ROMFS}/spyro_shaders_nx.bin"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${SPYRONX_ROMFS}"
    COMMAND "${CMAKE_COMMAND}" -E copy "${SPYRONX_SHADER_PACK}" "${SPYRONX_ROMFS}/spyro_shaders_nx.bin"
    DEPENDS "${SPYRONX_SHADER_PACK}" VERBATIM)
  switch_add_nro(spyronx NAME "SpyroNX test 14" AUTHOR "Spyro DotD Recomp" VERSION "0.0.14"
                 ROMFS "${SPYRONX_ROMFS}" ROMFS_DEPENDS "${SPYRONX_ROMFS}/spyro_shaders_nx.bin")
else()
  message(WARNING "No shader pack at ${SPYRONX_SHADER_PACK}: spyronx.nro will need spyro_shaders_nx.bin next to it")
  switch_add_nro(spyronx NAME "SpyroNX test 14" AUTHOR "Spyro DotD Recomp" VERSION "0.0.14")
endif()
