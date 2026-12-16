# The repo's arm64-ios triplet, for the iOS simulator (used to run the app and its tests on a Mac without a device).
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME iOS)
set(VCPKG_OSX_ARCHITECTURES arm64)
set(VCPKG_OSX_SYSROOT iphonesimulator)

set(VCPKG_OSX_DEPLOYMENT_TARGET 16.0)
set(VCPKG_MAKE_BUILD_TRIPLET "--host=aarch64-apple-ios${VCPKG_OSX_DEPLOYMENT_TARGET}-simulator")

set(VCPKG_BUILD_TYPE release)
set(VCPKG_CXX_FLAGS "-fvisibility=hidden")
set(VCPKG_C_FLAGS "-fvisibility=hidden")

include("${CMAKE_CURRENT_LIST_DIR}/qgis-build-type.cmake")

# Some ports (exiv2, poppler) pass the SDK's usr/include to the compiler with -isystem (taken from FindIconv), which
# hides libc++'s own <stddef.h>, <ctype.h> etc. and breaks the build. iconv is part of the SDK anyway, so point it at an
# include dir that is already searched. Only for these ports: gdal would then pick up vcpkg's libiconv header and fail.
if(PORT STREQUAL "exiv2" OR PORT STREQUAL "poppler")
  list(APPEND VCPKG_CMAKE_CONFIGURE_OPTIONS "-DIconv_INCLUDE_DIR=${CURRENT_INSTALLED_DIR}/include")
endif()
