// MSVC compatibility shims for the pinned backend/scaffold submodule, whose
// framework headers and generated plugin code assume a GCC/Clang toolchain:
//
//   1. EXPORT_PLUGIN (singleton/PluginRegistration.hpp) emits
//      __attribute__((visibility("default"))) on the C entry point. MSVC has
//      no __attribute__; defining it as an empty function-like macro erases
//      the attribute before cl ever parses the line. (DLL export is restored
//      separately: CommonBuildParameters.cmake sets
//      CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS, the Windows twin of default
//      visibility.)
//
//   2. generate_plugin.py's GenerateUuid() instantiates
//      std::uniform_int_distribution<uint8_t> in every generated plugin
//      header. The standard forbids char-sized IntTypes ([rand.req.genl]) and
//      MSVC's <random> enforces it with a static_assert; GCC/Clang accept it
//      as an extension, which is why only the Windows lane dies on it.
//      Explicitly specializing it as a thin alias of the unsigned int
//      instantiation means the primary (asserting) template is never
//      instantiated for uint8_t.
//
// Force-included into every C++ TU via /FI in CommonBuildParameters.cmake
// (MSVC branch only) — the same mechanism as the Linux -include limits.h
// fix for PATH_MAX. The scaffold is consumed at a fixed submodule pointer,
// so the shims live here in the parent.
#ifndef MSVC_GCC_COMPAT_H
#define MSVC_GCC_COMPAT_H

#if defined(_MSC_VER) && !defined(__clang__)

#ifndef __attribute__
#define __attribute__(x)
#endif

#include <cstdint>
#include <random>

namespace std {

template <>
class uniform_int_distribution<std::uint8_t>
    : public uniform_int_distribution<unsigned int> {
public:
    using uniform_int_distribution<unsigned int>::uniform_int_distribution;
    using uniform_int_distribution<unsigned int>::operator();
};

} // namespace std

#endif // _MSC_VER && !__clang__

#endif // MSVC_GCC_COMPAT_H
