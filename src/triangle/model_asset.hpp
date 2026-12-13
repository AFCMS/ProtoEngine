#ifndef PROTOENGINE_MODEL_ASSET_HPP
#define PROTOENGINE_MODEL_ASSET_HPP

#include "triangle_shared.h"

#include <NoGraphicsAPI/NoGraphicsAPI.hpp>
#include <cstddef>
#include <vector>

struct ModelTexture {
  gpu::uint32x3 extent{};
  gpu::SamplerDesc sampler{};
  bool mip_filtering = true;
  std::vector<std::byte> pixels;
  std::vector<size_t> mip_offsets;
};

struct ModelAsset {
  std::vector<ModelVertex> vertices;
  std::vector<uint32> indices;
  std::vector<ModelTexture> textures;
};

// Loads the active scene as an opaque, static, base-color preview.
bool load_model_asset(const char *path, ModelAsset &model);

#endif
