if(CMAKE_VERSION VERSION_LESS 4.4)
  message(FATAL_ERROR "The Windows preset needs CMake 4.4 or newer for clang-cl modules.")
endif()

set(XWIN_ROOT "$ENV{XWIN_ROOT}" CACHE PATH "xwin sysroot in /winsysroot layout")
if(NOT IS_ABSOLUTE "${XWIN_ROOT}" OR NOT IS_DIRECTORY "${XWIN_ROOT}/VC/Tools/MSVC"
    OR NOT IS_DIRECTORY "${XWIN_ROOT}/Windows Kits/10")
  message(FATAL_ERROR
    "Set XWIN_ROOT to the absolute path of an xwin splat made with "
    "--use-winsysroot-style and --preserve-ms-arch-notation.")
endif()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES XWIN_ROOT)
file(TO_CMAKE_PATH "${XWIN_ROOT}" xwin_sysroot)

if(NOT CMAKE_HOST_WIN32)
  set(CMAKE_SYSTEM_NAME Windows)
endif()
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(CMAKE_C_COMPILER clang-cl)
set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_CXX_COMPILER clang-cl)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)
find_program(CMAKE_LINKER NAMES lld-link REQUIRED)
set(CMAKE_LINKER_TYPE LLD)
find_program(CMAKE_AR NAMES llvm-lib REQUIRED)
find_program(CMAKE_RC_COMPILER NAMES llvm-rc REQUIRED)
find_program(CMAKE_MT NAMES llvm-mt REQUIRED)

set(CMAKE_C_FLAGS_INIT "/winsysroot \"${xwin_sysroot}\"")
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "/winsysroot:\"${xwin_sysroot}\"")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${CMAKE_EXE_LINKER_FLAGS_INIT}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${CMAKE_EXE_LINKER_FLAGS_INIT}")

# xwin does not splat the debug CRT by default. Keep debug info but link the release CRT.
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
