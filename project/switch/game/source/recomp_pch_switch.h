// Precompiled header for the recompiled game on the Switch (WORK_LOG 166): the generated
// spyrodotd_pch.h, with one macro defined first.
//
// The generated DEFINE_REX_FUNC writes its GNU attributes (alias + weak) in front of extern "C".
// Clang accepts that; GCC drops them with only a warning (hidden by -w), so every recompiled
// function lost its public name 'sub_XXXXXXXX' and only '__imp__sub_XXXXXXXX' was emitted -
// 21,000 missing symbols at link time. Same macro with the attributes after the linkage: a weak
// alias, so our hooks' own sub_XXXXXXXX still replace the originals as on PC. The generated header
// keeps this definition (its own is inside #ifndef DEFINE_REX_FUNC).
#pragma once

#define DEFINE_REX_FUNC(name)                                                       \
  extern "C" __attribute__((alias("__imp__" #name), weak, noinline)) REX_FUNC(name); \
  REX_EXTERN(__imp__##name)

#include "spyrodotd_pch.h"
