# Nintendo Switch (homebrew, libnx) toolchain for plain Windows CMake + Ninja (WORK_LOG 165).
# devkitPro's own CMake files insist on MSYS2 and its link spec splices $DEVKITPRO into the linker
# command (breaks on paths with spaces, like this project's), so this file sets the same flags as
# devkitPro's Platform/NintendoSwitch.cmake and libnx/switch.specs directly:
#   compile: -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -ftls-model=local-exec
#            -ffunction-sections -fdata-sections -D__SWITCH__, PIE
#   link:    libnx's switch.ld + its linker options; the start files via switch-start.specs.
# devkitPro itself: TOOLS\devkitpro (TOOLS\_scripts\fetch-devkitpro.py).
# switch_add_nro(<target> NAME <n> AUTHOR <a> VERSION <v> [ICON <jpg>]) -> <target>.nro next to it.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(NINTENDO_SWITCH TRUE)

get_filename_component(SPYRO_TOOLS "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(DEVKITPRO "${SPYRO_TOOLS}/devkitpro")
set(NX_ROOT "${DEVKITPRO}/libnx")
set(DKA64 "${DEVKITPRO}/devkitA64")

set(CMAKE_C_COMPILER "${DKA64}/bin/aarch64-none-elf-gcc.exe")
set(CMAKE_CXX_COMPILER "${DKA64}/bin/aarch64-none-elf-g++.exe")
set(CMAKE_ASM_COMPILER "${DKA64}/bin/aarch64-none-elf-gcc.exe")
set(CMAKE_AR "${DKA64}/bin/aarch64-none-elf-gcc-ar.exe" CACHE FILEPATH "")
set(CMAKE_RANLIB "${DKA64}/bin/aarch64-none-elf-gcc-ranlib.exe" CACHE FILEPATH "")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)  # compiler checks without a full Switch link

set(NX_ARCH "-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -ftls-model=local-exec")
set(NX_COMMON "-ffunction-sections -fdata-sections -D__SWITCH__ -fPIE")
set(CMAKE_C_FLAGS_INIT "${NX_ARCH} ${NX_COMMON}")
set(CMAKE_CXX_FLAGS_INIT "${NX_ARCH} ${NX_COMMON}")
set(CMAKE_ASM_FLAGS_INIT "${NX_ARCH} ${NX_COMMON} -x assembler-with-cpp")
set(CMAKE_C_STANDARD_INCLUDE_DIRECTORIES "${NX_ROOT}/include")
set(CMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES "${NX_ROOT}/include")

# Paths quoted inside the flag string: they are pasted into the command line as they are.
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "-fPIE \"-L${NX_ROOT}/lib\" \"-specs=${CMAKE_CURRENT_LIST_DIR}/switch-start.specs\" \"-Wl,-T,${NX_ROOT}/switch.ld\" -Wl,-pie,--no-dynamic-linker,--spare-dynamic-tags=0,--gc-sections,-z,text,-z,now,-z,nodynamic-undefined-weak,-z,pack-relative-relocs,--build-id=sha1,--nx-module-name")
set(CMAKE_C_STANDARD_LIBRARIES "-lnx -lm")
set(CMAKE_CXX_STANDARD_LIBRARIES "-lnx -lm")

set(CMAKE_FIND_ROOT_PATH "${NX_ROOT}" "${DEVKITPRO}/portlibs/switch")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(NX_NACPTOOL "${DEVKITPRO}/tools/bin/nacptool.exe")
set(NX_ELF2NRO "${DEVKITPRO}/tools/bin/elf2nro.exe")
set(NX_DEFAULT_ICON "${NX_ROOT}/default_icon.jpg")

#   [ROMFS <dir> ROMFS_DEPENDS <files...>]: <dir> packed into the .nro as its romfs ("romfs:/" after
#   romfsInit), rebuilt when one of the files changes (WORK_LOG 167, test 14).
function(switch_add_nro target)
  cmake_parse_arguments(PARSE_ARGV 1 NRO "" "NAME;AUTHOR;VERSION;ICON;ROMFS" "ROMFS_DEPENDS")
  if(NOT NRO_ICON)
    set(NRO_ICON "${NX_DEFAULT_ICON}")
  endif()
  set(nacp "${CMAKE_CURRENT_BINARY_DIR}/${target}.nacp")
  set(nro "${CMAKE_CURRENT_BINARY_DIR}/${target}.nro")
  set(romfs_arg "")
  if(NRO_ROMFS)
    set(romfs_arg "--romfsdir=${NRO_ROMFS}")
  endif()
  add_custom_command(OUTPUT "${nro}"
    COMMAND "${NX_NACPTOOL}" --create "${NRO_NAME}" "${NRO_AUTHOR}" "${NRO_VERSION}" "${nacp}"
    COMMAND "${NX_ELF2NRO}" "$<TARGET_FILE:${target}>" "${nro}" "--icon=${NRO_ICON}" "--nacp=${nacp}" ${romfs_arg}
    DEPENDS ${target} "${NRO_ICON}" ${NRO_ROMFS_DEPENDS}
    VERBATIM)
  add_custom_target(${target}_nro ALL DEPENDS "${nro}")
endfunction()
