cmake_minimum_required(VERSION 3.28)

project(ProtoEngine LANGUAGES CXX)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "ProtoEngine requires LLVM Clang. Use a CMake preset.")
endif()

set(CMAKE_CXX_EXTENSIONS OFF)

option(PROTOENGINE_ENABLE_CLANG_TIDY "Run clang-tidy during C++ compilation" OFF)
if(PROTOENGINE_ENABLE_CLANG_TIDY)
  string(REGEX MATCH "^[0-9]+" llvm_major "${CMAKE_CXX_COMPILER_VERSION}")
  find_program(PROTOENGINE_CLANG_TIDY NAMES "clang-tidy-${llvm_major}" clang-tidy REQUIRED)
  set(CMAKE_CXX_CLANG_TIDY "${PROTOENGINE_CLANG_TIDY}")
endif()

add_library(protoengine STATIC)
target_compile_features(protoengine PUBLIC cxx_std_23)
target_sources(protoengine
  PUBLIC
    FILE_SET CXX_MODULES FILES src/core.cppm
)

option(PROTOENGINE_BUILD_TRIANGLE "Build the SDL3 and NoGraphicsAPI triangle" OFF)
if(PROTOENGINE_BUILD_TRIANGLE)
  add_subdirectory(src/triangle)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(protoengine_module_smoke tests/module_smoke.cpp)
  target_link_libraries(protoengine_module_smoke PRIVATE protoengine)
  add_test(NAME protoengine.module-smoke COMMAND protoengine_module_smoke)
endif()
