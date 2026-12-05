# SpyroNX Probe (phase 1 of the Switch port, WORK_LOG 165). Configure with the Switch toolchain:
#   cmake -S project/switch/probe -B project/switch/probe/out -G Ninja
#         -DCMAKE_TOOLCHAIN_FILE=TOOLS/switch/toolchain-switch.cmake -DCMAKE_BUILD_TYPE=Release
# (project\switch\build-probe.ps1 does it). Output: out\spyronx_probe.nro
cmake_minimum_required(VERSION 3.20)
project(spyronx_probe C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

add_executable(spyronx_probe source/main.cpp)
target_compile_options(spyronx_probe PRIVATE -Wall -Wno-unused-result)
switch_add_nro(spyronx_probe NAME "SpyroNX Probe" AUTHOR "Spyro DotD Recomp" VERSION "0.2.0")
