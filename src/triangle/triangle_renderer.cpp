#include "triangle_renderer.hpp"
#include "triangle_shared.h"

#include <SDL3/SDL.h>
#include <cstring>
#include <memory>

namespace {

constexpr auto target_usage =
    gpu::TextureUsage::sampled | gpu::TextureUsage::color_attachment;
constexpr auto lookup_usage =
    gpu::TextureUsage::sampled | gpu::TextureUsage::transfer_destination;
constexpr auto color_format = gpu::Format::rgba8_srgb;
constexpr auto velocity_format = gpu::Format::rg16_float;
constexpr auto weights_format = gpu::Format::rgba8_unorm;
constexpr auto history_format = gpu::Format::rgba16_float;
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

Asset load_asset(const char *filename) {
  const char *base_path = SDL_GetBasePath();
  if (!base_path) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not find shader directory: %s",
                 SDL_GetError());
    return {};
  }

  char *path = nullptr;
  if (SDL_asprintf(&path, "%sshaders/%s", base_path, filename) < 0) {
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
                          gpu::Span<const gpu::ColorTargetDesc> targets) {
  if (!vertex.code.data)
    return nullptr;
  const auto fragment = load_asset(fragment_entry.filename);
  if (!fragment.bytes)
    return nullptr;
  return gpu::create_graphics_pso(
      device, {.vertex = vertex,
               .fragment = fragment.stage(fragment_entry.entry_point),
               .color_targets = targets});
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
  if ((static_cast<uint32>(desc.usage) &
       static_cast<uint32>(gpu::TextureUsage::color_attachment)) != 0) {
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
  destroy_targets();
  area_.destroy();
  search_.destroy();
  gpu::destroy_pso(scene_pso_);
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

bool TriangleRenderer::initialize(const gpu::DeviceDesc &desc) {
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
  const auto scene = load_asset("triangle.vert.shader");
  const ShaderEntry scene_fragment =
      temporal ? ShaderEntry{"scene_temporal.frag.shader", "sceneTemporal"}
               : ShaderEntry{"triangle.frag.shader", "fragmentMain"};
  scene_pso_ =
      create_pipeline(device_, scene.stage("vertexMain"), scene_fragment,
                      {scene_targets, temporal ? 2U : 1U});
  if (!scene_pso_ || off)
    return scene_pso_ != nullptr;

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
  gpu::barrier(commands, gpu::Stage::transfer, gpu::Access::transfer_write,
               gpu::Stage::fragment, gpu::Access::shader_read);
  gpu::end_commands(commands);
  ++completion_.value;
  gpu::submit(device_, {.commands = {commands}, .completion = completion_});
  gpu::wait_timeline(completion_);
  gpu::destroy_gpu_heap(area_staging);
  gpu::destroy_gpu_heap(search_staging);
  return true;
}

bool TriangleRenderer::resize_targets(gpu::CommandBuffer *commands,
                                      gpu::uint32x2 extent) {
  if (extent.x == extent_.x && extent.y == extent_.y)
    return true;

  // The heap owns sampled views of the targets. Retire it before the images.
  if (textures_)
    gpu::wait_timeline(completion_);
  gpu::destroy_texture_descriptor_heap(textures_);
  textures_ = nullptr;
  destroy_targets();
  reset_history();

  const gpu::uint32x3 size{extent.x, extent.y, 1};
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
  const gpu::ColorAttachment attachments[] = {
      {.render_view = output,
       .load = gpu::LoadOp::clear,
       .clear = {.x = 0.012F, .y = 0.016F, .z = 0.026F}},
      {.render_view = velocity_.view, .load = gpu::LoadOp::clear},
  };
  const bool temporal = antialiasing_ == Antialiasing::smaa_t2x;
  gpu::begin_render_pass(commands,
                         {.colors = {attachments, temporal ? 2U : 1U}});
  gpu::bind_pso(commands, scene_pso_);
  gpu::draw(commands, root, 3);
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
  gpu::set_texture_descriptor_heap(commands, textures_);
  gpu::set_sampler_descriptor_heap(commands, samplers_);

  draw_scene(commands, root, color_.view);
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

FrameStatus TriangleRenderer::draw_frame(float offset_uv) {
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
  if (!off && !resize_targets(commands, frame.extent)) {
    // NoGraphicsAPI requires every acquired image to be presented, even
    // if we cannot allocate the size-dependent offscreen textures.
    gpu::begin_render_pass(commands,
                           {.colors = {{.render_view = frame.render_view,
                                        .load = gpu::LoadOp::clear}}});
    gpu::end_render_pass(commands);
    present(commands);
    SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                 "Could not create SMAA render targets");
    return FrameStatus::error;
  }

  const float width = static_cast<float>(frame.extent.x);
  const float height = static_cast<float>(frame.extent.y);
  TriangleFrame root{};
  root.transform.x = 2.0F * offset_uv;
  root.metrics = {1.0F / width, 1.0F / height, width, height};
  const bool temporal = antialiasing_ == Antialiasing::smaa_t2x;
  if (temporal) {
    // Clip displacement is opposite the raster sample position.
    const float jitter = phase_ == 0 ? -0.5F : 0.5F;
    root.transform.x += jitter * root.metrics.x;
    root.transform.y = jitter * root.metrics.y;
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

void TriangleRenderer::reset_history() {
  history_valid_ = false;
  phase_ = 0;
}

const char *TriangleRenderer::device_name() const {
  return gpu::get_device_caps(device_).device_name;
}
