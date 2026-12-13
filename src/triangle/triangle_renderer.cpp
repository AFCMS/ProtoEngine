#include "triangle_renderer.hpp"
#include "model_asset.hpp"
#include "triangle_shared.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <ktx.h>
#include <memory>
#include <numbers>
#include <vulkan/vulkan_core.h>

namespace {

constexpr auto target_usage =
    gpu::TextureUsage::sampled | gpu::TextureUsage::color_attachment;
constexpr auto lookup_usage =
    gpu::TextureUsage::sampled | gpu::TextureUsage::transfer_destination;
constexpr auto color_format = gpu::Format::rgba8_srgb;
constexpr auto velocity_format = gpu::Format::rg16_float;
constexpr auto weights_format = gpu::Format::rgba8_unorm;
constexpr auto history_format = gpu::Format::rgba16_float;
constexpr auto depth_format = gpu::Format::d32_float;
constexpr float full_turn = 2.0F * std::numbers::pi_v<float>;
constexpr float pitch_limit = 85.0F * full_turn / 360.0F;
constexpr gpu::uint32x3 area_extent{160, 560, 1};
constexpr gpu::uint32x3 search_extent{64, 16, 1};
constexpr size_t area_size = size_t{area_extent.x} * area_extent.y * 2;
constexpr size_t search_size = size_t{search_extent.x} * search_extent.y;
constexpr SmaaTexture history_slots[] = {SmaaTexture::history_0,
                                         SmaaTexture::history_1};

struct Asset {
  std::unique_ptr<void, decltype(&SDL_free)> bytes{nullptr, SDL_free};
  size_t size = 0;

  gpu::ShaderStage stage(const char *entry_point) const {
    return {.code = {static_cast<const gpu::byte *>(bytes.get()), size},
            .entry_point = entry_point};
  }
};

struct ShaderEntry {
  const char *filename;
  const char *entry_point;
};

Asset load_asset(const char *filename, const char *directory = "shaders") {
  const char *base_path = SDL_GetBasePath();
  if (!base_path) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not find asset directory: %s",
                 SDL_GetError());
    return {};
  }

  char *path = nullptr;
  if (SDL_asprintf(&path, "%s%s/%s", base_path, directory, filename) < 0) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not form asset path for %s",
                 filename);
    return {};
  }
  Asset asset;
  asset.bytes.reset(SDL_LoadFile(path, &asset.size));
  if (!asset.bytes)
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not load %s: %s", path,
                 SDL_GetError());
  SDL_free(path);
  return asset;
}

gpu::PSO *create_pipeline(gpu::Device *device, const gpu::ShaderStage &vertex,
                          ShaderEntry fragment_entry,
                          gpu::Span<const gpu::ColorTargetDesc> targets,
                          gpu::Format depth = gpu::Format::undefined) {
  if (!vertex.code.data)
    return nullptr;
  const auto fragment = load_asset(fragment_entry.filename);
  if (!fragment.bytes)
    return nullptr;
  return gpu::create_graphics_pso(
      device, {.vertex = vertex,
               .fragment = fragment.stage(fragment_entry.entry_point),
               .color_targets = targets,
               .depth_format = depth});
}

void describe_sampled(gpu::TextureDescriptorHeap *heap, SmaaTexture slot,
                      gpu::Texture *texture,
                      gpu::Format format = gpu::Format::undefined) {
  gpu::write_texture_descriptor(heap, static_cast<uint32>(slot), texture,
                                gpu::TextureDescriptorType::sampled,
                                {.format = format});
}

void make_color_visible(gpu::CommandBuffer *commands) {
  gpu::barrier(commands, gpu::Stage::color_output, gpu::Access::color_write,
               gpu::Stage::fragment, gpu::Access::shader_read);
}

void fullscreen_pass(gpu::CommandBuffer *commands, const void *root,
                     gpu::RenderView *target, gpu::PSO *pipeline,
                     gpu::LoadOp load = gpu::LoadOp::discard) {
  gpu::begin_render_pass(commands, {.colors = {{.render_view = target,
                                                .load = load,
                                                .clear = {.w = 0.0F}}}});
  gpu::bind_pso(commands, pipeline);
  gpu::draw(commands, root, 3);
  gpu::end_render_pass(commands);
}

} // namespace

bool TriangleRenderer::Image::create(gpu::Device *device,
                                     const gpu::TextureDesc &desc) {
  const auto requirements = gpu::get_texture_size_align(device, desc);
  if (!requirements.size)
    return false;
  heap = gpu::create_texture_heap(device, requirements.size);
  if (!heap.owner)
    return false;
  texture = gpu::create_texture(device, desc, heap, 0);
  if (!texture)
    return false;
  constexpr auto attachment_usages =
      gpu::TextureUsage::color_attachment |
      gpu::TextureUsage::depth_stencil_attachment;
  if ((static_cast<uint32>(desc.usage) &
       static_cast<uint32>(attachment_usages)) != 0) {
    view = gpu::create_render_view(texture);
    return view != nullptr;
  }
  return true;
}

void TriangleRenderer::Image::destroy() {
  gpu::destroy_render_view(view);
  gpu::destroy_texture(texture);
  gpu::destroy_texture_heap(heap);
  *this = {};
}

TriangleRenderer::~TriangleRenderer() {
  if (!device_)
    return;
  gpu::wait_idle(device_);
  gpu::destroy_texture_descriptor_heap(textures_);
  gpu::destroy_sampler_descriptor_heap(samplers_);
  gpu::destroy_texture_descriptor_heap(model_textures_);
  gpu::destroy_sampler_descriptor_heap(model_samplers_);
  destroy_targets();
  for (auto &image : base_colors_)
    image.destroy();
  skybox_.destroy();
  gpu::destroy_gpu_heap(model_vertices_);
  gpu::destroy_gpu_heap(model_indices_);
  area_.destroy();
  search_.destroy();
  gpu::destroy_pso(scene_pso_);
  gpu::destroy_pso(skybox_pso_);
  gpu::destroy_pso(edge_pso_);
  gpu::destroy_pso(weights_pso_);
  gpu::destroy_pso(neighborhood_pso_);
  gpu::destroy_pso(resolve_pso_);
  for (const auto &frame : frames_) {
    gpu::destroy_command_pool(frame.commands);
    gpu::destroy_gpu_heap(frame.root);
  }
  gpu::destroy_timeline_semaphore(completion_.semaphore);
  gpu::destroy_device(device_);
}

bool TriangleRenderer::initialize(const gpu::DeviceDesc &desc,
                                  const char *model_path) {
  device_ = gpu::create_device(desc).device;
  if (!device_)
    return false;

  completion_.semaphore = gpu::create_timeline_semaphore(device_);
  if (!completion_.semaphore)
    return false;
  for (auto &frame : frames_) {
    frame.commands = gpu::create_command_pool(device_);
    frame.root = gpu::create_gpu_heap(device_, sizeof(TriangleFrame));
    if (!frame.commands || !frame.root.range.cpu)
      return false;
  }

  if (model_path && (!upload_model(model_path) || !upload_skybox()))
    return false;
  if (!create_pipelines(desc.swapchain_format))
    return false;
  if (antialiasing_ == Antialiasing::off)
    return true;

  samplers_ = gpu::create_sampler_descriptor_heap(
      device_, static_cast<uint32>(SmaaSampler::count));
  if (!samplers_)
    return false;
  gpu::SamplerDesc clamp{
      .mip_filter = gpu::Filter::nearest,
      .address_u = gpu::AddressMode::clamp_to_edge,
      .address_v = gpu::AddressMode::clamp_to_edge,
      .address_w = gpu::AddressMode::clamp_to_edge,
  };
  gpu::write_sampler_descriptor(
      samplers_, static_cast<uint32>(SmaaSampler::linear_clamp), clamp);
  clamp.min_filter = gpu::Filter::nearest;
  clamp.mag_filter = gpu::Filter::nearest;
  gpu::write_sampler_descriptor(
      samplers_, static_cast<uint32>(SmaaSampler::point_clamp), clamp);
  return upload_lookup_textures();
}

bool TriangleRenderer::create_pipelines(gpu::Format output_format) {
  const bool temporal = antialiasing_ == Antialiasing::smaa_t2x;
  const bool off = antialiasing_ == Antialiasing::off;
  const gpu::ColorTargetDesc scene_targets[] = {
      {.format = off ? output_format : color_format},
      {.format = velocity_format},
  };
  const bool model = model_index_count_ != 0;
  const auto scene =
      load_asset(model ? "model.vert.shader" : "triangle.vert.shader");
  ShaderEntry scene_fragment;
  if (model)
    scene_fragment =
        temporal ? ShaderEntry{"model_temporal.frag.shader", "modelTemporal"}
                 : ShaderEntry{"model.frag.shader", "modelFragment"};
  else
    scene_fragment =
        temporal ? ShaderEntry{"scene_temporal.frag.shader", "sceneTemporal"}
                 : ShaderEntry{"triangle.frag.shader", "fragmentMain"};
  scene_pso_ = create_pipeline(
      device_, scene.stage(model ? "modelVertex" : "vertexMain"),
      scene_fragment, {scene_targets, temporal ? 2U : 1U},
      model ? depth_format : gpu::Format::undefined);
  if (!scene_pso_)
    return false;
  if (model) {
    const auto sky = load_asset("skybox.vert.shader");
    skybox_pso_ = create_pipeline(
        device_, sky.stage("skyVertex"),
        temporal ? ShaderEntry{"skybox_temporal.frag.shader", "skyTemporal"}
                 : ShaderEntry{"skybox.frag.shader", "skyFragment"},
        {scene_targets, temporal ? 2U : 1U}, depth_format);
    if (!skybox_pso_)
      return false;
  }
  if (off)
    return true;

  if (!gpu::get_texture_size_align(
           device_, {.format = edge_format_, .usage = target_usage})
           .size)
    edge_format_ = weights_format;

  const auto fullscreen = load_asset("smaa.vert.shader");
  const auto fullscreen_stage = fullscreen.stage("fullscreenMain");
  edge_pso_ = create_pipeline(device_, fullscreen_stage,
                              {"smaa_edges.frag.shader", "edgesMain"},
                              {{.format = edge_format_}});
  weights_pso_ = create_pipeline(device_, fullscreen_stage,
                                 {"smaa_weights.frag.shader", "weightsMain"},
                                 {{.format = weights_format}});
  neighborhood_pso_ =
      create_pipeline(device_, fullscreen_stage,
                      {temporal ? "smaa_neighborhood_temporal.frag.shader"
                                : "smaa_neighborhood.frag.shader",
                       "neighborhoodMain"},
                      {{.format = temporal ? history_format : output_format}});
  if (temporal)
    resolve_pso_ = create_pipeline(device_, fullscreen_stage,
                                   {"smaa_resolve.frag.shader", "resolveMain"},
                                   {{.format = output_format}});
  return edge_pso_ && weights_pso_ && neighborhood_pso_ &&
         (!temporal || resolve_pso_);
}

bool TriangleRenderer::upload_model(const char *path) {
  ModelAsset model;
  if (!load_model_asset(path, model))
    return false;
  const auto vertex_bytes = model.vertices.size() * sizeof(ModelVertex);
  const auto index_bytes = model.indices.size() * sizeof(uint32);
  model_vertices_ = gpu::create_gpu_heap(device_, vertex_bytes);
  model_indices_ = gpu::create_gpu_heap(device_, index_bytes);
  const auto texture_count = static_cast<uint32>(model.textures.size());
  // The skybox takes the slot after the material textures in both heaps.
  model_textures_ =
      gpu::create_texture_descriptor_heap(device_, texture_count + 1);
  model_samplers_ =
      gpu::create_sampler_descriptor_heap(device_, texture_count + 1);
  if (!model_vertices_.range.cpu || !model_indices_.range.cpu ||
      !model_textures_ || !model_samplers_)
    return false;
  std::memcpy(model_vertices_.range.cpu, model.vertices.data(), vertex_bytes);
  std::memcpy(model_indices_.range.cpu, model.indices.data(), index_bytes);

  base_colors_.resize(texture_count);
  size_t staging_bytes = 0;
  for (uint32 i = 0; i < texture_count; ++i) {
    const auto &source = model.textures[i];
    auto &image = base_colors_[i];
    if (!image.create(device_, {.extent = source.extent,
                                .mip_levels = static_cast<uint32>(
                                    source.mip_offsets.size()),
                                .format = color_format,
                                .usage = lookup_usage}))
      return false;
    gpu::write_texture_descriptor(
        model_textures_, i, image.texture, gpu::TextureDescriptorType::sampled,
        {.mip_count = source.mip_filtering ? 0U : 1U});
    gpu::write_sampler_descriptor(model_samplers_, i, source.sampler);
    staging_bytes += source.pixels.size();
  }
  const auto staging = gpu::create_gpu_heap(device_, staging_bytes);
  if (!staging.range.cpu) {
    gpu::destroy_gpu_heap(staging);
    return false;
  }
  auto *commands = gpu::begin_commands(frames_.front().commands);
  size_t cursor = 0;
  for (uint32 i = 0; i < texture_count; ++i) {
    const auto &source = model.textures[i];
    auto *texture = base_colors_[i].texture;
    std::memcpy(staging.range.cpu + cursor, source.pixels.data(),
                source.pixels.size());
    gpu::initialize_texture(commands, texture);
    for (uint32 level = 0; level < source.mip_offsets.size(); ++level) {
      const auto offset = source.mip_offsets[level];
      gpu::copy_memory_to_texture(commands,
                                  {.gpu = staging.range.gpu + cursor + offset,
                                   .size = source.pixels.size() - offset},
                                  texture, {.mip_level = level});
    }
    cursor += source.pixels.size();
  }
  finish_upload(commands);
  gpu::destroy_gpu_heap(staging);
  model_index_count_ = static_cast<uint32>(model.indices.size());
  SDL_Log("Loaded model %s (%u triangles)", path, model_index_count_ / 3);
  return true;
}

bool TriangleRenderer::upload_skybox() {
  const auto file = load_asset("qwantani_moon_noon.ktx2", "skyboxes");
  if (!file.bytes)
    return false;

  ktxTexture2 *raw = nullptr;
  const auto result = ktxTexture2_CreateFromMemory(
      static_cast<const ktx_uint8_t *>(file.bytes.get()), file.size,
      KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &raw);
  if (result != KTX_SUCCESS) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not load skybox KTX2: %s",
                 ktxErrorString(result));
    return false;
  }
  const std::unique_ptr<ktxTexture2, decltype(&ktxTexture2_Destroy)> cube(
      raw, ktxTexture2_Destroy);
  constexpr uint32 face_count = 6;
  const auto width = cube->baseWidth;
  if (!cube->isCubemap || cube->isArray || cube->numDimensions != 2 ||
      cube->numFaces != face_count || width != cube->baseHeight ||
      cube->numLevels == 0 || cube->numLevels > std::bit_width(width) ||
      cube->generateMipmaps || cube->orientation.x != KTX_ORIENT_X_RIGHT ||
      cube->orientation.y != KTX_ORIENT_Y_DOWN ||
      cube->vkFormat != VK_FORMAT_B10G11R11_UFLOAT_PACK32) {
    SDL_LogError(
        SDL_LOG_CATEGORY_RENDER,
        "Expected a top-left packed HDR KTX2 cubemap with stored mips");
    return false;
  }

  auto *texture = ktxTexture(cube.get());
  const auto *pixels = ktxTexture_GetData(texture);
  const auto size = ktxTexture_GetDataSize(texture);
  std::array<ktx_size_t, 32> mip_offsets{};
  for (uint32 level = 0; level < cube->numLevels; ++level) {
    auto &offset = mip_offsets[level];
    // The six packed 32-bit faces of each KTX2 mip are contiguous.
    const auto face_size = ktxTexture_GetImageSize(texture, level);
    if (ktxTexture_GetImageOffset(texture, level, 0, 0, &offset) !=
            KTX_SUCCESS ||
        offset > size || face_size > (size - offset) / face_count) {
      SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Invalid cubemap mip %u", level);
      return false;
    }
  }

  if (!skybox_.create(device_, {.type = gpu::TextureType::cube,
                                .extent = {width, width, 1},
                                .mip_levels = cube->numLevels,
                                .layer_count = face_count,
                                .format = gpu::Format::rg11b10_float,
                                .usage = lookup_usage}))
    return false;
  const auto slot = static_cast<uint32>(base_colors_.size());
  gpu::write_texture_descriptor(model_textures_, slot, skybox_.texture,
                                gpu::TextureDescriptorType::sampled);
  gpu::write_sampler_descriptor(model_samplers_, slot,
                                {.address_u = gpu::AddressMode::clamp_to_edge,
                                 .address_v = gpu::AddressMode::clamp_to_edge,
                                 .address_w = gpu::AddressMode::clamp_to_edge});

  const auto staging = gpu::create_gpu_heap(device_, size);
  if (!staging.range.cpu) {
    gpu::destroy_gpu_heap(staging);
    return false;
  }
  std::memcpy(staging.range.cpu, pixels, size);
  auto *commands = gpu::begin_commands(frames_.front().commands);
  gpu::initialize_texture(commands, skybox_.texture);
  for (uint32 level = 0; level < cube->numLevels; ++level) {
    const auto offset = mip_offsets[level];
    gpu::copy_memory_to_texture(
        commands, {.gpu = staging.range.gpu + offset, .size = size - offset},
        skybox_.texture, {.mip_level = level, .slice_count = face_count});
  }
  finish_upload(commands);
  gpu::destroy_gpu_heap(staging);
  return true;
}

void TriangleRenderer::finish_upload(gpu::CommandBuffer *commands) {
  gpu::barrier(commands, gpu::Stage::transfer, gpu::Access::transfer_write,
               gpu::Stage::fragment, gpu::Access::shader_read);
  gpu::end_commands(commands);
  ++completion_.value;
  gpu::submit(device_, {.commands = {commands}, .completion = completion_});
  gpu::wait_timeline(completion_);
  gpu::reset_command_pool(frames_.front().commands);
}

bool TriangleRenderer::upload_lookup_textures() {
  const auto area = load_asset("AreaTex.rg8");
  const auto search = load_asset("SearchTex.r8");
  if (!area.bytes || !search.bytes)
    return false;
  if (area.size != area_size || search.size != search_size) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                 "Unexpected SMAA lookup texture size");
    return false;
  }
  if (!area_.create(device_, {.extent = area_extent,
                              .format = gpu::Format::rg8_unorm,
                              .usage = lookup_usage}) ||
      !search_.create(device_, {.extent = search_extent,
                                .format = gpu::Format::r8_unorm,
                                .usage = lookup_usage}))
    return false;

  const auto area_staging = gpu::create_gpu_heap(device_, area_size);
  const auto search_staging = gpu::create_gpu_heap(device_, search_size);
  if (!area_staging.range.cpu || !search_staging.range.cpu) {
    gpu::destroy_gpu_heap(area_staging);
    gpu::destroy_gpu_heap(search_staging);
    return false;
  }
  std::memcpy(area_staging.range.cpu, area.bytes.get(), area_size);
  std::memcpy(search_staging.range.cpu, search.bytes.get(), search_size);

  auto *commands = gpu::begin_commands(frames_.front().commands);
  gpu::initialize_texture(commands, area_.texture);
  gpu::initialize_texture(commands, search_.texture);
  gpu::copy_memory_to_texture(commands, gpu::gpu_range(area_staging),
                              area_.texture);
  gpu::copy_memory_to_texture(commands, gpu::gpu_range(search_staging),
                              search_.texture);
  finish_upload(commands);
  gpu::destroy_gpu_heap(area_staging);
  gpu::destroy_gpu_heap(search_staging);
  return true;
}

bool TriangleRenderer::resize_targets(gpu::CommandBuffer *commands,
                                      gpu::uint32x2 extent) {
  if (extent.x == extent_.x && extent.y == extent_.y)
    return true;

  // The heap owns sampled views of the targets. Retire it before the images.
  if (textures_ || depth_.texture)
    gpu::wait_timeline(completion_);
  gpu::destroy_texture_descriptor_heap(textures_);
  textures_ = nullptr;
  destroy_targets();
  reset_history();

  const gpu::uint32x3 size{extent.x, extent.y, 1};
  if (model_index_count_ != 0) {
    if (!depth_.create(device_,
                       {.extent = size,
                        .format = depth_format,
                        .usage = gpu::TextureUsage::depth_stencil_attachment}))
      return false;
    gpu::initialize_texture(commands, depth_.texture);
  }
  if (antialiasing_ == Antialiasing::off) {
    extent_ = extent;
    return true;
  }
  if (!color_.create(device_, {.extent = size,
                               .format = color_format,
                               .srgb_views = true,
                               .usage = target_usage}) ||
      !edges_.create(
          device_,
          {.extent = size, .format = edge_format_, .usage = target_usage}) ||
      !weights_.create(
          device_,
          {.extent = size, .format = weights_format, .usage = target_usage}))
    return false;
  const bool temporal = antialiasing_ == Antialiasing::smaa_t2x;
  if (temporal) {
    if (!velocity_.create(
            device_,
            {.extent = size, .format = velocity_format, .usage = target_usage}))
      return false;
    for (auto &image : history_)
      if (!image.create(device_, {.extent = size,
                                  .format = history_format,
                                  .usage = target_usage}))
        return false;
  }

  textures_ = gpu::create_texture_descriptor_heap(
      device_, static_cast<uint32>(SmaaTexture::count));
  if (!textures_)
    return false;
  describe_sampled(textures_, SmaaTexture::area, area_.texture);
  describe_sampled(textures_, SmaaTexture::search, search_.texture);
  describe_sampled(textures_, SmaaTexture::color_linear, color_.texture);
  describe_sampled(textures_, SmaaTexture::color_encoded, color_.texture,
                   gpu::Format::rgba8_unorm);
  describe_sampled(textures_, SmaaTexture::edges, edges_.texture);
  describe_sampled(textures_, SmaaTexture::weights, weights_.texture);
  gpu::initialize_texture(commands, color_.texture);
  gpu::initialize_texture(commands, edges_.texture);
  gpu::initialize_texture(commands, weights_.texture);
  if (temporal) {
    describe_sampled(textures_, SmaaTexture::velocity, velocity_.texture);
    gpu::initialize_texture(commands, velocity_.texture);
    for (unsigned index = 0; index < history_.size(); ++index) {
      describe_sampled(textures_, history_slots[index],
                       history_[index].texture);
      gpu::initialize_texture(commands, history_[index].texture);
    }
  }
  extent_ = extent;
  return true;
}

void TriangleRenderer::destroy_targets() {
  depth_.destroy();
  color_.destroy();
  edges_.destroy();
  weights_.destroy();
  velocity_.destroy();
  for (auto &image : history_)
    image.destroy();
}

void TriangleRenderer::draw_scene(gpu::CommandBuffer *commands,
                                  const void *root,
                                  gpu::RenderView *output) const {
  const bool model = model_index_count_ != 0;
  const auto load = model ? gpu::LoadOp::discard : gpu::LoadOp::clear;
  const gpu::ColorAttachment attachments[] = {
      {.render_view = output,
       .load = load,
       .clear = {.x = 0.012F, .y = 0.016F, .z = 0.026F}},
      {.render_view = velocity_.view, .load = load},
  };
  const bool temporal = antialiasing_ == Antialiasing::smaa_t2x;
  gpu::RenderingDesc pass{.colors = {attachments, temporal ? 2U : 1U}};
  if (model) {
    // Queue zero reuses the depth attachment across submissions.
    gpu::barrier(
        commands, gpu::Stage::depth_stencil_tests,
        gpu::Access::depth_stencil_write, gpu::Stage::depth_stencil_tests,
        gpu::Access::depth_stencil_read | gpu::Access::depth_stencil_write);
    gpu::set_texture_descriptor_heap(commands, model_textures_);
    gpu::set_sampler_descriptor_heap(commands, model_samplers_);
    pass.depth = {.render_view = depth_.view,
                  .load = gpu::LoadOp::clear,
                  .store = gpu::StoreOp::discard};
  }
  gpu::begin_render_pass(commands, pass);
  gpu::bind_pso(commands, scene_pso_);
  if (model) {
    gpu::set_depth_stencil(commands, {.depth_test = true, .depth_write = true});
    gpu::draw_indexed(commands, root, gpu::gpu_range(model_indices_),
                      gpu::IndexType::uint32, model_index_count_);
    // At depth 1 the sky shades only the pixels the model didn't cover.
    gpu::bind_pso(commands, skybox_pso_);
    gpu::set_depth_stencil(
        commands,
        {.depth_test = true, .depth_compare = gpu::CompareOp::less_equal});
    gpu::draw(commands, root, 3);
  } else {
    gpu::draw(commands, root, 3);
  }
  gpu::end_render_pass(commands);
}

void TriangleRenderer::draw_smaa(gpu::CommandBuffer *commands, const void *root,
                                 gpu::RenderView *output) const {
  // Queue zero reuses the images across submissions. Complete all prior
  // fragment reads and color writes before the next attachment overwrites.
  gpu::barrier(commands, gpu::Stage::fragment, gpu::Access::shader_read,
               gpu::Stage::color_output, gpu::Access::color_write);
  gpu::barrier(commands, gpu::Stage::color_output, gpu::Access::color_write,
               gpu::Stage::color_output, gpu::Access::color_write);
  draw_scene(commands, root, color_.view);
  gpu::set_texture_descriptor_heap(commands, textures_);
  gpu::set_sampler_descriptor_heap(commands, samplers_);
  make_color_visible(commands);
  fullscreen_pass(commands, root, edges_.view, edge_pso_, gpu::LoadOp::clear);
  make_color_visible(commands);
  fullscreen_pass(commands, root, weights_.view, weights_pso_,
                  gpu::LoadOp::clear);
  make_color_visible(commands);
  if (antialiasing_ == Antialiasing::smaa_t2x) {
    fullscreen_pass(commands, root, history_[phase_].view, neighborhood_pso_);
    make_color_visible(commands);
    fullscreen_pass(commands, root, output, resolve_pso_);
  } else {
    fullscreen_pass(commands, root, output, neighborhood_pso_);
  }
}

FrameStatus TriangleRenderer::draw_frame(float offset_uv,
                                         float elapsed_seconds) {
  if (completion_.value >= frames_.size()) {
    gpu::wait_timeline({.semaphore = completion_.semaphore,
                        .value = completion_.value - frames_.size() + 1});
  }
  const auto &slot = frames_[completion_.value % frames_.size()];
  gpu::reset_command_pool(slot.commands);
  auto *commands = gpu::begin_commands(slot.commands);
  const auto frame = gpu::acquire(commands);
  if (!frame.render_view) {
    gpu::end_commands(commands);
    return FrameStatus::unavailable;
  }

  const bool off = antialiasing_ == Antialiasing::off;
  if ((!off || model_index_count_ != 0) &&
      !resize_targets(commands, frame.extent)) {
    // NoGraphicsAPI requires every acquired image to be presented, even
    // if we cannot allocate the size-dependent offscreen textures.
    gpu::begin_render_pass(commands,
                           {.colors = {{.render_view = frame.render_view,
                                        .load = gpu::LoadOp::clear}}});
    gpu::end_render_pass(commands);
    present(commands);
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not create render targets");
    return FrameStatus::error;
  }

  const float width = static_cast<float>(frame.extent.x);
  const float height = static_cast<float>(frame.extent.y);
  TriangleFrame root{};
  root.transform.x = 2.0F * offset_uv;
  root.metrics = {1.0F / width, 1.0F / height, width, height};
  if (model_index_count_ != 0) {
    update_camera(elapsed_seconds);
    root.skybox_slot = static_cast<uint32>(base_colors_.size());
    root.model_vertices =
        reinterpret_cast<ModelVertex *>(model_vertices_.range.gpu);
    // Keep a 50-degree FOV on the shorter axis to fit the normalized model
    // in both landscape and portrait windows.
    const float focal_length =
        1.0F / std::tan(25.0F * std::numbers::pi_v<float> / 180.0F);
    root.camera_projection = {focal_length * std::min(1.0F, height / width),
                              focal_length * std::min(1.0F, width / height),
                              3.4F, 0.1F};

    const float sin_yaw = std::sin(camera_yaw_);
    const float cos_yaw = std::cos(camera_yaw_);
    const float sin_pitch = std::sin(camera_pitch_);
    const float cos_pitch = std::cos(camera_pitch_);
    root.camera_right = {cos_yaw, 0.0F, -sin_yaw, 0.0F};
    // Clip Y points down, and clip Z increases away from the camera.
    root.camera_down = {sin_yaw * sin_pitch, -cos_pitch, cos_yaw * sin_pitch,
                        0.0F};
    root.camera_forward = {-sin_yaw * cos_pitch, -sin_pitch,
                           -cos_yaw * cos_pitch, 0.0F};
  }
  const bool temporal = antialiasing_ == Antialiasing::smaa_t2x;
  if (temporal) {
    // Clip displacement is opposite the raster sample position.
    const float jitter = phase_ == 0 ? -0.5F : 0.5F;
    root.clip_jitter = {jitter * root.metrics.x, jitter * root.metrics.y};
    root.transform.x += root.clip_jitter.x;
    root.transform.y = root.clip_jitter.y;
    root.transform.z = history_valid_ ? offset_uv - previous_offset_uv_ : 0.0F;
    const float index = static_cast<float>(phase_ + 1);
    root.subsample_indices = {index, index, index, 0.0F};
    root.current_history = static_cast<uint32>(history_slots[phase_]);
    root.previous_history = static_cast<uint32>(history_slots[phase_ ^ 1U]);
    root.history_valid = history_valid_ ? 1U : 0U;
  }
  std::memcpy(slot.root.range.cpu, &root, sizeof(root));
  if (off)
    draw_scene(commands, slot.root.range.gpu, frame.render_view);
  else
    draw_smaa(commands, slot.root.range.gpu, frame.render_view);

  present(commands);
  if (temporal) {
    phase_ ^= 1U;
    previous_offset_uv_ = offset_uv;
    history_valid_ = true;
  }
  return FrameStatus::submitted;
}

void TriangleRenderer::present(gpu::CommandBuffer *commands) {
  gpu::end_commands(commands);
  ++completion_.value;
  gpu::submit_and_present(device_,
                          {.commands = {commands}, .completion = completion_});
}

void TriangleRenderer::orbit_camera(float yaw_delta, float pitch_delta) {
  if (model_index_count_ == 0)
    return;
  target_yaw_ = std::remainder(target_yaw_ + yaw_delta, full_turn);
  target_pitch_ = std::clamp(target_pitch_ + pitch_delta, -pitch_limit, pitch_limit);
}

void TriangleRenderer::update_camera(float elapsed_seconds) {
  if (camera_yaw_ == target_yaw_ && camera_pitch_ == target_pitch_)
    return;

  // Mouse reports can be coarser than rendered frames. Ease both the sky and
  // model toward the same pose so a report doesn't jerk the whole background.
  constexpr float response_seconds = 0.035F;
  constexpr float snap_angle = 0.0001F;
  const float blend = -std::expm1(-elapsed_seconds / response_seconds);
  const float yaw_delta = std::remainder(target_yaw_ - camera_yaw_, full_turn);
  const float yaw = std::abs(yaw_delta) < snap_angle
                        ? target_yaw_
                        : std::remainder(camera_yaw_ + yaw_delta * blend, full_turn);
  const float pitch = std::abs(target_pitch_ - camera_pitch_) < snap_angle
                          ? target_pitch_
                          : std::lerp(camera_pitch_, target_pitch_, blend);
  if (yaw == camera_yaw_ && pitch == camera_pitch_)
    return;
  camera_yaw_ = yaw;
  camera_pitch_ = pitch;
  // The temporal velocity only describes the scene animation, not orbiting.
  reset_history();
}

void TriangleRenderer::reset_history() {
  history_valid_ = false;
  phase_ = 0;
}

const char *TriangleRenderer::device_name() const {
  return gpu::get_device_caps(device_).device_name;
}
