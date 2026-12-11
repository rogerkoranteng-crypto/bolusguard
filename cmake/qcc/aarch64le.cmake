# Toolchain for the QNX 8.0 aarch64le target (Raspberry Pi 5).
#   source ~/qnx800/qnxsdp-env.sh
#   then configure with -DCMAKE_TOOLCHAIN_FILE=cmake/qcc/aarch64le.cmake (BUILD.md section 2)
set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_SYSTEM_VERSION 8.0.0)
set(CMAKE_SYSTEM_PROCESSOR aarch64le)
foreach(v QNX_HOST QNX_TARGET)
  if("$ENV{${v}}" STREQUAL "")
    message(FATAL_ERROR "${v} is empty: source qnxsdp-env.sh from the SDP 8.0 install first")
  endif()
endforeach()
set(BG_SDP_BIN "$ENV{QNX_HOST}/usr/bin")   # qcc, q++ and the binutils
set(BG_SDP_SYSROOT "$ENV{QNX_TARGET}")      # headers and target libraries
set(CMAKE_C_COMPILER ${BG_SDP_BIN}/qcc)
set(CMAKE_CXX_COMPILER ${BG_SDP_BIN}/q++)
set(CMAKE_C_COMPILER_TARGET gcc_ntoaarch64le)
set(CMAKE_CXX_COMPILER_TARGET gcc_ntoaarch64le_cxx)   # CMake passes -V<target> to qcc/q++ itself
# SDP 8.0 names its binutils <triple>-ar; 7.x used nto<arch>-ar. Either is accepted.
find_program(CMAKE_AR NAMES aarch64-unknown-nto-qnx8.0.0-ar ntoaarch64-ar PATHS ${BG_SDP_BIN} NO_DEFAULT_PATH)
find_program(CMAKE_RANLIB NAMES aarch64-unknown-nto-qnx8.0.0-ranlib ntoaarch64-ranlib PATHS ${BG_SDP_BIN} NO_DEFAULT_PATH)
set(CMAKE_FIND_ROOT_PATH ${BG_SDP_SYSROOT} ${BG_SDP_SYSROOT}/aarch64le)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
