# GeneralsX @build bulle21 28/12/2026 vcpkg overlay triplet for Intel Macs
# Pins VCPKG_OSX_DEPLOYMENT_TARGET to the value used by the macos-intel preset.

set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Darwin)
set(VCPKG_OSX_ARCHITECTURES x86_64)
set(VCPKG_OSX_DEPLOYMENT_TARGET "10.15")
