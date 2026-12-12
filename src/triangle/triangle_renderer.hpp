#ifndef PROTOENGINE_TRIANGLE_RENDERER_HPP
#define PROTOENGINE_TRIANGLE_RENDERER_HPP

#include <NoGraphicsAPI/NoGraphicsAPI.hpp>
#include <array>
#include <cstdint>

enum class Antialiasing : std::uint8_t { off, smaa1x, smaa_t2x };
enum class FrameStatus : std::uint8_t { submitted, unavailable, error };

class TriangleRenderer {
public:
  explicit TriangleRenderer(Antialiasing antialiasing)
      : antialiasing_(antialiasing) {}
  TriangleRenderer(const TriangleRenderer &) = delete;
  TriangleRenderer &operator=(const TriangleRenderer &) = delete;
  ~TriangleRenderer();

  bool initialize(const gpu::DeviceDesc &desc);
  FrameStatus draw_frame(float offset_uv);
  void reset_history();
  const char *device_name() const;

private:
  struct Image {
    gpu::TextureHeap heap{};
    gpu::Texture *texture = nullptr;
    gpu::RenderView *view = nullptr;

    bool create(gpu::Device *device, const gpu::TextureDesc &desc);
    void destroy();
  };

  struct FrameSlot {
    gpu::CommandPool *commands = nullptr;
    gpu::GpuHeap root{};
  };

  bool create_pipelines(gpu::Format output_format);
  bool upload_lookup_textures();
  bool resize_targets(gpu::CommandBuffer *commands, gpu::uint32x2 extent);
  void destroy_targets();
  void draw_scene(gpu::CommandBuffer *commands, const void *root,
                  gpu::RenderView *output) const;
  void draw_smaa(gpu::CommandBuffer *commands, const void *root,
                 gpu::RenderView *output) const;
  void present(gpu::CommandBuffer *commands);

  Antialiasing antialiasing_;
  gpu::Device *device_ = nullptr;
  gpu::TimelinePoint completion_{};
  std::array<FrameSlot, 2> frames_{};
  gpu::PSO *scene_pso_ = nullptr;
  gpu::PSO *edge_pso_ = nullptr;
  gpu::PSO *weights_pso_ = nullptr;
  gpu::PSO *neighborhood_pso_ = nullptr;
  gpu::PSO *resolve_pso_ = nullptr;
  gpu::TextureDescriptorHeap *textures_ = nullptr;
  gpu::SamplerDescriptorHeap *samplers_ = nullptr;

  Image area_;
  Image search_;
  Image color_;
  Image velocity_;
  Image edges_;
  Image weights_;
  std::array<Image, 2> history_;
  gpu::Format edge_format_ = gpu::Format::rg8_unorm;
  gpu::uint32x2 extent_{};
  unsigned phase_ = 0;
  bool history_valid_ = false;
  float previous_offset_uv_ = 0.0F;
};

#endif
