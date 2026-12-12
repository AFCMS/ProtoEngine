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
set(triangle_shader_dir "${triangle_runtime_dir}/shaders")

add_executable(protoengine_triangle main.cpp triangle_renderer.cpp)
set_target_properties(protoengine_triangle PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${triangle_runtime_dir}")
target_compile_features(protoengine_triangle PRIVATE cxx_std_23)
target_link_libraries(protoengine_triangle PRIVATE NoGraphicsAPI::NoGraphicsAPI NoGraphicsAPIUtility::types SDL3::SDL3)
NoGraphicsAPI_disable_exceptions(protoengine_triangle)

function(triangle_shader name source entry stage)
  set(output "${triangle_shader_dir}/${name}.${NOGRAPHICSAPI_SHADER_EXTENSION}")
  NoGraphicsAPI_compile_slang("${output}" "${source}" "${entry}" "${stage}" ${ARGN})
  target_sources(protoengine_triangle PRIVATE "${output}")
endfunction()

triangle_shader(triangle.vert triangle.slang vertexMain vertex)
triangle_shader(triangle.frag triangle.slang fragmentMain fragment)
triangle_shader(scene_temporal.frag triangle.slang sceneTemporal fragment)
triangle_shader(smaa.vert smaa.slang fullscreenMain vertex)
triangle_shader(smaa_edges.frag smaa.slang edgesMain fragment)
triangle_shader(smaa_weights.frag smaa.slang weightsMain fragment)
triangle_shader(smaa_neighborhood.frag smaa.slang neighborhoodMain fragment)
triangle_shader(smaa_neighborhood_temporal.frag smaa.slang neighborhoodMain fragment DEFINES SMAA_REPROJECTION=1)
triangle_shader(smaa_resolve.frag smaa.slang resolveMain fragment DEFINES SMAA_REPROJECTION=1)

# Tightly packed array bytes from iryoku/smaa@71c806a838bdd7d517df19192a20f0c61b3ca29d,
# the same revision as SMAA.hlsl. See docs/wayfinding/smaa-t2x.md for the layout.
foreach(name IN ITEMS AreaTex.rg8 SearchTex.r8)
  set(input "${CMAKE_CURRENT_SOURCE_DIR}/smaa_reference/${name}")
  set(output "${triangle_shader_dir}/${name}")
  add_custom_command(
    OUTPUT "${output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${triangle_shader_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${input}" "${output}"
    DEPENDS "${input}"
    VERBATIM
  )
  target_sources(protoengine_triangle PRIVATE "${output}")
endforeach()
