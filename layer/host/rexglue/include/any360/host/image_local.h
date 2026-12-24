// What each image of a title (its executable, each guest DLL module) has a copy of its own of. The native handlers are
// compiled into the image that binds them (xdk_natives.h, d3d_draw.h) and read that image's D3D device layout and
// runtime table. On Windows an image never shares an inline variable or function with another. On ELF the dynamic
// linker would give a module the executable's: between these two, declarations are hidden, so each image keeps its own.
#pragma once

#if defined(_WIN32)
#define ANY360_IMAGE_LOCAL_BEGIN
#define ANY360_IMAGE_LOCAL_END
#else
#define ANY360_IMAGE_LOCAL_BEGIN _Pragma("GCC visibility push(hidden)")
#define ANY360_IMAGE_LOCAL_END _Pragma("GCC visibility pop")
#endif
