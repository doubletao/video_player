# Custom x64-windows triplet: base settings + MSVC stdalign.h shim for FFmpeg
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)

set(_VP_COMPAT_INC "D:/xiaolanpang/video_player/cmake/compat")
set(VCPKG_C_FLAGS "${VCPKG_C_FLAGS} -I\"${_VP_COMPAT_INC}\"")
set(VCPKG_CXX_FLAGS "${VCPKG_CXX_FLAGS} -I\"${_VP_COMPAT_INC}\"")
