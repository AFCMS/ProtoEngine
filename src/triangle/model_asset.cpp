#include "model_asset.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ktx.h>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vulkan/vulkan_core.h>

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

namespace {

bool model_error(const char *path, const char *reason) {
  SDL_LogError(SDL_LOG_CATEGORY_RENDER, "%s: %s", path, reason);
  return false;
}

bool decode_ktx2(std::span<const uint8_t> bytes, ModelTexture &image) {
  ktxTexture2 *raw = nullptr;
  auto result = ktxTexture2_CreateFromMemory(
      bytes.data(), bytes.size(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &raw);
  if (result != KTX_SUCCESS) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "KTX2 load: %s",
                 ktxErrorString(result));
    return false;
  }
  const std::unique_ptr<ktxTexture2, decltype(&ktxTexture2_Destroy)> texture(
      raw, ktxTexture2_Destroy);
  if (texture->numDimensions != 2 || texture->isArray || texture->isCubemap ||
      texture->generateMipmaps || texture->numLevels == 0 ||
      texture->numLevels > 32 || texture->orientation.x != KTX_ORIENT_X_RIGHT ||
      texture->orientation.y != KTX_ORIENT_Y_DOWN)
    return model_error("KTX2", "Expected a top-left 2D image with stored mips");

  if (ktxTexture2_NeedsTranscoding(texture.get())) {
    result = ktxTexture2_TranscodeBasis(texture.get(), KTX_TTF_RGBA32, 0);
    if (result != KTX_SUCCESS) {
      SDL_LogError(SDL_LOG_CATEGORY_RENDER, "KTX2 Basis transcode: %s",
                   ktxErrorString(result));
      return false;
    }
  }
  if (texture->vkFormat != VK_FORMAT_R8G8B8A8_SRGB &&
      texture->vkFormat != VK_FORMAT_R8G8B8A8_UNORM)
    return model_error("KTX2",
                       "Expected RGBA8 or Basis Universal texture data");

  auto *base = ktxTexture(texture.get());
  const std::span data(ktxTexture_GetData(base), ktxTexture_GetDataSize(base));
  image.extent = {texture->baseWidth, texture->baseHeight, 1};
  for (uint32 level = 0; level < texture->numLevels; ++level) {
    ktx_size_t offset = 0;
    const auto size = ktxTexture_GetImageSize(base, level);
    if (ktxTexture_GetImageOffset(base, level, 0, 0, &offset) != KTX_SUCCESS ||
        offset > data.size() || size > data.size() - offset)
      return model_error("KTX2", "Invalid mip level data");

    image.mip_offsets.push_back(image.pixels.size());
    const auto mip = std::as_bytes(data.subspan(offset, size));
    image.pixels.insert(image.pixels.end(), mip.begin(), mip.end());
  }
  return true;
}

bool load_image(const cgltf_image &image, const char *model_path,
                ModelTexture &texture) {
  if (image.buffer_view) {
    const auto *data = cgltf_buffer_view_data(image.buffer_view);
    return data && decode_ktx2({data, image.buffer_view->size}, texture);
  }
  if (!image.uri)
    return false;

  const std::string_view uri(image.uri);
  constexpr std::string_view data_prefix = "data:image/ktx2;base64,";
  if (uri.starts_with(data_prefix)) {
    const auto payload = uri.substr(data_prefix.size());
    if (payload.empty() || payload.size() % 4 != 0)
      return false;
    const auto padding = payload.ends_with("==")  ? 2U
                         : payload.ends_with("=") ? 1U
                                                  : 0U;
    const auto size = payload.size() / 4 * 3 - padding;
    const cgltf_options options{};
    void *raw = nullptr;
    if (cgltf_load_buffer_base64(&options, size, payload.data(), &raw) !=
        cgltf_result_success)
      return false;
    const std::unique_ptr<void, decltype(&std::free)> data(raw, std::free);
    return decode_ktx2({static_cast<const uint8_t *>(data.get()), size},
                       texture);
  }
  if (uri.find(':') != std::string_view::npos)
    return false;

  std::string filename(uri);
  filename.resize(cgltf_decode_uri(filename.data()));
  const std::string_view model(model_path);
  const auto separator = model.find_last_of("/\\");
  const auto directory =
      model.substr(0, separator == model.npos ? 0 : separator + 1);
  const auto path = std::string(directory) + filename;
  size_t size = 0;
  const std::unique_ptr<void, decltype(&SDL_free)> data(
      SDL_LoadFile(path.c_str(), &size), SDL_free);
  if (!data)
    return model_error(path.c_str(), SDL_GetError());
  return decode_ktx2({static_cast<const uint8_t *>(data.get()), size}, texture);
}

gpu::AddressMode address_mode(cgltf_wrap_mode mode) {
  switch (mode) {
  case cgltf_wrap_mode_clamp_to_edge:
    return gpu::AddressMode::clamp_to_edge;
  case cgltf_wrap_mode_mirrored_repeat:
    return gpu::AddressMode::mirrored_repeat;
  default:
    return gpu::AddressMode::repeat;
  }
}

void apply_sampler(const cgltf_sampler *source, ModelTexture &texture) {
  if (!source)
    return;
  const auto min = source->min_filter;
  texture.sampler.min_filter =
      min == cgltf_filter_type_nearest ||
              min == cgltf_filter_type_nearest_mipmap_nearest ||
              min == cgltf_filter_type_nearest_mipmap_linear
          ? gpu::Filter::nearest
          : gpu::Filter::linear;
  texture.sampler.mag_filter = source->mag_filter == cgltf_filter_type_nearest
                                   ? gpu::Filter::nearest
                                   : gpu::Filter::linear;
  texture.sampler.mip_filter =
      min == cgltf_filter_type_nearest_mipmap_nearest ||
              min == cgltf_filter_type_linear_mipmap_nearest
          ? gpu::Filter::nearest
          : gpu::Filter::linear;
  texture.mip_filtering =
      min != cgltf_filter_type_nearest && min != cgltf_filter_type_linear;
  texture.sampler.address_u = address_mode(source->wrap_s);
  texture.sampler.address_v = address_mode(source->wrap_t);
}

const char *append_primitive(const cgltf_primitive &primitive,
                             const float *world, const cgltf_data &data,
                             const char *path, std::span<uint32> texture_slots,
                             ModelAsset &model) {
  const auto *positions =
      cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
  if (primitive.type != cgltf_primitive_type_triangles || !positions ||
      positions->type != cgltf_type_vec3 || positions->count == 0)
    return "Only triangle primitives with POSITION are supported";
  if (primitive.targets_count != 0 ||
      (primitive.indices && primitive.indices->is_sparse))
    return "Morph targets and sparse index accessors are not supported";

  const auto count = positions->count;
  const auto index_count = primitive.indices ? primitive.indices->count : count;
  constexpr auto max_count = std::numeric_limits<uint32>::max();
  if (index_count == 0 || index_count % 3 != 0 ||
      count > max_count - model.vertices.size() ||
      index_count > max_count - model.indices.size())
    return "Invalid triangle count or model is too large";

  float4 factor{1.0F, 1.0F, 1.0F, 1.0F};
  uint32 slot = 0; // White fallback for untextured materials.
  std::vector<float> uvs;
  if (const auto *material = primitive.material) {
    if (material->alpha_mode != cgltf_alpha_mode_opaque)
      return "Only opaque materials are supported";
    const auto &pbr = material->pbr_metallic_roughness;
    factor = {pbr.base_color_factor[0], pbr.base_color_factor[1],
              pbr.base_color_factor[2], pbr.base_color_factor[3]};
    const auto &view = pbr.base_color_texture;
    if (const auto *texture = view.texture) {
      if (view.has_transform)
        return "KHR_texture_transform is not supported on base color";
      const auto *uv = cgltf_find_accessor(
          &primitive, cgltf_attribute_type_texcoord, view.texcoord);
      if (!uv || uv->type != cgltf_type_vec2 || uv->count != count)
        return "Base-color texture is missing its TEXCOORD accessor";
      uvs.resize(2 * count);
      if (cgltf_accessor_unpack_floats(uv, uvs.data(), uvs.size()) !=
          uvs.size())
        return "Could not read texture coordinates";
      auto &cached_slot = texture_slots[cgltf_texture_index(&data, texture)];
      if (cached_slot == 0) {
        const auto *source =
            texture->has_basisu ? texture->basisu_image : texture->image;
        ModelTexture image;
        if (!source || !load_image(*source, path, image))
          return "Could not load base-color image (a KTX2 image is required)";
        apply_sampler(texture->sampler, image);
        cached_slot = static_cast<uint32>(model.textures.size());
        model.textures.push_back(std::move(image));
      }
      slot = cached_slot;
    }
  }

  std::vector<float> xyz(3 * count);
  if (cgltf_accessor_unpack_floats(positions, xyz.data(), xyz.size()) !=
      xyz.size())
    return "Could not read vertex positions";
  const auto base = static_cast<uint32>(model.vertices.size());
  for (size_t i = 0; i < count; ++i) {
    const float x = xyz[3 * i];
    const float y = xyz[3 * i + 1];
    const float z = xyz[3 * i + 2];
    const float wx = world[0] * x + world[4] * y + world[8] * z + world[12];
    const float wy = world[1] * x + world[5] * y + world[9] * z + world[13];
    const float wz = world[2] * x + world[6] * y + world[10] * z + world[14];
    if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz))
      return "Non-finite vertex or node transform";
    const auto uv = uvs.empty() ? float2{} : float2{uvs[2 * i], uvs[2 * i + 1]};
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y))
      return "Non-finite texture coordinate";
    model.vertices.push_back({{wx, wy, wz, 1.0F}, factor, uv, slot, 0});
  }
  std::vector<uint32> indices(primitive.indices ? index_count : 0);
  if (primitive.indices &&
      cgltf_accessor_unpack_indices(primitive.indices, indices.data(),
                                    sizeof(uint32), index_count) != index_count)
    return "Could not read triangle indices";
  for (size_t i = 0; i < index_count; ++i) {
    const auto index = primitive.indices ? indices[i] : static_cast<uint32>(i);
    if (index >= count)
      return "Triangle index is outside the vertex accessor";
    model.indices.push_back(base + index);
  }
  return nullptr;
}

bool center_model(std::span<ModelVertex> vertices) {
  float4 low = vertices.front().position;
  float4 high = low;
  for (const auto &vertex : vertices) {
    low.x = std::min(low.x, vertex.position.x);
    low.y = std::min(low.y, vertex.position.y);
    low.z = std::min(low.z, vertex.position.z);
    high.x = std::max(high.x, vertex.position.x);
    high.y = std::max(high.y, vertex.position.y);
    high.z = std::max(high.z, vertex.position.z);
  }
  // Fit a unit sphere so the model stays framed at any camera angle.
  const double half_width = (double(high.x) - low.x) / 2.0;
  const double half_height = (double(high.y) - low.y) / 2.0;
  const double half_depth = (double(high.z) - low.z) / 2.0;
  const double radius = std::hypot(half_width, half_height, half_depth);
  if (radius == 0.0)
    return false;
  for (auto &vertex : vertices) {
    auto &p = vertex.position;
    p.x = static_cast<float>(((p.x - double(low.x)) - half_width) / radius);
    p.y = static_cast<float>(((p.y - double(low.y)) - half_height) / radius);
    p.z = static_cast<float>(((p.z - double(low.z)) - half_depth) / radius);
  }
  return true;
}

} // namespace

bool load_model_asset(const char *path, ModelAsset &model) {
  const cgltf_options options{};
  cgltf_data *raw = nullptr;
  if (cgltf_parse_file(&options, path, &raw) != cgltf_result_success)
    return model_error(path, "Could not read glTF/GLB");
  const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(raw,
                                                                cgltf_free);
  if (cgltf_load_buffers(&options, data.get(), path) != cgltf_result_success)
    return model_error(path, "Could not load glTF buffers");
  if (cgltf_validate(data.get()) != cgltf_result_success)
    return model_error(path, "Invalid glTF document");
  for (size_t i = 0; i < data->extensions_required_count; ++i) {
    const std::string_view name(data->extensions_required[i]);
    if (name != "KHR_texture_basisu" && name != "KHR_materials_unlit" &&
        name != "KHR_mesh_quantization") {
      SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                   "%s: Unsupported required glTF extension %s", path,
                   data->extensions_required[i]);
      return false;
    }
  }

  ModelAsset loaded;
  ModelTexture white;
  white.extent = {1, 1, 1};
  white.mip_offsets = {0};
  white.pixels.assign(4, std::byte{255});
  loaded.textures.push_back(std::move(white));
  std::vector<uint32> texture_slots(data->textures_count);
  const auto *scene = data->scene ? data->scene : data->scenes;
  for (size_t i = 0; i < data->nodes_count; ++i) {
    const auto &node = data->nodes[i];
    if (!node.mesh)
      continue;
    const auto *root = &node;
    while (root->parent)
      root = root->parent;
    if (scene) {
      const std::span roots(scene->nodes, scene->nodes_count);
      if (std::ranges::find(roots, root) == roots.end())
        continue;
    }
    if (node.skin || node.has_mesh_gpu_instancing)
      return model_error(path, "Skins and GPU instancing are not supported");
    float world[16];
    cgltf_node_transform_world(&node, world);
    for (size_t j = 0; j < node.mesh->primitives_count; ++j) {
      if (const char *error =
              append_primitive(node.mesh->primitives[j], world, *data, path,
                               texture_slots, loaded))
        return model_error(path, error);
    }
  }
  if (loaded.indices.empty() || !center_model(loaded.vertices))
    return model_error(path, "No drawable triangles in the active scene");
  model = std::move(loaded);
  return true;
}
