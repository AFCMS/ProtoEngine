if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Windows)$")
  message(FATAL_ERROR "The SDL3/Vulkan triangle supports Linux and Windows.")
endif()

find_package(SDL3 3.2 CONFIG REQUIRED)
include(FetchContent)

# Pin the petafab revision audited in docs/wayfinding/graphics-foundation.md.
FetchContent_Declare(NoGraphicsAPI
  URL https://codeload.github.com/sebbbi/NoGraphicsAPI/tar.gz/ee7545df613e9337c67088e2d2c7f3dd6c4f198e
  URL_HASH SHA256=4960c95dc9533b5aa6bca6d470d6b69f5490c647643ac40b31555d03d26e1722
  EXCLUDE_FROM_ALL
  SYSTEM
)
block()
  # Apply ProtoEngine's lint configuration to the app, not third-party code.
  set(CMAKE_CXX_CLANG_TIDY "")
  FetchContent_MakeAvailable(NoGraphicsAPI)
endblock()

set(triangle_runtime_dir "${CMAKE_BINARY_DIR}/$<CONFIG>")
set(vertex_package "${triangle_runtime_dir}/shaders/triangle.vert.${NOGRAPHICSAPI_SHADER_EXTENSION}")
set(fragment_package "${triangle_runtime_dir}/shaders/triangle.frag.${NOGRAPHICSAPI_SHADER_EXTENSION}")
NoGraphicsAPI_compile_slang("${vertex_package}" triangle.slang vertexMain vertex)
NoGraphicsAPI_compile_slang("${fragment_package}" triangle.slang fragmentMain fragment)

add_executable(protoengine_triangle main.cpp "${vertex_package}" "${fragment_package}")
set_target_properties(protoengine_triangle PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${triangle_runtime_dir}")
target_compile_features(protoengine_triangle PRIVATE cxx_std_23)
target_link_libraries(protoengine_triangle PRIVATE NoGraphicsAPI::NoGraphicsAPI SDL3::SDL3)
NoGraphicsAPI_disable_exceptions(protoengine_triangle)
