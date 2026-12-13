if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Windows)$")
  message(FATAL_ERROR "The SDL3/Vulkan triangle supports Linux and Windows.")
endif()

find_package(SDL3 3.2 CONFIG REQUIRED)
find_package(Vulkan 1.4.357 REQUIRED)
find_package(Git REQUIRED)
enable_language(C)
include(FetchContent)

# Pin the petafab revision audited in docs/wayfinding/graphics-foundation.md.
FetchContent_Declare(NoGraphicsAPI
  URL https://codeload.github.com/sebbbi/NoGraphicsAPI/tar.gz/ee7545df613e9337c67088e2d2c7f3dd6c4f198e
  URL_HASH SHA256=4960c95dc9533b5aa6bca6d470d6b69f5490c647643ac40b31555d03d26e1722
  PATCH_COMMAND
    "${CMAKE_COMMAND}"
      "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}"
      "-DSOURCE_DIR=<SOURCE_DIR>"
      "-DPATCH_FILE=${PROJECT_SOURCE_DIR}/cmake/nographicsapi-hdr.patch"
      -P "${PROJECT_SOURCE_DIR}/cmake/ApplyPinnedPatch.cmake"
  EXCLUDE_FROM_ALL
  SYSTEM
)
FetchContent_Declare(cgltf
  URL https://codeload.github.com/jkuhlmann/cgltf/tar.gz/refs/tags/v1.15
  URL_HASH SHA256=84e352092e5cd6aab7f66de62ddb66beb5e6f18d412ca9d12950d7a55bfef25a
)
FetchContent_Declare(ktx
  URL https://codeload.github.com/KhronosGroup/KTX-Software/tar.gz/refs/tags/v4.4.2
  URL_HASH SHA256=9412cb45045a503005acd47d98f9e8b47154634a50b4df21e17a1dfa8971d323
  EXCLUDE_FROM_ALL
  SYSTEM
)
block()
  # Apply ProtoEngine's lint configuration to the app, not third-party code.
  set(CMAKE_CXX_CLANG_TIDY "")
  FetchContent_MakeAvailable(NoGraphicsAPI cgltf)
  set(BUILD_SHARED_LIBS OFF)
  set(KTX_GIT_VERSION_FULL v4.4.2)
  set(KTX_FEATURE_TESTS OFF)
  set(KTX_FEATURE_TOOLS OFF)
  set(KTX_FEATURE_GL_UPLOAD OFF)
  set(KTX_FEATURE_VK_UPLOAD OFF)
  # libktx 4.4.2's common texture code calls the KTX1 constructor even
  # when the app only uses the KTX2 API.
  set(KTX_FEATURE_KTX1 ON)
  FetchContent_MakeAvailable(ktx)
endblock()
FetchContent_GetProperties(cgltf)

set(triangle_runtime_dir "${CMAKE_BINARY_DIR}/$<CONFIG>")
set(triangle_shader_dir "${triangle_runtime_dir}/shaders")

add_executable(protoengine_triangle main.cpp gt7.cpp gt7_probe.cpp hdr_probe.cpp model_asset.cpp triangle_renderer.cpp)
set_target_properties(protoengine_triangle PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${triangle_runtime_dir}")
target_compile_features(protoengine_triangle PRIVATE cxx_std_23)
target_include_directories(protoengine_triangle SYSTEM PRIVATE "${cgltf_SOURCE_DIR}")
target_link_libraries(protoengine_triangle PRIVATE NoGraphicsAPI::NoGraphicsAPI NoGraphicsAPIUtility::types SDL3::SDL3 ktx_read Vulkan::Headers)
NoGraphicsAPI_disable_exceptions(protoengine_triangle)

function(triangle_shader name source entry stage)
  set(output "${triangle_shader_dir}/${name}.${NOGRAPHICSAPI_SHADER_EXTENSION}")
  NoGraphicsAPI_compile_slang("${output}" "${source}" "${entry}" "${stage}" ${ARGN})
  target_sources(protoengine_triangle PRIVATE "${output}")
endfunction()

triangle_shader(triangle.vert triangle.slang vertexMain vertex)
triangle_shader(triangle.frag triangle.slang fragmentMain fragment)
triangle_shader(scene_temporal.frag triangle.slang sceneTemporal fragment)
triangle_shader(model.vert model.slang modelVertex vertex)
triangle_shader(model.frag model.slang modelFragment fragment)
triangle_shader(model_temporal.frag model.slang modelTemporal fragment)
triangle_shader(skybox.vert skybox.slang skyVertex vertex)
triangle_shader(skybox.frag skybox.slang skyFragment fragment)
triangle_shader(skybox_temporal.frag skybox.slang skyTemporal fragment)
triangle_shader(fullscreen.vert output.slang fullscreenMain vertex)
triangle_shader(output.frag output.slang outputMain fragment)
triangle_shader(gt7_probe.comp gt7_probe.slang gt7Probe compute)
triangle_shader(hdr_fixture.frag hdr_fixture.slang fixtureMain fragment)
triangle_shader(hdr_fixture_temporal.frag hdr_fixture.slang fixtureTemporal fragment)
triangle_shader(smaa_edges.frag smaa.slang edgesMain fragment DEFINES SMAA_HDR_EDGES=1)
triangle_shader(smaa_weights.frag smaa.slang weightsMain fragment)
triangle_shader(smaa_neighborhood.frag smaa.slang neighborhoodMain fragment)
triangle_shader(smaa_neighborhood_temporal.frag smaa.slang neighborhoodMain fragment DEFINES SMAA_REPROJECTION=1)
triangle_shader(smaa_resolve.frag smaa.slang resolveMain fragment DEFINES SMAA_REPROJECTION=1)

function(triangle_copy_assets source_dir runtime_dir)
  foreach(name IN LISTS ARGN)
    set(input "${CMAKE_CURRENT_SOURCE_DIR}/${source_dir}/${name}")
    set(output "${triangle_runtime_dir}/${runtime_dir}/${name}")
    add_custom_command(
      OUTPUT "${output}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${triangle_runtime_dir}/${runtime_dir}"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${input}" "${output}"
      DEPENDS "${input}"
      VERBATIM
    )
    target_sources(protoengine_triangle PRIVATE "${output}")
  endforeach()
endfunction()

# Tightly packed array bytes from iryoku/smaa@71c806a838bdd7d517df19192a20f0c61b3ca29d,
# the same revision as SMAA.hlsl. See docs/wayfinding/smaa-t2x.md for the layout.
triangle_copy_assets(smaa_reference shaders AreaTex.rg8 SearchTex.r8)
triangle_copy_assets(. shaders gt7-LICENSE.txt)
triangle_copy_assets(models models cube.gltf checker.ktx2)
triangle_copy_assets(skyboxes skyboxes qwantani_moon_noon.ktx2)
